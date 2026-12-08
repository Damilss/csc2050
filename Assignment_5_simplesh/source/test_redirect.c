/**
 * author: Emilio Scott <escott15@calpoly.edu>
 * date: 2026-12-07
 * file: test_redirect.c
 *
 * tests for redirect_input, redirect_output, redirect_apply, redirect_save,
 * and redirect_restore
 *
 * build + run:
 *   make build/test_redirect.out && ./build/test_redirect.out
 *   (or "make test" from the assignment directory to run every test)
 *
 * what is tested, from the assignment and redirect.h:
 *   - an input file is opened read only and becomes fd 0
 *   - an output file is opened write only, created if missing (mode 0644
 *     before the umask) and truncated if it already exists, and becomes fd 1
 *   - a file that can't be opened prints exactly
 *     "simplesh: cannot open <file> for input" (or "for output") to stderr
 *     and the function returns -1
 *   - a background command with no '<' reads from /dev/null
 *   - no file descriptor is left open besides the moved fd 0 / fd 1
 *   - redirect_save / redirect_restore (used around the built-ins cd, status,
 *     exit, which run in the shell itself) put fd 0 and fd 1 back exactly,
 *     send buffered stdout text to the redirect's file, and leak nothing
 *
 * every function here moves the caller's own fd 0, 1, or 2. each test runs in
 * its own child process (see test_harness.h), so that is safe, but a test
 * that moves fd 1 must put it back before any EXPECT, because the harness
 * prints failures to stdout.
 */
#define _XOPEN_SOURCE 700

#include "test_harness.h"

#include <errno.h>
#include <fcntl.h>
#include <dirent.h>
#include <sys/stat.h>

#include "redirect.h"

#define DIR_LEN 64		/* fits "/tmp/test_redirect.XXXXXX" */
#define PATH_LEN 512
#define TEXT_LEN 256
#define INPUT_TEXT "hello from the input file\n"
#define LONG_TEXT "this line is much longer than what replaces it\n"

/* temp directory for one test, made by make_dir and removed by remove_dir */
static char dir[DIR_LEN];

static void make_dir(void){
	strcpy(dir, "/tmp/test_redirect.XXXXXX");
	if (mkdtemp(dir) == NULL){
		perror("mkdtemp");
		_exit(1);
	}
}

/* removes every file in dir (one level of subdirectories too), then dir */
static void remove_dir(void){
	char path[PATH_LEN];
	struct dirent *entry;
	DIR *d = opendir(dir);

	if (d == NULL){
		return;
	}
	while ((entry = readdir(d)) != NULL){
		if (strcmp(entry->d_name, ".") == 0 || strcmp(entry->d_name, "..") == 0){
			continue;
		}
		snprintf(path, sizeof(path), "%s/%s", dir, entry->d_name);
		if (unlink(path) < 0){
			rmdir(path);
		}
	}
	closedir(d);
	rmdir(dir);
}

/* full path of name inside dir. each call gets its own buffer (4 at once) */
static const char *in_dir(const char *name){
	static char paths[4][PATH_LEN];
	static int next = 0;
	char *path = paths[next];

	next = (next + 1) % 4;
	snprintf(path, PATH_LEN, "%s/%s", dir, name);
	return path;
}

static void write_file(const char *path, const char *text){
	int fd = open(path, O_WRONLY | O_CREAT | O_TRUNC, 0644);
	if (fd < 0){
		perror(path);
		_exit(1);
	}
	if (write(fd, text, strlen(text)) != (ssize_t)strlen(text)){
		perror("write");
		_exit(1);
	}
	close(fd);
}

/* reads a whole (small) file into buf as a string. "" if it can't */
static const char *read_file(const char *path, char *buf, size_t size){
	ssize_t n;
	int fd = open(path, O_RDONLY);

	buf[0] = '\0';
	if (fd < 0){
		return buf;
	}
	n = read(fd, buf, size - 1);
	buf[n > 0 ? n : 0] = '\0';
	close(fd);
	return buf;
}

/* reads whatever is waiting on fd (up to size - 1 bytes) as a string */
static const char *read_fd(int fd, char *buf, size_t size){
	ssize_t n = read(fd, buf, size - 1);
	buf[n > 0 ? n : 0] = '\0';
	return buf;
}

/* the fd the next open() will get: used to see that nothing was leaked */
static int lowest_free_fd(void){
	int fd = open("/dev/null", O_RDONLY);
	if (fd >= 0){
		close(fd);
	}
	return fd;
}

/* points fd at a new file at path. return: a copy of the old fd, to undo */
static int capture(int fd, const char *path){
	int saved = dup(fd);
	int file = open(path, O_WRONLY | O_CREAT | O_TRUNC, 0644);

	if (saved < 0 || file < 0){
		perror("capture");
		_exit(1);
	}
	fflush(NULL);
	dup2(file, fd);
	close(file);
	return saved;
}

