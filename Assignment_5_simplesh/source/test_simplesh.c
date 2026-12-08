/**
 * author: Emilio Scott <escott15@calpoly.edu>
 * date: 2026-12-07
 * file: test_simplesh.c
 *
 * tests for every function in simplesh.c except simplesh_parseCommand
 * (test_parseCommand.c has those):
 *	dyn_get_line, get_line, simplesh_isBlankOrComment,
 *	simplesh_buildCommand, simplesh_isBuiltin, simplesh_isOwnProgram,
 *	simplesh_runBuiltin, simplesh_describeStatus,
 *	simplesh_dirOf, simplesh_findProgramDir, simplesh_init,
 *	simplesh_setupSignals, simplesh_launch, simplesh_waitForeground,
 *	simplesh_reapBackground, simplesh_reportBackground, simpleshHandler
 *
 * build + run:
 *   make build/test_simplesh.out && ./build/test_simplesh.out
 *   (or "make test" from the assignment directory to run every test)
 *
 * the line readers are fed through a pipe, so they see exactly what the shell
 * sees when a script is piped into it. wait statuses come from real children
 * that exit or get killed, never from hand-built numbers.
 *
 * anything that runs ls needs the built ls program, so run "make" first.
 * those tests point the shell at PROGRAM_DIR. cd, status, and exit are
 * functions inside the shell, so their tests need no program.
 *
 * every test runs in its own child process (test_harness.h), so a test can
 * chdir, change its environment, signals, or file descriptors, and fork
 * without affecting the next one. files go in a mkdtemp directory under /tmp
 * that the test removes at the end.
 */
#define _XOPEN_SOURCE 700
#include "test_harness.h"

#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <stdbool.h>
#include <time.h>
#include <sys/stat.h>

#include "simplesh.h"
#include "status.h"
#include "ls.h"

/* where make puts this test (what /proc/self/exe points into): build/ */
static const char *test_bin_dir(void){
	static char dir[PATH_MAX];
	if (dir[0] == '\0'){
		ssize_t len = readlink("/proc/self/exe", dir, sizeof(dir) - 1);
		dir[len > 0 ? len : 0] = '\0';
		char *slash = strrchr(dir, '/');
		if (slash != NULL){
			*slash = '\0';
		}
	}
	return dir;
}

/* where make puts simplesh, ls, cd, status, and exit: the parent of build/ */
static const char *program_dir(void){
	static char dir[PATH_MAX];
	if (dir[0] == '\0'){
		snprintf(dir, sizeof(dir), "%s", test_bin_dir());
		char *slash = strrchr(dir, '/');
		if (slash != NULL){
			*slash = '\0';
		}
	}
	return dir;
}

#define PROGRAM_DIR program_dir()
#define TEST_BIN_DIR test_bin_dir()
#define TMP_TEMPLATE "/tmp/test_simplesh.XXXXXX"
#define NO_SUCH_COMMAND "simplesh_test_no_such_command"
#define FILE_TEXT_MAX 8192		/* most text a test reads back from a file */
#define SENTINEL_EXIT 42		/* exit value no command here returns */

/* scratch directory for the current test (TMP_TEMPLATE fits easily) */
static char tmpdir[64];

/* storage for split(): the line's words point into lineCopy */
static char lineCopy[BUFFER_MAX];
static char *words[CMD_ARG_MAX + 8];

/* ---------- helpers ---------- */

static void make_tmpdir(void){
	strcpy(tmpdir, TMP_TEMPLATE);
	if (mkdtemp(tmpdir) == NULL){
		perror("mkdtemp");
		_exit(1);
	}
}

static void remove_tmpdir(void){
	char cmd[sizeof(tmpdir) + 16];
	snprintf(cmd, sizeof(cmd), "rm -rf %s", tmpdir);
	if (system(cmd) != 0){
		printf("    could not remove %s\n", tmpdir);
	}
}

/* tmpdir + "/" + name */
static const char *in_tmp(const char *name){
	static char path[PATH_MAX];
	snprintf(path, sizeof(path), "%s/%s", tmpdir, name);
	return path;
}

static void write_file(const char *path, const char *text){
	FILE *f = fopen(path, "w");
	if (f == NULL){
		perror(path);
		_exit(1);
	}
	fputs(text, f);
	fclose(f);
}

/* reads the whole file into out. a missing file reads as "<missing>" */
static void read_file(const char *path, char *out, size_t size){
	FILE *f = fopen(path, "r");
	if (f == NULL){
		snprintf(out, size, "<missing>");
		return;
	}
	size_t n = fread(out, 1, size - 1, f);
	out[n] = '\0';
	fclose(f);
}

/* points fd at path (created/truncated) and returns a copy of the old fd */
static int capture_start(int fd, const char *path){
	fflush(stdout);
	fflush(stderr);
	int saved = dup(fd);
	int file = open(path, O_WRONLY | O_CREAT | O_TRUNC, 0644);
	if (saved < 0 || file < 0 || dup2(file, fd) < 0){
		perror("capture_start");
		_exit(1);
	}
	close(file);
	return saved;
}

/* puts fd back the way capture_start found it */
static void capture_stop(int fd, int saved){
	fflush(stdout);
	fflush(stderr);
	dup2(saved, fd);
	close(saved);
}

/* returns the read end of a pipe that holds text, then EOF */
static int pipe_with(const char *text){
	int fds[2];
	if (pipe(fds) < 0){
		perror("pipe");
		_exit(1);
	}
	size_t len = strlen(text);
	if (write(fds[1], text, len) != (ssize_t)len){
		perror("write");
		_exit(1);
	}
	close(fds[1]);
	return fds[0];
}

static void nap_ms(long ms){
	struct timespec ts = { ms / 1000, (ms % 1000) * 1000000L };
	while (nanosleep(&ts, &ts) < 0 && errno == EINTR){
	}
}

/* splits a line on single spaces into words[], the way the parser would */
static u32 split(const char *line){
	u32 count = 0;
	strncpy(lineCopy, line, sizeof(lineCopy) - 1);
	lineCopy[sizeof(lineCopy) - 1] = '\0';
	for (char *w = strtok(lineCopy, " "); w != NULL; w = strtok(NULL, " ")){
		words[count++] = w;
	}
	words[count] = NULL;
	return count;
}

/* wait status of a real child that exits with code, or dies from sig */
static int child_status(int code, int sig){
	pid_t pid = fork();
	if (pid == 0){
		if (sig != 0){
			signal(sig, SIG_DFL);
			raise(sig);
		}
		_exit(code);
	}
	int wstatus = 0;
	waitpid(pid, &wstatus, 0);
	return wstatus;
}

/* a shell whose built-ins are the ones make built */
static void init_shell(Shell *sh){
	memset(sh, 0, sizeof(*sh));
	sh->lastStatus = 0;
	strcpy(sh->programDir, PROGRAM_DIR);
	if (getcwd(sh->launchDir, sizeof(sh->launchDir)) == NULL){
		strcpy(sh->launchDir, "/");
	}
}

/* builds and launches line; returns the pid, or -1 */
static pid_t launch_line(const Shell *sh, const char *line){
	Command cmd;
	u32 count = split(line);
	if (simplesh_buildCommand(words, count, &cmd) < 0){
		return -1;
	}
	return simplesh_launch(sh, &cmd);
}

/* launches line in the foreground and returns its wait status */
static int run_fg(const Shell *sh, const char *line){
	int wstatus = -1;
	pid_t pid = launch_line(sh, line);
	if (pid > 0){
		simplesh_waitForeground(pid, &wstatus);
	}
	return wstatus;
}

static i32 handle(Shell *sh, const char *line){
	u32 count = split(line);
	return simpleshHandler(words, count, sh);
}

/* sends sig to pid every 10 ms until it ends or ms runs out. returns true
 * (and its wait status) if it ended */
static bool signal_until_done(pid_t pid, int sig, long ms, int *wstatus){
	for (long waited = 0; waited < ms; waited += 10){
		kill(pid, sig);
		nap_ms(10);
		if (waitpid(pid, wstatus, WNOHANG) == pid){
			return true;
		}
	}
	return false;
}

/* waits until pid is done but leaves it for simplesh_reapBackground */
static void wait_until_zombie(pid_t pid){
	siginfo_t info;
	while (waitid(P_PID, (id_t)pid, &info, WEXITED | WNOWAIT) < 0
			&& errno == EINTR){
	}
}

static bool exited_with(int wstatus, int code){
	return WIFEXITED(wstatus) && WEXITSTATUS(wstatus) == code;
}

/* ---------- get_line ---------- */

static void test_get_line_splits_at_newline(void){
	char buf[BUFFER_MAX];
	int fd = pipe_with("ls\npwd\n");

	EXPECT_INT(get_line(fd, buf, sizeof(buf)), 3);
	EXPECT_STR(buf, "ls\n");
	EXPECT_INT(get_line(fd, buf, sizeof(buf)), 4);
	EXPECT_STR(buf, "pwd\n");
	EXPECT_INT(get_line(fd, buf, sizeof(buf)), 0);
	EXPECT_STR(buf, "");
	close(fd);
}

/* a child started by the shell must still be able to read the next line */
static void test_get_line_leaves_rest_unread(void){
	char buf[BUFFER_MAX];
	char rest[32] = {0};
	int fd = pipe_with("cat\nfor cat\n");

	EXPECT_INT(get_line(fd, buf, sizeof(buf)), 4);
	EXPECT_INT(read(fd, rest, sizeof(rest) - 1), 8);
	EXPECT_STR(rest, "for cat\n");
	close(fd);
}

static void test_get_line_eof(void){
	char buf[16] = "junk";
	int fd = pipe_with("");

	EXPECT_INT(get_line(fd, buf, sizeof(buf)), 0);
	EXPECT_STR(buf, "");
	close(fd);
}

static void test_get_line_blank_line(void){
	char buf[16];
	int fd = pipe_with("\n");

	EXPECT_INT(get_line(fd, buf, sizeof(buf)), 1);
	EXPECT_STR(buf, "\n");
	close(fd);
}

/* the last line of a script may not end in a newline */
static void test_get_line_last_line_without_newline(void){
	char buf[16];
	int fd = pipe_with("ls\nexit");

	EXPECT_INT(get_line(fd, buf, sizeof(buf)), 3);
	EXPECT_INT(get_line(fd, buf, sizeof(buf)), 4);
	EXPECT_STR(buf, "exit");
	EXPECT_INT(get_line(fd, buf, sizeof(buf)), 0);
	close(fd);
}

/* a line longer than capacity - 1 is cut; the rest comes next call */
static void test_get_line_capacity_cut(void){
	char buf[4];
	int fd = pipe_with("abcdef\n");

	EXPECT_INT(get_line(fd, buf, sizeof(buf)), 3);
	EXPECT_STR(buf, "abc");
	EXPECT_INT(get_line(fd, buf, sizeof(buf)), 3);
	EXPECT_STR(buf, "def");
	EXPECT_INT(get_line(fd, buf, sizeof(buf)), 1);
	EXPECT_STR(buf, "\n");
	EXPECT_INT(get_line(fd, buf, sizeof(buf)), 0);
	close(fd);
}

