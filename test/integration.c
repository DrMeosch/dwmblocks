/* Integration test: runs a dwmblocks binary built with test/config.h, drives
 * it with signals and checks the status it prints with -p. When DISPLAY is
 * set, it also checks the status dwmblocks sets as the root window name. */
#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#include <signal.h>
#include <stddef.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>
#include <X11/Xlib.h>
#include <X11/Xutil.h>

#define TIMEOUT_MS 5000

static const char *binary;
static char dir[] = "/tmp/dwmblocks-test.XXXXXX";
static int failures;

typedef struct {
	pid_t pid;
	int out;
	char buf[4096];
	size_t len;
} Proc;

static void
fail(const char *fmt, const char *arg)
{
	fprintf(stderr, "integration: ");
	fprintf(stderr, fmt, arg);
	fputc('\n', stderr);
	failures++;
}

static long
nowms(void)
{
	struct timespec ts;

	clock_gettime(CLOCK_MONOTONIC, &ts);
	return ts.tv_sec * 1000 + ts.tv_nsec / 1000000;
}

static void
sleepms(long ms)
{
	struct timespec ts = {ms / 1000, ms % 1000 * 1000000};

	nanosleep(&ts, NULL);
}

static void
writefile(const char *name, const char *content)
{
	char path[256];
	FILE *f;

	snprintf(path, sizeof(path), "%s/%s", dir, name);
	if (!(f = fopen(path, "w"))) {
		perror(path);
		exit(1);
	}
	fputs(content, f);
	fclose(f);
}

static void
readfile(const char *name, char *buf, size_t size)
{
	char path[256];
	FILE *f;

	buf[0] = '\0';
	snprintf(path, sizeof(path), "%s/%s", dir, name);
	if ((f = fopen(path, "r"))) {
		if (!fgets(buf, size, f))
			buf[0] = '\0';
		fclose(f);
	}
}

/* Starts dwmblocks with the given arguments, capturing its stdout and,
 * if quiet is set, discarding its stderr. */
static Proc
start(char *const argv[], int quiet)
{
	Proc p = {0};
	int fds[2], fd;

	if (pipe(fds) == -1) {
		perror("pipe");
		exit(1);
	}
	if ((p.pid = fork()) == -1) {
		perror("fork");
		exit(1);
	}
	if (p.pid == 0) {
		dup2(fds[1], STDOUT_FILENO);
		if (quiet && (fd = open("/dev/null", O_WRONLY)) != -1)
			dup2(fd, STDERR_FILENO);
		close(fds[0]);
		close(fds[1]);
		execv(binary, argv);
		_exit(127);
	}
	close(fds[1]);
	p.out = fds[0];
	return p;
}

/* Reads the next line dwmblocks prints into line. Returns 0 on timeout or
 * end of output. */
static int
nextline(Proc *p, char *line, size_t size)
{
	long deadline = nowms() + TIMEOUT_MS;
	struct pollfd pfd = {.fd = p->out, .events = POLLIN};
	char *nl;
	ssize_t r;
	size_t n;

	/* Parenthesized to bypass glibc's C11 _Generic memchr macro under -std=c99 -pedantic. */
	while (!(nl = (memchr)(p->buf, '\n', p->len))) {
		long left = deadline - nowms();
		if (left <= 0 || poll(&pfd, 1, left) <= 0)
			return 0;
		r = read(p->out, p->buf + p->len, sizeof(p->buf) - p->len);
		if (r <= 0)
			return 0;
		p->len += r;
	}
	n = nl - p->buf < (ptrdiff_t)size ? (size_t)(nl - p->buf) : size - 1;
	memcpy(line, p->buf, n);
	line[n] = '\0';
	p->len -= nl + 1 - p->buf;
	memmove(p->buf, nl + 1, p->len);
	return 1;
}

static void
expectline(Proc *p, const char *want)
{
	char line[1024];

	if (!nextline(p, line, sizeof(line))) {
		fail("timed out waiting for \"%s\"", want);
	} else if (strcmp(line, want)) {
		fail("expected status \"%s\"", want);
		fprintf(stderr, "integration:      got \"%s\"\n", line);
	}
}

/* Waits for the process to exit and returns its exit status, or -1 if it
 * did not exit normally in time. */
static int
waitexit(pid_t pid)
{
	long deadline = nowms() + TIMEOUT_MS;
	int status;

	while (nowms() < deadline) {
		if (waitpid(pid, &status, WNOHANG) == pid)
			return WIFEXITED(status) ? WEXITSTATUS(status) : -1;
		sleepms(10);
	}
	kill(pid, SIGKILL);
	waitpid(pid, NULL, 0);
	return -1;
}

static void
stop(Proc *p)
{
	kill(p->pid, SIGTERM);
	if (waitexit(p->pid) != 0)
		fail("%s did not exit cleanly on SIGTERM", binary);
	close(p->out);
}

static void
click(pid_t pid, int signal, int button)
{
	union sigval v = {.sival_int = signal << 8 | button};

	sigqueue(pid, SIGUSR1, v);
}

/* Changes the output of the block with signal 2 and refreshes it. Seeing
 * the refreshed status means dwmblocks handled all lower signals sent
 * before. */
static void
refresh(Proc *p, const char *two, const char *want)
{
	writefile("two", two);
	kill(p->pid, SIGRTMIN + 2);
	expectline(p, want);
}