/* puts back the fd that capture() saved */
static void restore(int fd, int saved){
	fflush(NULL);
	dup2(saved, fd);
	close(saved);
}

/* true if fd and path are the same file */
static int same_file(int fd, const char *path){
	struct stat a, b;
	if (fstat(fd, &a) < 0 || stat(path, &b) < 0){
		return 0;
	}
	return a.st_dev == b.st_dev && a.st_ino == b.st_ino;
}

/* true if fd still is the file it was when *before was taken */
static int unchanged(int fd, const struct stat *before){
	struct stat now;
	if (fstat(fd, &now) < 0){
		return 0;
	}
	return now.st_dev == before->st_dev && now.st_ino == before->st_ino;
}

/* true if fd is the /dev/null device */
static int is_dev_null(int fd){
	struct stat a, b;
	if (fstat(fd, &a) < 0 || stat(REDIRECT_NULL_DEVICE, &b) < 0){
		return 0;
	}
	return S_ISCHR(a.st_mode) && a.st_rdev == b.st_rdev;
}

/* ---------- redirect_input: bad arguments ---------- */

static void test_input_null(void){
	struct stat before;
	int free_fd = lowest_free_fd();

	fstat(STDIN_FILENO, &before);
	EXPECT_INT(redirect_input(NULL), -1);
	EXPECT_TRUE(unchanged(STDIN_FILENO, &before));
	EXPECT_INT(lowest_free_fd(), free_fd);
}

/* the exact message from the assignment's example: wc < badfile */
static void test_input_missing_file(void){
	char err[TEXT_LEN];
	char want[TEXT_LEN];
	struct stat before;
	int saved, result, free_fd;

	make_dir();
	fstat(STDIN_FILENO, &before);
	saved = capture(STDERR_FILENO, in_dir("err"));
	free_fd = lowest_free_fd();
	result = redirect_input(in_dir("badfile"));
	EXPECT_INT(lowest_free_fd(), free_fd);
	restore(STDERR_FILENO, saved);

	snprintf(want, sizeof(want), "simplesh: cannot open %s for input\n",
			in_dir("badfile"));
	EXPECT_INT(result, -1);
	EXPECT_STR(read_file(in_dir("err"), err, sizeof(err)), want);
	EXPECT_TRUE(unchanged(STDIN_FILENO, &before));
	remove_dir();
}

/* the path is printed exactly as given, relative paths too */
static void test_input_missing_relative(void){
	char err[TEXT_LEN];
	int saved, result;

	make_dir();
	EXPECT_INT(chdir(dir), 0);
	saved = capture(STDERR_FILENO, "err");
	result = redirect_input("badfile");
	restore(STDERR_FILENO, saved);

	EXPECT_INT(result, -1);
	EXPECT_STR(read_file("err", err, sizeof(err)),
			"simplesh: cannot open badfile for input\n");
	remove_dir();
}

static void test_input_empty_path(void){
	char err[TEXT_LEN];
	int saved, result;

	make_dir();
	saved = capture(STDERR_FILENO, in_dir("err"));
	result = redirect_input("");
	restore(STDERR_FILENO, saved);

	EXPECT_INT(result, -1);
	EXPECT_STR(read_file(in_dir("err"), err, sizeof(err)),
			"simplesh: cannot open  for input\n");
	remove_dir();
}

/* a file the user can't read can't be opened for reading */
static void test_input_unreadable(void){
	char err[TEXT_LEN];
	char want[TEXT_LEN];
	int saved, result;

	/* root can read anything, so there is nothing to test */
	if (geteuid() == 0){
		return;
	}
	make_dir();
	write_file(in_dir("secret"), INPUT_TEXT);
	chmod(in_dir("secret"), 0200);
	saved = capture(STDERR_FILENO, in_dir("err"));
	result = redirect_input(in_dir("secret"));
	restore(STDERR_FILENO, saved);

	snprintf(want, sizeof(want), "simplesh: cannot open %s for input\n",
			in_dir("secret"));
	EXPECT_INT(result, -1);
	EXPECT_STR(read_file(in_dir("err"), err, sizeof(err)), want);
	remove_dir();
}

/* ---------- redirect_input: success ---------- */

static void test_input_reads_file(void){
	char buf[TEXT_LEN];

	make_dir();
	write_file(in_dir("in"), INPUT_TEXT);
	EXPECT_INT(redirect_input(in_dir("in")), 0);
	EXPECT_TRUE(same_file(STDIN_FILENO, in_dir("in")));
	EXPECT_STR(read_fd(STDIN_FILENO, buf, sizeof(buf)), INPUT_TEXT);
	remove_dir();
}