static void test_get_line_capacity_two(void){
	char buf[2];
	int fd = pipe_with("ab");

	EXPECT_INT(get_line(fd, buf, sizeof(buf)), 1);
	EXPECT_STR(buf, "a");
	EXPECT_INT(get_line(fd, buf, sizeof(buf)), 1);
	EXPECT_STR(buf, "b");
	close(fd);
}

/* the assignment's longest line: 2048 characters */
static void test_get_line_2048_chars(void){
	static char line[2048 + 2];
	static char buf[BUFFER_MAX];
	memset(line, 'x', 2048);
	line[2048] = '\n';
	line[2049] = '\0';
	int fd = pipe_with(line);

	EXPECT_INT(get_line(fd, buf, sizeof(buf)), 2049);
	EXPECT_STR(buf, line);
	close(fd);
}

static void test_get_line_bad_args(void){
	char buf[16];
	int fd = pipe_with("ls\n");

	EXPECT_INT(get_line(fd, NULL, sizeof(buf)), -1);
	EXPECT_INT(get_line(fd, buf, 0), -1);
	EXPECT_INT(get_line(fd, buf, 1), -1);
	/* none of those may have read anything */
	EXPECT_INT(get_line(fd, buf, sizeof(buf)), 3);
	close(fd);
}

static void test_get_line_bad_fd(void){
	char buf[16];
	EXPECT_INT(get_line(-1, buf, sizeof(buf)), -1);
}

/* ---------- dyn_get_line ---------- */

static void test_dyn_get_line_allocates(void){
	char *buf = NULL;
	size_t cap = 0;
	int fd = pipe_with("ls -l\n");

	EXPECT_INT(dyn_get_line(fd, &buf, &cap), 6);
	EXPECT_TRUE(buf != NULL);
	EXPECT_INT(cap, DYN_INITAL_CAPACITY);
	EXPECT_STR(buf, "ls -l\n");
	free(buf);
	close(fd);
}

/* a buffer with capacity 0 gets the initial capacity too */
static void test_dyn_get_line_zero_capacity(void){
	char *buf = malloc(1);
	size_t cap = 0;
	int fd = pipe_with("pwd\n");

	EXPECT_INT(dyn_get_line(fd, &buf, &cap), 4);
	EXPECT_INT(cap, DYN_INITAL_CAPACITY);
	EXPECT_STR(buf, "pwd\n");
	free(buf);
	close(fd);
}

static void test_dyn_get_line_splits_at_newline(void){
	char *buf = NULL;
	size_t cap = 0;
	char rest[16] = {0};
	int fd = pipe_with("ls\nwc\n");

	EXPECT_INT(dyn_get_line(fd, &buf, &cap), 3);
	EXPECT_STR(buf, "ls\n");
	EXPECT_INT(read(fd, rest, sizeof(rest) - 1), 3);
	EXPECT_STR(rest, "wc\n");
	free(buf);
	close(fd);
}

static void test_dyn_get_line_eof(void){
	char *buf = NULL;
	size_t cap = 0;
	int fd = pipe_with("");

	EXPECT_INT(dyn_get_line(fd, &buf, &cap), 0);
	EXPECT_TRUE(buf != NULL);
	EXPECT_STR(buf, "");
	free(buf);
	close(fd);
}

static void test_dyn_get_line_last_line_without_newline(void){
	char *buf = NULL;
	size_t cap = 0;
	int fd = pipe_with("exit");

	EXPECT_INT(dyn_get_line(fd, &buf, &cap), 4);
	EXPECT_STR(buf, "exit");
	EXPECT_INT(dyn_get_line(fd, &buf, &cap), 0);
	free(buf);
	close(fd);
}

/* 255 bytes + '\0' fit in 256; one more byte doubles the buffer */
static void test_dyn_get_line_exact_fit(void){
	static char line[DYN_INITAL_CAPACITY + 1];
	char *buf = NULL;
	size_t cap = 0;
	memset(line, 'a', DYN_INITAL_CAPACITY - 2);
	line[DYN_INITAL_CAPACITY - 2] = '\n';
	line[DYN_INITAL_CAPACITY - 1] = '\0';
	int fd = pipe_with(line);

	EXPECT_INT(dyn_get_line(fd, &buf, &cap), DYN_INITAL_CAPACITY - 1);
	EXPECT_INT(cap, DYN_INITAL_CAPACITY);
	EXPECT_STR(buf, line);
	free(buf);
	close(fd);

	memset(line, 'b', DYN_INITAL_CAPACITY - 1);
	line[DYN_INITAL_CAPACITY - 1] = '\n';
	line[DYN_INITAL_CAPACITY] = '\0';
	buf = NULL;
	cap = 0;
	fd = pipe_with(line);

	EXPECT_INT(dyn_get_line(fd, &buf, &cap), DYN_INITAL_CAPACITY);
	EXPECT_INT(cap, DBL_CAPACITY(DYN_INITAL_CAPACITY));
	EXPECT_STR(buf, line);
	free(buf);
	close(fd);
}

static void test_dyn_get_line_grows(void){
	static char line[3000 + 2];
	char *buf = NULL;
	size_t cap = 0;
	memset(line, 'z', 3000);
	line[3000] = '\n';
	line[3001] = '\0';
	int fd = pipe_with(line);

	EXPECT_INT(dyn_get_line(fd, &buf, &cap), 3001);
	EXPECT_TRUE(cap > 3001);
	EXPECT_INT(strlen(buf), 3001);
	EXPECT_STR(buf, line);
	free(buf);
	close(fd);
}

/* a small buffer the caller already has is grown, not replaced blindly */
static void test_dyn_get_line_grows_caller_buffer(void){
	size_t cap = 4;
	char *buf = malloc(cap);
	int fd = pipe_with("hello world\n");

	EXPECT_INT(dyn_get_line(fd, &buf, &cap), 12);
	EXPECT_TRUE(cap > 12);
	EXPECT_STR(buf, "hello world\n");
	free(buf);
	close(fd);
}

static void test_dyn_get_line_bad_args(void){
	char *buf = NULL;
	size_t cap = 0;
	int fd = pipe_with("ls\n");

	EXPECT_INT(dyn_get_line(fd, NULL, &cap), -1);
	EXPECT_INT(dyn_get_line(fd, &buf, NULL), -1);
	EXPECT_NULL(buf);
	EXPECT_INT(dyn_get_line(-1, &buf, &cap), -1);
	free(buf);
	close(fd);
}

/* ---------- simplesh_isBlankOrComment ---------- */

static void test_blank_no_words(void){
	char *none[] = { NULL };
	EXPECT_TRUE(simplesh_isBlankOrComment(none, 0));
	EXPECT_TRUE(simplesh_isBlankOrComment(NULL, 0));
	EXPECT_TRUE(simplesh_isBlankOrComment(NULL, 3));
	EXPECT_TRUE(simplesh_isBlankOrComment(none, -1));
}

static void test_comment_lines(void){
	EXPECT_TRUE(simplesh_isBlankOrComment(words, split("#")));
	EXPECT_TRUE(simplesh_isBlankOrComment(words, split("# a comment")));
	EXPECT_TRUE(simplesh_isBlankOrComment(words, split("#ls -l")));
}

/* only a first word starting with '#' makes a comment */
static void test_not_comment(void){
	EXPECT_FALSE(simplesh_isBlankOrComment(words, split("ls")));
	EXPECT_FALSE(simplesh_isBlankOrComment(words, split("echo # not a comment")));
	EXPECT_FALSE(simplesh_isBlankOrComment(words, split("a#b")));
}

/* ---------- simplesh_buildCommand ---------- */

static void test_build_null_args(void){
	Command cmd;
	EXPECT_INT(simplesh_buildCommand(NULL, 1, &cmd), -1);
	EXPECT_INT(simplesh_buildCommand(words, split("ls"), NULL), -1);
}

static void test_build_args(void){
	Command cmd;
	EXPECT_INT(simplesh_buildCommand(words, split("ls -l /tmp"), &cmd), 0);
	EXPECT_INT(cmd.argc, 3);
	EXPECT_STR(cmd.argv[0], "ls");
	EXPECT_STR(cmd.argv[1], "-l");
	EXPECT_STR(cmd.argv[2], "/tmp");
	EXPECT_NULL(cmd.argv[3]);
	EXPECT_NULL(cmd.infile);
	EXPECT_NULL(cmd.outfile);
	EXPECT_FALSE(cmd.background);
}

/* argv points into the words, not into copies */
static void test_build_points_into_words(void){
	Command cmd;
	EXPECT_INT(simplesh_buildCommand(words, split("wc < junk"), &cmd), 0);
	EXPECT_TRUE(cmd.argv[0] == words[0]);
	EXPECT_TRUE(cmd.infile == words[2]);
}

static void test_build_input(void){
	Command cmd;
	EXPECT_INT(simplesh_buildCommand(words, split("wc < junk"), &cmd), 0);
	EXPECT_INT(cmd.argc, 1);
	EXPECT_STR(cmd.argv[0], "wc");
	EXPECT_NULL(cmd.argv[1]);
	EXPECT_STR(cmd.infile, "junk");
	EXPECT_NULL(cmd.outfile);
	EXPECT_FALSE(cmd.background);
}

static void test_build_output(void){
	Command cmd;
	EXPECT_INT(simplesh_buildCommand(words, split("ls -l > junk"), &cmd), 0);
	EXPECT_INT(cmd.argc, 2);
	EXPECT_NULL(cmd.argv[2]);
	EXPECT_NULL(cmd.infile);
	EXPECT_STR(cmd.outfile, "junk");
}

static void test_build_input_then_output(void){
	Command cmd;
	EXPECT_INT(simplesh_buildCommand(words, split("wc -l < in > out"), &cmd), 0);
	EXPECT_INT(cmd.argc, 2);
	EXPECT_STR(cmd.argv[1], "-l");
	EXPECT_STR(cmd.infile, "in");
	EXPECT_STR(cmd.outfile, "out");
	EXPECT_FALSE(cmd.background);
}

static void test_build_output_then_input(void){
	Command cmd;
	EXPECT_INT(simplesh_buildCommand(words, split("wc -l > out < in"), &cmd), 0);
	EXPECT_INT(cmd.argc, 2);
	EXPECT_STR(cmd.infile, "in");
	EXPECT_STR(cmd.outfile, "out");
}

static void test_build_background(void){
	Command cmd;
	EXPECT_INT(simplesh_buildCommand(words, split("sleep 15 &"), &cmd), 0);
	EXPECT_INT(cmd.argc, 2);
	EXPECT_STR(cmd.argv[0], "sleep");
	EXPECT_STR(cmd.argv[1], "15");
	EXPECT_NULL(cmd.argv[2]);
	EXPECT_TRUE(cmd.background);
}

static void test_build_everything(void){
	Command cmd;
	EXPECT_INT(simplesh_buildCommand(words,
				split("sort -r < in > out &"), &cmd), 0);
	EXPECT_INT(cmd.argc, 2);
	EXPECT_STR(cmd.argv[0], "sort");
	EXPECT_STR(cmd.argv[1], "-r");
	EXPECT_NULL(cmd.argv[2]);
	EXPECT_STR(cmd.infile, "in");
	EXPECT_STR(cmd.outfile, "out");
	EXPECT_TRUE(cmd.background);
}

