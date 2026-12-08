/**
 * author: Emilio Scott <escott15@calpoly.edu>
 * date: 2026-12-07
 * file: test_exit.c
 *
 * tests for exit_builtin
 *
 * build + run:
 *   make build/test_exit.out && ./build/test_exit.out
 *   (or "make test" from the assignment directory to run every test)
 *
 * what is tested, from the assignment and exit.h:
 *   - the exit command "sets the exit status to 0": exit_builtin returns
 *     EXIT_SHELL_STATUS, which is 0
 *   - "when simplesh exits, the working directory should be the directory
 *     simplesh was launched from": exit_builtin changes back to it
 *   - a launch directory that is gone, or NULL, still returns 0 (the shell
 *     must still be able to exit), with a message for the missing one
 *   - it prints nothing on success
 *
 * the shell's loop stopping after "exit" is tested in test_simplesh.c and
 * test_shell.sh. each test runs in its own child process (see
 * test_harness.h), so changing the working directory doesn't leak.
 */
#define _XOPEN_SOURCE 700

#include "test_harness.h"

#include <fcntl.h>
#include <limits.h>
#include <stdlib.h>
#include <sys/stat.h>

#include "exit.h"

#define DIR_LEN 64		/* fits "/tmp/test_exit.XXXXXX" */
#define PATH_LEN 512
#define TEXT_LEN 256

/* temp directory for one test, made by make_dir and removed by remove_dir */
static char dir[DIR_LEN];

static void make_dir(void){
	strcpy(dir, "/tmp/test_exit.XXXXXX");
	if (mkdtemp(dir) == NULL){
		perror("mkdtemp");
		_exit(1);
	}
}

static void remove_dir(void){
	char path[PATH_LEN];
	snprintf(path, sizeof(path), "%s/err", dir);
	unlink(path);
	snprintf(path, sizeof(path), "%s/sub", dir);
	rmdir(path);
	rmdir(dir);
}

/* runs exit_builtin with stderr written to a file, which is read into err */
static i32 run_exit(const char *launchDir, char *err, size_t size){
	char path[PATH_LEN];
	snprintf(path, sizeof(path), "%s/err", dir);

	fflush(NULL);
	int saved = dup(STDERR_FILENO);
	int file = open(path, O_WRONLY | O_CREAT | O_TRUNC, 0644);
	if (saved < 0 || file < 0){
		perror("run_exit");
		_exit(1);
	}
	dup2(file, STDERR_FILENO);
	close(file);

	i32 result = exit_builtin(launchDir);

	fflush(NULL);
	dup2(saved, STDERR_FILENO);
	close(saved);

	err[0] = '\0';
	int fd = open(path, O_RDONLY);
	if (fd >= 0){
		ssize_t n = read(fd, err, size - 1);
		err[n > 0 ? n : 0] = '\0';
		close(fd);
	}
	return result;
}

/* ---------- the exit status ---------- */

static void test_exit_status_is_zero(void){
	EXPECT_INT(EXIT_SHELL_STATUS, 0);
}

static void test_returns_zero(void){
	char err[TEXT_LEN];
	char here[PATH_MAX];
	make_dir();
	EXPECT_TRUE(getcwd(here, sizeof(here)) != NULL);
	EXPECT_INT(run_exit(here, err, sizeof(err)), 0);
	EXPECT_STR(err, "");
	remove_dir();
}

/* ---------- back to the launch directory ---------- */

/* the assignment's example: cd ~, cd CSC2050, exit -> back where it started */
static void test_goes_back_to_launch_dir(void){
	char err[TEXT_LEN];
	char launch[PATH_MAX];
	char now[PATH_MAX];
	char sub[PATH_LEN];
	make_dir();
	EXPECT_INT(chdir(dir), 0);
	EXPECT_TRUE(getcwd(launch, sizeof(launch)) != NULL);

	snprintf(sub, sizeof(sub), "%s/sub", dir);
	EXPECT_INT(mkdir(sub, 0755), 0);
	EXPECT_INT(chdir(sub), 0);
	EXPECT_INT(chdir("/"), 0);

	EXPECT_INT(run_exit(launch, err, sizeof(err)), 0);
	EXPECT_STR(getcwd(now, sizeof(now)), launch);
	EXPECT_STR(err, "");
	remove_dir();
}

/* already in the launch directory: stays there */
static void test_already_there(void){
	char err[TEXT_LEN];
	char launch[PATH_MAX];
	char now[PATH_MAX];
	make_dir();
	EXPECT_INT(chdir(dir), 0);
	EXPECT_TRUE(getcwd(launch, sizeof(launch)) != NULL);

	EXPECT_INT(run_exit(launch, err, sizeof(err)), 0);
	EXPECT_STR(getcwd(now, sizeof(now)), launch);
	remove_dir();
}

/* ---------- the shell must always be able to exit ---------- */

/* the launch directory was deleted: a message, but still status 0 */
static void test_launch_dir_gone(void){
	char err[TEXT_LEN];
	char gone[PATH_LEN];
	char want[PATH_LEN + 64];
	char before[PATH_MAX];
	char now[PATH_MAX];
	make_dir();
	snprintf(gone, sizeof(gone), "%s/sub", dir);
	EXPECT_TRUE(getcwd(before, sizeof(before)) != NULL);

	EXPECT_INT(run_exit(gone, err, sizeof(err)), 0);
	snprintf(want, sizeof(want), "simplesh: %s: No such file or directory\n",
			gone);
	EXPECT_STR(err, want);
	/* nowhere to go back to: the working directory doesn't change */
	EXPECT_STR(getcwd(now, sizeof(now)), before);
	remove_dir();
}

static void test_null_launch_dir(void){
	char err[TEXT_LEN];
	char before[PATH_MAX];
	char now[PATH_MAX];
	make_dir();
	EXPECT_TRUE(getcwd(before, sizeof(before)) != NULL);

	EXPECT_INT(run_exit(NULL, err, sizeof(err)), 0);
	EXPECT_STR(err, "");
	EXPECT_STR(getcwd(now, sizeof(now)), before);
	remove_dir();
}

/* it's a function, not a program: the caller is still running afterwards */
static void test_caller_keeps_running(void){
	char err[TEXT_LEN];
	make_dir();
	EXPECT_INT(run_exit("/", err, sizeof(err)), 0);
	EXPECT_INT(run_exit("/", err, sizeof(err)), 0);
	remove_dir();
}

static const struct test tests[] = {
	TEST(test_exit_status_is_zero),
	TEST(test_returns_zero),
	TEST(test_goes_back_to_launch_dir),
	TEST(test_already_there),
	TEST(test_launch_dir_gone),
	TEST(test_null_launch_dir),
	TEST(test_caller_keeps_running),
};

int main(void){
	return RUN_TESTS(tests);
}