/* stdio reads through fd 0 too, which is what an exec'd program would use */
static void test_input_through_stdio(void){
	char buf[TEXT_LEN];

	make_dir();
	write_file(in_dir("in"), "first\nsecond\n");
	EXPECT_INT(redirect_input(in_dir("in")), 0);
	EXPECT_TRUE(fgets(buf, sizeof(buf), stdin) != NULL);
	EXPECT_STR(buf, "first\n");
	EXPECT_TRUE(fgets(buf, sizeof(buf), stdin) != NULL);
	EXPECT_STR(buf, "second\n");
	EXPECT_TRUE(fgets(buf, sizeof(buf), stdin) == NULL);
	remove_dir();
}

static void test_input_empty_file(void){
	char buf[TEXT_LEN];

	make_dir();
	write_file(in_dir("empty"), "");
	EXPECT_INT(redirect_input(in_dir("empty")), 0);
	EXPECT_INT(read(STDIN_FILENO, buf, sizeof(buf)), 0);
	remove_dir();
}

/* the assignment: "opened for reading only" */
static void test_input_read_only(void){
	make_dir();
	write_file(in_dir("in"), INPUT_TEXT);
	EXPECT_INT(redirect_input(in_dir("in")), 0);
	EXPECT_INT(fcntl(STDIN_FILENO, F_GETFL) & O_ACCMODE, O_RDONLY);
	errno = 0;
	EXPECT_INT(write(STDIN_FILENO, "x", 1), -1);
	EXPECT_INT(errno, EBADF);
	remove_dir();
}

/* redirecting input must not touch fd 1 or fd 2 */
static void test_input_leaves_output(void){
	struct stat out_before, err_before;

	make_dir();
	write_file(in_dir("in"), INPUT_TEXT);
	fstat(STDOUT_FILENO, &out_before);
	fstat(STDERR_FILENO, &err_before);
	EXPECT_INT(redirect_input(in_dir("in")), 0);
	EXPECT_TRUE(unchanged(STDOUT_FILENO, &out_before));
	EXPECT_TRUE(unchanged(STDERR_FILENO, &err_before));
	remove_dir();
}

/* the fd open() gave back is closed after dup2: nothing leaks */
static void test_input_no_leak(void){
	int free_fd;

	make_dir();
	write_file(in_dir("in"), INPUT_TEXT);
	free_fd = lowest_free_fd();
	EXPECT_INT(redirect_input(in_dir("in")), 0);
	EXPECT_INT(lowest_free_fd(), free_fd);
	remove_dir();
}

/* with fd 0 already closed, open() lands right on it and is kept */
static void test_input_stdin_closed(void){
	char buf[TEXT_LEN];
	int free_fd;

	make_dir();
	write_file(in_dir("in"), INPUT_TEXT);
	free_fd = lowest_free_fd();
	close(STDIN_FILENO);
	EXPECT_INT(redirect_input(in_dir("in")), 0);
	EXPECT_TRUE(same_file(STDIN_FILENO, in_dir("in")));
	EXPECT_STR(read_fd(STDIN_FILENO, buf, sizeof(buf)), INPUT_TEXT);
	EXPECT_INT(lowest_free_fd(), free_fd);
	remove_dir();
}

/* a second redirect replaces the first */
static void test_input_twice(void){
	char buf[TEXT_LEN];
	int free_fd;

	make_dir();
	write_file(in_dir("a"), "aaa\n");
	write_file(in_dir("b"), "bbb\n");
	free_fd = lowest_free_fd();
	EXPECT_INT(redirect_input(in_dir("a")), 0);
	EXPECT_INT(redirect_input(in_dir("b")), 0);
	EXPECT_STR(read_fd(STDIN_FILENO, buf, sizeof(buf)), "bbb\n");
	EXPECT_INT(lowest_free_fd(), free_fd);
	remove_dir();
}

/* ---------- redirect_output: bad arguments ---------- */

static void test_output_null(void){
	struct stat before;
	int free_fd = lowest_free_fd();

	fstat(STDOUT_FILENO, &before);
	EXPECT_INT(redirect_output(NULL), -1);
	EXPECT_TRUE(unchanged(STDOUT_FILENO, &before));
	EXPECT_INT(lowest_free_fd(), free_fd);
}

/* a directory can't be opened for writing */
static void test_output_directory(void){
	char err[TEXT_LEN];
	char want[TEXT_LEN];
	struct stat before;
	int saved, result, free_fd;

	make_dir();
	EXPECT_INT(mkdir(in_dir("sub"), 0755), 0);
	fstat(STDOUT_FILENO, &before);
	saved = capture(STDERR_FILENO, in_dir("err"));
	free_fd = lowest_free_fd();
	result = redirect_output(in_dir("sub"));
	EXPECT_INT(lowest_free_fd(), free_fd);
	restore(STDERR_FILENO, saved);

	snprintf(want, sizeof(want), "simplesh: cannot open %s for output\n",
			in_dir("sub"));
	EXPECT_INT(result, -1);
	EXPECT_STR(read_file(in_dir("err"), err, sizeof(err)), want);
	EXPECT_TRUE(unchanged(STDOUT_FILENO, &before));
	remove_dir();
}