/* '&' anywhere but the end is just an argument */
static void test_build_ampersand_not_last(void){
	Command cmd;
	EXPECT_INT(simplesh_buildCommand(words, split("echo & done"), &cmd), 0);
	EXPECT_INT(cmd.argc, 3);
	EXPECT_STR(cmd.argv[1], "&");
	EXPECT_STR(cmd.argv[2], "done");
	EXPECT_FALSE(cmd.background);
}

static void test_build_ampersand_alone(void){
	Command cmd;
	EXPECT_INT(simplesh_buildCommand(words, split("&"), &cmd), 0);
	EXPECT_INT(cmd.argc, 0);
	EXPECT_NULL(cmd.argv[0]);
	EXPECT_TRUE(cmd.background);
}

static void test_build_no_words(void){
	Command cmd;
	EXPECT_INT(simplesh_buildCommand(words, 0, &cmd), 0);
	EXPECT_INT(cmd.argc, 0);
	EXPECT_NULL(cmd.argv[0]);
	EXPECT_FALSE(cmd.background);
}

/* nothing from an earlier command may leak into the next one */
static void test_build_resets_command(void){
	Command cmd;
	EXPECT_INT(simplesh_buildCommand(words, split("cat < a > b &"), &cmd), 0);
	EXPECT_INT(simplesh_buildCommand(words, split("pwd"), &cmd), 0);
	EXPECT_INT(cmd.argc, 1);
	EXPECT_NULL(cmd.argv[1]);
	EXPECT_NULL(cmd.infile);
	EXPECT_NULL(cmd.outfile);
	EXPECT_FALSE(cmd.background);
}

static void test_build_missing_input_file(void){
	Command cmd;
	char err[FILE_TEXT_MAX];
	make_tmpdir();
	int saved = capture_start(STDERR_FILENO, in_tmp("err"));

	i32 result = simplesh_buildCommand(words, split("wc <"), &cmd);

	capture_stop(STDERR_FILENO, saved);
	read_file(in_tmp("err"), err, sizeof(err));
	EXPECT_INT(result, -1);
	EXPECT_STR(err, "simplesh: missing file name after <\n");
	remove_tmpdir();
}

static void test_build_missing_output_file(void){
	Command cmd;
	char err[FILE_TEXT_MAX];
	make_tmpdir();
	int saved = capture_start(STDERR_FILENO, in_tmp("err"));

	i32 result = simplesh_buildCommand(words, split("ls < in >"), &cmd);

	capture_stop(STDERR_FILENO, saved);
	read_file(in_tmp("err"), err, sizeof(err));
	EXPECT_INT(result, -1);
	EXPECT_STR(err, "simplesh: missing file name after >\n");
	remove_tmpdir();
}

/* the '&' at the end is not a file name */
static void test_build_missing_file_before_ampersand(void){
	Command cmd;
	char err[FILE_TEXT_MAX];
	make_tmpdir();
	int saved = capture_start(STDERR_FILENO, in_tmp("err"));

	i32 result = simplesh_buildCommand(words, split("ls > &"), &cmd);

	capture_stop(STDERR_FILENO, saved);
	read_file(in_tmp("err"), err, sizeof(err));
	EXPECT_INT(result, -1);
	EXPECT_STR(err, "simplesh: missing file name after >\n");
	remove_tmpdir();
}

/* the assignment's limit: a command plus 512 arguments, 513 words */
static void test_build_512_words(void){
	static char storage[CMD_ARG_MAX + 8][16];
	static char *many[CMD_ARG_MAX + 8];
	Command cmd;
	for (u32 i = 0; i < 1 + CMD_ARG_MAX; i++){
		snprintf(storage[i], sizeof(storage[i]), "w%u", i);
		many[i] = storage[i];
	}

	EXPECT_INT(simplesh_buildCommand(many, 1 + CMD_ARG_MAX, &cmd), 0);
	EXPECT_INT(cmd.argc, 1 + CMD_ARG_MAX);
	EXPECT_STR(cmd.argv[0], "w0");
	EXPECT_STR(cmd.argv[CMD_ARG_MAX], "w512");
	EXPECT_NULL(cmd.argv[1 + CMD_ARG_MAX]);
}

/* a command, 512 arguments, redirects, and '&' still fit */
static void test_build_512_words_with_redirects(void){
	static char storage[CMD_ARG_MAX + 8][16];
	static char *many[CMD_ARG_MAX + 8];
	const char *tail[] = { "<", "in", ">", "out", "&" };
	Command cmd;
	for (u32 i = 0; i < 1 + CMD_ARG_MAX; i++){
		snprintf(storage[i], sizeof(storage[i]), "w%u", i);
		many[i] = storage[i];
	}
	for (u32 i = 0; i < 5; i++){
		strcpy(storage[1 + CMD_ARG_MAX + i], tail[i]);
		many[1 + CMD_ARG_MAX + i] = storage[1 + CMD_ARG_MAX + i];
	}

	EXPECT_INT(simplesh_buildCommand(many, 1 + CMD_ARG_MAX + 5, &cmd), 0);
	EXPECT_INT(cmd.argc, 1 + CMD_ARG_MAX);
	EXPECT_NULL(cmd.argv[1 + CMD_ARG_MAX]);
	EXPECT_STR(cmd.infile, "in");
	EXPECT_STR(cmd.outfile, "out");
	EXPECT_TRUE(cmd.background);
}

/* more words than argv holds are dropped instead of overflowing it */
static void test_build_too_many_words(void){
	static char storage[CMD_ARG_MAX + 100][16];
	static char *many[CMD_ARG_MAX + 100];
	Command cmd;
	for (u32 i = 0; i < CMD_ARG_MAX + 100; i++){
		snprintf(storage[i], sizeof(storage[i]), "w%u", i);
		many[i] = storage[i];
	}

	EXPECT_INT(simplesh_buildCommand(many, CMD_ARG_MAX + 100, &cmd), 0);
	EXPECT_INT(cmd.argc, 1 + CMD_ARG_MAX);
	EXPECT_NULL(cmd.argv[1 + CMD_ARG_MAX]);
}

/* ---------- simplesh_isBuiltin ---------- */

static void test_builtins(void){
	EXPECT_TRUE(simplesh_isBuiltin("cd"));
	EXPECT_TRUE(simplesh_isBuiltin("status"));
	EXPECT_TRUE(simplesh_isBuiltin("exit"));
}

static void test_not_builtins(void){
	EXPECT_FALSE(simplesh_isBuiltin(NULL));
	EXPECT_FALSE(simplesh_isBuiltin(""));
	EXPECT_FALSE(simplesh_isBuiltin("cat"));
	EXPECT_FALSE(simplesh_isBuiltin("echo"));
	EXPECT_FALSE(simplesh_isBuiltin("LS"));
	EXPECT_FALSE(simplesh_isBuiltin("l"));
	EXPECT_FALSE(simplesh_isBuiltin("lsx"));
	EXPECT_FALSE(simplesh_isBuiltin("exit2"));
	EXPECT_FALSE(simplesh_isBuiltin("./ls"));
	/* ls is a separate program, not a function in the shell */
	EXPECT_FALSE(simplesh_isBuiltin("ls"));
}

/* ---------- simplesh_isOwnProgram ---------- */

static void test_own_programs(void){
	EXPECT_TRUE(simplesh_isOwnProgram("ls"));
}

static void test_not_own_programs(void){
	EXPECT_FALSE(simplesh_isOwnProgram(NULL));
	EXPECT_FALSE(simplesh_isOwnProgram(""));
	EXPECT_FALSE(simplesh_isOwnProgram("cd"));
	EXPECT_FALSE(simplesh_isOwnProgram("status"));
	EXPECT_FALSE(simplesh_isOwnProgram("exit"));
	EXPECT_FALSE(simplesh_isOwnProgram("cat"));
	EXPECT_FALSE(simplesh_isOwnProgram("LS"));
	EXPECT_FALSE(simplesh_isOwnProgram("./ls"));
}

/* ---------- simplesh_describeStatus ---------- */

static void test_describe_exit_values(void){
	char text[STATUS_DESC_MAX];

	EXPECT_INT(simplesh_describeStatus(child_status(0, 0), text, sizeof(text)), 0);
	EXPECT_STR(text, "exit value 0");
	EXPECT_INT(simplesh_describeStatus(child_status(1, 0), text, sizeof(text)), 0);
	EXPECT_STR(text, "exit value 1");
	EXPECT_INT(simplesh_describeStatus(child_status(255, 0), text, sizeof(text)), 0);
	EXPECT_STR(text, "exit value 255");
}

static void test_describe_signals(void){
	char text[STATUS_DESC_MAX];

	EXPECT_INT(simplesh_describeStatus(child_status(0, SIGINT), text, sizeof(text)), 0);
	EXPECT_STR(text, "terminated by signal 2");
	EXPECT_INT(simplesh_describeStatus(child_status(0, SIGKILL), text, sizeof(text)), 0);
	EXPECT_STR(text, "terminated by signal 9");
	EXPECT_INT(simplesh_describeStatus(child_status(0, SIGTERM), text, sizeof(text)), 0);
	EXPECT_STR(text, "terminated by signal 15");
}

static void test_describe_bad_args(void){
	char text[STATUS_DESC_MAX];
	EXPECT_INT(simplesh_describeStatus(0, NULL, sizeof(text)), -1);
	EXPECT_INT(simplesh_describeStatus(0, text, 0), -1);
}

/* "exit value 0" is 12 characters: it needs 13 bytes */
static void test_describe_too_small(void){
	char text[STATUS_DESC_MAX];
	int wstatus = child_status(0, 0);

	EXPECT_INT(simplesh_describeStatus(wstatus, text, 12), -1);
	EXPECT_INT(simplesh_describeStatus(wstatus, text, 13), 0);
	EXPECT_STR(text, "exit value 0");
	EXPECT_INT(simplesh_describeStatus(child_status(0, SIGTERM), text, 5), -1);
}

/* ---------- simplesh_dirOf ---------- */

static void test_dir_of_paths(void){
	char out[PATH_MAX];

	EXPECT_INT(simplesh_dirOf("/a/b/simplesh", out, sizeof(out)), 0);
	EXPECT_STR(out, "/a/b");
	EXPECT_INT(simplesh_dirOf("/simplesh", out, sizeof(out)), 0);
	EXPECT_STR(out, "/");
	EXPECT_INT(simplesh_dirOf("simplesh", out, sizeof(out)), 0);
	EXPECT_STR(out, ".");
	EXPECT_INT(simplesh_dirOf("./simplesh", out, sizeof(out)), 0);
	EXPECT_STR(out, ".");
	EXPECT_INT(simplesh_dirOf("../a/simplesh", out, sizeof(out)), 0);
	EXPECT_STR(out, "../a");
	EXPECT_INT(simplesh_dirOf("", out, sizeof(out)), 0);
	EXPECT_STR(out, ".");
}

static void test_dir_of_bad_args(void){
	char out[PATH_MAX];
	EXPECT_INT(simplesh_dirOf(NULL, out, sizeof(out)), -1);
	EXPECT_INT(simplesh_dirOf("/a/b", NULL, sizeof(out)), -1);
	EXPECT_INT(simplesh_dirOf("/a/b", out, 0), -1);
}

