/**
 * author: Emilio Scott <escott15@calpoly.edu>
 * date: 2026-12-07
 * file: test_status.c
 *
 * tests for status_format and status_builtin
 *
 * build + run:
 *   make build/test_status.out && ./build/test_status.out
 *   (or "make test" from the assignment directory to run every test)
 *
 * what is tested, from the assignment and status.h:
 *   - status_format prints "<exit value>" or "terminated by signal <n>",
 *     the same as the assignment's example output, for real wait statuses
 *     taken from children that exit or get killed
 *   - status_builtin (what the shell calls for "status") prints that message
 *     and a newline to the stream it is given, and flushes it
 *
 * each test runs in its own child process (see test_harness.h).
 */
#define _XOPEN_SOURCE 700

#include "test_harness.h"

#include <fcntl.h>
#include <dirent.h>

#include "status.h"

#define DIR_LEN 64		/* fits "/tmp/test_status.XXXXXX" */
#define PATH_LEN 512
#define TEXT_LEN 256

/* temp directory for one test, made by make_dir and removed by remove_dir */
static char dir[DIR_LEN];

static void make_dir(void){
	strcpy(dir, "/tmp/test_status.XXXXXX");
	if (mkdtemp(dir) == NULL){
		perror("mkdtemp");
		_exit(1);
	}
}

/* removes every file in dir, then dir */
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
		unlink(path);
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

/* the raw wait status of a child that exits with value */
static int exit_wstatus(int value){
	int wstatus = -1;
	pid_t pid = fork();

	if (pid == 0){
		_exit(value);
	}
	if (pid < 0 || waitpid(pid, &wstatus, 0) < 0){
		perror("exit_wstatus");
		_exit(1);
	}
	return wstatus;
}

/* the raw wait status of a child that is killed by sig */
static int signal_wstatus(int sig){
	int wstatus = -1;
	pid_t pid = fork();

	if (pid == 0){
		signal(sig, SIG_DFL);
		raise(sig);
		_exit(99);
	}
	if (pid < 0 || waitpid(pid, &wstatus, 0) < 0){
		perror("signal_wstatus");
		_exit(1);
	}
	return wstatus;
}

/* shorthand: the message status_format writes for wstatus */
static const char *format(int wstatus, char *buf, size_t size){
	if (status_format(wstatus, buf, size) < 0){
		strcpy(buf, "<failed>");
	}
	return buf;
}

/* ---------- status_format: bad arguments ---------- */

static void test_format_null(void){
	EXPECT_INT(status_format(0, NULL, STATUS_TEXT_MAX), -1);
}

static void test_format_zero_size(void){
	char buf[STATUS_TEXT_MAX];
	EXPECT_INT(status_format(0, buf, 0), -1);
}

/* "0" needs 2 bytes with its '\0' */
static void test_format_too_small(void){
	char buf[STATUS_TEXT_MAX];
	EXPECT_INT(status_format(exit_wstatus(0), buf, 1), -1);
}

static void test_format_exact_fit(void){
	char buf[STATUS_TEXT_MAX];
	EXPECT_INT(status_format(exit_wstatus(0), buf, 2), 0);
	EXPECT_STR(buf, "0");
}

/* "terminated by signal 15" is 23 characters: 24 bytes fit, 23 don't */
static void test_format_signal_exact_fit(void){
	char buf[STATUS_TEXT_MAX];
	int wstatus = signal_wstatus(SIGTERM);

	EXPECT_INT(status_format(wstatus, buf, 24), 0);
	EXPECT_STR(buf, "terminated by signal 15");
	EXPECT_INT(status_format(wstatus, buf, 23), -1);
}

/* ---------- status_format: exit values ---------- */

/* the assignment's example: status after ls prints 0 */
static void test_format_exit_zero(void){
	char buf[STATUS_TEXT_MAX];
	EXPECT_STR(format(exit_wstatus(0), buf, sizeof(buf)), "0");
}

/* the assignment's example: status after "test -f badfile" prints 1 */
static void test_format_exit_one(void){
	char buf[STATUS_TEXT_MAX];
	EXPECT_STR(format(exit_wstatus(1), buf, sizeof(buf)), "1");
}

static void test_format_exit_two(void){
	char buf[STATUS_TEXT_MAX];
	EXPECT_STR(format(exit_wstatus(2), buf, sizeof(buf)), "2");
}

static void test_format_exit_max(void){
	char buf[STATUS_TEXT_MAX];
	EXPECT_STR(format(exit_wstatus(255), buf, sizeof(buf)), "255");
}

/* there is no newline: status_builtin adds it */
static void test_format_no_newline(void){
	char buf[STATUS_TEXT_MAX];
	format(exit_wstatus(1), buf, sizeof(buf));
	EXPECT_NULL(strchr(buf, '\n'));
}

/* ---------- status_format: signals ---------- */