/* O_CREAT does not make missing parent directories */
static void test_output_missing_dir(void){
	char err[TEXT_LEN];
	struct stat before;
	int saved, result;

	make_dir();
	fstat(STDOUT_FILENO, &before);
	saved = capture(STDERR_FILENO, in_dir("err"));
	result = redirect_output("/nonexistent/dir/f");
	restore(STDERR_FILENO, saved);

	EXPECT_INT(result, -1);
	EXPECT_STR(read_file(in_dir("err"), err, sizeof(err)),
			"simplesh: cannot open /nonexistent/dir/f for output\n");
	EXPECT_TRUE(unchanged(STDOUT_FILENO, &before));
	remove_dir();
}

static void test_output_empty_path(void){
	char err[TEXT_LEN];
	int saved, result;

	make_dir();
	saved = capture(STDERR_FILENO, in_dir("err"));
	result = redirect_output("");
	restore(STDERR_FILENO, saved);

	EXPECT_INT(result, -1);
	EXPECT_STR(read_file(in_dir("err"), err, sizeof(err)),
			"simplesh: cannot open  for output\n");
	remove_dir();
}

/* an existing file without write permission can't be truncated */
static void test_output_read_only_file(void){
	char err[TEXT_LEN];
	char want[TEXT_LEN];
	char buf[TEXT_LEN];
	int saved, result;

	/* root can write anything, so there is nothing to test */
	if (geteuid() == 0){
		return;
	}
	make_dir();
	write_file(in_dir("locked"), LONG_TEXT);
	chmod(in_dir("locked"), 0444);
	saved = capture(STDERR_FILENO, in_dir("err"));
	result = redirect_output(in_dir("locked"));
	restore(STDERR_FILENO, saved);

	snprintf(want, sizeof(want), "simplesh: cannot open %s for output\n",
			in_dir("locked"));
	EXPECT_INT(result, -1);
	EXPECT_STR(read_file(in_dir("err"), err, sizeof(err)), want);
	/* and the failed open did not truncate it */
	EXPECT_STR(read_file(in_dir("locked"), buf, sizeof(buf)), LONG_TEXT);
	remove_dir();
}

/* ---------- redirect_output: success ---------- */

static void test_output_creates_file(void){
	char buf[TEXT_LEN];
	int saved, result, same;

	make_dir();
	saved = dup(STDOUT_FILENO);
	result = redirect_output(in_dir("out"));
	same = same_file(STDOUT_FILENO, in_dir("out"));
	printf("written through stdout\n");
	fflush(stdout);
	restore(STDOUT_FILENO, saved);

	EXPECT_INT(result, 0);
	EXPECT_TRUE(same);
	EXPECT_STR(read_file(in_dir("out"), buf, sizeof(buf)),
			"written through stdout\n");
	remove_dir();
}

/* the assignment: "truncated if it already exists" */
static void test_output_truncates(void){
	char buf[TEXT_LEN];
	int saved, result;

	make_dir();
	write_file(in_dir("out"), LONG_TEXT);
	saved = dup(STDOUT_FILENO);
	result = redirect_output(in_dir("out"));
	write(STDOUT_FILENO, "hi\n", 3);
	restore(STDOUT_FILENO, saved);

	EXPECT_INT(result, 0);
	EXPECT_STR(read_file(in_dir("out"), buf, sizeof(buf)), "hi\n");
	remove_dir();
}

/* nothing written: the old contents are still gone */
static void test_output_truncates_to_empty(void){
	struct stat st;
	int saved, result;

	make_dir();
	write_file(in_dir("out"), LONG_TEXT);
	saved = dup(STDOUT_FILENO);
	result = redirect_output(in_dir("out"));
	restore(STDOUT_FILENO, saved);

	EXPECT_INT(result, 0);
	EXPECT_INT(stat(in_dir("out"), &st), 0);
	EXPECT_INT(st.st_size, 0);
	remove_dir();
}

/* a new file gets rw-r--r--, minus whatever the umask takes away */
static void test_output_mode(void){
	struct stat st;
	int saved;

	make_dir();
	saved = dup(STDOUT_FILENO);

	umask(022);
	EXPECT_INT(redirect_output(in_dir("a")), 0);
	umask(0);
	EXPECT_INT(redirect_output(in_dir("b")), 0);
	umask(077);
	EXPECT_INT(redirect_output(in_dir("c")), 0);
	restore(STDOUT_FILENO, saved);

	EXPECT_INT(stat(in_dir("a"), &st), 0);
	EXPECT_INT(st.st_mode & 0777, 0644);
	EXPECT_INT(stat(in_dir("b"), &st), 0);
	EXPECT_INT(st.st_mode & 0777, 0644);
	EXPECT_INT(stat(in_dir("c"), &st), 0);
	EXPECT_INT(st.st_mode & 0777, 0600);
	EXPECT_TRUE(S_ISREG(st.st_mode));
	remove_dir();
}

