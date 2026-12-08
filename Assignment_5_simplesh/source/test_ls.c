/**
 * author: Emilio Scott <escott15@calpoly.edu>
 * date: 2026-12-07
 * file: test_ls.c
 *
 * tests for ls_parseOptions, ls_formatMode, ls_formatTime, and ls_listPath,
 * plus a few runs of the built ls program next to the system's /bin/ls
 *
 * build + run:
 *   make build/test_ls.out && ./build/test_ls.out
 *   (or "make test" from the assignment directory to run every test)
 *
 * what is tested, from the assignment and ls.h:
 *   - options: -l, -a, -la, -al, "-l -a", "--", a lone "-" is a path, and a
 *     bad option prints exactly "ls: invalid option -- 'x'" and returns -1
 *   - the 10 character mode string for every file type and permission bit,
 *     with setuid / setgid / sticky in lower case (execute set) and upper
 *     case (execute not set)
 *   - the time column: "%b %e %H:%M" within the last six months, "%b %e  %Y"
 *     for older or future times, in the local time zone
 *   - listing: names sorted, hidden names only with -a, one per line or on
 *     one line with two spaces between, "path:" headers, a file lists just
 *     itself, and the long format has a "total N" line and one lined up line
 *     per entry (symbolic links also show " -> target")
 *   - errors: a missing path returns LS_EXIT_SERIOUS and prints
 *     "ls: cannot access '<path>': No such file or directory", an unreadable
 *     directory returns LS_EXIT_MINOR
 *   - the ls program prints the same names as "/bin/ls -1" when its output
 *     is a file (as in "ls > junk"), and exits 2 for a missing path
 *
 * the time tests set TZ so the expected text doesn't depend on where the
 * tests run. /bin/ls is run with LC_ALL=C so it sorts the way alphasort does
 * in a program that never calls setlocale.
 *
 * every test runs in its own child process (see test_harness.h), so tests
 * can chdir, change the environment, and move fd 2 freely.
 */
#define _XOPEN_SOURCE 700

#include "test_harness.h"

#include <errno.h>
#include <fcntl.h>
#include <dirent.h>
#include <pwd.h>
#include <grp.h>
#include <time.h>
#include <sys/stat.h>

#include "ls.h"

#define DIR_LEN 64			/* fits "/tmp/test_ls.XXXXXX" */
#define PATH_LEN 512
#define TEXT_LEN 8192		/* output of one listing */
#define LINE_LEN 512
#define MAX_LINES 32

#define NOW_TIME ((time_t)1796681040L)		/* Dec  7 22:04:00 2026 UTC */
#define OLD_TIME ((time_t)1579089600L)		/* Jan 15 12:00:00 2020 UTC */
#define MARCH_TIME ((time_t)1772703000L)	/* Mar  5 09:30:00 2026 UTC */
#define DAY_SECS 86400L

#define BANANA_TEXT "hello\n"		/* 6 bytes */
#define ZEBRA_SIZE 12345			/* a 5 digit size, to test the column */

/* temp directory for one test, made by make_dir and removed by remove_dir */
static char dir[DIR_LEN];

static void make_dir(void){
	strcpy(dir, "/tmp/test_ls.XXXXXX");
	if (mkdtemp(dir) == NULL){
		perror("mkdtemp");
		_exit(1);
	}
}

/* removes path and everything under it (the tests only nest a little) */
static void remove_tree(const char *path){
	struct stat st;
	char child[PATH_LEN];
	struct dirent *entry;
	DIR *d;

	if (lstat(path, &st) < 0){
		return;
	}
	if (! S_ISDIR(st.st_mode)){
		unlink(path);
		return;
	}
	chmod(path, 0700);
	d = opendir(path);
	if (d != NULL){
		while ((entry = readdir(d)) != NULL){
			if (strcmp(entry->d_name, ".") == 0 || strcmp(entry->d_name, "..") == 0){
				continue;
			}
			snprintf(child, sizeof(child), "%s/%s", path, entry->d_name);
			remove_tree(child);
		}
		closedir(d);
	}
	rmdir(path);
}

