/* Blocks for the integration test. Commands read and write files in
 * $DWMBLOCKS_TEST_DIR, which the test sets up. */
static const Block blocks[] = {
	/*Icon*/	/*Command*/	/*Update Interval*/	/*Update Signal*/
	{"A:",	"echo one",	0,	1},
	{"",	"cat \"$DWMBLOCKS_TEST_DIR/two\"",	0,	2},
	{"",	"[ -z \"$BLOCK_BUTTON\" ] || { echo \"$BLOCK_BUTTON\" > \"$DWMBLOCKS_TEST_DIR/button\"; "
		"grep SigBlk /proc/self/status > \"$DWMBLOCKS_TEST_DIR/sigblk\"; }; "
		"cat \"$DWMBLOCKS_TEST_DIR/button\" 2>/dev/null || echo none",	0,	3},
	{"T:",	"[ -z \"$BLOCK_BUTTON\" ] || echo \"$BLOCK_BUTTON\" > \"$DWMBLOCKS_TEST_DIR/button\"; "
		"n=$(cat \"$DWMBLOCKS_TEST_DIR/ticks\" 2>/dev/null || echo 0); "
		"[ \"$n\" -ge 2 ] || n=$((n + 1)); echo \"$n\" > \"$DWMBLOCKS_TEST_DIR/ticks\"; echo \"$n\"",	1,	0},
};

static char *delim = " | ";