/* "/a/b" is 4 characters: it needs 5 bytes */
static void test_dir_of_too_small(void){
	char out[8];
	EXPECT_INT(simplesh_dirOf("/a/b/c", out, 4), -1);
	EXPECT_INT(simplesh_dirOf("/a/b/c", out, 5), 0);
	EXPECT_STR(out, "/a/b");
	EXPECT_INT(simplesh_dirOf("/c", out, 1), -1);
	EXPECT_INT(simplesh_dirOf("c", out, 1), -1);
}

/* ---------- simplesh_findProgramDir ---------- */

/* this test program's own directory, the way simplesh finds its own */
static void test_find_program_dir(void){
	char out[PATH_MAX];
	char want[PATH_MAX];
	EXPECT_TRUE(realpath(TEST_BIN_DIR, want) != NULL);

	EXPECT_INT(simplesh_findProgramDir("./build/test_simplesh.out",
				out, sizeof(out)), 0);
	EXPECT_STR(out, want);
}

/* argv[0] doesn't matter when /proc/self/exe is there */
static void test_find_program_dir_ignores_argv0(void){
	char out[PATH_MAX];
	char want[PATH_MAX];
	EXPECT_TRUE(realpath(TEST_BIN_DIR, want) != NULL);

	make_tmpdir();
	EXPECT_INT(chdir(tmpdir), 0);
	EXPECT_INT(simplesh_findProgramDir(NULL, out, sizeof(out)), 0);
	EXPECT_STR(out, want);
	EXPECT_INT(simplesh_findProgramDir("simplesh", out, sizeof(out)), 0);
	EXPECT_STR(out, want);
	remove_tmpdir();
}

static void test_find_program_dir_bad_out(void){
	char out[4];
	EXPECT_INT(simplesh_findProgramDir("simplesh", NULL, PATH_MAX), -1);
	EXPECT_INT(simplesh_findProgramDir("simplesh", out, sizeof(out)), -1);
}

/* ---------- simplesh_init ---------- */

static void test_init_null(void){
	EXPECT_INT(simplesh_init(NULL, "simplesh"), -1);
}

static void test_init_fills_shell(void){
	Shell sh;
	char want[PATH_MAX];
	char launch[PATH_MAX];
	memset(&sh, 'x', sizeof(sh));
	sh.lastStatus = child_status(3, 0);
	make_tmpdir();
	EXPECT_INT(chdir(tmpdir), 0);

	EXPECT_INT(simplesh_init(&sh, "simplesh"), 0);
	EXPECT_INT(sh.lastStatus, 0);
	EXPECT_TRUE(realpath(tmpdir, launch) != NULL);
	EXPECT_STR(sh.launchDir, launch);
	EXPECT_TRUE(realpath(TEST_BIN_DIR, want) != NULL);
	EXPECT_STR(sh.programDir, want);
	remove_tmpdir();
}

/* the working directory was deleted: there is no launch directory */
static void test_init_no_cwd(void){
	Shell sh;
	make_tmpdir();
	EXPECT_INT(chdir(tmpdir), 0);
	EXPECT_INT(rmdir(tmpdir), 0);

	EXPECT_INT(simplesh_init(&sh, "simplesh"), -1);
}

/* ---------- simplesh_setupSignals ---------- */

static void test_setup_signals_ignores_sigint(void){
	struct sigaction now;

	EXPECT_INT(simplesh_setupSignals(), 0);
	EXPECT_INT(sigaction(SIGINT, NULL, &now), 0);
	EXPECT_TRUE(now.sa_handler == SIG_IGN);

	/* CTRL-C: the test (the "shell") must still be here afterward */
	EXPECT_INT(raise(SIGINT), 0);
	EXPECT_INT(kill(getpid(), SIGINT), 0);
	EXPECT_TRUE(true);
}

/* children inherit the ignore until something gives it back */
static void test_setup_signals_inherited(void){
	EXPECT_INT(simplesh_setupSignals(), 0);
	pid_t pid = fork();
	if (pid == 0){
		raise(SIGINT);
		_exit(7);
	}
	int wstatus;
	EXPECT_INT(waitpid(pid, &wstatus, 0), pid);
	EXPECT_TRUE(exited_with(wstatus, 7));
}

/* other signals keep their default action */
/* compares before and after, since a caller (sh, nohup) may already have
 * changed SIGTERM or SIGQUIT before this test started */
static void test_setup_signals_only_sigint(void){
	struct sigaction termBefore, quitBefore, now;
	EXPECT_INT(sigaction(SIGTERM, NULL, &termBefore), 0);
	EXPECT_INT(sigaction(SIGQUIT, NULL, &quitBefore), 0);
	EXPECT_INT(simplesh_setupSignals(), 0);
	EXPECT_INT(sigaction(SIGTERM, NULL, &now), 0);
	EXPECT_TRUE(now.sa_handler == termBefore.sa_handler);
	EXPECT_INT(sigaction(SIGQUIT, NULL, &now), 0);
	EXPECT_TRUE(now.sa_handler == quitBefore.sa_handler);
}

/* ---------- simplesh_launch ---------- */

static void test_launch_bad_args(void){
	Shell sh;
	Command cmd;
	init_shell(&sh);
	EXPECT_INT(simplesh_buildCommand(words, split("true"), &cmd), 0);

	EXPECT_INT(simplesh_launch(NULL, &cmd), -1);
	EXPECT_INT(simplesh_launch(&sh, NULL), -1);
	EXPECT_INT(simplesh_buildCommand(words, split("&"), &cmd), 0);
	EXPECT_INT(simplesh_launch(&sh, &cmd), -1);
	/* nothing was forked */
	EXPECT_INT(waitpid(-1, NULL, WNOHANG), -1);
}

static void test_launch_foreground_output(void){
	Shell sh;
	char text[FILE_TEXT_MAX];
	init_shell(&sh);
	make_tmpdir();
	EXPECT_INT(chdir(tmpdir), 0);

	int wstatus = run_fg(&sh, "echo hello world > out");

	EXPECT_TRUE(exited_with(wstatus, 0));
	read_file(in_tmp("out"), text, sizeof(text));
	EXPECT_STR(text, "hello world\n");
	remove_tmpdir();
}

/* output files are truncated, not appended to */
static void test_launch_output_truncates(void){
	Shell sh;
	char text[FILE_TEXT_MAX];
	init_shell(&sh);
	make_tmpdir();
	EXPECT_INT(chdir(tmpdir), 0);
	write_file(in_tmp("out"), "a much longer line that was here first\n");

	EXPECT_TRUE(exited_with(run_fg(&sh, "echo hi > out"), 0));
	read_file(in_tmp("out"), text, sizeof(text));
	EXPECT_STR(text, "hi\n");
	remove_tmpdir();
}

static void test_launch_input_and_output(void){
	Shell sh;
	char text[FILE_TEXT_MAX];
	init_shell(&sh);
	make_tmpdir();
	EXPECT_INT(chdir(tmpdir), 0);
	write_file(in_tmp("in"), "one two three\nfour\n");

	EXPECT_TRUE(exited_with(run_fg(&sh, "wc -w < in > out"), 0));
	read_file(in_tmp("out"), text, sizeof(text));
	EXPECT_STR(text, "4\n");

	EXPECT_TRUE(exited_with(run_fg(&sh, "wc -l > out2 < in"), 0));
	read_file(in_tmp("out2"), text, sizeof(text));
	EXPECT_STR(text, "2\n");
	remove_tmpdir();
}

/* the shell's own output isn't held in a buffer while a child writes */
static void test_launch_flushes_first(void){
	Shell sh;
	char text[FILE_TEXT_MAX];
	init_shell(&sh);
	make_tmpdir();
	int saved = capture_start(STDOUT_FILENO, in_tmp("stdout"));
	setvbuf(stdout, NULL, _IOFBF, BUFSIZ);

	printf("before\n");
	int wstatus = run_fg(&sh, "echo after");
	printf("end\n");

	capture_stop(STDOUT_FILENO, saved);
	read_file(in_tmp("stdout"), text, sizeof(text));
	EXPECT_TRUE(exited_with(wstatus, 0));
	EXPECT_STR(text, "before\nafter\nend\n");
	remove_tmpdir();
}

static void test_launch_exit_value(void){
	Shell sh;
	init_shell(&sh);
	EXPECT_TRUE(exited_with(run_fg(&sh, "false"), 1));
	EXPECT_TRUE(exited_with(run_fg(&sh, "true"), 0));
}

static void test_launch_unknown_command(void){
	Shell sh;
	char err[FILE_TEXT_MAX];
	init_shell(&sh);
	make_tmpdir();
	int saved = capture_start(STDERR_FILENO, in_tmp("err"));

	int wstatus = run_fg(&sh, NO_SUCH_COMMAND " arg");

	capture_stop(STDERR_FILENO, saved);
	read_file(in_tmp("err"), err, sizeof(err));
	EXPECT_TRUE(exited_with(wstatus, 1));
	EXPECT_STR(err, NO_SUCH_COMMAND ": no such file or directory\n");
	remove_tmpdir();
}

static void test_launch_bad_input_file(void){
	Shell sh;
	char err[FILE_TEXT_MAX];
	init_shell(&sh);
	make_tmpdir();
	EXPECT_INT(chdir(tmpdir), 0);
	int saved = capture_start(STDERR_FILENO, in_tmp("err"));

	int wstatus = run_fg(&sh, "wc < badfile");

	capture_stop(STDERR_FILENO, saved);
	read_file(in_tmp("err"), err, sizeof(err));
	EXPECT_TRUE(exited_with(wstatus, 1));
	EXPECT_STR(err, "simplesh: cannot open badfile for input\n");
	remove_tmpdir();
}

static void test_launch_bad_output_file(void){
	Shell sh;
	char err[FILE_TEXT_MAX];
	init_shell(&sh);
	make_tmpdir();
	EXPECT_INT(chdir(tmpdir), 0);
	int saved = capture_start(STDERR_FILENO, in_tmp("err"));

	int wstatus = run_fg(&sh, "echo hi > nodir/out");

	capture_stop(STDERR_FILENO, saved);
	read_file(in_tmp("err"), err, sizeof(err));
	EXPECT_TRUE(exited_with(wstatus, 1));
	EXPECT_STR(err, "simplesh: cannot open nodir/out for output\n");
	remove_tmpdir();
}

/* background with no '<' reads /dev/null, never the shell's input */
static void test_launch_background_stdin_dev_null(void){
	Shell sh;
	char text[FILE_TEXT_MAX];
	char rest[32] = {0};
	init_shell(&sh);
	make_tmpdir();
	EXPECT_INT(chdir(tmpdir), 0);
	int fd = pipe_with("not for cat\n");
	EXPECT_INT(dup2(fd, STDIN_FILENO), STDIN_FILENO);
	close(fd);

	int wstatus = -1;
	pid_t pid = launch_line(&sh, "cat > out &");
	EXPECT_TRUE(pid > 0);
	EXPECT_INT(waitpid(pid, &wstatus, 0), pid);

	EXPECT_TRUE(exited_with(wstatus, 0));
	read_file(in_tmp("out"), text, sizeof(text));
	EXPECT_STR(text, "");
	EXPECT_INT(read(STDIN_FILENO, rest, sizeof(rest) - 1), 12);
	EXPECT_STR(rest, "not for cat\n");
	remove_tmpdir();
}

