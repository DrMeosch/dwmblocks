#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#include <signal.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/signalfd.h>
#include <sys/timerfd.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>
#include <X11/Xlib.h>

#define LENGTH(X) (sizeof(X) / sizeof (X[0]))
#define CMDLENGTH		50
#define DELIMLENGTH		16
#define READLENGTH		1024
#define STATUSLENGTH	(LENGTH(blocks) * (CMDLENGTH + DELIMLENGTH) + 1)

/* The block list can be swapped out at build time, which the tests use. */
#ifndef CONFIG
#define CONFIG "config.h"
#endif

typedef struct {
	const char *icon;
	const char *command;
	unsigned int interval;
	unsigned int signal;
} Block;

#include CONFIG

static Display *dpy;
static char statusbar[LENGTH(blocks)][CMDLENGTH];
static char statusstr[2][STATUSLENGTH];
static int statuswritten;
static int printstdout;
static int signalfd_ = -1;
static int timerfd_ = -1;
static unsigned int timerinterval;
static unsigned long long elapsed;
static sigset_t origmask;

static void
die(const char *msg)
{
	fprintf(stderr, "dwmblocks: %s\n", msg);
	exit(1);
}

static unsigned int
gcd(unsigned int a, unsigned int b)
{
	while (b) {
		unsigned int t = a % b;
		a = b;
		b = t;
	}
	return a;
}

/* Whether a block with the given interval is due when the clock moves from
 * prev to now seconds, so blocks still run if timer ticks were missed. */
static int
isdue(unsigned int interval, unsigned long long prev, unsigned long long now)
{
	return interval && prev / interval != now / interval;
}

/* Formats a block as its icon followed by the first line of the command
 * output in text (n bytes, not NUL-terminated). Control characters are
 * dropped since dwm reads them as block markers, and the result is cut to
 * fit CMDLENGTH without splitting a UTF-8 sequence. */
static void
formatblock(char *out, const char *icon, const char *text, size_t n)
{
	char buf[CMDLENGTH]; /* one byte more than fits, to find a clean cut */
	size_t len = 0;

	for (; *icon && len < sizeof(buf); icon++)
		buf[len++] = *icon;
	for (size_t i = 0; i < n && text[i] != '\n' && len < sizeof(buf); i++)
		if ((unsigned char)text[i] >= ' ' && text[i] != 0x7f)
			buf[len++] = text[i];
	/* Cut before the first byte that does not fit, backing up to the start
	 * of the UTF-8 sequence it belongs to. */
	if (len == sizeof(buf))
		for (len--; len > 0 && ((unsigned char)buf[len] & 0xc0) == 0x80; len--)
			;
	memcpy(out, buf, len);
	out[len] = '\0';
}

/* Joins the non-empty block outputs with delim into dst. With markers set,
 * each block starts with its signal number as a raw byte, which dwm's
 * statuscmd patch uses to tell which block was clicked. Blocks that do not
 * fit in size are left out. */
static void
buildstatus(char *dst, size_t size, const Block *b, char out[][CMDLENGTH],
            size_t n, const char *delim, int markers)
{
	size_t len = 0, dlen = strlen(delim), tlen;
	int marker;

	dst[0] = '\0';
	for (size_t i = 0; i < n; i++) {
		if (!(tlen = strlen(out[i])))
			continue;
		marker = markers && b[i].signal;
		if (len + (len ? dlen : 0) + marker + tlen >= size)
			break;
		if (len) {
			memcpy(dst + len, delim, dlen);
			len += dlen;
		}
		if (marker)
			dst[len++] = b[i].signal;
		memcpy(dst + len, out[i], tlen + 1);
		len += tlen;
	}
}

/* Prepares a forked child to run a command like any other program, without
 * the signal mask dwmblocks uses for its signalfd, and with the default
 * SIGPIPE action even if dwmblocks was started with SIGPIPE ignored, so
 * commands writing to a closed pipe end instead of running forever. */
static void
childsetup(void)
{
	sigprocmask(SIG_SETMASK, &origmask, NULL);
	signal(SIGPIPE, SIG_DFL);
}

/* Runs the block command through the shell and stores its formatted output
 * in output. On failure the previous output is kept. */