/* the assignment's example: CTRL-C on sleep, then status */
static void test_format_sigint(void){
	char buf[STATUS_TEXT_MAX];
	EXPECT_STR(format(signal_wstatus(SIGINT), buf, sizeof(buf)),
			"terminated by signal 2");
}

static void test_format_sigterm(void){
	char buf[STATUS_TEXT_MAX];
	EXPECT_STR(format(signal_wstatus(SIGTERM), buf, sizeof(buf)),
			"terminated by signal 15");
}

static void test_format_sigkill(void){
	char buf[STATUS_TEXT_MAX];
	EXPECT_STR(format(signal_wstatus(SIGKILL), buf, sizeof(buf)),
			"terminated by signal 9");
}

/* ---------- status_builtin ---------- */

/* runs status_builtin into a file in dir and reads back what it printed */
static i32 builtin(int wstatus, char *text, size_t size){
	FILE *out = fopen(in_dir("out"), "w");
	if (out == NULL){
		perror("fopen");
		_exit(1);
	}
	i32 result = status_builtin(wstatus, out);
	fclose(out);
	read_file(in_dir("out"), text, size);
	return result;
}

static void test_builtin_null_stream(void){
	EXPECT_INT(status_builtin(0, NULL), -1);
}

/* nothing has run yet: the shell's last status starts as 0 */
static void test_builtin_nothing_run(void){
	char text[TEXT_LEN];
	make_dir();
	EXPECT_INT(builtin(0, text, sizeof(text)), 0);
	EXPECT_STR(text, "0\n");
	remove_dir();
}

/* the assignment's "wc < badfile" then "status" */
static void test_builtin_exit_one(void){
	char text[TEXT_LEN];
	make_dir();
	EXPECT_INT(builtin(exit_wstatus(1), text, sizeof(text)), 0);
	EXPECT_STR(text, "1\n");
	remove_dir();
}

/* the assignment's CTRL-C on "sleep 5" then "status" */
static void test_builtin_sigint(void){
	char text[TEXT_LEN];
	make_dir();
	EXPECT_INT(builtin(signal_wstatus(SIGINT), text, sizeof(text)), 0);
	EXPECT_STR(text, "terminated by signal 2\n");
	remove_dir();
}

static void test_builtin_sigterm(void){
	char text[TEXT_LEN];
	make_dir();
	EXPECT_INT(builtin(signal_wstatus(SIGTERM), text, sizeof(text)), 0);
	EXPECT_STR(text, "terminated by signal 15\n");
	remove_dir();
}

/* asking twice prints the same thing: status doesn't change the status */
static void test_builtin_twice(void){
	char text[TEXT_LEN];
	int wstatus = exit_wstatus(3);
	make_dir();
	FILE *out = fopen(in_dir("out"), "w");
	EXPECT_TRUE(out != NULL);
	EXPECT_INT(status_builtin(wstatus, out), 0);
	EXPECT_INT(status_builtin(wstatus, out), 0);
	fclose(out);
	EXPECT_STR(read_file(in_dir("out"), text, sizeof(text)), "3\n3\n");
	remove_dir();
}

/* it flushes, so the text is in the file before the stream is closed (the
 * shell relies on this when "status > file" puts stdout back afterwards) */
static void test_builtin_flushes(void){
	char text[TEXT_LEN];
	make_dir();
	FILE *out = fopen(in_dir("out"), "w");
	EXPECT_TRUE(out != NULL);
	EXPECT_INT(status_builtin(exit_wstatus(7), out), 0);
	EXPECT_STR(read_file(in_dir("out"), text, sizeof(text)), "7\n");
	fclose(out);
	remove_dir();
}

/* a stream that can't be written to: -1 */
static void test_builtin_read_only_stream(void){
	make_dir();
	FILE *w = fopen(in_dir("out"), "w");
	fclose(w);
	FILE *r = fopen(in_dir("out"), "r");
	EXPECT_TRUE(r != NULL);
	EXPECT_INT(status_builtin(0, r), -1);
	fclose(r);
	remove_dir();
}

static const struct test tests[] = {
	/* status_format */
	TEST(test_format_null),
	TEST(test_format_zero_size),
	TEST(test_format_too_small),
	TEST(test_format_exact_fit),
	TEST(test_format_signal_exact_fit),
	TEST(test_format_exit_zero),
	TEST(test_format_exit_one),
	TEST(test_format_exit_two),
	TEST(test_format_exit_max),
	TEST(test_format_no_newline),
	TEST(test_format_sigint),
	TEST(test_format_sigterm),
	TEST(test_format_sigkill),
	/* status_builtin */
	TEST(test_builtin_null_stream),
	TEST(test_builtin_nothing_run),
	TEST(test_builtin_exit_one),
	TEST(test_builtin_sigint),
	TEST(test_builtin_sigterm),
	TEST(test_builtin_twice),
	TEST(test_builtin_flushes),
	TEST(test_builtin_read_only_stream),
};

int main(void){
	return RUN_TESTS(tests);
}
