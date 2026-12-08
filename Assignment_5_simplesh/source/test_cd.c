/**
 * author: Emilio Scott <escott15@calpoly.edu>
 * date: 2026-12-07
 * file: test_cd.c
 *
 * tests for cd_target, cd_change, and cd_builtin
 *
 * build + run:
 *   make build/test_cd.out && ./build/test_cd.out
 *   (or "make test" from the assignment directory to run every test)
 *
 * what is tested, from the assignment and cd.h:
 *   - "cd" and "cd ~" go to $HOME, "cd ~/sub" goes to $HOME/sub
 *   - "~user" is not expanded, and other paths are passed on unchanged
 *   - more than one argument prints "cd: too many arguments" and fails
 *   - HOME unset or empty prints "cd: HOME not set" when it is needed
 *   - a path that doesn't fit in out, or a NULL argument, fails
 *   - cd_change moves the working directory, and on failure prints
 *     "cd: <path>: <reason>" and leaves the working directory alone
 *   - cd_builtin (what the shell calls for "cd") moves the calling process
 *     itself, which is why cd is a function in the shell and not a program
 *
 * each test runs in its own child process (see test_harness.h), so changing
 * the working directory or HOME doesn't leak into the next test.
 */
#define _XOPEN_SOURCE 700

#include "test_harness.h"

#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <dirent.h>
#include <sys/stat.h>

#include "cd.h"

#ifndef PATH_MAX
#define PATH_MAX 4096
#endif

#define DIR_LEN 64		/* fits "/tmp/test_cd.XXXXXX" */
#define PATH_LEN 512
#define TEXT_LEN 512

extern char **environ;

/* temp directory for one test, made by make_dir and removed by remove_dir */
static char dir[DIR_LEN];