static void
test_stdout(void)
{
	char *argv[] = {"dwmblocks", "-p", NULL};
	char sigblk[256], line[1024];
	Proc p = start(argv, 0);

	/* All blocks run at startup, then the interval block keeps running. */
	expectline(&p, "A:one | two | none | T:1");
	expectline(&p, "A:one | two | none | T:2");

	/* A signal refreshes its block. */
	refresh(&p, "zwei\n", "A:one | zwei | none | T:2");

	/* Empty blocks are left out together with their delimiter. */
	refresh(&p, "", "A:one | none | T:2");

	/* A click runs the block command with BLOCK_BUTTON in the signal mask
	 * dwmblocks started with, then refreshes the block. The output of the
	 * click itself is not printed. */
	click(p.pid, 3, 2);
	expectline(&p, "A:one | 2 | T:2");
	readfile("sigblk", line, sizeof(line));
	snprintf(sigblk, sizeof(sigblk), "SigBlk:\t%016llx\n", 0ULL);
	if (strcmp(line, sigblk))
		fail("click command ran with blocked signals: %s", line);

	/* Clicks no block owns run no command, including clicks without a
	 * block signal, which would otherwise match the T: block. Pending
	 * SIGUSR1 signals do not queue, so each click is sent on its own
	 * and a refresh shows when dwmblocks has handled it. */
	writefile("button", "untouched\n");
	click(p.pid, 9, 1);
	refresh(&p, "drei\n", "A:one | drei | 2 | T:2");
	click(p.pid, 0, 1);
	refresh(&p, "vier\n", "A:one | vier | 2 | T:2");
	kill(p.pid, SIGUSR1);
	refresh(&p, "fuenf\n", "A:one | fuenf | 2 | T:2");

	/* Signals no block owns change nothing and do not terminate
	 * dwmblocks. */
	kill(p.pid, SIGRTMIN);
	kill(p.pid, SIGRTMIN + 20);
	kill(p.pid, SIGRTMAX);
	refresh(&p, "sechs\n", "A:one | sechs | 2 | T:2");

	/* Click commands run detached, so give a wrongly started one time
	 * to finish. */
	sleepms(200);
	readfile("button", line, sizeof(line));
	if (strcmp(line, "untouched\n"))
		fail("a click on an unknown block ran a command: %s", line);

	stop(&p);
}

static void
test_x(void)
{
	char *argv[] = {"dwmblocks", NULL};
	const char *want = "\x01" "A:one | \x02" "sechs | \x03" "untouched | T:2";
	char *name = NULL;
	Display *dpy;
	long deadline;
	Proc p;

	if (!getenv("DISPLAY")) {
		puts("integration: DISPLAY not set, skipping root window test");
		return;
	}
	if (!(dpy = XOpenDisplay(NULL))) {
		fail("cannot open display %s", getenv("DISPLAY"));
		return;
	}
	XStoreName(dpy, DefaultRootWindow(dpy), "");
	XSync(dpy, False);
	p = start(argv, 0);
	/* The root window name carries the block markers for dwm. */
	for (deadline = nowms() + TIMEOUT_MS; nowms() < deadline; ) {
		if (name)
			XFree(name);
		name = NULL;
		if (XFetchName(dpy, DefaultRootWindow(dpy), &name) && !strcmp(name, want))
			break;
		sleepms(20);
	}
	if (!name || strcmp(name, want))
		fail("unexpected root window name \"%s\"", name ? name : "(none)");
	if (name)
		XFree(name);
	XCloseDisplay(dpy);
	stop(&p);
}

static void
test_errors(void)
{
	char *missing[] = {"dwmblocks", "-p", "-d", NULL};
	char *unknown[] = {"dwmblocks", "-x", NULL};
	char *longdelim[] = {"dwmblocks", "-p", "-d", "0123456789abcdefghij", NULL};
	char *nodisplay[] = {"dwmblocks", NULL};
	char *display = getenv("DISPLAY");
	Proc p;

	p = start(missing, 1);
	if (waitexit(p.pid) != 1)
		fail("%s", "-d without a delimiter did not exit with an error");
	close(p.out);
	p = start(unknown, 1);
	if (waitexit(p.pid) != 1)
		fail("%s", "an unknown option did not exit with an error");
	close(p.out);
	p = start(longdelim, 1);
	if (waitexit(p.pid) != 1)
		fail("%s", "a too long delimiter did not exit with an error");
	close(p.out);

	unsetenv("DISPLAY");
	p = start(nodisplay, 1);
	if (waitexit(p.pid) != 1)
		fail("%s", "a missing display did not exit with an error");
	close(p.out);
	if (display)
		setenv("DISPLAY", display, 1);
}

int
main(int argc, char *argv[])
{
	sigset_t none;

	if (argc != 2) {
		fputs("usage: integration path/to/dwmblocks\n", stderr);
		return 2;
	}
	binary = argv[1];
	/* dwmblocks should pass on the signal mask it starts with, so start
	 * it with nothing blocked. */
	sigemptyset(&none);
	sigprocmask(SIG_SETMASK, &none, NULL);
	if (!mkdtemp(dir)) {
		perror("mkdtemp");
		return 1;
	}
	setenv("DWMBLOCKS_TEST_DIR", dir, 1);
	writefile("two", "two\n");

	test_stdout();
	test_x();
	test_errors();

	const char *files[] = {"two", "button", "sigblk", "ticks"};
	char path[256];
	for (size_t i = 0; i < sizeof(files) / sizeof(files[0]); i++) {
		snprintf(path, sizeof(path), "%s/%s", dir, files[i]);
		unlink(path);
	}
	rmdir(dir);

	if (failures) {
		fprintf(stderr, "integration: %d check(s) failed\n", failures);
		return 1;
	}
	puts("integration: all checks passed");
	return 0;
}