/* truncating an existing file keeps its permissions */
static void test_output_keeps_existing_mode(void){
	struct stat st;
	int saved, result;

	make_dir();
	write_file(in_dir("out"), LONG_TEXT);
	chmod(in_dir("out"), 0600);
	saved = dup(STDOUT_FILENO);
	result = redirect_output(in_dir("out"));
	restore(STDOUT_FILENO, saved);

	EXPECT_INT(result, 0);
	EXPECT_INT(stat(in_dir("out"), &st), 0);
	EXPECT_INT(st.st_mode & 0777, 0600);
	remove_dir();
}

/* the assignment: "opened for write only" */
static void test_output_write_only(void){
	char c;
	int saved, result, mode, got, err;

	make_dir();
	write_file(in_dir("out"), LONG_TEXT);
	saved = dup(STDOUT_FILENO);
	result = redirect_output(in_dir("out"));
	mode = fcntl(STDOUT_FILENO, F_GETFL) & O_ACCMODE;
	errno = 0;
	got = read(STDOUT_FILENO, &c, 1);
	err = errno;
	restore(STDOUT_FILENO, saved);

	EXPECT_INT(result, 0);
	EXPECT_INT(mode, O_WRONLY);
	EXPECT_INT(got, -1);
	EXPECT_INT(err, EBADF);
	remove_dir();
}

/* redirecting output must not touch fd 0 or fd 2 */
static void test_output_leaves_input(void){
	struct stat in_before, err_before;
	int saved, result, in_same, err_same;

	make_dir();
	fstat(STDIN_FILENO, &in_before);
	fstat(STDERR_FILENO, &err_before);
	saved = dup(STDOUT_FILENO);
	result = redirect_output(in_dir("out"));
	in_same = unchanged(STDIN_FILENO, &in_before);
	err_same = unchanged(STDERR_FILENO, &err_before);
	restore(STDOUT_FILENO, saved);

	EXPECT_INT(result, 0);
	EXPECT_TRUE(in_same);
	EXPECT_TRUE(err_same);
	remove_dir();
}

static void test_output_no_leak(void){
	int saved, result, free_fd, after;

	make_dir();
	saved = dup(STDOUT_FILENO);
	free_fd = lowest_free_fd();
	result = redirect_output(in_dir("out"));
	after = lowest_free_fd();
	restore(STDOUT_FILENO, saved);

	EXPECT_INT(result, 0);
	EXPECT_INT(after, free_fd);
	remove_dir();
}

/* with fd 1 already closed, open() lands right on it and is kept */
static void test_output_stdout_closed(void){
	char buf[TEXT_LEN];
	int saved, result, free_fd, after;

	make_dir();
	saved = dup(STDOUT_FILENO);
	free_fd = lowest_free_fd();
	close(STDOUT_FILENO);
	result = redirect_output(in_dir("out"));
	write(STDOUT_FILENO, "hi\n", 3);
	after = lowest_free_fd();
	restore(STDOUT_FILENO, saved);

	EXPECT_INT(result, 0);
	EXPECT_INT(after, free_fd);
	EXPECT_STR(read_file(in_dir("out"), buf, sizeof(buf)), "hi\n");
	remove_dir();
}

/* ---------- redirect_apply ---------- */

/* no '<', no '>', no '&': every fd stays where it was */
static void test_apply_nothing(void){
	struct stat in_before, out_before;
	int free_fd = lowest_free_fd();

	fstat(STDIN_FILENO, &in_before);
	fstat(STDOUT_FILENO, &out_before);
	EXPECT_INT(redirect_apply(NULL, NULL, false), 0);
	EXPECT_TRUE(unchanged(STDIN_FILENO, &in_before));
	EXPECT_TRUE(unchanged(STDOUT_FILENO, &out_before));
	EXPECT_INT(lowest_free_fd(), free_fd);
}

static void test_apply_input_only(void){
	char buf[TEXT_LEN];
	struct stat out_before;
	int free_fd;

	make_dir();
	write_file(in_dir("in"), INPUT_TEXT);
	fstat(STDOUT_FILENO, &out_before);
	free_fd = lowest_free_fd();
	EXPECT_INT(redirect_apply(in_dir("in"), NULL, false), 0);
	EXPECT_TRUE(same_file(STDIN_FILENO, in_dir("in")));
	EXPECT_STR(read_fd(STDIN_FILENO, buf, sizeof(buf)), INPUT_TEXT);
	EXPECT_TRUE(unchanged(STDOUT_FILENO, &out_before));
	EXPECT_INT(lowest_free_fd(), free_fd);
	remove_dir();
}