/* a '<' on a background command wins over /dev/null */
static void test_launch_background_with_input(void){
	Shell sh;
	char text[FILE_TEXT_MAX];
	init_shell(&sh);
	make_tmpdir();
	EXPECT_INT(chdir(tmpdir), 0);
	write_file(in_tmp("in"), "from the file\n");

	int wstatus = -1;
	pid_t pid = launch_line(&sh, "cat < in > out &");
	EXPECT_TRUE(pid > 0);
	EXPECT_INT(waitpid(pid, &wstatus, 0), pid);

	EXPECT_TRUE(exited_with(wstatus, 0));
	read_file(in_tmp("out"), text, sizeof(text));
	EXPECT_STR(text, "from the file\n");
	remove_tmpdir();
}

/* launch doesn't wait for anything, background or not */
static void test_launch_does_not_wait(void){
	Shell sh;
	init_shell(&sh);
	pid_t pid = launch_line(&sh, "sleep 5 &");
	EXPECT_TRUE(pid > 0);
	EXPECT_INT(waitpid(pid, NULL, WNOHANG), 0);
	kill(pid, SIGKILL);
	waitpid(pid, NULL, 0);
}

/* CTRL-C goes to the whole terminal group; a background job lives through it */
static void test_launch_background_ignores_sigint(void){
	Shell sh;
	int wstatus = 0;
	init_shell(&sh);
	EXPECT_INT(simplesh_setupSignals(), 0);

	pid_t pid = launch_line(&sh, "sleep 5 &");
	EXPECT_TRUE(pid > 0);
	EXPECT_FALSE(signal_until_done(pid, SIGINT, 300, &wstatus));

	kill(pid, SIGTERM);
	EXPECT_INT(waitpid(pid, &wstatus, 0), pid);
	EXPECT_TRUE(WIFSIGNALED(wstatus) && WTERMSIG(wstatus) == SIGTERM);
}

/* the shell ignores CTRL-C, but its foreground command must not */
static void test_launch_foreground_gets_sigint_back(void){
	Shell sh;
	int wstatus = 0;
	init_shell(&sh);
	EXPECT_INT(simplesh_setupSignals(), 0);

	pid_t pid = launch_line(&sh, "sleep 5");
	EXPECT_TRUE(pid > 0);
	bool done = signal_until_done(pid, SIGINT, 1000, &wstatus);
	EXPECT_TRUE(done);
	if (! done){
		kill(pid, SIGKILL);
		waitpid(pid, &wstatus, 0);
	}
	EXPECT_TRUE(WIFSIGNALED(wstatus) && WTERMSIG(wstatus) == SIGINT);
}

/* ls is our program from programDir, not /bin/ls */
static void test_launch_builtin_from_program_dir(void){
	Shell sh;
	char text[FILE_TEXT_MAX];
	init_shell(&sh);
	make_tmpdir();
	EXPECT_INT(chdir(tmpdir), 0);
	write_file(in_tmp("junk"), "");

	EXPECT_TRUE(exited_with(run_fg(&sh, "ls > out"), 0));
	read_file(in_tmp("out"), text, sizeof(text));
	EXPECT_STR(text, "junk\nout\n");
	remove_tmpdir();
}

/* with no ls in programDir, ls fails even though /bin/ls exists */
static void test_launch_builtin_missing(void){
	Shell sh;
	char err[FILE_TEXT_MAX];
	init_shell(&sh);
	make_tmpdir();
	strcpy(sh.programDir, tmpdir);
	int saved = capture_start(STDERR_FILENO, in_tmp("err"));

	int wstatus = run_fg(&sh, "ls");

	capture_stop(STDERR_FILENO, saved);
	read_file(in_tmp("err"), err, sizeof(err));
	EXPECT_TRUE(exited_with(wstatus, 1));
	EXPECT_STR(err, "ls: no such file or directory\n");
	remove_tmpdir();
}

/* ---------- simplesh_runBuiltin ---------- */

/* builds a Command from line and runs it with simplesh_runBuiltin */
static i32 run_builtin(Shell *sh, const char *line){
	Command cmd;
	if (simplesh_buildCommand(words, split(line), &cmd) < 0){
		return -99;
	}
	return simplesh_runBuiltin(sh, &cmd);
}

static void test_run_builtin_bad_args(void){
	Shell sh;
	Command cmd;
	init_shell(&sh);
	EXPECT_INT(simplesh_buildCommand(words, split("cd /"), &cmd), 0);
	EXPECT_INT(simplesh_runBuiltin(NULL, &cmd), SIMPLESH_ERROR);
	EXPECT_INT(simplesh_runBuiltin(&sh, NULL), SIMPLESH_ERROR);
	/* not a built-in */
	EXPECT_INT(run_builtin(&sh, "echo hi"), SIMPLESH_ERROR);
	EXPECT_INT(run_builtin(&sh, "ls"), SIMPLESH_ERROR);
}

/* the reason built-ins are functions: cd moves the shell's own process,
 * and nothing is forked */
static void test_run_builtin_cd_moves_shell(void){
	Shell sh;
	char line[PATH_MAX + 8];
	char now[PATH_MAX];
	char want[PATH_MAX];
	init_shell(&sh);
	make_tmpdir();
	snprintf(line, sizeof(line), "cd %s", tmpdir);

	EXPECT_INT(run_builtin(&sh, line), SIMPLESH_CONTINUE);
	EXPECT_TRUE(realpath(tmpdir, want) != NULL);
	EXPECT_STR(getcwd(now, sizeof(now)), want);
	EXPECT_INT(waitpid(-1, NULL, WNOHANG), -1);
	remove_tmpdir();
}

/* status prints the last status from the shell's own memory */
static void test_run_builtin_status(void){
	Shell sh;
	char text[FILE_TEXT_MAX];
	init_shell(&sh);
	make_tmpdir();
	EXPECT_INT(chdir(tmpdir), 0);
	sh.lastStatus = child_status(SENTINEL_EXIT, 0);

	int saved = capture_start(STDOUT_FILENO, in_tmp("out"));
	EXPECT_INT(run_builtin(&sh, "status"), SIMPLESH_CONTINUE);
	capture_stop(STDOUT_FILENO, saved);
	read_file(in_tmp("out"), text, sizeof(text));
	EXPECT_STR(text, "42\n");
	remove_tmpdir();
}

/* "status > out": the text goes to the file, then stdout is the shell's
 * again, so later output doesn't end up in the file */
static void test_run_builtin_status_redirect(void){
	Shell sh;
	char text[FILE_TEXT_MAX];
	char after[FILE_TEXT_MAX];
	init_shell(&sh);
	make_tmpdir();
	EXPECT_INT(chdir(tmpdir), 0);
	sh.lastStatus = child_status(0, SIGINT);

	int saved = capture_start(STDOUT_FILENO, in_tmp("terminal"));
	EXPECT_INT(run_builtin(&sh, "status > out"), SIMPLESH_CONTINUE);
	printf("back on stdout\n");
	capture_stop(STDOUT_FILENO, saved);

	read_file(in_tmp("out"), text, sizeof(text));
	EXPECT_STR(text, "terminated by signal 2\n");
	read_file(in_tmp("terminal"), after, sizeof(after));
	EXPECT_STR(after, "back on stdout\n");
	remove_tmpdir();
}

/* a redirect file that can't be opened: message, the built-in doesn't
 * run, and the status becomes 1 like for any other command */
static void test_run_builtin_bad_redirect(void){
	Shell sh;
	char err[FILE_TEXT_MAX];
	char now[PATH_MAX];
	char before[PATH_MAX];
	init_shell(&sh);
	make_tmpdir();
	EXPECT_INT(chdir(tmpdir), 0);
	EXPECT_TRUE(getcwd(before, sizeof(before)) != NULL);

	int saved = capture_start(STDERR_FILENO, in_tmp("err"));
	EXPECT_INT(run_builtin(&sh, "cd / < no_such_file"), SIMPLESH_CONTINUE);
	capture_stop(STDERR_FILENO, saved);

	read_file(in_tmp("err"), err, sizeof(err));
	EXPECT_STR(err, "simplesh: cannot open no_such_file for input\n");
	EXPECT_TRUE(exited_with(sh.lastStatus, 1));
	/* cd didn't run */
	EXPECT_STR(getcwd(now, sizeof(now)), before);
	remove_tmpdir();
}

/* the shell's own stdin and stdout are the same descriptors afterwards */
static void test_run_builtin_restores_fds(void){
	Shell sh;
	struct stat inBefore, outBefore, inAfter, outAfter;
	init_shell(&sh);
	make_tmpdir();
	EXPECT_INT(chdir(tmpdir), 0);
	write_file(in_tmp("in"), "x\n");
	EXPECT_INT(fstat(STDIN_FILENO, &inBefore), 0);
	EXPECT_INT(fstat(STDOUT_FILENO, &outBefore), 0);

	EXPECT_INT(run_builtin(&sh, "status < in > out"), SIMPLESH_CONTINUE);

	EXPECT_INT(fstat(STDIN_FILENO, &inAfter), 0);
	EXPECT_INT(fstat(STDOUT_FILENO, &outAfter), 0);
	EXPECT_TRUE(inBefore.st_ino == inAfter.st_ino && inBefore.st_dev == inAfter.st_dev);
	EXPECT_TRUE(outBefore.st_ino == outAfter.st_ino && outBefore.st_dev == outAfter.st_dev);
	/* no copies left open: the lowest free descriptor is the same as before */
	int fd = open("/dev/null", O_RDONLY);
	int fd2 = open("/dev/null", O_RDONLY);
	EXPECT_INT(fd2, fd + 1);
	close(fd);
	close(fd2);
	remove_tmpdir();
}

/* exit returns SIMPLESH_EXIT and puts the shell back in its launch dir */
static void test_run_builtin_exit(void){
	Shell sh;
	char now[PATH_MAX];
	init_shell(&sh);
	make_tmpdir();
	EXPECT_TRUE(realpath(tmpdir, sh.launchDir) != NULL);
	EXPECT_INT(chdir("/"), 0);

	EXPECT_INT(run_builtin(&sh, "exit"), SIMPLESH_EXIT);
	EXPECT_STR(getcwd(now, sizeof(now)), sh.launchDir);
	remove_tmpdir();
}

/* built-ins aren't processes: they don't replace the last status */
static void test_run_builtin_keeps_status(void){
	Shell sh;
	init_shell(&sh);
	sh.lastStatus = child_status(SENTINEL_EXIT, 0);
	int before = sh.lastStatus;
	int saved = capture_start(STDOUT_FILENO, "/dev/null");
	int savedErr = capture_start(STDERR_FILENO, "/dev/null");

	run_builtin(&sh, "status");
	run_builtin(&sh, "cd /");
	run_builtin(&sh, "cd /no/such/dir");

	capture_stop(STDERR_FILENO, savedErr);
	capture_stop(STDOUT_FILENO, saved);
	EXPECT_INT(sh.lastStatus, before);
}

/* '&' on a built-in is ignored: it still runs now, in the shell */
static void test_run_builtin_background_ignored(void){
	Shell sh;
	char now[PATH_MAX];
	init_shell(&sh);
	EXPECT_INT(chdir("/tmp"), 0);

	EXPECT_INT(run_builtin(&sh, "cd / &"), SIMPLESH_CONTINUE);
	EXPECT_STR(getcwd(now, sizeof(now)), "/");
	EXPECT_INT(waitpid(-1, NULL, WNOHANG), -1);
}

