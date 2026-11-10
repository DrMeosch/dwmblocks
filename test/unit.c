/* Unit tests for the status assembly and buffer handling of dwmblocks. */
#define main dwmblocks_main
#include "../dwmblocks.c"
#undef main

static int failures;

#define CHECK(cond) do { \
	if (!(cond)) { \
		fprintf(stderr, "%s:%d: check failed: %s\n", __FILE__, __LINE__, #cond); \
		failures++; \
	} \
} while (0)

#define CHECKSTR(got, want) do { \
	const char *g_ = (got), *w_ = (want); \
	if (strcmp(g_, w_)) { \
		fprintf(stderr, "%s:%d: got \"%s\", want \"%s\"\n", __FILE__, __LINE__, g_, w_); \
		failures++; \
	} \
} while (0)

/* Whether s is well-formed UTF-8 without truncated sequences. */
static int
validutf8(const char *s)
{
	const unsigned char *p = (const unsigned char *)s;
	int follow;

	while (*p) {
		if (*p < 0x80)
			follow = 0;
		else if ((*p & 0xe0) == 0xc0)
			follow = 1;
		else if ((*p & 0xf0) == 0xe0)
			follow = 2;
		else if ((*p & 0xf8) == 0xf0)
			follow = 3;
		else
			return 0;
		p++;
		for (; follow > 0; follow--, p++)
			if ((*p & 0xc0) != 0x80)
				return 0;
	}
	return 1;
}

static void
test_gcd(void)
{
	CHECK(gcd(0, 0) == 0);
	CHECK(gcd(5, 0) == 5);
	CHECK(gcd(0, 60) == 60);
	CHECK(gcd(60, 5) == 5);
	CHECK(gcd(10, 25) == 5);
	CHECK(gcd(7, 13) == 1);
}

static void
test_isdue(void)
{
	CHECK(!isdue(0, 0, 100));
	CHECK(isdue(5, 0, 5));
	CHECK(!isdue(5, 5, 9));
	CHECK(isdue(5, 9, 10));
	CHECK(isdue(1, 3, 4));
	/* Missed ticks still run a block whose time passed in between. */
	CHECK(isdue(60, 50, 130));
	CHECK(!isdue(60, 60, 110));
}

static void
test_formatblock(void)
{
	char out[CMDLENGTH], text[256];
	const char *euro = "\xe2\x82\xac";

	formatblock(out, "", "", 0);
	CHECKSTR(out, "");
	formatblock(out, "I:", "", 0);
	CHECKSTR(out, "I:");
	formatblock(out, "I:", "text\n", 5);
	CHECKSTR(out, "I:text");
	/* Only the first line counts. */
	formatblock(out, "", "first\nsecond\n", 13);
	CHECKSTR(out, "first");
	/* Not NUL-terminated input is bounded by its length. */
	formatblock(out, "", "abcdef", 3);
	CHECKSTR(out, "abc");
	/* Control characters would act as dwm block markers. */
	formatblock(out, "", "a\tb\x01" "c\x1b[0md\x7f" "e\r\n", 14);
	CHECKSTR(out, "abc[0mde");
	formatblock(out, "", "a\0b", 3);
	CHECKSTR(out, "ab");

	/* Long output is cut to CMDLENGTH - 1 bytes. */
	memset(text, 'x', sizeof(text));
	formatblock(out, "", text, sizeof(text));
	CHECK(strlen(out) == CMDLENGTH - 1);
	formatblock(out, "icon", text, sizeof(text));
	CHECK(strlen(out) == CMDLENGTH - 1);
	CHECK(!strncmp(out, "iconxxx", 7));
	/* Output that fits exactly is kept whole. */
	formatblock(out, "", text, CMDLENGTH - 1);
	CHECK(strlen(out) == CMDLENGTH - 1);

	/* Multi-byte characters are never split, whatever the alignment. */
	for (size_t lead = 0; lead < 3; lead++) {
		size_t n = 0;
		for (; n < lead; n++)
			text[n] = 'x';
		for (; n + 3 <= sizeof(text); n += 3)
			memcpy(text + n, euro, 3);
		formatblock(out, "", text, n);
		CHECK(validutf8(out));
		CHECK(strlen(out) >= CMDLENGTH - 3);
		CHECK(strlen(out) <= CMDLENGTH - 1);
	}
	/* A long icon is cut like the output. */
	memset(text, 'i', sizeof(text));
	text[sizeof(text) - 1] = '\0';
	formatblock(out, text, "text", 4);
	CHECK(strlen(out) == CMDLENGTH - 1);
}

static void
test_buildstatus(void)
{
	const Block b[] = {
		{"", "", 0, 1},
		{"", "", 0, 0},
		{"", "", 0, 10},
		{"", "", 0, 3},
	};
	char out[LENGTH(b)][CMDLENGTH] = {"one", "two", "three", "four"};
	char status[256];

	buildstatus(status, sizeof(status), b, out, LENGTH(b), " | ", 0);
	CHECKSTR(status, "one | two | three | four");
	buildstatus(status, sizeof(status), b, out, LENGTH(b), "", 0);
	CHECKSTR(status, "onetwothreefour");
	/* Markers precede each block, and the delimiter belongs to the
	 * block before it. Blocks without a signal get no marker. */
	buildstatus(status, sizeof(status), b, out, LENGTH(b), " ", 1);
	CHECKSTR(status, "\x01one two \x0athree \x03" "four");

	/* Empty blocks leave no stray delimiters, wherever they are. */
	out[0][0] = '\0';
	buildstatus(status, sizeof(status), b, out, LENGTH(b), " | ", 0);
	CHECKSTR(status, "two | three | four");
	out[2][0] = '\0';
	buildstatus(status, sizeof(status), b, out, LENGTH(b), " | ", 0);
	CHECKSTR(status, "two | four");
	out[3][0] = '\0';
	buildstatus(status, sizeof(status), b, out, LENGTH(b), " | ", 1);
	CHECKSTR(status, "two");
	out[1][0] = '\0';
	buildstatus(status, sizeof(status), b, out, LENGTH(b), " | ", 1);
	CHECKSTR(status, "");
}