static void test_apply_output_only(void){
	char buf[TEXT_LEN];
	struct stat in_before;
	int saved, result, in_same, free_fd, after;

	make_dir();
	fstat(STDIN_FILENO, &in_before);
	saved = dup(STDOUT_FILENO);
	free_fd = lowest_free_fd();
	result = redirect_apply(NULL, in_dir("out"), false);
	in_same = unchanged(STDIN_FILENO, &in_before);
	after = lowest_free_fd();
	write(STDOUT_FILENO, "out\n", 4);
	restore(STDOUT_FILENO, saved);

	EXPECT_INT(result, 0);
	EXPECT_TRUE(in_same);
	EXPECT_INT(after, free_fd);
	EXPECT_STR(read_file(in_dir("out"), buf, sizeof(buf)), "out\n");
	remove_dir();
}

/* like "wc < in > out": copy fd 0 to fd 1 the way the program would */
static void test_apply_both(void){
	char buf[TEXT_LEN];
	ssize_t n;
	int saved, result, free_fd, after;

	make_dir();
	write_file(in_dir("in"), INPUT_TEXT);
	write_file(in_dir("out"), LONG_TEXT LONG_TEXT);
	saved = dup(STDOUT_FILENO);
	free_fd = lowest_free_fd();
	result = redirect_apply(in_dir("in"), in_dir("out"), false);
	after = lowest_free_fd();
	while ((n = read(STDIN_FILENO, buf, sizeof(buf))) > 0){
		write(STDOUT_FILENO, buf, n);
	}
	restore(STDOUT_FILENO, saved);

	EXPECT_INT(result, 0);
	EXPECT_INT(after, free_fd);
	EXPECT_STR(read_file(in_dir("out"), buf, sizeof(buf)), INPUT_TEXT);
	remove_dir();
}

/* the assignment: background stdin is /dev/null unless '<' was given */
static void test_apply_background_dev_null(void){
	char buf[TEXT_LEN];
	struct stat out_before;
	int free_fd = lowest_free_fd();

	fstat(STDOUT_FILENO, &out_before);
	EXPECT_INT(redirect_apply(NULL, NULL, true), 0);
	EXPECT_TRUE(is_dev_null(STDIN_FILENO));
	/* end of file right away, instead of waiting on the terminal */
	EXPECT_INT(read(STDIN_FILENO, buf, sizeof(buf)), 0);
	EXPECT_TRUE(unchanged(STDOUT_FILENO, &out_before));
	EXPECT_INT(lowest_free_fd(), free_fd);
}

/* a pipe with its write end held open would block a read forever, so this
 * shows the read comes from /dev/null and not the old stdin */
static void test_apply_background_ignores_old_stdin(void){
	char buf[TEXT_LEN];
	int fds[2];

	EXPECT_INT(pipe(fds), 0);
	dup2(fds[0], STDIN_FILENO);
	close(fds[0]);
	EXPECT_INT(redirect_apply(NULL, NULL, true), 0);
	EXPECT_INT(read(STDIN_FILENO, buf, sizeof(buf)), 0);
	close(fds[1]);
}

static void test_apply_background_with_infile(void){
	char buf[TEXT_LEN];
	int free_fd;

	make_dir();
	write_file(in_dir("in"), INPUT_TEXT);
	free_fd = lowest_free_fd();
	EXPECT_INT(redirect_apply(in_dir("in"), NULL, true), 0);
	EXPECT_FALSE(is_dev_null(STDIN_FILENO));
	EXPECT_TRUE(same_file(STDIN_FILENO, in_dir("in")));
	EXPECT_STR(read_fd(STDIN_FILENO, buf, sizeof(buf)), INPUT_TEXT);
	EXPECT_INT(lowest_free_fd(), free_fd);
	remove_dir();
}

/* like "ls > out &": stdin is /dev/null and stdout is the file */
static void test_apply_background_with_outfile(void){
	char buf[TEXT_LEN];
	int saved, result, null_in, free_fd, after;

	make_dir();
	saved = dup(STDOUT_FILENO);
	free_fd = lowest_free_fd();
	result = redirect_apply(NULL, in_dir("out"), true);
	null_in = is_dev_null(STDIN_FILENO);
	after = lowest_free_fd();
	write(STDOUT_FILENO, "bg\n", 3);
	restore(STDOUT_FILENO, saved);

	EXPECT_INT(result, 0);
	EXPECT_TRUE(null_in);
	EXPECT_INT(after, free_fd);
	EXPECT_STR(read_file(in_dir("out"), buf, sizeof(buf)), "bg\n");
	remove_dir();
}