/* ---------- simplesh_waitForeground ---------- */

static void test_wait_exit_value(void){
	int wstatus = -1;
	pid_t pid = fork();
	if (pid == 0){
		_exit(4);
	}
	EXPECT_INT(simplesh_waitForeground(pid, &wstatus), 0);
	EXPECT_TRUE(exited_with(wstatus, 4));
	/* it was collected: there is nothing left to wait for */
	EXPECT_INT(waitpid(pid, NULL, WNOHANG), -1);
}

static void test_wait_signal(void){
	int wstatus = -1;
	pid_t pid = fork();
	if (pid == 0){
		signal(SIGTERM, SIG_DFL);
		raise(SIGTERM);
		_exit(0);
	}
	EXPECT_INT(simplesh_waitForeground(pid, &wstatus), 0);
	EXPECT_TRUE(WIFSIGNALED(wstatus) && WTERMSIG(wstatus) == SIGTERM);
}

/* waits for that pid only, not whichever child ends first */
static void test_wait_only_that_pid(void){
	int wstatus = -1;
	pid_t quick = fork();
	if (quick == 0){
		_exit(1);
	}
	pid_t slow = fork();
	if (slow == 0){
		nap_ms(100);
		_exit(2);
	}
	EXPECT_INT(simplesh_waitForeground(slow, &wstatus), 0);
	EXPECT_TRUE(exited_with(wstatus, 2));
	EXPECT_INT(waitpid(quick, &wstatus, 0), quick);
	EXPECT_TRUE(exited_with(wstatus, 1));
}

static volatile sig_atomic_t gotSignal = 0;
static void on_usr1(int sig){
	(void)sig;
	gotSignal = 1;
}

/* a signal that interrupts waitpid doesn't end the wait */
static void test_wait_retries_after_signal(void){
	struct sigaction act;
	memset(&act, 0, sizeof(act));
	act.sa_handler = on_usr1;
	sigemptyset(&act.sa_mask);
	act.sa_flags = 0;	/* no SA_RESTART: waitpid fails with EINTR */
	sigaction(SIGUSR1, &act, NULL);

	int wstatus = -1;
	pid_t pid = fork();
	if (pid == 0){
		nap_ms(50);
		kill(getppid(), SIGUSR1);
		nap_ms(100);
		_exit(5);
	}
	EXPECT_INT(simplesh_waitForeground(pid, &wstatus), 0);
	EXPECT_TRUE(gotSignal);
	EXPECT_TRUE(exited_with(wstatus, 5));
}

static void test_wait_bad_args(void){
	int wstatus;
	pid_t pid = fork();
	if (pid == 0){
		_exit(0);
	}
	EXPECT_INT(simplesh_waitForeground(pid, NULL), -1);
	/* not our child */
	EXPECT_INT(simplesh_waitForeground(getpid(), &wstatus), -1);
	waitpid(pid, NULL, 0);
	/* already collected */
	EXPECT_INT(simplesh_waitForeground(pid, &wstatus), -1);
}

/* ---------- simplesh_reapBackground ---------- */

/* runs simplesh_reapBackground into a temp file and reads it back */
static i32 reap_into(char *text, size_t size){
	FILE *f = tmpfile();
	if (f == NULL){
		perror("tmpfile");
		_exit(1);
	}
	i32 reaped = simplesh_reapBackground(f);
	rewind(f);
	size_t n = fread(text, 1, size - 1, f);
	text[n] = '\0';
	fclose(f);
	return reaped;
}

static void test_reap_nothing(void){
	char text[FILE_TEXT_MAX];
	EXPECT_INT(reap_into(text, sizeof(text)), 0);
	EXPECT_STR(text, "");
}

static void test_reap_exit_value(void){
	char text[FILE_TEXT_MAX];
	char want[128];
	pid_t pid = fork();
	if (pid == 0){
		_exit(0);
	}
	wait_until_zombie(pid);

	EXPECT_INT(reap_into(text, sizeof(text)), 1);
	snprintf(want, sizeof(want), "background pid %d is done: exit value 0\n",
			(int)pid);
	EXPECT_STR(text, want);
	/* reported once only */
	EXPECT_INT(reap_into(text, sizeof(text)), 0);
	EXPECT_STR(text, "");
}

static void test_reap_nonzero_exit(void){
	char text[FILE_TEXT_MAX];
	char want[128];
	pid_t pid = fork();
	if (pid == 0){
		_exit(3);
	}
	wait_until_zombie(pid);

	EXPECT_INT(reap_into(text, sizeof(text)), 1);
	snprintf(want, sizeof(want), "background pid %d is done: exit value 3\n",
			(int)pid);
	EXPECT_STR(text, want);
}

/* the assignment's "kill -15" example */
static void test_reap_signal(void){
	char text[FILE_TEXT_MAX];
	char want[128];
	pid_t pid = fork();
	if (pid == 0){
		for (;;){
			pause();
		}
	}
	kill(pid, SIGTERM);
	wait_until_zombie(pid);

	EXPECT_INT(reap_into(text, sizeof(text)), 1);
	snprintf(want, sizeof(want),
			"background pid %d is done: terminated by signal 15\n", (int)pid);
	EXPECT_STR(text, want);
}

/* a job that is still running is left alone */
static void test_reap_running(void){
	char text[FILE_TEXT_MAX];
	pid_t pid = fork();
	if (pid == 0){
		for (;;){
			pause();
		}
	}

	EXPECT_INT(reap_into(text, sizeof(text)), 0);
	EXPECT_STR(text, "");
	EXPECT_INT(waitpid(pid, NULL, WNOHANG), 0);
	kill(pid, SIGKILL);
	waitpid(pid, NULL, 0);
}

static void test_reap_several(void){
	char text[FILE_TEXT_MAX];
	char want[128];
	pid_t first = fork();
	if (first == 0){
		_exit(0);
	}
	pid_t second = fork();
	if (second == 0){
		_exit(6);
	}
	wait_until_zombie(first);
	wait_until_zombie(second);

	EXPECT_INT(reap_into(text, sizeof(text)), 2);
	snprintf(want, sizeof(want), "background pid %d is done: exit value 0\n",
			(int)first);
	EXPECT_TRUE(strstr(text, want) != NULL);
	snprintf(want, sizeof(want), "background pid %d is done: exit value 6\n",
			(int)second);
	EXPECT_TRUE(strstr(text, want) != NULL);
}

/* a NULL stream still collects the children, it just prints nothing */
static void test_reap_null_stream(void){
	pid_t pid = fork();
	if (pid == 0){
		_exit(0);
	}
	wait_until_zombie(pid);

	EXPECT_INT(simplesh_reapBackground(NULL), 1);
	EXPECT_INT(waitpid(pid, NULL, WNOHANG), -1);
}

/* ---------- simplesh_reportBackground ---------- */

/* runs simplesh_reportBackground into a temp file and reads it back */
static i32 report_into(Shell *sh, char *text, size_t size){
	FILE *f = tmpfile();
	if (f == NULL){
		perror("tmpfile");
		_exit(1);
	}
	i32 reaped = simplesh_reportBackground(sh, f);
	rewind(f);
	size_t n = fread(text, 1, size - 1, f);
	text[n] = '\0';
	fclose(f);
	return reaped;
}

/* milliseconds between two CLOCK_MONOTONIC readings */
static long elapsed_ms(const struct timespec *start, const struct timespec *end){
	return (end->tv_sec - start->tv_sec) * 1000L
		+ (end->tv_nsec - start->tv_nsec) / 1000000L;
}

static void test_report_null(void){
	EXPECT_INT(simplesh_reportBackground(NULL, stdout), -1);
}

/* the brief's "kill -15 <pid>" case: the job was signalled a moment ago and
 * may not have died yet, but it is still reported in this call */
static void test_report_just_killed(void){
	Shell sh;
	char text[FILE_TEXT_MAX];
	char want[128];
	init_shell(&sh);
	pid_t pid = fork();
	if (pid == 0){
		pause();
		_exit(0);
	}
	sh.bgRunning = 1;
	kill(pid, SIGTERM);

	EXPECT_INT(report_into(&sh, text, sizeof(text)), 1);
	snprintf(want, sizeof(want),
			"background pid %d is done: terminated by signal 15\n", (int)pid);
	EXPECT_STR(text, want);
	EXPECT_INT(sh.bgRunning, 0);
}

/* a job that is still running is left alone, after a short wait only */
static void test_report_still_running(void){
	Shell sh;
	char text[FILE_TEXT_MAX];
	struct timespec start, end;
	init_shell(&sh);
	pid_t pid = fork();
	if (pid == 0){
		pause();
		_exit(0);
	}
	sh.bgRunning = 1;

	clock_gettime(CLOCK_MONOTONIC, &start);
	EXPECT_INT(report_into(&sh, text, sizeof(text)), 0);
	clock_gettime(CLOCK_MONOTONIC, &end);
	EXPECT_STR(text, "");
	EXPECT_INT(sh.bgRunning, 1);
	EXPECT_TRUE(elapsed_ms(&start, &end) < 500);

	kill(pid, SIGKILL);
	waitpid(pid, NULL, 0);
}

/* no background jobs: returns right away without waiting */
static void test_report_no_jobs_no_wait(void){
	Shell sh;
	char text[FILE_TEXT_MAX];
	struct timespec start, end;
	init_shell(&sh);

	clock_gettime(CLOCK_MONOTONIC, &start);
	EXPECT_INT(report_into(&sh, text, sizeof(text)), 0);
	clock_gettime(CLOCK_MONOTONIC, &end);
	EXPECT_STR(text, "");
	EXPECT_TRUE(elapsed_ms(&start, &end) < BG_SETTLE_MS / 2);
}

/* the handler counts background jobs so the report knows to wait */
static void test_handler_counts_background(void){
	Shell sh;
	char text[FILE_TEXT_MAX];
	init_shell(&sh);
	int saved = dup(STDOUT_FILENO);
	int devnull = open("/dev/null", O_WRONLY);
	dup2(devnull, STDOUT_FILENO);
	close(devnull);

	EXPECT_INT(simpleshHandler(words, split("true &"), &sh), SIMPLESH_CONTINUE);
	fflush(stdout);
	dup2(saved, STDOUT_FILENO);
	close(saved);
	EXPECT_INT(sh.bgRunning, 1);

	/* true exits right away; the report waits for it if it hasn't yet */
	for (int i = 0; i < 20 && sh.bgRunning > 0; i++){
		report_into(&sh, text, sizeof(text));
	}
	EXPECT_INT(sh.bgRunning, 0);
}

/* ---------- simpleshHandler ---------- */

static void test_handler_null_args(void){
	Shell sh;
	init_shell(&sh);
	u32 count = split("ls");
	EXPECT_INT(simpleshHandler(NULL, count, &sh), SIMPLESH_ERROR);
	EXPECT_INT(simpleshHandler(words, count, NULL), SIMPLESH_ERROR);
}