static void
getcmd(const Block *block, char *output)
{
	char buf[READLENGTH];
	size_t n = 0;
	ssize_t r;
	int fds[2];
	pid_t pid;

	if (pipe2(fds, O_CLOEXEC) == -1) {
		perror("dwmblocks: pipe");
		return;
	}
	if ((pid = fork()) == -1) {
		perror("dwmblocks: fork");
		close(fds[0]);
		close(fds[1]);
		return;
	}
	if (pid == 0) {
		childsetup();
		if (fds[1] == STDOUT_FILENO)
			fcntl(fds[1], F_SETFD, 0);
		else
			dup2(fds[1], STDOUT_FILENO);
		execl("/bin/sh", "sh", "-c", block->command, (char *)NULL);
		_exit(127);
	}
	close(fds[1]);
	/* Only the first line is shown, so stop reading once it is complete. */
	while (n < sizeof(buf)) {
		r = read(fds[0], buf + n, sizeof(buf) - n);
		if (r == -1 && errno == EINTR)
			continue;
		if (r <= 0)
			break;
		n += r;
		/* Parenthesized to bypass glibc's C11 _Generic memchr macro under -std=c99 -pedantic. */
		if ((memchr)(buf + n - r, '\n', r))
			break;
	}
	close(fds[0]);
	while (waitpid(pid, NULL, 0) == -1 && errno == EINTR)
		;
	formatblock(output, block->icon, buf, n);
}

static void
getcmds(int all, unsigned long long prev, unsigned long long now)
{
	for (size_t i = 0; i < LENGTH(blocks); i++)
		if (all || isdue(blocks[i].interval, prev, now))
			getcmd(&blocks[i], statusbar[i]);
}

static void
getsigcmds(unsigned int signal)
{
	for (size_t i = 0; i < LENGTH(blocks); i++)
		if (blocks[i].signal == signal)
			getcmd(&blocks[i], statusbar[i]);
}

static void
writestatus(void)
{
	buildstatus(statusstr[0], STATUSLENGTH, blocks, statusbar,
	            LENGTH(blocks), delim, !printstdout);
	if (statuswritten && !strcmp(statusstr[0], statusstr[1]))
		return;
	memcpy(statusstr[1], statusstr[0], STATUSLENGTH);
	statuswritten = 1;
	if (printstdout) {
		if (puts(statusstr[0]) == EOF || fflush(stdout) == EOF)
			die("failed to write status");
	} else {
		XStoreName(dpy, DefaultRootWindow(dpy), statusstr[0]);
		XFlush(dpy);
	}
}

static void
checkblocks(void)
{
	char msg[64];

	for (size_t i = 0; i < LENGTH(blocks); i++) {
		if (blocks[i].signal > (unsigned int)(SIGRTMAX - SIGRTMIN)) {
			snprintf(msg, sizeof(msg), "block %zu: signal %u is above %d",
			         i + 1, blocks[i].signal, SIGRTMAX - SIGRTMIN);
			die(msg);
		}
	}
}

static void
setupsignals(void)
{
	sigset_t signals;

	sigemptyset(&signals);
	sigaddset(&signals, SIGUSR1); /* Button events */
	sigaddset(&signals, SIGTERM);
	sigaddset(&signals, SIGINT);
	/* All real-time signals, so unassigned ones are ignored instead of
	 * terminating dwmblocks. */
	for (int i = SIGRTMIN; i <= SIGRTMAX; i++)
		sigaddset(&signals, i);
	if (sigprocmask(SIG_BLOCK, &signals, &origmask) == -1)
		die("cannot block signals");
	if ((signalfd_ = signalfd(-1, &signals, SFD_CLOEXEC)) == -1)
		die("cannot create signalfd");
}

static void
setuptimer(void)
{
	struct itimerspec its = {0};

	/* Tick at the greatest common divisor of all intervals. */
	for (size_t i = 0; i < LENGTH(blocks); i++)
		timerinterval = gcd(blocks[i].interval, timerinterval);
	if (!timerinterval)
		return;
	/* CLOCK_BOOTTIME keeps counting during suspend, so blocks refresh
	 * right after resume. */
	if ((timerfd_ = timerfd_create(CLOCK_BOOTTIME, TFD_CLOEXEC)) == -1)
		die("cannot create timerfd");
	its.it_value.tv_sec = its.it_interval.tv_sec = timerinterval;
	if (timerfd_settime(timerfd_, 0, &its, NULL) == -1)
		die("cannot start timer");
}