static void make_dir(void){
	strcpy(dir, "/tmp/test_cd.XXXXXX");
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

/* the real path of the current working directory, "" if it can't */
static const char *cwd(char *buf, size_t size){
	if (getcwd(buf, size) == NULL){
		buf[0] = '\0';
	}
	return buf;
}

/* the real path of path (symlinks in /tmp resolved), "" if it can't */
static const char *real(const char *path, char *buf){
	if (realpath(path, buf) == NULL){
		buf[0] = '\0';
	}
	return buf;
}

/* shorthand: cd_target on a command line, with stderr written to err_path */
static i32 target(int argc, char *argv[], char *out, size_t size,
		const char *err_path){
	int saved = capture(STDERR_FILENO, err_path);
	i32 result = cd_target(argc, argv, out, size);
	restore(STDERR_FILENO, saved);
	return result;
}

/* shorthand: cd_change with stderr written to err_path */
static i32 change(const char *path, const char *err_path){
	int saved = capture(STDERR_FILENO, err_path);
	i32 result = cd_change(path);
	restore(STDERR_FILENO, saved);
	return result;
}

/* ---------- cd_target: bad arguments ---------- */

static void test_target_null_argv(void){
	char out[PATH_LEN];
	EXPECT_INT(cd_target(1, NULL, out, sizeof(out)), -1);
}

static void test_target_null_out(void){
	char *argv[] = { "cd", "/tmp", NULL };
	EXPECT_INT(cd_target(2, argv, NULL, PATH_LEN), -1);
}

static void test_target_zero_size(void){
	char out[PATH_LEN];
	char *argv[] = { "cd", "/tmp", NULL };
	EXPECT_INT(cd_target(2, argv, out, 0), -1);
}

/* ---------- cd_target: going home ---------- */

/* "cd" on its own goes to HOME, like the real cd */
static void test_target_no_argument(void){
	char out[PATH_LEN];
	char *argv[] = { "cd", NULL };

	setenv("HOME", "/home/someone", 1);
	EXPECT_INT(cd_target(1, argv, out, sizeof(out)), 0);
	EXPECT_STR(out, "/home/someone");
}

/* the assignment: "cd ~" goes to the directory in HOME */
static void test_target_tilde(void){
	char out[PATH_LEN];
	char *argv[] = { "cd", "~", NULL };

	setenv("HOME", "/home/someone", 1);
	EXPECT_INT(cd_target(2, argv, out, sizeof(out)), 0);
	EXPECT_STR(out, "/home/someone");
}

static void test_target_tilde_subdir(void){
	char out[PATH_LEN];
	char *argv[] = { "cd", "~/CSC2050", NULL };

	setenv("HOME", "/home/someone", 1);
	EXPECT_INT(cd_target(2, argv, out, sizeof(out)), 0);
	EXPECT_STR(out, "/home/someone/CSC2050");
}

static void test_target_tilde_slash(void){
	char out[PATH_LEN];
	char *argv[] = { "cd", "~/", NULL };

	setenv("HOME", "/home/someone", 1);
	EXPECT_INT(cd_target(2, argv, out, sizeof(out)), 0);
	EXPECT_STR(out, "/home/someone/");
}

static void test_target_tilde_deep(void){
	char out[PATH_LEN];
	char *argv[] = { "cd", "~/a/b/c", NULL };

	setenv("HOME", "/h", 1);
	EXPECT_INT(cd_target(2, argv, out, sizeof(out)), 0);
	EXPECT_STR(out, "/h/a/b/c");
}

/* "~user" means another user's home in bash; simplesh leaves it as is */
static void test_target_tilde_user(void){
	char out[PATH_LEN];
	char *argv[] = { "cd", "~root", NULL };

	setenv("HOME", "/home/someone", 1);
	EXPECT_INT(cd_target(2, argv, out, sizeof(out)), 0);
	EXPECT_STR(out, "~root");
}

/* only a leading ~ is special */
static void test_target_tilde_not_first(void){
	char out[PATH_LEN];
	char *argv[] = { "cd", "dir/~", NULL };

	setenv("HOME", "/home/someone", 1);
	EXPECT_INT(cd_target(2, argv, out, sizeof(out)), 0);
	EXPECT_STR(out, "dir/~");
}

/* a relative HOME is used as given */
static void test_target_relative_home(void){
	char out[PATH_LEN];
	char *argv[] = { "cd", "~", NULL };

	setenv("HOME", "somewhere", 1);
	EXPECT_INT(cd_target(2, argv, out, sizeof(out)), 0);
	EXPECT_STR(out, "somewhere");
}

/* ---------- cd_target: other paths ---------- */

static void test_target_absolute(void){
	char out[PATH_LEN];
	char *argv[] = { "cd", "/usr/bin", NULL };

	EXPECT_INT(cd_target(2, argv, out, sizeof(out)), 0);
	EXPECT_STR(out, "/usr/bin");
}

/* the assignment's example: cd CSC2050 */
static void test_target_relative(void){
	char out[PATH_LEN];
	char *argv[] = { "cd", "CSC2050", NULL };

	EXPECT_INT(cd_target(2, argv, out, sizeof(out)), 0);
	EXPECT_STR(out, "CSC2050");
}

static void test_target_dot_dot(void){
	char out[PATH_LEN];
	char *argv[] = { "cd", "..", NULL };

	EXPECT_INT(cd_target(2, argv, out, sizeof(out)), 0);
	EXPECT_STR(out, "..");
}

static void test_target_dot(void){
	char out[PATH_LEN];
	char *argv[] = { "cd", ".", NULL };

	EXPECT_INT(cd_target(2, argv, out, sizeof(out)), 0);
	EXPECT_STR(out, ".");
}

/* HOME is only needed for ~, so a plain path works without it */
static void test_target_path_without_home(void){
	char out[PATH_LEN];
	char *argv[] = { "cd", "/tmp", NULL };

	unsetenv("HOME");
	EXPECT_INT(cd_target(2, argv, out, sizeof(out)), 0);
	EXPECT_STR(out, "/tmp");
}

/* ---------- cd_target: errors ---------- */

static void test_target_too_many(void){
	char out[PATH_LEN];
	char err[TEXT_LEN];
	char *argv[] = { "cd", "a", "b", NULL };

	make_dir();
	EXPECT_INT(target(3, argv, out, sizeof(out), in_dir("err")), -1);
	EXPECT_STR(read_file(in_dir("err"), err, sizeof(err)),
			"cd: too many arguments\n");
	remove_dir();
}

/* the extra arguments are an error even when the first one is ~ */
static void test_target_too_many_tilde(void){
	char out[PATH_LEN];
	char err[TEXT_LEN];
	char *argv[] = { "cd", "~", "x", "y", NULL };

	make_dir();
	setenv("HOME", "/home/someone", 1);
	EXPECT_INT(target(4, argv, out, sizeof(out), in_dir("err")), -1);
	EXPECT_STR(read_file(in_dir("err"), err, sizeof(err)),
			"cd: too many arguments\n");
	remove_dir();
}

static void test_target_home_unset(void){
	char out[PATH_LEN];
	char err[TEXT_LEN];
	char *argv[] = { "cd", "~", NULL };

	make_dir();
	unsetenv("HOME");
	EXPECT_INT(target(2, argv, out, sizeof(out), in_dir("err")), -1);
	EXPECT_STR(read_file(in_dir("err"), err, sizeof(err)),
			"cd: HOME not set\n");
	remove_dir();
}

static void test_target_home_unset_no_argument(void){
	char out[PATH_LEN];
	char err[TEXT_LEN];
	char *argv[] = { "cd", NULL };

	make_dir();
	unsetenv("HOME");
	EXPECT_INT(target(1, argv, out, sizeof(out), in_dir("err")), -1);
	EXPECT_STR(read_file(in_dir("err"), err, sizeof(err)),
			"cd: HOME not set\n");
	remove_dir();
}

static void test_target_home_empty(void){
	char out[PATH_LEN];
	char err[TEXT_LEN];
	char *argv[] = { "cd", "~/sub", NULL };

	make_dir();
	setenv("HOME", "", 1);
	EXPECT_INT(target(2, argv, out, sizeof(out), in_dir("err")), -1);
	EXPECT_STR(read_file(in_dir("err"), err, sizeof(err)),
			"cd: HOME not set\n");
	remove_dir();
}

/* "/usr/bin" needs 9 bytes with its '\0': 9 fits, 8 doesn't */
static void test_target_exact_fit(void){
	char out[9];
	char *argv[] = { "cd", "/usr/bin", NULL };

	EXPECT_INT(cd_target(2, argv, out, sizeof(out)), 0);
	EXPECT_STR(out, "/usr/bin");
}

static void test_target_too_small(void){
	char out[8];
	char err[TEXT_LEN];
	char *argv[] = { "cd", "/usr/bin", NULL };

	make_dir();
	EXPECT_INT(target(2, argv, out, sizeof(out), in_dir("err")), -1);
	/* cd.h: every failure message starts with "cd: " */
	EXPECT_INT(strncmp(read_file(in_dir("err"), err, sizeof(err)), "cd: ", 4), 0);
	remove_dir();
}

/* HOME + the rest of the path must fit too, not just the argument */
static void test_target_home_too_small(void){
	char out[16];
	char err[TEXT_LEN];
	char *argv[] = { "cd", "~/sub", NULL };

	make_dir();
	setenv("HOME", "/a/very/long/home/directory", 1);
	EXPECT_INT(target(2, argv, out, sizeof(out), in_dir("err")), -1);
	EXPECT_INT(strncmp(read_file(in_dir("err"), err, sizeof(err)), "cd: ", 4), 0);
	remove_dir();
}

/* ---------- cd_change ---------- */

static void test_change_null(void){
	EXPECT_INT(cd_change(NULL), -1);
}

static void test_change_absolute(void){
	char buf[PATH_MAX];
	char want[PATH_MAX];

	make_dir();
	EXPECT_INT(cd_change(dir), 0);
	EXPECT_STR(cwd(buf, sizeof(buf)), real(dir, want));
	remove_dir();
}

static void test_change_relative(void){
	char buf[PATH_MAX];
	char want[PATH_MAX];

	make_dir();
	EXPECT_INT(mkdir(in_dir("CSC2050"), 0755), 0);
	EXPECT_INT(chdir(dir), 0);
	EXPECT_INT(cd_change("CSC2050"), 0);
	EXPECT_STR(cwd(buf, sizeof(buf)), real(in_dir("CSC2050"), want));
	remove_dir();
}

static void test_change_dot_dot(void){
	char buf[PATH_MAX];
	char want[PATH_MAX];

	make_dir();
	EXPECT_INT(mkdir(in_dir("sub"), 0755), 0);
	EXPECT_INT(chdir(in_dir("sub")), 0);
	EXPECT_INT(cd_change(".."), 0);
	EXPECT_STR(cwd(buf, sizeof(buf)), real(dir, want));
	remove_dir();
}

/* the exact message the real shell prints for a missing directory */
static void test_change_missing(void){
	char buf[PATH_MAX];
	char before[PATH_MAX];
	char err[TEXT_LEN];
	char want[TEXT_LEN];

	make_dir();
	EXPECT_INT(chdir(dir), 0);
	cwd(before, sizeof(before));
	EXPECT_INT(change(in_dir("nope"), in_dir("err")), -1);
	snprintf(want, sizeof(want), "cd: %s: No such file or directory\n",
			in_dir("nope"));
	EXPECT_STR(read_file(in_dir("err"), err, sizeof(err)), want);
	EXPECT_STR(cwd(buf, sizeof(buf)), before);
	remove_dir();
}

/* the path is printed exactly as the user typed it */
static void test_change_missing_relative(void){
	char err[TEXT_LEN];

	make_dir();
	EXPECT_INT(chdir(dir), 0);
	EXPECT_INT(change("CSC2050", "err"), -1);
	EXPECT_STR(read_file("err", err, sizeof(err)),
			"cd: CSC2050: No such file or directory\n");
	remove_dir();
}

static void test_change_not_directory(void){
	char buf[PATH_MAX];
	char before[PATH_MAX];
	char err[TEXT_LEN];

	make_dir();
	EXPECT_INT(chdir(dir), 0);
	write_file("junk", "not a directory\n");
	cwd(before, sizeof(before));
	EXPECT_INT(change("junk", "err"), -1);
	EXPECT_STR(read_file("err", err, sizeof(err)),
			"cd: junk: Not a directory\n");
	EXPECT_STR(cwd(buf, sizeof(buf)), before);
	remove_dir();
}

static void test_change_empty_path(void){
	char buf[PATH_MAX];
	char before[PATH_MAX];

	make_dir();
	EXPECT_INT(chdir(dir), 0);
	cwd(before, sizeof(before));
	EXPECT_INT(change("", in_dir("err")), -1);
	EXPECT_STR(cwd(buf, sizeof(buf)), before);
	remove_dir();
}

/* a directory without execute permission can't be entered */
static void test_change_no_permission(void){
	char err[TEXT_LEN];

	/* root can enter anything, so there is nothing to test */
	if (geteuid() == 0){
		return;
	}
	make_dir();
	EXPECT_INT(chdir(dir), 0);
	EXPECT_INT(mkdir("locked", 0755), 0);
	EXPECT_INT(chmod("locked", 0000), 0);
	EXPECT_INT(change("locked", "err"), -1);
	EXPECT_STR(read_file("err", err, sizeof(err)),
			"cd: locked: Permission denied\n");
	remove_dir();
}

/* cd_target, then cd_change: the same steps cd_builtin takes */
static void test_target_then_change_home(void){
	char out[PATH_LEN];
	char buf[PATH_MAX];
	char want[PATH_MAX];
	char *argv[] = { "cd", "~/CSC2050", NULL };

	make_dir();
	EXPECT_INT(mkdir(in_dir("CSC2050"), 0755), 0);
	setenv("HOME", dir, 1);
	EXPECT_INT(cd_target(2, argv, out, sizeof(out)), 0);
	EXPECT_INT(cd_change(out), 0);
	EXPECT_STR(cwd(buf, sizeof(buf)), real(in_dir("CSC2050"), want));
	remove_dir();
}

/* ---------- cd_builtin ---------- */

/* shorthand: cd_builtin with stderr written to err_path */
static i32 builtin(int argc, char *argv[], const char *err_path){
	int saved = capture(STDERR_FILENO, err_path);
	i32 result = cd_builtin(argc, argv);
	restore(STDERR_FILENO, saved);
	return result;
}

/* the point of making cd a function: the caller itself moves */
static void test_builtin_moves_caller(void){
	char buf[PATH_MAX];
	char want[PATH_MAX];
	char err[TEXT_LEN];
	char sub[PATH_MAX];
	char *argv[] = { "cd", sub, NULL };

	make_dir();
	EXPECT_INT(mkdir(in_dir("sub"), 0755), 0);
	snprintf(sub, sizeof(sub), "%s", in_dir("sub"));
	EXPECT_INT(builtin(2, argv, in_dir("err")), 0);
	EXPECT_STR(cwd(buf, sizeof(buf)), real(in_dir("sub"), want));
	EXPECT_STR(read_file(in_dir("err"), err, sizeof(err)), "");
	remove_dir();
}

static void test_builtin_relative(void){
	char buf[PATH_MAX];
	char want[PATH_MAX];
	char *argv[] = { "cd", "sub", NULL };
	char *back[] = { "cd", "..", NULL };

	make_dir();
	EXPECT_INT(mkdir(in_dir("sub"), 0755), 0);
	EXPECT_INT(chdir(dir), 0);
	EXPECT_INT(builtin(2, argv, "/dev/null"), 0);
	EXPECT_STR(cwd(buf, sizeof(buf)), real(in_dir("sub"), want));
	EXPECT_INT(builtin(2, back, "/dev/null"), 0);
	EXPECT_STR(cwd(buf, sizeof(buf)), real(dir, want));
	remove_dir();
}

/* the assignment's "cd ~" */
static void test_builtin_tilde(void){
	char buf[PATH_MAX];
	char want[PATH_MAX];
	char *argv[] = { "cd", "~", NULL };

	make_dir();
	setenv("HOME", dir, 1);
	EXPECT_INT(chdir("/"), 0);
	EXPECT_INT(builtin(2, argv, "/dev/null"), 0);
	EXPECT_STR(cwd(buf, sizeof(buf)), real(dir, want));
	remove_dir();
}

static void test_builtin_no_argument(void){
	char buf[PATH_MAX];
	char want[PATH_MAX];
	char *argv[] = { "cd", NULL };

	make_dir();
	setenv("HOME", dir, 1);
	EXPECT_INT(chdir("/"), 0);
	EXPECT_INT(builtin(1, argv, "/dev/null"), 0);
	EXPECT_STR(cwd(buf, sizeof(buf)), real(dir, want));
	remove_dir();
}

/* a failed cd prints why and leaves the caller where it was */
static void test_builtin_missing(void){
	char buf[PATH_MAX];
	char before[PATH_MAX];
	char err[TEXT_LEN];
	char *argv[] = { "cd", "nope", NULL };

	make_dir();
	EXPECT_INT(chdir(dir), 0);
	cwd(before, sizeof(before));
	EXPECT_INT(builtin(2, argv, in_dir("err")), -1);
	EXPECT_STR(read_file(in_dir("err"), err, sizeof(err)),
			"cd: nope: No such file or directory\n");
	EXPECT_STR(cwd(buf, sizeof(buf)), before);
	remove_dir();
}

static void test_builtin_file(void){
	char err[TEXT_LEN];
	char *argv[] = { "cd", "junk", NULL };

	make_dir();
	EXPECT_INT(chdir(dir), 0);
	write_file("junk", "not a directory\n");
	EXPECT_INT(builtin(2, argv, "err"), -1);
	EXPECT_STR(read_file("err", err, sizeof(err)), "cd: junk: Not a directory\n");
	remove_dir();
}

/* HOME pointing at a missing directory: nothing moves */
static void test_builtin_home_missing(void){
	char buf[PATH_MAX];
	char before[PATH_MAX];
	char *argv[] = { "cd", "~", NULL };

	make_dir();
	EXPECT_INT(chdir(dir), 0);
	cwd(before, sizeof(before));
	setenv("HOME", in_dir("gone"), 1);
	EXPECT_INT(builtin(2, argv, "/dev/null"), -1);
	EXPECT_STR(cwd(buf, sizeof(buf)), before);
	remove_dir();
}

static void test_builtin_home_unset(void){
	char err[TEXT_LEN];
	char *argv[] = { "cd", NULL };

	make_dir();
	unsetenv("HOME");
	EXPECT_INT(builtin(1, argv, in_dir("err")), -1);
	EXPECT_STR(read_file(in_dir("err"), err, sizeof(err)), "cd: HOME not set\n");
	remove_dir();
}

static void test_builtin_too_many(void){
	char buf[PATH_MAX];
	char before[PATH_MAX];
	char err[TEXT_LEN];
	char *argv[] = { "cd", "/tmp", "/usr", NULL };

	make_dir();
	EXPECT_INT(chdir(dir), 0);
	cwd(before, sizeof(before));
	EXPECT_INT(builtin(3, argv, in_dir("err")), -1);
	EXPECT_STR(read_file(in_dir("err"), err, sizeof(err)),
			"cd: too many arguments\n");
	EXPECT_STR(cwd(buf, sizeof(buf)), before);
	remove_dir();
}

static void test_builtin_null(void){
	EXPECT_INT(builtin(1, NULL, "/dev/null"), -1);
}

static const struct test tests[] = {
	/* cd_target */
	TEST(test_target_null_argv),
	TEST(test_target_null_out),
	TEST(test_target_zero_size),
	TEST(test_target_no_argument),
	TEST(test_target_tilde),
	TEST(test_target_tilde_subdir),
	TEST(test_target_tilde_slash),
	TEST(test_target_tilde_deep),
	TEST(test_target_tilde_user),
	TEST(test_target_tilde_not_first),
	TEST(test_target_relative_home),
	TEST(test_target_absolute),
	TEST(test_target_relative),
	TEST(test_target_dot_dot),
	TEST(test_target_dot),
	TEST(test_target_path_without_home),
	TEST(test_target_too_many),
	TEST(test_target_too_many_tilde),
	TEST(test_target_home_unset),
	TEST(test_target_home_unset_no_argument),
	TEST(test_target_home_empty),
	TEST(test_target_exact_fit),
	TEST(test_target_too_small),
	TEST(test_target_home_too_small),
	/* cd_change */
	TEST(test_change_null),
	TEST(test_change_absolute),
	TEST(test_change_relative),
	TEST(test_change_dot_dot),
	TEST(test_change_missing),
	TEST(test_change_missing_relative),
	TEST(test_change_not_directory),
	TEST(test_change_empty_path),
	TEST(test_change_no_permission),
	TEST(test_target_then_change_home),
	/* cd_builtin */
	TEST(test_builtin_moves_caller),
	TEST(test_builtin_relative),
	TEST(test_builtin_tilde),
	TEST(test_builtin_no_argument),
	TEST(test_builtin_missing),
	TEST(test_builtin_file),
	TEST(test_builtin_home_missing),
	TEST(test_builtin_home_unset),
	TEST(test_builtin_too_many),
	TEST(test_builtin_null),
};

int main(void){
	return RUN_TESTS(tests);
}