static void
test_buildstatus_bounded(void)
{
	const Block b[] = {{"", "", 0, 1}, {"", "", 0, 2}, {"", "", 0, 3}};
	char out[LENGTH(b)][CMDLENGTH];
	char status[STATUSLENGTH + 16];
	char small[12];

	/* Full blocks with the longest delimiter fit the status buffer. */
	for (size_t i = 0; i < LENGTH(b); i++) {
		memset(out[i], 'x', CMDLENGTH - 1);
		out[i][CMDLENGTH - 1] = '\0';
	}
	memset(status, '#', sizeof(status));
	buildstatus(status, STATUSLENGTH, b, out, LENGTH(b), "123456789012345", 1);
	CHECK(strlen(status) == LENGTH(b) * CMDLENGTH + (LENGTH(b) - 1) * (DELIMLENGTH - 1));
	CHECK(status[STATUSLENGTH] == '#');

	/* A short buffer only takes the blocks that fit whole, without a
	 * trailing delimiter. */
	strcpy(out[0], "abcdefgh");
	strcpy(out[1], "\xe2\x82\xac\xe2\x82\xac");
	buildstatus(small, sizeof(small), b, out, LENGTH(b), " ", 0);
	CHECKSTR(small, "abcdefgh");
	strcpy(out[0], "abcd");
	strcpy(out[1], "\xe2\x82\xac");
	buildstatus(small, sizeof(small), b, out, LENGTH(b), " ", 1);
	CHECKSTR(small, "\x01" "abcd \x02\xe2\x82\xac");
	strcpy(out[0], "abcdefghijk");
	buildstatus(small, sizeof(small), b, out, LENGTH(b), " ", 0);
	CHECKSTR(small, "abcdefghijk");
	strcpy(out[0], "abcdefghijkl");
	buildstatus(small, sizeof(small), b, out, LENGTH(b), " ", 0);
	CHECKSTR(small, "");
}

/* Returns the SigBlk line of /proc/self/status. */
static void
readsigblk(char *buf, size_t size)
{
	FILE *f = fopen("/proc/self/status", "r");
	char line[256];

	buf[0] = '\0';
	while (f && fgets(line, sizeof(line), f)) {
		if (!strncmp(line, "SigBlk:\t", 8)) {
			line[strcspn(line, "\n")] = '\0';
			snprintf(buf, size, "%s", line + 8);
		}
	}
	if (f)
		fclose(f);
}

static void
test_getcmd(void)
{
	char out[CMDLENGTH], before[256], after[256];
	Block b = {"I:", "printf 'line one\\nline two\\n'", 0, 0};

	getcmd(&b, out);
	CHECKSTR(out, "I:line one");
	b.command = "printf 'no newline'";
	getcmd(&b, out);
	CHECKSTR(out, "I:no newline");
	b.command = "true";
	getcmd(&b, out);
	CHECKSTR(out, "I:");
	b.command = "exit 3";
	getcmd(&b, out);
	CHECKSTR(out, "I:");
	/* A command producing endless output is cut off. */
	b.command = "yes abcdefghij";
	b.icon = "";
	getcmd(&b, out);
	CHECKSTR(out, "abcdefghij");
	/* Even with SIGPIPE ignored by dwmblocks, as some launchers do, the
	 * command stops once the read end is closed. */
	b.command = "while :; do printf 'abcdefghij'; done";
	void (*pipeaction)(int) = signal(SIGPIPE, SIG_IGN);
	getcmd(&b, out);
	signal(SIGPIPE, pipeaction);
	CHECK(strlen(out) == CMDLENGTH - 1);
	/* Stderr is not part of the block. */
	b.command = "echo err >&2; echo out";
	fflush(stderr);
	int saved = dup(STDERR_FILENO), null = open("/dev/null", O_WRONLY);
	dup2(null, STDERR_FILENO);
	getcmd(&b, out);
	dup2(saved, STDERR_FILENO);
	close(saved);
	close(null);
	CHECKSTR(out, "out");

	/* Commands run with the signal mask dwmblocks started with, not the
	 * one it uses for its signalfd. */
	readsigblk(before, sizeof(before));
	setupsignals();
	readsigblk(after, sizeof(after));
	CHECK(strcmp(before, after) != 0);
	b.command = "grep SigBlk /proc/self/status | cut -f2";
	getcmd(&b, out);
	CHECKSTR(out, before);
	CHECK(fcntl(signalfd_, F_GETFD) & FD_CLOEXEC);
	sigprocmask(SIG_SETMASK, &origmask, NULL);
	close(signalfd_);
}

int
main(void)
{
	test_gcd();
	test_isdue();
	test_formatblock();
	test_buildstatus();
	test_buildstatus_bounded();
	test_getcmd();
	if (failures) {
		fprintf(stderr, "unit: %d check(s) failed\n", failures);
		return 1;
	}
	puts("unit: all checks passed");
	return 0;
}