/* Runs the command of the clicked block with BLOCK_BUTTON set, then signals
 * dwmblocks to refresh the block if the command succeeded. value holds the
 * block signal in its upper bits and the mouse button in its lowest byte. */
static void
buttonhandler(int value)
{
	unsigned int sig = (unsigned int)value >> 8;
	int button = value & 0xff;
	const Block *block = NULL;
	char buttonstr[4];
	pid_t parent = getpid(), pid;
	int fd;

	for (size_t i = 0; sig && i < LENGTH(blocks); i++) {
		if (blocks[i].signal == sig) {
			block = &blocks[i];
			break;
		}
	}
	if (!block)
		return;
	if ((pid = fork()) == -1) {
		perror("dwmblocks: fork");
		return;
	}
	if (pid == 0) {
		/* Fork again so the command runs detached and is never left
		 * as a zombie of dwmblocks. */
		if (fork() != 0)
			_exit(0);
		childsetup();
		setsid();
		snprintf(buttonstr, sizeof(buttonstr), "%d", button);
		setenv("BLOCK_BUTTON", buttonstr, 1);
		/* The block output is read on the refresh, and must not end
		 * up in the status printed with -p. */
		if ((fd = open("/dev/null", O_WRONLY)) != -1) {
			dup2(fd, STDOUT_FILENO);
			if (fd != STDOUT_FILENO)
				close(fd);
		}
		if (system(block->command) == 0)
			kill(parent, SIGRTMIN + sig);
		_exit(0);
	}
	while (waitpid(pid, NULL, 0) == -1 && errno == EINTR)
		;
}

static void
statusloop(void)
{
	struct pollfd pfd[] = {
		{.fd = signalfd_, .events = POLLIN},
		{.fd = timerfd_, .events = POLLIN},
		/* Watched so dwmblocks exits as soon as the X server goes away. */
		{.fd = dpy ? ConnectionNumber(dpy) : -1, .events = POLLIN},
	};
	struct signalfd_siginfo si;
	XEvent ev;
	uint64_t ticks;
	unsigned long long prev;

	getcmds(1, 0, 0);
	writestatus();
	for (;;) {
		if (poll(pfd, LENGTH(pfd), -1) == -1) {
			if (errno == EINTR)
				continue;
			die("poll failed");
		}
		if (pfd[2].revents)
			while (XPending(dpy))
				XNextEvent(dpy, &ev);
		if (pfd[1].revents & POLLIN &&
		    read(timerfd_, &ticks, sizeof(ticks)) == sizeof(ticks)) {
			prev = elapsed;
			elapsed += ticks * timerinterval;
			getcmds(0, prev, elapsed);
			writestatus();
		}
		if (!(pfd[0].revents & POLLIN) ||
		    read(signalfd_, &si, sizeof(si)) != sizeof(si))
			continue;
		if (si.ssi_signo == SIGTERM || si.ssi_signo == SIGINT)
			return;
		if (si.ssi_signo == SIGUSR1) {
			buttonhandler(si.ssi_int);
		} else if (si.ssi_signo > (uint32_t)SIGRTMIN) {
			getsigcmds(si.ssi_signo - SIGRTMIN);
			writestatus();
		}
	}
}

static void
usage(void)
{
	fputs("usage: dwmblocks [-p] [-d delim]\n", stderr);
	exit(1);
}

int
main(int argc, char *argv[])
{
	for (int i = 1; i < argc; i++) {
		if (!strcmp("-d", argv[i]) && i + 1 < argc)
			delim = argv[++i];
		else if (!strcmp("-p", argv[i]))
			printstdout = 1;
		else
			usage();
	}
	if (strlen(delim) >= DELIMLENGTH)
		die("delimiter is too long");
	checkblocks();
	if (!printstdout && !(dpy = XOpenDisplay(NULL)))
		die("cannot open display");
	setupsignals();
	setuptimer();
	statusloop();
	close(signalfd_);
	if (timerfd_ != -1)
		close(timerfd_);
	if (dpy)
		XCloseDisplay(dpy);
	return 0;
}