static void remove_dir(void){
	remove_tree(dir);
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

static void write_file(const char *path, const char *text, size_t len, mode_t mode){
	int fd = open(path, O_WRONLY | O_CREAT | O_TRUNC, 0600);
	if (fd < 0){
		perror(path);
		_exit(1);
	}
	if (len > 0 && write(fd, text, len) != (ssize_t)len){
		perror("write");
		_exit(1);
	}
	close(fd);
	/* chmod after, so the umask can't change the mode */
	chmod(path, mode);
}

static void make_subdir(const char *path, mode_t mode){
	if (mkdir(path, 0700) < 0){
		perror(path);
		_exit(1);
	}
	chmod(path, mode);
}

/*
 * the usual test tree:
 *	Zebra		12345 bytes, 0644
 *	apple		empty, 0600
 *	banana		"hello\n", 0644
 *	cherry/		0755, holds one file "pit"
 *	.hidden		empty, 0644
 * sorted the C way: Zebra apple banana cherry (upper case first)
 */
static void make_tree(void){
	static char zebra[ZEBRA_SIZE];

	make_dir();
	memset(zebra, 'z', sizeof(zebra));
	write_file(in_dir("Zebra"), zebra, sizeof(zebra), 0644);
	write_file(in_dir("apple"), "", 0, 0600);
	write_file(in_dir("banana"), BANANA_TEXT, strlen(BANANA_TEXT), 0644);
	make_subdir(in_dir("cherry"), 0755);
	write_file(in_dir("cherry/pit"), "", 0, 0644);
	write_file(in_dir(".hidden"), "", 0, 0644);
}

static LsOptions options(bool longFormat, bool showAll, bool onePerLine){
	LsOptions opts;
	opts.longFormat = longFormat;
	opts.showAll = showAll;
	opts.onePerLine = onePerLine;
	return opts;
}

/* reads everything written to stream as a string */
static const char *read_stream(FILE *stream, char *buf, size_t size){
	size_t n;

	fflush(stream);
	rewind(stream);
	n = fread(buf, 1, size - 1, stream);
	buf[n] = '\0';
	return buf;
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

/* points fd at a new temp file. return: a copy of the old fd, to undo */
static int capture(int fd, FILE **file){
	int saved;

	fflush(NULL);
	*file = tmpfile();
	saved = dup(fd);
	if (*file == NULL || saved < 0 || dup2(fileno(*file), fd) < 0){
		perror("capture");
		_exit(1);
	}
	return saved;
}

/* puts fd back and returns what was written to it while captured */
static const char *uncapture(int fd, int saved, FILE *file, char *buf, size_t size){
	fflush(NULL);
	dup2(saved, fd);
	close(saved);
	read_stream(file, buf, size);
	fclose(file);
	return buf;
}

/* runs ls_listPath with stdout text in out and stderr text in err */
static i32 list(const char *path, const LsOptions *opts, bool header,
		char *out, char *err){
	FILE *stream = tmpfile();
	FILE *errFile;
	int saved;
	i32 result;

	if (stream == NULL){
		perror("tmpfile");
		_exit(1);
	}
	saved = capture(STDERR_FILENO, &errFile);
	result = ls_listPath(path, opts, header, stream);
	uncapture(STDERR_FILENO, saved, errFile, err, TEXT_LEN);
	read_stream(stream, out, TEXT_LEN);
	fclose(stream);
	return result;
}

/* runs ls_parseOptions with its stderr text in err */
static i32 parse(int argc, char *argv[], LsOptions *opts, char *err){
	FILE *errFile;
	int saved = capture(STDERR_FILENO, &errFile);
	i32 result = ls_parseOptions(argc, argv, opts);

	uncapture(STDERR_FILENO, saved, errFile, err, TEXT_LEN);
	return result;
}

#define ARGC(argv) ((int)(sizeof(argv) / sizeof((argv)[0])) - 1)

/* splits text into lines (the '\n's become '\0'). return: number of lines */
static int split_lines(char *text, char *lines[], int max){
	int count = 0;
	char *start = text;
	char *end;

	while (count < max && (end = strchr(start, '\n')) != NULL){
		*end = '\0';
		lines[count++] = start;
		start = end + 1;
	}
	return count;
}

/* the line in lines that ends with " name", or NULL */
static const char *line_for(char *lines[], int count, const char *name){
	size_t nameLen = strlen(name);

	for (int i = 0; i < count; i++){
		size_t len = strlen(lines[i]);
		if (len > nameLen && lines[i][len - nameLen - 1] == ' '
				&& strcmp(lines[i] + len - nameLen, name) == 0){
			return lines[i];
		}
	}
	return NULL;
}

/* number of lines with " -> " in them */
static int count_arrows(char *lines[], int count){
	int arrows = 0;

	for (int i = 0; i < count; i++){
		if (strstr(lines[i], " -> ") != NULL){
			arrows++;
		}
	}
	return arrows;
}

static void use_time_zone(const char *tz){
	setenv("TZ", tz, 1);
	tzset();
}

/* ls_formatTime's answer, or "<error>" */
static const char *format_time(time_t mtime, time_t now){
	static char buf[LS_TIME_LEN];
	if (ls_formatTime(mtime, now, buf, sizeof(buf)) != 0){
		return "<error>";
	}
	return buf;
}

static const char *format_mode(mode_t mode){
	static char buf[LS_MODE_LEN];
	ls_formatMode(mode, buf);
	return buf;
}

/* ---------- ls_parseOptions: no options ---------- */

static void test_parse_no_words(void){
	char *argv[] = { "ls", NULL };
	char err[TEXT_LEN];
	LsOptions opts = options(true, true, false);

	EXPECT_INT(parse(ARGC(argv), argv, &opts, err), 1);
	EXPECT_FALSE(opts.longFormat);
	EXPECT_FALSE(opts.showAll);
	EXPECT_STR(err, "");
}

static void test_parse_path_only(void){
	char *argv[] = { "ls", "/tmp", NULL };
	char err[TEXT_LEN];
	LsOptions opts;

	EXPECT_INT(parse(ARGC(argv), argv, &opts, err), 1);
	EXPECT_FALSE(opts.longFormat);
	EXPECT_FALSE(opts.showAll);
	EXPECT_STR(err, "");
}

/* onePerLine is set by the caller from isatty, so parsing leaves it alone */
static void test_parse_keeps_one_per_line(void){
	char *argv[] = { "ls", "-l", NULL };
	char err[TEXT_LEN];
	LsOptions opts = options(false, false, true);

	EXPECT_INT(parse(ARGC(argv), argv, &opts, err), 2);
	EXPECT_TRUE(opts.onePerLine);

	opts.onePerLine = false;
	EXPECT_INT(parse(ARGC(argv), argv, &opts, err), 2);
	EXPECT_FALSE(opts.onePerLine);
}

/* ---------- ls_parseOptions: -l and -a ---------- */

static void test_parse_l(void){
	char *argv[] = { "ls", "-l", NULL };
	char err[TEXT_LEN];
	LsOptions opts;

	EXPECT_INT(parse(ARGC(argv), argv, &opts, err), 2);
	EXPECT_TRUE(opts.longFormat);
	EXPECT_FALSE(opts.showAll);
	EXPECT_STR(err, "");
}

static void test_parse_a(void){
	char *argv[] = { "ls", "-a", NULL };
	char err[TEXT_LEN];
	LsOptions opts;

	EXPECT_INT(parse(ARGC(argv), argv, &opts, err), 2);
	EXPECT_FALSE(opts.longFormat);
	EXPECT_TRUE(opts.showAll);
}

static void test_parse_la(void){
	char *argv[] = { "ls", "-la", NULL };
	char err[TEXT_LEN];
	LsOptions opts;

	EXPECT_INT(parse(ARGC(argv), argv, &opts, err), 2);
	EXPECT_TRUE(opts.longFormat);
	EXPECT_TRUE(opts.showAll);
}

static void test_parse_al(void){
	char *argv[] = { "ls", "-al", NULL };
	char err[TEXT_LEN];
	LsOptions opts;

	EXPECT_INT(parse(ARGC(argv), argv, &opts, err), 2);
	EXPECT_TRUE(opts.longFormat);
	EXPECT_TRUE(opts.showAll);
}

static void test_parse_l_a_separate(void){
	char *argv[] = { "ls", "-l", "-a", NULL };
	char err[TEXT_LEN];
	LsOptions opts;

	EXPECT_INT(parse(ARGC(argv), argv, &opts, err), 3);
	EXPECT_TRUE(opts.longFormat);
	EXPECT_TRUE(opts.showAll);
}

/* giving an option twice is allowed, like Unix ls */
static void test_parse_repeated(void){
	char *argv[] = { "ls", "-ll", "-l", NULL };
	char err[TEXT_LEN];
	LsOptions opts;

	EXPECT_INT(parse(ARGC(argv), argv, &opts, err), 3);
	EXPECT_TRUE(opts.longFormat);
	EXPECT_FALSE(opts.showAll);
	EXPECT_STR(err, "");
}

/* a second parse starts from scratch, not from the last one's options */
static void test_parse_resets_options(void){
	char *withL[] = { "ls", "-la", NULL };
	char *without[] = { "ls", "dir", NULL };
	char err[TEXT_LEN];
	LsOptions opts;

	EXPECT_INT(parse(ARGC(withL), withL, &opts, err), 2);
	EXPECT_INT(parse(ARGC(without), without, &opts, err), 1);
	EXPECT_FALSE(opts.longFormat);
	EXPECT_FALSE(opts.showAll);
}

/* ---------- ls_parseOptions: where the paths start ---------- */

static void test_parse_first_path(void){
	char *argv[] = { "ls", "-l", "one", "two", NULL };
	char err[TEXT_LEN];
	LsOptions opts;

	EXPECT_INT(parse(ARGC(argv), argv, &opts, err), 2);
	EXPECT_TRUE(opts.longFormat);
}

/* option words stop at the first path, so a later "-a" is a path */
static void test_parse_stops_at_path(void){
	char *argv[] = { "ls", "dir", "-a", NULL };
	char err[TEXT_LEN];
	LsOptions opts;

	EXPECT_INT(parse(ARGC(argv), argv, &opts, err), 1);
	EXPECT_FALSE(opts.showAll);
	EXPECT_STR(err, "");
}

static void test_parse_double_dash(void){
	char *argv[] = { "ls", "--", "-l", NULL };
	char err[TEXT_LEN];
	LsOptions opts;

	EXPECT_INT(parse(ARGC(argv), argv, &opts, err), 2);
	EXPECT_FALSE(opts.longFormat);
	EXPECT_STR(err, "");
}

static void test_parse_double_dash_after_options(void){
	char *argv[] = { "ls", "-a", "--", "-x", NULL };
	char err[TEXT_LEN];
	LsOptions opts;

	EXPECT_INT(parse(ARGC(argv), argv, &opts, err), 3);
	EXPECT_TRUE(opts.showAll);
	EXPECT_STR(err, "");
}

/* "--" with nothing after it: no paths, so the index is argc */
static void test_parse_double_dash_last(void){
	char *argv[] = { "ls", "-l", "--", NULL };
	char err[TEXT_LEN];
	LsOptions opts;

	EXPECT_INT(parse(ARGC(argv), argv, &opts, err), 3);
	EXPECT_TRUE(opts.longFormat);
}

static void test_parse_lone_dash(void){
	char *argv[] = { "ls", "-", "-l", NULL };
	char err[TEXT_LEN];
	LsOptions opts;

	EXPECT_INT(parse(ARGC(argv), argv, &opts, err), 1);
	EXPECT_FALSE(opts.longFormat);
	EXPECT_STR(err, "");
}

static void test_parse_lone_dash_after_option(void){
	char *argv[] = { "ls", "-l", "-", NULL };
	char err[TEXT_LEN];
	LsOptions opts;

	EXPECT_INT(parse(ARGC(argv), argv, &opts, err), 2);
	EXPECT_TRUE(opts.longFormat);
}

/* ---------- ls_parseOptions: bad options ---------- */

static void test_parse_bad_option(void){
	char *argv[] = { "ls", "-x", NULL };
	char err[TEXT_LEN];
	LsOptions opts;

	EXPECT_INT(parse(ARGC(argv), argv, &opts, err), -1);
	EXPECT_STR(err, "ls: invalid option -- 'x'\n");
}

/* the message names the bad letter even inside a group of good ones */
static void test_parse_bad_in_group(void){
	char *argv[] = { "ls", "-lza", NULL };
	char err[TEXT_LEN];
	LsOptions opts;

	EXPECT_INT(parse(ARGC(argv), argv, &opts, err), -1);
	EXPECT_STR(err, "ls: invalid option -- 'z'\n");
}

static void test_parse_bad_after_good(void){
	char *argv[] = { "ls", "-l", "-q", "dir", NULL };
	char err[TEXT_LEN];
	LsOptions opts;

	EXPECT_INT(parse(ARGC(argv), argv, &opts, err), -1);
	EXPECT_STR(err, "ls: invalid option -- 'q'\n");
}

/* only the first bad letter is reported */
static void test_parse_two_bad(void){
	char *argv[] = { "ls", "-xy", NULL };
	char err[TEXT_LEN];
	LsOptions opts;

	EXPECT_INT(parse(ARGC(argv), argv, &opts, err), -1);
	EXPECT_STR(err, "ls: invalid option -- 'x'\n");
}

/* options are case sensitive: -L is not -l */
static void test_parse_upper_case(void){
	char *argv[] = { "ls", "-L", NULL };
	char err[TEXT_LEN];
	LsOptions opts;

	EXPECT_INT(parse(ARGC(argv), argv, &opts, err), -1);
	EXPECT_STR(err, "ls: invalid option -- 'L'\n");
}

/* a bad option after the first path is just a path */
static void test_parse_bad_after_path(void){
	char *argv[] = { "ls", "dir", "-x", NULL };
	char err[TEXT_LEN];
	LsOptions opts;

	EXPECT_INT(parse(ARGC(argv), argv, &opts, err), 1);
	EXPECT_STR(err, "");
}

/* ---------- ls_parseOptions: bad arguments to the function itself ---------- */

static void test_parse_null_argv(void){
	char err[TEXT_LEN];
	LsOptions opts;

	EXPECT_INT(parse(1, NULL, &opts, err), -1);
}

static void test_parse_null_opts(void){
	char *argv[] = { "ls", "-l", NULL };
	char err[TEXT_LEN];

	EXPECT_INT(parse(ARGC(argv), argv, NULL, err), -1);
}

/* ---------- ls_formatMode: file types ---------- */

static void test_mode_regular(void){
	EXPECT_STR(format_mode(S_IFREG | 0644), "-rw-r--r--");
}

static void test_mode_directory(void){
	EXPECT_STR(format_mode(S_IFDIR | 0755), "drwxr-xr-x");
}

static void test_mode_symlink(void){
	EXPECT_STR(format_mode(S_IFLNK | 0777), "lrwxrwxrwx");
}

static void test_mode_fifo(void){
	EXPECT_STR(format_mode(S_IFIFO | 0644), "prw-r--r--");
}

static void test_mode_char_device(void){
	EXPECT_STR(format_mode(S_IFCHR | 0666), "crw-rw-rw-");
}

static void test_mode_block_device(void){
	EXPECT_STR(format_mode(S_IFBLK | 0660), "brw-rw----");
}

static void test_mode_socket(void){
	EXPECT_STR(format_mode(S_IFSOCK | 0755), "srwxr-xr-x");
}

/* the type letter for real files, straight from stat */
static void test_mode_from_stat(void){
	struct stat st;

	make_dir();
	write_file(in_dir("file"), "", 0, 0640);
	if (mkfifo(in_dir("pipe"), 0600) < 0){
		perror("mkfifo");
	}
	chmod(in_dir("pipe"), 0600);
	symlink("file", in_dir("link"));

	EXPECT_INT(lstat(in_dir("file"), &st), 0);
	EXPECT_STR(format_mode(st.st_mode), "-rw-r-----");
	EXPECT_INT(lstat(dir, &st), 0);
	EXPECT_STR(format_mode(st.st_mode), "drwx------");
	EXPECT_INT(lstat(in_dir("pipe"), &st), 0);
	EXPECT_STR(format_mode(st.st_mode), "prw-------");
	EXPECT_INT(lstat(in_dir("link"), &st), 0);
	EXPECT_TRUE(format_mode(st.st_mode)[0] == 'l');
	EXPECT_INT(stat("/dev/null", &st), 0);
	EXPECT_TRUE(format_mode(st.st_mode)[0] == 'c');
	remove_dir();
}

/* ---------- ls_formatMode: permission bits ---------- */

static void test_mode_no_permissions(void){
	EXPECT_STR(format_mode(S_IFREG), "----------");
}

static void test_mode_all_permissions(void){
	EXPECT_STR(format_mode(S_IFREG | 0777), "-rwxrwxrwx");
}

/* each bit on its own shows exactly one letter in the right place */
static void test_mode_each_bit(void){
	static const struct {
		mode_t bit;
		const char *want;
	} bits[] = {
		{ S_IRUSR, "-r--------" },
		{ S_IWUSR, "--w-------" },
		{ S_IXUSR, "---x------" },
		{ S_IRGRP, "----r-----" },
		{ S_IWGRP, "-----w----" },
		{ S_IXGRP, "------x---" },
		{ S_IROTH, "-------r--" },
		{ S_IWOTH, "--------w-" },
		{ S_IXOTH, "---------x" },
	};

	for (size_t i = 0; i < sizeof(bits) / sizeof(bits[0]); i++){
		EXPECT_STR(format_mode(S_IFREG | bits[i].bit), bits[i].want);
	}
}

static void test_mode_common(void){
	EXPECT_STR(format_mode(S_IFREG | 0600), "-rw-------");
	EXPECT_STR(format_mode(S_IFREG | 0755), "-rwxr-xr-x");
	EXPECT_STR(format_mode(S_IFREG | 0444), "-r--r--r--");
	EXPECT_STR(format_mode(S_IFDIR | 0700), "drwx------");
	EXPECT_STR(format_mode(S_IFDIR | 0555), "dr-xr-xr-x");
}

/* ---------- ls_formatMode: setuid, setgid, sticky ---------- */

static void test_mode_setuid(void){
	EXPECT_STR(format_mode(S_IFREG | S_ISUID | 0755), "-rwsr-xr-x");
}

static void test_mode_setuid_no_execute(void){
	EXPECT_STR(format_mode(S_IFREG | S_ISUID | 0644), "-rwSr--r--");
}

static void test_mode_setgid(void){
	EXPECT_STR(format_mode(S_IFDIR | S_ISGID | 0775), "drwxrwsr-x");
}

static void test_mode_setgid_no_execute(void){
	EXPECT_STR(format_mode(S_IFREG | S_ISGID | 0644), "-rw-r-Sr--");
}

static void test_mode_sticky(void){
	EXPECT_STR(format_mode(S_IFDIR | S_ISVTX | 0777), "drwxrwxrwt");
}

static void test_mode_sticky_no_execute(void){
	EXPECT_STR(format_mode(S_IFDIR | S_ISVTX | 0776), "drwxrwxrwT");
}

static void test_mode_all_special(void){
	EXPECT_STR(format_mode(S_IFREG | 07777), "-rwsrwsrwt");
	EXPECT_STR(format_mode(S_IFREG | 07000), "---S--S--T");
}

/* the string is exactly 10 characters plus '\0', whatever was there before */
static void test_mode_terminated(void){
	char buf[LS_MODE_LEN + 8];

	memset(buf, 'X', sizeof(buf));
	ls_formatMode(S_IFREG | 0644, buf);
	EXPECT_INT(strlen(buf), LS_MODE_LEN - 1);
	EXPECT_TRUE(buf[LS_MODE_LEN] == 'X');
}

/* a NULL buffer is ignored instead of crashing */
static void test_mode_null_out(void){
	char *volatile nothing = NULL;

	ls_formatMode(S_IFREG | 0644, nothing);
	EXPECT_TRUE(1);
}

/* ---------- ls_formatTime: recent times show the clock ---------- */

static void test_time_now(void){
	use_time_zone("UTC0");
	EXPECT_STR(format_time(NOW_TIME, NOW_TIME), "Dec  7 22:04");
}

static void test_time_one_month(void){
	use_time_zone("UTC0");
	EXPECT_STR(format_time(NOW_TIME - 30 * DAY_SECS, NOW_TIME), "Nov  7 22:04");
}

/* the day is two digits wide: padded with a space, not a zero */
static void test_time_two_digit_day(void){
	use_time_zone("UTC0");
	EXPECT_STR(format_time(NOW_TIME + 8 * DAY_SECS, NOW_TIME + 10 * DAY_SECS),
			"Dec 15 22:04");
}

/* the clock is in the local time zone, from TZ */
static void test_time_local_zone(void){
	use_time_zone("EST5");
	EXPECT_STR(format_time(NOW_TIME, NOW_TIME), "Dec  7 17:04");
}

/* one second short of six months is still recent */
static void test_time_just_recent(void){
	char want[LS_TIME_LEN];
	time_t mtime = NOW_TIME - LS_SIX_MONTHS + 1;
	struct tm parts;

	use_time_zone("UTC0");
	gmtime_r(&mtime, &parts);
	strftime(want, sizeof(want), "%b %e %H:%M", &parts);
	EXPECT_STR(format_time(mtime, NOW_TIME), want);
}

/* ---------- ls_formatTime: old and future times show the year ---------- */

static void test_time_old(void){
	use_time_zone("UTC0");
	EXPECT_STR(format_time(OLD_TIME, NOW_TIME), "Jan 15  2020");
}

/* more than six months ago, though in the same year */
static void test_time_nine_months(void){
	use_time_zone("UTC0");
	EXPECT_STR(format_time(MARCH_TIME, NOW_TIME), "Mar  5  2026");
}

static void test_time_exactly_six_months(void){
	char want[LS_TIME_LEN];
	time_t mtime = NOW_TIME - LS_SIX_MONTHS;
	struct tm parts;

	use_time_zone("UTC0");
	gmtime_r(&mtime, &parts);
	strftime(want, sizeof(want), "%b %e  %Y", &parts);
	EXPECT_STR(format_time(mtime, NOW_TIME), want);
}

static void test_time_future(void){
	use_time_zone("UTC0");
	EXPECT_STR(format_time(NOW_TIME + 60, NOW_TIME), "Dec  7  2026");
	EXPECT_STR(format_time(NOW_TIME + 400 * DAY_SECS, NOW_TIME), "Jan 11  2028");
}

/* every answer matches strftime on the same time, in a zone with DST */
static void test_time_matches_strftime(void){
	static const long offsets[] = {
		0, 59, 3600, DAY_SECS, 45 * DAY_SECS, 150 * DAY_SECS,
		LS_SIX_MONTHS - 1, LS_SIX_MONTHS, 200 * DAY_SECS, 3000 * DAY_SECS,
		-1, -DAY_SECS, -365 * DAY_SECS,
	};
	time_t now = time(NULL);

	use_time_zone("PST8PDT,M3.2.0,M11.1.0");
	for (size_t i = 0; i < sizeof(offsets) / sizeof(offsets[0]); i++){
		char want[LS_TIME_LEN];
		time_t mtime = now - offsets[i];
		struct tm parts;
		bool recent = offsets[i] >= 0 && offsets[i] < LS_SIX_MONTHS;

		localtime_r(&mtime, &parts);
		strftime(want, sizeof(want), recent ? "%b %e %H:%M" : "%b %e  %Y", &parts);
		EXPECT_STR(format_time(mtime, now), want);
	}
}

/* both forms are 12 characters, so the name column lines up */
static void test_time_same_width(void){
	use_time_zone("UTC0");
	EXPECT_INT(strlen(format_time(NOW_TIME, NOW_TIME)), 12);
	EXPECT_INT(strlen(format_time(OLD_TIME, NOW_TIME)), 12);
}

/* ---------- ls_formatTime: bad buffers ---------- */

static void test_time_null_out(void){
	EXPECT_INT(ls_formatTime(NOW_TIME, NOW_TIME, NULL, LS_TIME_LEN), -1);
}

static void test_time_zero_size(void){
	char buf[LS_TIME_LEN];
	EXPECT_INT(ls_formatTime(NOW_TIME, NOW_TIME, buf, 0), -1);
}

/* "Dec  7 22:04" needs 13 bytes with its '\0' */
static void test_time_small_buffer(void){
	char buf[LS_TIME_LEN];

	use_time_zone("UTC0");
	EXPECT_INT(ls_formatTime(NOW_TIME, NOW_TIME, buf, 12), -1);
	EXPECT_INT(ls_formatTime(NOW_TIME, NOW_TIME, buf, 5), -1);
	EXPECT_INT(ls_formatTime(NOW_TIME, NOW_TIME, buf, 13), 0);
	EXPECT_STR(buf, "Dec  7 22:04");
}

/* ---------- ls_listPath: short format ---------- */

static void test_list_one_per_line(void){
	char out[TEXT_LEN], err[TEXT_LEN];
	LsOptions opts = options(false, false, true);

	make_tree();
	EXPECT_INT(list(dir, &opts, false, out, err), LS_EXIT_OK);
	EXPECT_STR(out, "Zebra\napple\nbanana\ncherry\n");
	EXPECT_STR(err, "");
	remove_dir();
}

/* on a terminal: one line, two spaces between names */
static void test_list_single_line(void){
	char out[TEXT_LEN], err[TEXT_LEN];
	LsOptions opts = options(false, false, false);

	make_tree();
	EXPECT_INT(list(dir, &opts, false, out, err), LS_EXIT_OK);
	EXPECT_STR(out, "Zebra  apple  banana  cherry\n");
	remove_dir();
}

static void test_list_show_all(void){
	char out[TEXT_LEN], err[TEXT_LEN];
	LsOptions opts = options(false, true, true);

	make_tree();
	EXPECT_INT(list(dir, &opts, false, out, err), LS_EXIT_OK);
	EXPECT_STR(out, ".\n..\n.hidden\nZebra\napple\nbanana\ncherry\n");
	remove_dir();
}

static void test_list_show_all_single_line(void){
	char out[TEXT_LEN], err[TEXT_LEN];
	LsOptions opts = options(false, true, false);

	make_tree();
	EXPECT_INT(list(dir, &opts, false, out, err), LS_EXIT_OK);
	EXPECT_STR(out, ".  ..  .hidden  Zebra  apple  banana  cherry\n");
	remove_dir();
}

/* sorting is by bytes: digits, then upper case, then '_', then lower case */
static void test_list_sorted(void){
	static const char *names[] = { "b", "_under", "10", "9", "B", "a", "a.c", "ab" };
	char out[TEXT_LEN], err[TEXT_LEN];
	LsOptions opts = options(false, false, true);

	make_dir();
	for (size_t i = 0; i < sizeof(names) / sizeof(names[0]); i++){
		write_file(in_dir(names[i]), "", 0, 0644);
	}
	EXPECT_INT(list(dir, &opts, false, out, err), LS_EXIT_OK);
	EXPECT_STR(out, "10\n9\nB\n_under\na\na.c\nab\nb\n");
	remove_dir();
}

/* a directory holding only hidden names prints nothing without -a */
static void test_list_only_hidden(void){
	char out[TEXT_LEN], err[TEXT_LEN];
	LsOptions opts = options(false, false, false);

	make_dir();
	write_file(in_dir(".secret"), "", 0, 0644);
	EXPECT_INT(list(dir, &opts, false, out, err), LS_EXIT_OK);
	EXPECT_STR(out, "");
	remove_dir();
}

static void test_list_empty_dir(void){
	char out[TEXT_LEN], err[TEXT_LEN];
	LsOptions opts = options(false, false, true);

	make_dir();
	EXPECT_INT(list(dir, &opts, false, out, err), LS_EXIT_OK);
	EXPECT_STR(out, "");
	opts.onePerLine = false;
	EXPECT_INT(list(dir, &opts, false, out, err), LS_EXIT_OK);
	EXPECT_STR(out, "");
	EXPECT_STR(err, "");
	remove_dir();
}

static void test_list_empty_dir_show_all(void){
	char out[TEXT_LEN], err[TEXT_LEN];
	LsOptions opts = options(false, true, false);

	make_dir();
	EXPECT_INT(list(dir, &opts, false, out, err), LS_EXIT_OK);
	EXPECT_STR(out, ".  ..\n");
	remove_dir();
}

/* subdirectories are listed by name, not entered */
static void test_list_not_recursive(void){
	char out[TEXT_LEN], err[TEXT_LEN];
	LsOptions opts = options(false, false, true);

	make_tree();
	EXPECT_INT(list(dir, &opts, false, out, err), LS_EXIT_OK);
	EXPECT_TRUE(strstr(out, "pit") == NULL);
	remove_dir();
}

static void test_list_subdirectory(void){
	char out[TEXT_LEN], err[TEXT_LEN];
	LsOptions opts = options(false, false, true);

	make_tree();
	EXPECT_INT(list(in_dir("cherry"), &opts, false, out, err), LS_EXIT_OK);
	EXPECT_STR(out, "pit\n");
	remove_dir();
}

/* "." and relative paths work from the current directory */
static void test_list_relative(void){
	char out[TEXT_LEN], err[TEXT_LEN];
	LsOptions opts = options(false, false, true);

	make_tree();
	EXPECT_INT(chdir(dir), 0);
	EXPECT_INT(list(".", &opts, false, out, err), LS_EXIT_OK);
	EXPECT_STR(out, "Zebra\napple\nbanana\ncherry\n");
	EXPECT_INT(list("cherry", &opts, false, out, err), LS_EXIT_OK);
	EXPECT_STR(out, "pit\n");
	EXPECT_INT(list("..", &opts, false, out, err), LS_EXIT_OK);
	EXPECT_TRUE(strstr(out, strrchr(dir, '/') + 1) != NULL);
	remove_dir();
}

static void test_list_trailing_slash(void){
	char out[TEXT_LEN], err[TEXT_LEN];
	LsOptions opts = options(false, false, true);
	char path[PATH_LEN];

	make_tree();
	snprintf(path, sizeof(path), "%s/", dir);
	EXPECT_INT(list(path, &opts, false, out, err), LS_EXIT_OK);
	EXPECT_STR(out, "Zebra\napple\nbanana\ncherry\n");
	remove_dir();
}

/* ---------- ls_listPath: headers ---------- */

static void test_list_header(void){
	char out[TEXT_LEN], err[TEXT_LEN], want[TEXT_LEN];
	LsOptions opts = options(false, false, true);

	make_tree();
	snprintf(want, sizeof(want), "%s:\nZebra\napple\nbanana\ncherry\n", dir);
	EXPECT_INT(list(dir, &opts, true, out, err), LS_EXIT_OK);
	EXPECT_STR(out, want);
	remove_dir();
}

/* the header is the path exactly as given */
static void test_list_header_relative(void){
	char out[TEXT_LEN], err[TEXT_LEN];
	LsOptions opts = options(false, false, false);

	make_tree();
	EXPECT_INT(chdir(dir), 0);
	EXPECT_INT(list("cherry", &opts, true, out, err), LS_EXIT_OK);
	EXPECT_STR(out, "cherry:\npit\n");
	remove_dir();
}

static void test_list_header_empty_dir(void){
	char out[TEXT_LEN], err[TEXT_LEN], want[TEXT_LEN];
	LsOptions opts = options(false, false, true);

	make_dir();
	snprintf(want, sizeof(want), "%s:\n", dir);
	EXPECT_INT(list(dir, &opts, true, out, err), LS_EXIT_OK);
	EXPECT_STR(out, want);
	remove_dir();
}

static void test_list_header_long(void){
	char out[TEXT_LEN], err[TEXT_LEN], want[TEXT_LEN];
	LsOptions opts = options(true, false, true);

	make_dir();
	snprintf(want, sizeof(want), "%s:\ntotal 0\n", dir);
	EXPECT_INT(list(dir, &opts, true, out, err), LS_EXIT_OK);
	EXPECT_STR(out, want);
	remove_dir();
}

/* ---------- ls_listPath: a file lists just itself ---------- */

static void test_list_file(void){
	char out[TEXT_LEN], err[TEXT_LEN], want[TEXT_LEN];
	LsOptions opts = options(false, false, true);

	make_tree();
	snprintf(want, sizeof(want), "%s\n", in_dir("banana"));
	EXPECT_INT(list(in_dir("banana"), &opts, false, out, err), LS_EXIT_OK);
	EXPECT_STR(out, want);
	opts.onePerLine = false;
	EXPECT_INT(list(in_dir("banana"), &opts, false, out, err), LS_EXIT_OK);
	EXPECT_STR(out, want);
	remove_dir();
}

static void test_list_file_relative(void){
	char out[TEXT_LEN], err[TEXT_LEN];
	LsOptions opts = options(false, false, true);

	make_tree();
	EXPECT_INT(chdir(dir), 0);
	EXPECT_INT(list("banana", &opts, false, out, err), LS_EXIT_OK);
	EXPECT_STR(out, "banana\n");
	EXPECT_INT(list("cherry/pit", &opts, false, out, err), LS_EXIT_OK);
	EXPECT_STR(out, "cherry/pit\n");
	remove_dir();
}

/* a file never gets a "path:" header */
static void test_list_file_no_header(void){
	char out[TEXT_LEN], err[TEXT_LEN];
	LsOptions opts = options(false, false, true);

	make_tree();
	EXPECT_INT(chdir(dir), 0);
	EXPECT_INT(list("banana", &opts, true, out, err), LS_EXIT_OK);
	EXPECT_STR(out, "banana\n");
	remove_dir();
}

/* a hidden file named on purpose is listed even without -a */
static void test_list_hidden_file_by_name(void){
	char out[TEXT_LEN], err[TEXT_LEN];
	LsOptions opts = options(false, false, true);

	make_tree();
	EXPECT_INT(chdir(dir), 0);
	EXPECT_INT(list(".hidden", &opts, false, out, err), LS_EXIT_OK);
	EXPECT_STR(out, ".hidden\n");
	remove_dir();
}

static void test_list_file_long(void){
	char out[TEXT_LEN], err[TEXT_LEN];
	char *lines[MAX_LINES];
	LsOptions opts = options(true, false, true);
	int count;

	make_tree();
	EXPECT_INT(chdir(dir), 0);
	EXPECT_INT(list("banana", &opts, false, out, err), LS_EXIT_OK);
	count = split_lines(out, lines, MAX_LINES);
	EXPECT_INT(count, 1);
	if (count == 1){
		EXPECT_TRUE(strncmp(lines[0], "-rw-r--r-- 1 ", 13) == 0);
		EXPECT_TRUE(line_for(lines, count, "banana") != NULL);
		EXPECT_TRUE(strstr(lines[0], " 6 ") != NULL);
	}
	remove_dir();
}

/* ---------- ls_listPath: symbolic links ---------- */

static void test_list_symlink_short(void){
	char out[TEXT_LEN], err[TEXT_LEN];
	LsOptions opts = options(false, false, true);

	make_tree();
	EXPECT_INT(symlink("banana", in_dir("link")), 0);
	EXPECT_INT(list(dir, &opts, false, out, err), LS_EXIT_OK);
	EXPECT_STR(out, "Zebra\napple\nbanana\ncherry\nlink\n");
	remove_dir();
}

static void test_list_symlink_long(void){
	char out[TEXT_LEN], err[TEXT_LEN];
	char *lines[MAX_LINES];
	LsOptions opts = options(true, false, true);
	const char *line;
	int count;

	make_tree();
	EXPECT_INT(symlink("banana", in_dir("link")), 0);
	EXPECT_INT(list(dir, &opts, false, out, err), LS_EXIT_OK);
	count = split_lines(out, lines, MAX_LINES);
	line = line_for(lines, count, "link -> banana");
	EXPECT_TRUE(line != NULL);
	if (line != NULL){
		EXPECT_TRUE(line[0] == 'l');
	}
	/* only the link gets an arrow */
	EXPECT_INT(count_arrows(lines, count), 1);
	remove_dir();
}

/* a link that points nowhere is still listed, with its target */
static void test_list_broken_symlink(void){
	char out[TEXT_LEN], err[TEXT_LEN];
	char *lines[MAX_LINES];
	LsOptions opts = options(true, false, true);
	int count;

	make_dir();
	EXPECT_INT(symlink("nowhere", in_dir("broken")), 0);
	EXPECT_INT(list(dir, &opts, false, out, err), LS_EXIT_OK);
	count = split_lines(out, lines, MAX_LINES);
	EXPECT_INT(count, 2);
	EXPECT_TRUE(line_for(lines, count, "broken -> nowhere") != NULL);
	EXPECT_STR(err, "");

	opts.longFormat = false;
	EXPECT_INT(list(dir, &opts, false, out, err), LS_EXIT_OK);
	EXPECT_STR(out, "broken\n");
	remove_dir();
}

/* a link to a directory named on the command line lists the directory */
static void test_list_symlink_to_dir_followed(void){
	char out[TEXT_LEN], err[TEXT_LEN];
	LsOptions opts = options(false, false, true);

	make_tree();
	EXPECT_INT(symlink("cherry", in_dir("dirlink")), 0);
	EXPECT_INT(list(in_dir("dirlink"), &opts, false, out, err), LS_EXIT_OK);
	EXPECT_STR(out, "pit\n");
	remove_dir();
}

/* with -l the link itself is shown, like Unix "ls -l link" */
static void test_list_symlink_to_dir_long(void){
	char out[TEXT_LEN], err[TEXT_LEN];
	char *lines[MAX_LINES];
	LsOptions opts = options(true, false, true);
	int count;

	make_tree();
	EXPECT_INT(chdir(dir), 0);
	EXPECT_INT(symlink("cherry", "dirlink"), 0);
	EXPECT_INT(list("dirlink", &opts, false, out, err), LS_EXIT_OK);
	count = split_lines(out, lines, MAX_LINES);
	EXPECT_INT(count, 1);
	if (count == 1){
		EXPECT_TRUE(lines[0][0] == 'l');
		EXPECT_TRUE(line_for(lines, count, "dirlink -> cherry") != NULL);
	}
	remove_dir();
}

/* ---------- ls_listPath: long format ---------- */

static void test_long_empty_dir(void){
	char out[TEXT_LEN], err[TEXT_LEN];
	LsOptions opts = options(true, false, true);

	make_dir();
	EXPECT_INT(list(dir, &opts, false, out, err), LS_EXIT_OK);
	EXPECT_STR(out, "total 0\n");
	remove_dir();
}

/* "total" is the 1024 byte blocks used by the entries shown */
static void test_long_total(void){
	static const char *shown[] = { "Zebra", "apple", "banana", "cherry" };
	char out[TEXT_LEN], err[TEXT_LEN], want[LINE_LEN];
	char *lines[MAX_LINES];
	LsOptions opts = options(true, false, true);
	long long blocks = 0;
	struct stat st;

	make_tree();
	for (size_t i = 0; i < sizeof(shown) / sizeof(shown[0]); i++){
		EXPECT_INT(lstat(in_dir(shown[i]), &st), 0);
		blocks += (long long)st.st_blocks;
	}
	snprintf(want, sizeof(want), "total %lld", (blocks + 1) / 2);

	EXPECT_INT(list(dir, &opts, false, out, err), LS_EXIT_OK);
	EXPECT_INT(split_lines(out, lines, MAX_LINES), 5);
	EXPECT_STR(lines[0], want);
	/* the 12345 byte file takes some blocks, so the total isn't 0 */
	EXPECT_TRUE(strcmp(lines[0], "total 0") != 0);
	remove_dir();
}

static void test_long_one_line_each(void){
	char out[TEXT_LEN], err[TEXT_LEN];
	char *lines[MAX_LINES];
	LsOptions opts = options(true, false, true);
	int count;

	make_tree();
	EXPECT_INT(list(dir, &opts, false, out, err), LS_EXIT_OK);
	count = split_lines(out, lines, MAX_LINES);
	EXPECT_INT(count, 5);
	if (count == 5){
		EXPECT_TRUE(strncmp(lines[0], "total ", 6) == 0);
		EXPECT_TRUE(line_for(lines + 1, 1, "Zebra") != NULL);
		EXPECT_TRUE(line_for(lines + 2, 1, "apple") != NULL);
		EXPECT_TRUE(line_for(lines + 3, 1, "banana") != NULL);
		EXPECT_TRUE(line_for(lines + 4, 1, "cherry") != NULL);
	}
	EXPECT_STR(err, "");
	remove_dir();
}

/* "onePerLine" doesn't matter for -l: it's always one line per entry */
static void test_long_on_terminal(void){
	char out[TEXT_LEN], err[TEXT_LEN];
	char *lines[MAX_LINES];
	LsOptions opts = options(true, false, false);

	make_tree();
	EXPECT_INT(list(dir, &opts, false, out, err), LS_EXIT_OK);
	EXPECT_INT(split_lines(out, lines, MAX_LINES), 5);
	remove_dir();
}

static void test_long_show_all(void){
	char out[TEXT_LEN], err[TEXT_LEN];
	char *lines[MAX_LINES];
	LsOptions opts = options(true, true, true);
	int count;

	make_tree();
	EXPECT_INT(list(dir, &opts, false, out, err), LS_EXIT_OK);
	count = split_lines(out, lines, MAX_LINES);
	EXPECT_INT(count, 8);
	if (count == 8){
		EXPECT_TRUE(line_for(lines + 1, 1, ".") != NULL);
		EXPECT_TRUE(line_for(lines + 2, 1, "..") != NULL);
		EXPECT_TRUE(line_for(lines + 3, 1, ".hidden") != NULL);
		EXPECT_TRUE(lines[1][0] == 'd');
		EXPECT_TRUE(lines[2][0] == 'd');
	}
	remove_dir();
}

/* every column of every line: mode, links, owner, group, size, time, name */
static void test_long_fields(void){
	static const struct {
		const char *name;
		const char *mode;
		unsigned long links;
		long long size;		/* -1: the directory's own size from stat */
	} want[] = {
		{ "Zebra", "-rw-r--r--", 1, ZEBRA_SIZE },
		{ "apple", "-rw-------", 1, 0 },
		{ "banana", "-rw-r--r--", 1, 6 },
		{ "cherry", "drwxr-xr-x", 2, -1 },
	};
	char out[TEXT_LEN], err[TEXT_LEN];
	char *lines[MAX_LINES];
	char owner[64], group[64];
	struct passwd *pw = getpwuid(getuid());
	struct group *gr = getgrgid(getgid());
	LsOptions opts = options(true, false, true);
	struct stat st;
	int count;

	make_tree();
	EXPECT_INT(list(dir, &opts, false, out, err), LS_EXIT_OK);
	count = split_lines(out, lines, MAX_LINES);
	EXPECT_INT(count, 5);
	if (count != 5){
		remove_dir();
		return;
	}

	snprintf(owner, sizeof(owner), "%s", pw ? pw->pw_name : "?");
	snprintf(group, sizeof(group), "%s", gr ? gr->gr_name : "?");
	EXPECT_INT(lstat(in_dir("cherry"), &st), 0);

	for (int i = 0; i < 4; i++){
		char mode[16], gotOwner[64], gotGroup[64], month[8], clock[8], name[64];
		unsigned long links;
		long long size;
		int day;
		int fields = sscanf(lines[i + 1], "%15s %lu %63s %63s %lld %7s %d %7s %63s",
				mode, &links, gotOwner, gotGroup, &size, month, &day, clock, name);

		EXPECT_INT(fields, 9);
		EXPECT_STR(mode, want[i].mode);
		EXPECT_INT(links, want[i].links);
		EXPECT_STR(gotOwner, owner);
		EXPECT_STR(gotGroup, group);
		EXPECT_INT(size, want[i].size >= 0 ? want[i].size : (long long)st.st_size);
		/* just made, so the time is recent and shows the clock */
		EXPECT_TRUE(strchr(clock, ':') != NULL);
		EXPECT_STR(name, want[i].name);
	}
	remove_dir();
}

/* the line is exactly what the format says, checked against stat */
static void test_long_exact_line(void){
	char out[TEXT_LEN], err[TEXT_LEN], want[LINE_LEN], when[LS_TIME_LEN];
	char *lines[MAX_LINES];
	struct passwd *pw = getpwuid(getuid());
	struct group *gr = getgrgid(getgid());
	LsOptions opts = options(true, false, true);
	struct stat st;
	struct tm parts;

	use_time_zone("UTC0");
	make_dir();
	write_file(in_dir("only"), BANANA_TEXT, strlen(BANANA_TEXT), 0640);
	EXPECT_INT(lstat(in_dir("only"), &st), 0);
	gmtime_r(&st.st_mtime, &parts);
	strftime(when, sizeof(when), "%b %e %H:%M", &parts);
	snprintf(want, sizeof(want), "-rw-r----- 1 %s %s 6 %s only",
			pw ? pw->pw_name : "?", gr ? gr->gr_name : "?", when);

	EXPECT_INT(list(dir, &opts, false, out, err), LS_EXIT_OK);
	EXPECT_INT(split_lines(out, lines, MAX_LINES), 2);
	EXPECT_STR(lines[1], want);
	remove_dir();
}

/* numbers are right aligned and names start in the same column */
static void test_long_aligned(void){
	char out[TEXT_LEN], err[TEXT_LEN];
	char *lines[MAX_LINES];
	static const char *names[] = { "Zebra", "apple", "banana", "cherry" };
	LsOptions opts = options(true, false, true);
	int count, linksEnd = -1, sizeEnd = -1;
	size_t nameStart = 0;

	make_tree();
	EXPECT_INT(list(dir, &opts, false, out, err), LS_EXIT_OK);
	count = split_lines(out, lines, MAX_LINES);
	EXPECT_INT(count, 5);
	if (count != 5){
		remove_dir();
		return;
	}

	for (int i = 1; i < count; i++){
		char mode[16], owner[64], group[64];
		unsigned long links;
		long long size;
		int afterLinks = 0, afterSize = 0;
		size_t start = strlen(lines[i]) - strlen(names[i - 1]);

		sscanf(lines[i], "%15s %lu%n %63s %63s %lld%n",
				mode, &links, &afterLinks, owner, group, &size, &afterSize);
		if (i == 1){
			linksEnd = afterLinks;
			sizeEnd = afterSize;
			nameStart = start;
		}
		EXPECT_INT(afterLinks, linksEnd);
		EXPECT_INT(afterSize, sizeEnd);
		EXPECT_INT(start, nameStart);
	}
	/* the empty file's size is padded out to the 5 digit one's width */
	EXPECT_TRUE(strstr(lines[2], "     0 ") != NULL);
	remove_dir();
}

/* a time over six months old shows the year */
static void test_long_old_time(void){
	char out[TEXT_LEN], err[TEXT_LEN];
	char *lines[MAX_LINES];
	struct timespec times[2];
	LsOptions opts = options(true, false, true);
	int count;

	use_time_zone("UTC0");
	make_tree();
	times[0].tv_sec = OLD_TIME;
	times[0].tv_nsec = 0;
	times[1] = times[0];
	EXPECT_INT(utimensat(AT_FDCWD, in_dir("banana"), times, 0), 0);

	EXPECT_INT(list(dir, &opts, false, out, err), LS_EXIT_OK);
	count = split_lines(out, lines, MAX_LINES);
	EXPECT_TRUE(line_for(lines, count, "Jan 15  2020 banana") != NULL);
	remove_dir();
}

static void test_long_fifo(void){
	char out[TEXT_LEN], err[TEXT_LEN];
	char *lines[MAX_LINES];
	LsOptions opts = options(true, false, true);
	const char *line;
	int count;

	make_dir();
	EXPECT_INT(mkfifo(in_dir("pipe"), 0600), 0);
	chmod(in_dir("pipe"), 0640);
	EXPECT_INT(list(dir, &opts, false, out, err), LS_EXIT_OK);
	count = split_lines(out, lines, MAX_LINES);
	line = line_for(lines, count, "pipe");
	EXPECT_TRUE(line != NULL);
	if (line != NULL){
		EXPECT_TRUE(strncmp(line, "prw-r----- ", 11) == 0);
	}
	remove_dir();
}

/* a subdirectory with its own subdirectory has 3 links */
static void test_long_link_count(void){
	char out[TEXT_LEN], err[TEXT_LEN];
	char *lines[MAX_LINES];
	LsOptions opts = options(true, false, true);
	const char *line;
	char mode[16];
	unsigned long links = 0;
	int count;

	make_tree();
	make_subdir(in_dir("cherry/stone"), 0755);
	EXPECT_INT(link(in_dir("banana"), in_dir("banana2")), 0);
	EXPECT_INT(list(dir, &opts, false, out, err), LS_EXIT_OK);
	count = split_lines(out, lines, MAX_LINES);

	line = line_for(lines, count, "cherry");
	EXPECT_TRUE(line != NULL && sscanf(line, "%15s %lu", mode, &links) == 2);
	EXPECT_INT(links, 3);
	line = line_for(lines, count, "banana2");
	EXPECT_TRUE(line != NULL && sscanf(line, "%15s %lu", mode, &links) == 2);
	EXPECT_INT(links, 2);
	remove_dir();
}

/* ---------- ls_listPath: errors ---------- */

static void test_list_missing(void){
	char out[TEXT_LEN], err[TEXT_LEN], want[TEXT_LEN];
	LsOptions opts = options(false, false, true);

	make_dir();
	snprintf(want, sizeof(want),
			"ls: cannot access '%s': No such file or directory\n", in_dir("nope"));
	EXPECT_INT(list(in_dir("nope"), &opts, false, out, err), LS_EXIT_SERIOUS);
	EXPECT_STR(err, want);
	EXPECT_STR(out, "");
	remove_dir();
}

/* no header for a path that isn't there, and the same with -l */
static void test_list_missing_header_long(void){
	char out[TEXT_LEN], err[TEXT_LEN];
	LsOptions opts = options(true, true, false);

	make_dir();
	EXPECT_INT(chdir(dir), 0);
	EXPECT_INT(list("nope", &opts, true, out, err), LS_EXIT_SERIOUS);
	EXPECT_STR(err, "ls: cannot access 'nope': No such file or directory\n");
	EXPECT_STR(out, "");
	remove_dir();
}

/* a path through a file isn't a directory */
static void test_list_not_a_directory(void){
	char out[TEXT_LEN], err[TEXT_LEN];
	LsOptions opts = options(false, false, true);

	make_tree();
	EXPECT_INT(chdir(dir), 0);
	EXPECT_INT(list("banana/x", &opts, false, out, err), LS_EXIT_SERIOUS);
	EXPECT_STR(err, "ls: cannot access 'banana/x': Not a directory\n");
	remove_dir();
}

static void test_list_empty_path(void){
	char out[TEXT_LEN], err[TEXT_LEN];
	LsOptions opts = options(false, false, true);

	EXPECT_INT(list("", &opts, false, out, err), LS_EXIT_SERIOUS);
	EXPECT_STR(err, "ls: cannot access '': No such file or directory\n");
	EXPECT_STR(out, "");
}

static void test_list_unreadable_dir(void){
	char out[TEXT_LEN], err[TEXT_LEN], want[TEXT_LEN];
	LsOptions opts = options(false, false, true);

	if (geteuid() == 0){
		printf("    (skipped: root can read any directory)\n");
		return;
	}
	make_tree();
	EXPECT_INT(chmod(in_dir("cherry"), 0), 0);
	snprintf(want, sizeof(want),
			"ls: cannot open directory '%s': Permission denied\n", in_dir("cherry"));
	EXPECT_INT(list(in_dir("cherry"), &opts, false, out, err), LS_EXIT_MINOR);
	EXPECT_STR(err, want);
	EXPECT_TRUE(strstr(out, "pit") == NULL);

	/* the directory around it still lists fine */
	EXPECT_INT(list(dir, &opts, false, out, err), LS_EXIT_OK);
	EXPECT_STR(out, "Zebra\napple\nbanana\ncherry\n");
	remove_dir();
}

/* readable but not searchable: names can be read but not stat'ed for -l */
static void test_list_unsearchable_dir_long(void){
	char out[TEXT_LEN], err[TEXT_LEN];
	LsOptions opts = options(true, false, true);

	if (geteuid() == 0){
		printf("    (skipped: root can search any directory)\n");
		return;
	}
	make_tree();
	EXPECT_INT(chmod(in_dir("cherry"), 0444), 0);
	EXPECT_INT(list(in_dir("cherry"), &opts, false, out, err), LS_EXIT_MINOR);
	EXPECT_TRUE(strncmp(err, "ls: cannot access '", 19) == 0);
	EXPECT_TRUE(strstr(err, "pit': Permission denied\n") != NULL);

	/* the short form only needs the names, so it works */
	opts.longFormat = false;
	EXPECT_INT(list(in_dir("cherry"), &opts, false, out, err), LS_EXIT_OK);
	EXPECT_STR(out, "pit\n");
	remove_dir();
}

/* ---------- ls_listPath: bad arguments to the function itself ---------- */

static void test_list_null_path(void){
	LsOptions opts = options(false, false, true);
	FILE *stream = tmpfile();

	EXPECT_INT(ls_listPath(NULL, &opts, false, stream), LS_EXIT_SERIOUS);
	fclose(stream);
}

static void test_list_null_opts(void){
	FILE *stream = tmpfile();

	EXPECT_INT(ls_listPath("/", NULL, false, stream), LS_EXIT_SERIOUS);
	fclose(stream);
}

static void test_list_null_out(void){
	LsOptions opts = options(false, false, true);

	EXPECT_INT(ls_listPath("/", &opts, false, NULL), LS_EXIT_SERIOUS);
}

/* ---------- the ls program next to /bin/ls ---------- */

/* path of the built ls: the assignment directory, one above build/ */
static const char *ls_program(void){
	static char path[PATH_LEN];
	ssize_t len = readlink("/proc/self/exe", path, sizeof(path) - 1);
	char *slash;

	if (len > 0){
		path[len] = '\0';
		/* .../Assignment_5_simplesh/build/test_ls.out -> .../Assignment_5_simplesh */
		for (int i = 0; i < 2 && (slash = strrchr(path, '/')) != NULL; i++){
			*slash = '\0';
		}
		strncat(path, "/ls", sizeof(path) - strlen(path) - 1);
		if (access(path, X_OK) == 0){
			return path;
		}
	}
	return "./ls";
}

/*
 * runs program with argv, stdout and stderr each going to a file, with a
 * plain environment for /bin/ls (C locale, no colors, no block size).
 * return: the exit status, or -1 if it didn't exit normally
 */
static int run(const char *program, char *const argv[], const char *outPath,
		const char *errPath){
	int status;
	pid_t pid;

	fflush(NULL);
	pid = fork();
	if (pid < 0){
		perror("fork");
		_exit(1);
	}
	if (pid == 0){
		int out = open(outPath, O_WRONLY | O_CREAT | O_TRUNC, 0644);
		int err = open(errPath, O_WRONLY | O_CREAT | O_TRUNC, 0644);
		if (out < 0 || err < 0){
			_exit(126);
		}
		dup2(out, STDOUT_FILENO);
		dup2(err, STDERR_FILENO);
		close(out);
		close(err);
		setenv("LC_ALL", "C", 1);
		setenv("TZ", "UTC0", 1);
		unsetenv("LS_COLORS");
		unsetenv("BLOCK_SIZE");
		unsetenv("LS_BLOCK_SIZE");
		unsetenv("BLOCKSIZE");
		unsetenv("TIME_STYLE");
		unsetenv("QUOTING_STYLE");
		unsetenv("POSIXLY_CORRECT");
		execv(program, argv);
		_exit(127);
	}
	if (waitpid(pid, &status, 0) < 0 || ! WIFEXITED(status)){
		return -1;
	}
	return WEXITSTATUS(status);
}

/* output files live next to the test tree, not inside it */
static char outMine[PATH_LEN], outSystem[PATH_LEN], errMine[PATH_LEN],
		errSystem[PATH_LEN];
static char outDir[DIR_LEN];

static void make_out_dir(void){
	strcpy(outDir, "/tmp/test_ls_out.XXXXXX");
	if (mkdtemp(outDir) == NULL){
		perror("mkdtemp");
		_exit(1);
	}
	snprintf(outMine, sizeof(outMine), "%s/mine", outDir);
	snprintf(outSystem, sizeof(outSystem), "%s/system", outDir);
	snprintf(errMine, sizeof(errMine), "%s/mine.err", outDir);
	snprintf(errSystem, sizeof(errSystem), "%s/system.err", outDir);
}

static void remove_out_dir(void){
	remove_tree(outDir);
}

/* runs our ls with words, and /bin/ls with "-1" plus the same words */
static void compare_with_system(char *words[], int count, int wantStatus){
	char *mine[MAX_LINES], *theirs[MAX_LINES];
	char gotMine[TEXT_LEN], gotSystem[TEXT_LEN];
	const char *program = ls_program();

	mine[0] = "ls";
	theirs[0] = "ls";
	theirs[1] = "-1";
	for (int i = 0; i < count; i++){
		mine[i + 1] = words[i];
		theirs[i + 2] = words[i];
	}
	mine[count + 1] = NULL;
	theirs[count + 2] = NULL;

	EXPECT_INT(access(program, X_OK), 0);
	EXPECT_INT(run(program, mine, outMine, errMine), wantStatus);
	EXPECT_INT(run("/bin/ls", theirs, outSystem, errSystem), wantStatus);
	EXPECT_STR(read_file(outMine, gotMine, sizeof(gotMine)),
			read_file(outSystem, gotSystem, sizeof(gotSystem)));
}

/* "ls > junk" from the assignment: one name per line, same as Unix ls */
static void test_program_matches_system(void){
	char *words[] = { dir };

	make_tree();
	make_out_dir();
	compare_with_system(words, 1, 0);
	remove_out_dir();
	remove_dir();
}

static void test_program_show_all_matches_system(void){
	char *words[] = { "-a", dir };

	make_tree();
	make_out_dir();
	compare_with_system(words, 2, 0);
	remove_out_dir();
	remove_dir();
}

/* no path: the current directory */
static void test_program_no_path_matches_system(void){
	make_tree();
	make_out_dir();
	EXPECT_INT(chdir(dir), 0);
	compare_with_system(NULL, 0, 0);
	remove_out_dir();
	remove_dir();
}

/* several paths: files first, then each directory under a "path:" header */
static void test_program_several_paths_match_system(void){
	char *words[] = { "apple", ".", "banana", "cherry" };

	make_tree();
	make_out_dir();
	EXPECT_INT(chdir(dir), 0);
	compare_with_system(words, 4, 0);
	remove_out_dir();
	remove_dir();
}

/* Unix ls sorts the paths it's given too: the files by name, then the
 * directories by name, whatever order they were typed in */
static void test_program_sorts_paths(void){
	char *words[] = { "cherry", "banana", ".", "apple" };

	make_tree();
	make_out_dir();
	EXPECT_INT(chdir(dir), 0);
	compare_with_system(words, 4, 0);
	remove_out_dir();
	remove_dir();
}

/* names that sort differently in other locales still match in C */
static void test_program_sorting_matches_system(void){
	static const char *names[] = { "b", "_under", "10", "9", "B", "a", "a.c", "ab", "Z-z" };
	char *words[] = { dir };

	make_dir();
	make_out_dir();
	for (size_t i = 0; i < sizeof(names) / sizeof(names[0]); i++){
		write_file(in_dir(names[i]), "", 0, 0644);
	}
	compare_with_system(words, 1, 0);
	remove_out_dir();
	remove_dir();
}

static void test_program_missing_path(void){
	char *argv[] = { "ls", "nope", NULL };
	char text[TEXT_LEN];

	make_dir();
	make_out_dir();
	EXPECT_INT(chdir(dir), 0);
	EXPECT_INT(run(ls_program(), argv, outMine, errMine), LS_EXIT_SERIOUS);
	EXPECT_STR(read_file(errMine, text, sizeof(text)),
			"ls: cannot access 'nope': No such file or directory\n");
	EXPECT_STR(read_file(outMine, text, sizeof(text)), "");
	remove_out_dir();
	remove_dir();
}

/* a missing path doesn't stop the others from being listed */
static void test_program_missing_and_present(void){
	char *words[] = { "nope", "banana" };

	make_tree();
	make_out_dir();
	EXPECT_INT(chdir(dir), 0);
	compare_with_system(words, 2, LS_EXIT_SERIOUS);
	remove_out_dir();
	remove_dir();
}

static void test_program_bad_option(void){
	char *argv[] = { "ls", "-x", NULL };
	char text[TEXT_LEN];

	make_out_dir();
	EXPECT_INT(run(ls_program(), argv, outMine, errMine), LS_EXIT_SERIOUS);
	EXPECT_STR(read_file(errMine, text, sizeof(text)),
			"ls: invalid option -- 'x'\n");
	EXPECT_STR(read_file(outMine, text, sizeof(text)), "");
	remove_out_dir();
}

/* -l on a directory: same lines as "/bin/ls -l" (same owner, sizes, times) */
static void test_program_long_matches_system(void){
	char *mine[] = { "ls", "-l", NULL, NULL };
	char *theirs[] = { "ls", "-l", NULL, NULL };
	char gotMine[TEXT_LEN], gotSystem[TEXT_LEN];
	struct timespec times[2];

	make_tree();
	make_out_dir();
	times[0].tv_sec = OLD_TIME;
	times[0].tv_nsec = 0;
	times[1] = times[0];
	utimensat(AT_FDCWD, in_dir("apple"), times, 0);
	symlink("banana", in_dir("link"));
	mine[2] = dir;
	theirs[2] = dir;

	EXPECT_INT(run(ls_program(), mine, outMine, errMine), 0);
	EXPECT_INT(run("/bin/ls", theirs, outSystem, errSystem), 0);
	EXPECT_STR(read_file(outMine, gotMine, sizeof(gotMine)),
			read_file(outSystem, gotSystem, sizeof(gotSystem)));
	remove_out_dir();
	remove_dir();
}

static const struct test tests[] = {
	/* ls_parseOptions */
	TEST(test_parse_no_words),
	TEST(test_parse_path_only),
	TEST(test_parse_keeps_one_per_line),
	TEST(test_parse_l),
	TEST(test_parse_a),
	TEST(test_parse_la),
	TEST(test_parse_al),
	TEST(test_parse_l_a_separate),
	TEST(test_parse_repeated),
	TEST(test_parse_resets_options),
	TEST(test_parse_first_path),
	TEST(test_parse_stops_at_path),
	TEST(test_parse_double_dash),
	TEST(test_parse_double_dash_after_options),
	TEST(test_parse_double_dash_last),
	TEST(test_parse_lone_dash),
	TEST(test_parse_lone_dash_after_option),
	TEST(test_parse_bad_option),
	TEST(test_parse_bad_in_group),
	TEST(test_parse_bad_after_good),
	TEST(test_parse_two_bad),
	TEST(test_parse_upper_case),
	TEST(test_parse_bad_after_path),
	TEST(test_parse_null_argv),
	TEST(test_parse_null_opts),
	/* ls_formatMode */
	TEST(test_mode_regular),
	TEST(test_mode_directory),
	TEST(test_mode_symlink),
	TEST(test_mode_fifo),
	TEST(test_mode_char_device),
	TEST(test_mode_block_device),
	TEST(test_mode_socket),
	TEST(test_mode_from_stat),
	TEST(test_mode_no_permissions),
	TEST(test_mode_all_permissions),
	TEST(test_mode_each_bit),
	TEST(test_mode_common),
	TEST(test_mode_setuid),
	TEST(test_mode_setuid_no_execute),
	TEST(test_mode_setgid),
	TEST(test_mode_setgid_no_execute),
	TEST(test_mode_sticky),
	TEST(test_mode_sticky_no_execute),
	TEST(test_mode_all_special),
	TEST(test_mode_terminated),
	TEST(test_mode_null_out),
	/* ls_formatTime */
	TEST(test_time_now),
	TEST(test_time_one_month),
	TEST(test_time_two_digit_day),
	TEST(test_time_local_zone),
	TEST(test_time_just_recent),
	TEST(test_time_old),
	TEST(test_time_nine_months),
	TEST(test_time_exactly_six_months),
	TEST(test_time_future),
	TEST(test_time_matches_strftime),
	TEST(test_time_same_width),
	TEST(test_time_null_out),
	TEST(test_time_zero_size),
	TEST(test_time_small_buffer),
	/* ls_listPath: short format */
	TEST(test_list_one_per_line),
	TEST(test_list_single_line),
	TEST(test_list_show_all),
	TEST(test_list_show_all_single_line),
	TEST(test_list_sorted),
	TEST(test_list_only_hidden),
	TEST(test_list_empty_dir),
	TEST(test_list_empty_dir_show_all),
	TEST(test_list_not_recursive),
	TEST(test_list_subdirectory),
	TEST(test_list_relative),
	TEST(test_list_trailing_slash),
	/* ls_listPath: headers */
	TEST(test_list_header),
	TEST(test_list_header_relative),
	TEST(test_list_header_empty_dir),
	TEST(test_list_header_long),
	/* ls_listPath: files */
	TEST(test_list_file),
	TEST(test_list_file_relative),
	TEST(test_list_file_no_header),
	TEST(test_list_hidden_file_by_name),
	TEST(test_list_file_long),
	/* ls_listPath: symbolic links */
	TEST(test_list_symlink_short),
	TEST(test_list_symlink_long),
	TEST(test_list_broken_symlink),
	TEST(test_list_symlink_to_dir_followed),
	TEST(test_list_symlink_to_dir_long),
	/* ls_listPath: long format */
	TEST(test_long_empty_dir),
	TEST(test_long_total),
	TEST(test_long_one_line_each),
	TEST(test_long_on_terminal),
	TEST(test_long_show_all),
	TEST(test_long_fields),
	TEST(test_long_exact_line),
	TEST(test_long_aligned),
	TEST(test_long_old_time),
	TEST(test_long_fifo),
	TEST(test_long_link_count),
	/* ls_listPath: errors */
	TEST(test_list_missing),
	TEST(test_list_missing_header_long),
	TEST(test_list_not_a_directory),
	TEST(test_list_empty_path),
	TEST(test_list_unreadable_dir),
	TEST(test_list_unsearchable_dir_long),
	TEST(test_list_null_path),
	TEST(test_list_null_opts),
	TEST(test_list_null_out),
	/* the ls program */
	TEST(test_program_matches_system),
	TEST(test_program_show_all_matches_system),
	TEST(test_program_no_path_matches_system),
	TEST(test_program_several_paths_match_system),
	TEST(test_program_sorts_paths),
	TEST(test_program_sorting_matches_system),
	TEST(test_program_missing_path),
	TEST(test_program_missing_and_present),
	TEST(test_program_bad_option),
	TEST(test_program_long_matches_system),
};

int main(void){
	return RUN_TESTS(tests);
}