static void test_apply_background_both(void){
	char buf[TEXT_LEN];
	int saved, result, same_in, same_out;

	make_dir();
	write_file(in_dir("in"), INPUT_TEXT);
	saved = dup(STDOUT_FILENO);
	result = redirect_apply(in_dir("in"), in_dir("out"), true);
	same_in = same_file(STDIN_FILENO, in_dir("in"));
	same_out = same_file(STDOUT_FILENO, in_dir("out"));
	restore(STDOUT_FILENO, saved);

	EXPECT_INT(result, 0);
	EXPECT_TRUE(same_in);
	EXPECT_TRUE(same_out);
	EXPECT_STR(read_fd(STDIN_FILENO, buf, sizeof(buf)), INPUT_TEXT);
	remove_dir();
}

/* a bad '<' stops everything: the '>' file must not even be created */
static void test_apply_bad_input_stops(void){
	char err[TEXT_LEN];
	char want[TEXT_LEN];
	struct stat st, out_before;
	int saved, result;

	make_dir();
	fstat(STDOUT_FILENO, &out_before);
	saved = capture(STDERR_FILENO, in_dir("err"));
	result = redirect_apply(in_dir("badfile"), in_dir("out"), false);
	restore(STDERR_FILENO, saved);

	snprintf(want, sizeof(want), "simplesh: cannot open %s for input\n",
			in_dir("badfile"));
	EXPECT_INT(result, -1);
	EXPECT_STR(read_file(in_dir("err"), err, sizeof(err)), want);
	EXPECT_INT(stat(in_dir("out"), &st), -1);
	EXPECT_TRUE(unchanged(STDOUT_FILENO, &out_before));
	remove_dir();
}

/* same in the background: no fallback to /dev/null, no output file.
 * stdin starts as a pipe so it can't already be /dev/null */
static void test_apply_background_bad_input(void){
	char err[TEXT_LEN];
	char want[TEXT_LEN];
	struct stat st, in_before;
	int fds[2];
	int saved, result;

	make_dir();
	EXPECT_INT(pipe(fds), 0);
	dup2(fds[0], STDIN_FILENO);
	close(fds[0]);
	fstat(STDIN_FILENO, &in_before);
	saved = capture(STDERR_FILENO, in_dir("err"));
	result = redirect_apply(in_dir("badfile"), in_dir("out"), true);
	restore(STDERR_FILENO, saved);

	snprintf(want, sizeof(want), "simplesh: cannot open %s for input\n",
			in_dir("badfile"));
	EXPECT_INT(result, -1);
	EXPECT_STR(read_file(in_dir("err"), err, sizeof(err)), want);
	EXPECT_TRUE(unchanged(STDIN_FILENO, &in_before));
	EXPECT_FALSE(is_dev_null(STDIN_FILENO));
	EXPECT_INT(stat(in_dir("out"), &st), -1);
	close(fds[1]);
	remove_dir();
}

static void test_apply_bad_output(void){
	char err[TEXT_LEN];
	struct stat out_before;
	int saved, result;

	make_dir();
	write_file(in_dir("in"), INPUT_TEXT);
	fstat(STDOUT_FILENO, &out_before);
	saved = capture(STDERR_FILENO, in_dir("err"));
	result = redirect_apply(in_dir("in"), "/nonexistent/dir/f", false);
	restore(STDERR_FILENO, saved);

	EXPECT_INT(result, -1);
	EXPECT_STR(read_file(in_dir("err"), err, sizeof(err)),
			"simplesh: cannot open /nonexistent/dir/f for output\n");
	EXPECT_TRUE(unchanged(STDOUT_FILENO, &out_before));
	remove_dir();
}

/* exactly one message, even though both files are bad */
static void test_apply_both_bad_one_message(void){
	char err[TEXT_LEN];
	int saved, result;

	make_dir();
	EXPECT_INT(chdir(dir), 0);
	saved = capture(STDERR_FILENO, "err");
	result = redirect_apply("badfile", "/nonexistent/dir/f", false);
	restore(STDERR_FILENO, saved);

	EXPECT_INT(result, -1);
	EXPECT_STR(read_file("err", err, sizeof(err)),
			"simplesh: cannot open badfile for input\n");
	remove_dir();
}

/* ---------- redirect_save / redirect_restore ---------- */

static void test_save_null(void){
	EXPECT_INT(redirect_save(NULL), -1);
	EXPECT_INT(redirect_restore(NULL), -1);
}

/* the built-in case: save, redirect both, restore -> the same files again */
static void test_save_restore_puts_back(void){
	struct stat inBefore, outBefore;
	int saved[2];
	int ok_in, ok_out;
	make_dir();
	write_file(in_dir("in"), "from file\n");
	fstat(STDIN_FILENO, &inBefore);
	fstat(STDOUT_FILENO, &outBefore);
	int freeBefore = lowest_free_fd();

	EXPECT_INT(redirect_save(saved), 0);
	EXPECT_INT(redirect_apply(in_dir("in"), in_dir("out"), false), 0);
	EXPECT_INT(redirect_restore(saved), 0);

	ok_in = unchanged(STDIN_FILENO, &inBefore);
	ok_out = unchanged(STDOUT_FILENO, &outBefore);
	EXPECT_TRUE(ok_in);
	EXPECT_TRUE(ok_out);
	/* the two copies were closed */
	EXPECT_INT(lowest_free_fd(), freeBefore);
	remove_dir();
}