static void test_handler_blank_and_comment(void){
	Shell sh;
	init_shell(&sh);
	sh.lastStatus = child_status(SENTINEL_EXIT, 0);
	int before = sh.lastStatus;

	EXPECT_INT(simpleshHandler(words, 0, &sh), SIMPLESH_CONTINUE);
	EXPECT_INT(handle(&sh, "# exit"), SIMPLESH_CONTINUE);
	EXPECT_INT(handle(&sh, "#comment"), SIMPLESH_CONTINUE);
	EXPECT_INT(sh.lastStatus, before);
	/* nothing was run */
	EXPECT_INT(waitpid(-1, NULL, WNOHANG), -1);
}

/* lines with nothing to run: "&" alone, a redirect alone */
static void test_handler_no_command(void){
	Shell sh;
	init_shell(&sh);
	sh.lastStatus = child_status(SENTINEL_EXIT, 0);
	int before = sh.lastStatus;
	make_tmpdir();
	EXPECT_INT(chdir(tmpdir), 0);
	int saved = capture_start(STDOUT_FILENO, in_tmp("stdout"));

	EXPECT_INT(handle(&sh, "&"), SIMPLESH_CONTINUE);
	EXPECT_INT(handle(&sh, "< in"), SIMPLESH_CONTINUE);

	capture_stop(STDOUT_FILENO, saved);
	char text[FILE_TEXT_MAX];
	read_file(in_tmp("stdout"), text, sizeof(text));
	EXPECT_STR(text, "");
	EXPECT_INT(sh.lastStatus, before);
	EXPECT_INT(waitpid(-1, NULL, WNOHANG), -1);
	remove_tmpdir();
}

static void test_handler_foreground_updates_status(void){
	Shell sh;
	init_shell(&sh);
	sh.lastStatus = child_status(SENTINEL_EXIT, 0);

	EXPECT_INT(handle(&sh, "false"), SIMPLESH_CONTINUE);
	EXPECT_TRUE(exited_with(sh.lastStatus, 1));
	EXPECT_INT(handle(&sh, "true"), SIMPLESH_CONTINUE);
	EXPECT_TRUE(exited_with(sh.lastStatus, 0));
}

static void test_handler_foreground_with_redirects(void){
	Shell sh;
	char text[FILE_TEXT_MAX];
	init_shell(&sh);
	make_tmpdir();
	EXPECT_INT(chdir(tmpdir), 0);

	EXPECT_INT(handle(&sh, "echo junk > junk"), SIMPLESH_CONTINUE);
	EXPECT_INT(handle(&sh, "wc -c < junk > count"), SIMPLESH_CONTINUE);
	EXPECT_TRUE(exited_with(sh.lastStatus, 0));
	read_file(in_tmp("count"), text, sizeof(text));
	EXPECT_STR(text, "5\n");
	remove_tmpdir();
}

/* our ls is a normal foreground command: it sets the status too */
static void test_handler_ls_updates_status(void){
	Shell sh;
	char err[FILE_TEXT_MAX];
	init_shell(&sh);
	make_tmpdir();
	EXPECT_INT(chdir(tmpdir), 0);
	int saved = capture_start(STDERR_FILENO, in_tmp("err"));

	EXPECT_INT(handle(&sh, "ls no_such_dir"), SIMPLESH_CONTINUE);

	capture_stop(STDERR_FILENO, saved);
	read_file(in_tmp("err"), err, sizeof(err));
	EXPECT_TRUE(exited_with(sh.lastStatus, LS_EXIT_SERIOUS));
	EXPECT_TRUE(strncmp(err, "ls: ", 4) == 0);

	EXPECT_INT(handle(&sh, "ls > out"), SIMPLESH_CONTINUE);
	EXPECT_TRUE(exited_with(sh.lastStatus, 0));
	remove_tmpdir();
}

/* an unknown command is an error message and status 1, never the end */
static void test_handler_unknown_command(void){
	Shell sh;
	char err[FILE_TEXT_MAX];
	init_shell(&sh);
	make_tmpdir();
	int saved = capture_start(STDERR_FILENO, in_tmp("err"));

	i32 result = handle(&sh, NO_SUCH_COMMAND);

	capture_stop(STDERR_FILENO, saved);
	read_file(in_tmp("err"), err, sizeof(err));
	EXPECT_INT(result, SIMPLESH_CONTINUE);
	EXPECT_TRUE(exited_with(sh.lastStatus, 1));
	EXPECT_STR(err, NO_SUCH_COMMAND ": no such file or directory\n");
	remove_tmpdir();
}

/* the assignment's "wc < badfile", then "status" prints 1 */
static void test_handler_bad_input_file(void){
	Shell sh;
	char err[FILE_TEXT_MAX];
	char text[FILE_TEXT_MAX];
	init_shell(&sh);
	make_tmpdir();
	EXPECT_INT(chdir(tmpdir), 0);
	int saved = capture_start(STDERR_FILENO, in_tmp("err"));

	EXPECT_INT(handle(&sh, "wc < badfile"), SIMPLESH_CONTINUE);

	capture_stop(STDERR_FILENO, saved);
	read_file(in_tmp("err"), err, sizeof(err));
	EXPECT_STR(err, "simplesh: cannot open badfile for input\n");
	EXPECT_TRUE(exited_with(sh.lastStatus, 1));

	EXPECT_INT(handle(&sh, "status > out"), SIMPLESH_CONTINUE);
	read_file(in_tmp("out"), text, sizeof(text));
	EXPECT_STR(text, "1\n");
	remove_tmpdir();
}

static void test_handler_missing_file_name(void){
	Shell sh;
	char err[FILE_TEXT_MAX];
	init_shell(&sh);
	make_tmpdir();
	int saved = capture_start(STDERR_FILENO, in_tmp("err"));

	EXPECT_INT(handle(&sh, "ls >"), SIMPLESH_CONTINUE);

	capture_stop(STDERR_FILENO, saved);
	read_file(in_tmp("err"), err, sizeof(err));
	EXPECT_STR(err, "simplesh: missing file name after >\n");
	EXPECT_TRUE(exited_with(sh.lastStatus, 1));
	EXPECT_INT(waitpid(-1, NULL, WNOHANG), -1);
	remove_tmpdir();
}

static void test_handler_exit(void){
	Shell sh;
	init_shell(&sh);
	sh.lastStatus = child_status(SENTINEL_EXIT, 0);
	int before = sh.lastStatus;

	EXPECT_INT(handle(&sh, "exit"), SIMPLESH_EXIT);
	EXPECT_INT(sh.lastStatus, before);
}

/* exit takes no arguments and never runs in the background */
static void test_handler_exit_ignores_extras(void){
	Shell sh;
	init_shell(&sh);
	EXPECT_INT(handle(&sh, "exit 3"), SIMPLESH_EXIT);
	EXPECT_INT(handle(&sh, "exit &"), SIMPLESH_EXIT);
	/* both were waited for, so nothing is left running */
	EXPECT_INT(waitpid(-1, NULL, WNOHANG), -1);
}

static void test_handler_cd_absolute(void){
	Shell sh;
	char cwd[PATH_MAX];
	char want[PATH_MAX];
	init_shell(&sh);
	sh.lastStatus = child_status(SENTINEL_EXIT, 0);
	int before = sh.lastStatus;
	make_tmpdir();
	char line[sizeof(tmpdir) + 8];
	snprintf(line, sizeof(line), "cd %s", tmpdir);

	EXPECT_INT(handle(&sh, line), SIMPLESH_CONTINUE);
	EXPECT_TRUE(getcwd(cwd, sizeof(cwd)) != NULL);
	EXPECT_TRUE(realpath(tmpdir, want) != NULL);
	EXPECT_STR(cwd, want);
	EXPECT_INT(sh.lastStatus, before);
	remove_tmpdir();
}

static void test_handler_cd_relative(void){
	Shell sh;
	char cwd[PATH_MAX];
	char want[PATH_MAX];
	init_shell(&sh);
	make_tmpdir();
	EXPECT_INT(mkdir(in_tmp("sub"), 0755), 0);
	EXPECT_INT(chdir(tmpdir), 0);

	EXPECT_INT(handle(&sh, "cd sub"), SIMPLESH_CONTINUE);
	EXPECT_TRUE(getcwd(cwd, sizeof(cwd)) != NULL);
	EXPECT_TRUE(realpath(in_tmp("sub"), want) != NULL);
	EXPECT_STR(cwd, want);

	EXPECT_INT(handle(&sh, "cd .."), SIMPLESH_CONTINUE);
	EXPECT_TRUE(getcwd(cwd, sizeof(cwd)) != NULL);
	EXPECT_TRUE(realpath(tmpdir, want) != NULL);
	EXPECT_STR(cwd, want);
	remove_tmpdir();
}

/* "cd ~" and plain "cd" go to $HOME */
static void test_handler_cd_home(void){
	Shell sh;
	char cwd[PATH_MAX];
	char want[PATH_MAX];
	init_shell(&sh);
	make_tmpdir();
	EXPECT_INT(mkdir(in_tmp("home"), 0755), 0);
	EXPECT_TRUE(realpath(in_tmp("home"), want) != NULL);
	setenv("HOME", want, 1);

	EXPECT_INT(handle(&sh, "cd ~"), SIMPLESH_CONTINUE);
	EXPECT_TRUE(getcwd(cwd, sizeof(cwd)) != NULL);
	EXPECT_STR(cwd, want);

	EXPECT_INT(chdir("/"), 0);
	EXPECT_INT(handle(&sh, "cd"), SIMPLESH_CONTINUE);
	EXPECT_TRUE(getcwd(cwd, sizeof(cwd)) != NULL);
	EXPECT_STR(cwd, want);
	remove_tmpdir();
}

/* a failed cd prints why and the shell stays put */
static void test_handler_cd_bad_dir(void){
	Shell sh;
	char cwd[PATH_MAX];
	char want[PATH_MAX];
	char err[FILE_TEXT_MAX];
	init_shell(&sh);
	sh.lastStatus = child_status(SENTINEL_EXIT, 0);
	int before = sh.lastStatus;
	make_tmpdir();
	EXPECT_INT(chdir(tmpdir), 0);
	EXPECT_TRUE(getcwd(want, sizeof(want)) != NULL);
	int saved = capture_start(STDERR_FILENO, in_tmp("err"));

	EXPECT_INT(handle(&sh, "cd no_such_dir"), SIMPLESH_CONTINUE);

	capture_stop(STDERR_FILENO, saved);
	read_file(in_tmp("err"), err, sizeof(err));
	EXPECT_TRUE(strncmp(err, "cd: ", 4) == 0);
	EXPECT_TRUE(getcwd(cwd, sizeof(cwd)) != NULL);
	EXPECT_STR(cwd, want);
	EXPECT_INT(sh.lastStatus, before);
	remove_tmpdir();
}

/* cd always runs in the foreground, so "cd dir &" still moves the shell */
static void test_handler_cd_background_ignored(void){
	Shell sh;
	char cwd[PATH_MAX];
	char want[PATH_MAX];
	char text[FILE_TEXT_MAX];
	init_shell(&sh);
	make_tmpdir();
	EXPECT_INT(mkdir(in_tmp("sub"), 0755), 0);
	EXPECT_INT(chdir(tmpdir), 0);
	int saved = capture_start(STDOUT_FILENO, in_tmp("stdout"));

	EXPECT_INT(handle(&sh, "cd sub &"), SIMPLESH_CONTINUE);

	capture_stop(STDOUT_FILENO, saved);
	read_file(in_tmp("stdout"), text, sizeof(text));
	EXPECT_STR(text, "");
	EXPECT_TRUE(getcwd(cwd, sizeof(cwd)) != NULL);
	EXPECT_TRUE(realpath(in_tmp("sub"), want) != NULL);
	EXPECT_STR(cwd, want);
	remove_tmpdir();
}