/* "status > out": printf'd text that is still buffered must reach the
 * file, and text printed after the restore must not */
static void test_restore_flushes_into_file(void){
	char text[TEXT_LEN];
	char terminal[TEXT_LEN];
	int saved[2];
	make_dir();
	int term = capture(STDOUT_FILENO, in_dir("terminal"));

	EXPECT_INT(redirect_save(saved), 0);
	EXPECT_INT(redirect_output(in_dir("out")), 0);
	printf("0\n");				/* buffered: stdout is a file here */
	EXPECT_INT(redirect_restore(saved), 0);
	printf("after\n");

	restore(STDOUT_FILENO, term);
	EXPECT_STR(read_file(in_dir("out"), text, sizeof(text)), "0\n");
	EXPECT_STR(read_file(in_dir("terminal"), terminal, sizeof(terminal)),
			"after\n");
	remove_dir();
}

/* text printed before the save stays with the old stdout */
static void test_save_flushes_old_stdout(void){
	char text[TEXT_LEN];
	char terminal[TEXT_LEN];
	int saved[2];
	make_dir();
	int term = capture(STDOUT_FILENO, in_dir("terminal"));

	printf("before\n");
	EXPECT_INT(redirect_save(saved), 0);
	EXPECT_INT(redirect_output(in_dir("out")), 0);
	EXPECT_INT(redirect_restore(saved), 0);

	restore(STDOUT_FILENO, term);
	EXPECT_STR(read_file(in_dir("terminal"), terminal, sizeof(terminal)),
			"before\n");
	EXPECT_STR(read_file(in_dir("out"), text, sizeof(text)), "");
	remove_dir();
}

/* a failed redirect in between: restore still puts everything back */
static void test_restore_after_failed_redirect(void){
	struct stat inBefore;
	int saved[2];
	int ok;
	make_dir();
	fstat(STDIN_FILENO, &inBefore);
	int err = capture(STDERR_FILENO, in_dir("err"));

	EXPECT_INT(redirect_save(saved), 0);
	EXPECT_INT(redirect_apply(in_dir("missing"), NULL, false), -1);
	EXPECT_INT(redirect_restore(saved), 0);

	restore(STDERR_FILENO, err);
	ok = unchanged(STDIN_FILENO, &inBefore);
	EXPECT_TRUE(ok);
	remove_dir();
}

static const struct test tests[] = {
	/* redirect_input: bad arguments */
	TEST(test_input_null),
	TEST(test_input_missing_file),
	TEST(test_input_missing_relative),
	TEST(test_input_empty_path),
	TEST(test_input_unreadable),
	/* redirect_input: success */
	TEST(test_input_reads_file),
	TEST(test_input_through_stdio),
	TEST(test_input_empty_file),
	TEST(test_input_read_only),
	TEST(test_input_leaves_output),
	TEST(test_input_no_leak),
	TEST(test_input_stdin_closed),
	TEST(test_input_twice),
	/* redirect_output: bad arguments */
	TEST(test_output_null),
	TEST(test_output_directory),
	TEST(test_output_missing_dir),
	TEST(test_output_empty_path),
	TEST(test_output_read_only_file),
	/* redirect_output: success */
	TEST(test_output_creates_file),
	TEST(test_output_truncates),
	TEST(test_output_truncates_to_empty),
	TEST(test_output_mode),
	TEST(test_output_keeps_existing_mode),
	TEST(test_output_write_only),
	TEST(test_output_leaves_input),
	TEST(test_output_no_leak),
	TEST(test_output_stdout_closed),
	/* redirect_apply */
	TEST(test_apply_nothing),
	TEST(test_apply_input_only),
	TEST(test_apply_output_only),
	TEST(test_apply_both),
	TEST(test_apply_background_dev_null),
	TEST(test_apply_background_ignores_old_stdin),
	TEST(test_apply_background_with_infile),
	TEST(test_apply_background_with_outfile),
	TEST(test_apply_background_both),
	TEST(test_apply_bad_input_stops),
	TEST(test_apply_background_bad_input),
	TEST(test_apply_bad_output),
	TEST(test_apply_both_bad_one_message),
	/* redirect_save / redirect_restore */
	TEST(test_save_null),
	TEST(test_save_restore_puts_back),
	TEST(test_restore_flushes_into_file),
	TEST(test_save_flushes_old_stdout),
	TEST(test_restore_after_failed_redirect),
};

int main(void){
	return RUN_TESTS(tests);
}