/* status reports the last foreground status and doesn't replace it */
static void test_handler_status(void){
	Shell sh;
	char text[FILE_TEXT_MAX];
	init_shell(&sh);
	make_tmpdir();
	EXPECT_INT(chdir(tmpdir), 0);

	EXPECT_INT(handle(&sh, "status > out"), SIMPLESH_CONTINUE);
	read_file(in_tmp("out"), text, sizeof(text));
	EXPECT_STR(text, "0\n");

	EXPECT_INT(handle(&sh, "false"), SIMPLESH_CONTINUE);
	int afterFalse = sh.lastStatus;
	EXPECT_INT(handle(&sh, "status > out"), SIMPLESH_CONTINUE);
	read_file(in_tmp("out"), text, sizeof(text));
	EXPECT_STR(text, "1\n");
	EXPECT_INT(sh.lastStatus, afterFalse);

	/* a second status still sees false, not the first status */
	EXPECT_INT(handle(&sh, "status > out"), SIMPLESH_CONTINUE);
	read_file(in_tmp("out"), text, sizeof(text));
	EXPECT_STR(text, "1\n");
	remove_tmpdir();
}

/* status runs in the foreground even with '&' */
static void test_handler_status_background_ignored(void){
	Shell sh;
	char text[FILE_TEXT_MAX];
	init_shell(&sh);
	make_tmpdir();
	EXPECT_INT(chdir(tmpdir), 0);
	int saved = capture_start(STDOUT_FILENO, in_tmp("stdout"));

	EXPECT_INT(handle(&sh, "status > out &"), SIMPLESH_CONTINUE);

	capture_stop(STDOUT_FILENO, saved);
	read_file(in_tmp("stdout"), text, sizeof(text));
	EXPECT_STR(text, "");
	read_file(in_tmp("out"), text, sizeof(text));
	EXPECT_STR(text, "0\n");
	EXPECT_INT(waitpid(-1, NULL, WNOHANG), -1);
	remove_tmpdir();
}

/* a foreground command killed by a signal is reported right away, and
 * status reports it after */
static void test_handler_foreground_signal(void){
	Shell sh;
	char text[FILE_TEXT_MAX];
	init_shell(&sh);
	make_tmpdir();
	EXPECT_INT(chdir(tmpdir), 0);
	write_file(in_tmp("selfkill"), "#!/bin/sh\nkill -TERM $$\n");
	EXPECT_INT(chmod(in_tmp("selfkill"), 0755), 0);
	int saved = capture_start(STDOUT_FILENO, in_tmp("stdout"));

	EXPECT_INT(handle(&sh, "./selfkill"), SIMPLESH_CONTINUE);

	capture_stop(STDOUT_FILENO, saved);
	read_file(in_tmp("stdout"), text, sizeof(text));
	EXPECT_STR(text, "terminated by signal 15\n");
	EXPECT_TRUE(WIFSIGNALED(sh.lastStatus) && WTERMSIG(sh.lastStatus) == SIGTERM);

	EXPECT_INT(handle(&sh, "status > out"), SIMPLESH_CONTINUE);
	read_file(in_tmp("out"), text, sizeof(text));
	EXPECT_STR(text, "terminated by signal 15\n");
	remove_tmpdir();
}

static void test_handler_background(void){
	Shell sh;
	char text[FILE_TEXT_MAX];
	char want[64];
	int pid = 0;
	init_shell(&sh);
	sh.lastStatus = child_status(SENTINEL_EXIT, 0);
	int before = sh.lastStatus;
	make_tmpdir();
	int saved = capture_start(STDOUT_FILENO, in_tmp("stdout"));

	/* returns right away: the 2 second timeout is shorter than the sleep */
	EXPECT_INT(handle(&sh, "sleep 5 &"), SIMPLESH_CONTINUE);

	capture_stop(STDOUT_FILENO, saved);
	read_file(in_tmp("stdout"), text, sizeof(text));
	EXPECT_INT(sscanf(text, "background pid is %d", &pid), 1);
	snprintf(want, sizeof(want), "background pid is %d\n", pid);
	EXPECT_STR(text, want);
	EXPECT_INT(sh.lastStatus, before);

	/* that pid really is our running child */
	EXPECT_INT(waitpid((pid_t)pid, NULL, WNOHANG), 0);
	if (pid > 0){
		kill((pid_t)pid, SIGTERM);
		EXPECT_INT(waitpid((pid_t)pid, NULL, 0), pid);
	}
	remove_tmpdir();
}

/* a finished background job is reported by reapBackground, not the handler */
static void test_handler_background_then_reap(void){
	Shell sh;
	char text[FILE_TEXT_MAX];
	char want[128];
	int pid = 0;
	init_shell(&sh);
	make_tmpdir();
	int saved = capture_start(STDOUT_FILENO, in_tmp("stdout"));

	EXPECT_INT(handle(&sh, "true &"), SIMPLESH_CONTINUE);

	capture_stop(STDOUT_FILENO, saved);
	read_file(in_tmp("stdout"), text, sizeof(text));
	EXPECT_INT(sscanf(text, "background pid is %d", &pid), 1);
	wait_until_zombie((pid_t)pid);

	EXPECT_INT(reap_into(text, sizeof(text)), 1);
	snprintf(want, sizeof(want), "background pid %d is done: exit value 0\n",
			pid);
	EXPECT_STR(text, want);
	EXPECT_TRUE(exited_with(sh.lastStatus, 0));
	remove_tmpdir();
}

static const struct test tests[] = {
	TEST(test_get_line_splits_at_newline),
	TEST(test_get_line_leaves_rest_unread),
	TEST(test_get_line_eof),
	TEST(test_get_line_blank_line),
	TEST(test_get_line_last_line_without_newline),
	TEST(test_get_line_capacity_cut),
	TEST(test_get_line_capacity_two),
	TEST(test_get_line_2048_chars),
	TEST(test_get_line_bad_args),
	TEST(test_get_line_bad_fd),

	TEST(test_dyn_get_line_allocates),
	TEST(test_dyn_get_line_zero_capacity),
	TEST(test_dyn_get_line_splits_at_newline),
	TEST(test_dyn_get_line_eof),
	TEST(test_dyn_get_line_last_line_without_newline),
	TEST(test_dyn_get_line_exact_fit),
	TEST(test_dyn_get_line_grows),
	TEST(test_dyn_get_line_grows_caller_buffer),
	TEST(test_dyn_get_line_bad_args),

	TEST(test_blank_no_words),
	TEST(test_comment_lines),
	TEST(test_not_comment),

	TEST(test_build_null_args),
	TEST(test_build_args),
	TEST(test_build_points_into_words),
	TEST(test_build_input),
	TEST(test_build_output),
	TEST(test_build_input_then_output),
	TEST(test_build_output_then_input),
	TEST(test_build_background),
	TEST(test_build_everything),
	TEST(test_build_ampersand_not_last),
	TEST(test_build_ampersand_alone),
	TEST(test_build_no_words),
	TEST(test_build_resets_command),
	TEST(test_build_missing_input_file),
	TEST(test_build_missing_output_file),
	TEST(test_build_missing_file_before_ampersand),
	TEST(test_build_512_words),
	TEST(test_build_512_words_with_redirects),
	TEST(test_build_too_many_words),

	TEST(test_builtins),
	TEST(test_not_builtins),
	TEST(test_own_programs),
	TEST(test_not_own_programs),

	TEST(test_describe_exit_values),
	TEST(test_describe_signals),
	TEST(test_describe_bad_args),
	TEST(test_describe_too_small),

	TEST(test_dir_of_paths),
	TEST(test_dir_of_bad_args),
	TEST(test_dir_of_too_small),

	TEST(test_find_program_dir),
	TEST(test_find_program_dir_ignores_argv0),
	TEST(test_find_program_dir_bad_out),

	TEST(test_init_null),
	TEST(test_init_fills_shell),
	TEST(test_init_no_cwd),

	TEST(test_setup_signals_ignores_sigint),
	TEST(test_setup_signals_inherited),
	TEST(test_setup_signals_only_sigint),

	TEST(test_launch_bad_args),
	TEST(test_launch_foreground_output),
	TEST(test_launch_output_truncates),
	TEST(test_launch_input_and_output),
	TEST(test_launch_flushes_first),
	TEST(test_launch_exit_value),
	TEST(test_launch_unknown_command),
	TEST(test_launch_bad_input_file),
	TEST(test_launch_bad_output_file),
	TEST(test_launch_background_stdin_dev_null),
	TEST(test_launch_background_with_input),
	TEST(test_launch_does_not_wait),
	TEST(test_launch_background_ignores_sigint),
	TEST(test_launch_foreground_gets_sigint_back),
	TEST(test_launch_builtin_from_program_dir),
	TEST(test_launch_builtin_missing),

	TEST(test_run_builtin_bad_args),
	TEST(test_run_builtin_cd_moves_shell),
	TEST(test_run_builtin_status),
	TEST(test_run_builtin_status_redirect),
	TEST(test_run_builtin_bad_redirect),
	TEST(test_run_builtin_restores_fds),
	TEST(test_run_builtin_exit),
	TEST(test_run_builtin_keeps_status),
	TEST(test_run_builtin_background_ignored),

	TEST(test_wait_exit_value),
	TEST(test_wait_signal),
	TEST(test_wait_only_that_pid),
	TEST(test_wait_retries_after_signal),
	TEST(test_wait_bad_args),

	TEST(test_reap_nothing),
	TEST(test_reap_exit_value),
	TEST(test_reap_nonzero_exit),
	TEST(test_reap_signal),
	TEST(test_reap_running),
	TEST(test_reap_several),
	TEST(test_reap_null_stream),

	TEST(test_report_null),
	TEST(test_report_just_killed),
	TEST(test_report_still_running),
	TEST(test_report_no_jobs_no_wait),
	TEST(test_handler_counts_background),

	TEST(test_handler_null_args),
	TEST(test_handler_blank_and_comment),
	TEST(test_handler_no_command),
	TEST(test_handler_foreground_updates_status),
	TEST(test_handler_foreground_with_redirects),
	TEST(test_handler_ls_updates_status),
	TEST(test_handler_unknown_command),
	TEST(test_handler_bad_input_file),
	TEST(test_handler_missing_file_name),
	TEST(test_handler_exit),
	TEST(test_handler_exit_ignores_extras),
	TEST(test_handler_cd_absolute),
	TEST(test_handler_cd_relative),
	TEST(test_handler_cd_home),
	TEST(test_handler_cd_bad_dir),
	TEST(test_handler_cd_background_ignored),
	TEST(test_handler_status),
	TEST(test_handler_status_background_ignored),
	TEST(test_handler_foreground_signal),
	TEST(test_handler_background),
	TEST(test_handler_background_then_reap),
};

int main(void){
	return RUN_TESTS(tests);
}
