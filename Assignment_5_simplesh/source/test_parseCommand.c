/**
 * author: Emilio Scott <escott15@calpoly.edu>
 * date: 2026-12-06
 * file: test_parseCommand.c
 *
 * tests for simplesh_parseCommand
 *
 * build + run:
 *   make build/test_parseCommand.out && ./build/test_parseCommand.out
 *   (or "make test" from the assignment directory to run every test)
 *
 * assumption: no error checking is needed on the syntax of the command line.
 * every line used here is well formed, the way the assignment describes it:
 *
 *   command [arg1 arg2 ...] [< input_file] [> output_file] [&]
 *
 * words are separated by exactly one space, there are no leading or trailing
 * spaces, and the line stays inside the limits (2048 characters, 512 words).
 * lines end in a newline, because that is what get_line leaves in the buffer.
 *
 * every test runs in its own child process, so a crash or an infinite loop in
 * one test is reported for that test and the rest still run.
 */
#define _POSIX_C_SOURCE 200809L

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <signal.h>
#include <unistd.h>
#include <sys/types.h>
#include <sys/wait.h>

#include "simplesh.h"
#define NSLOTS CMD_ARG_MAX		/* number of word slots the tests hand over */
#define SLOT_SIZE BUFFER_MAX	/* bytes of storage behind each slot */
#define LINE_MAX_LEN 2048		/* longest command line in the assignment */
#define UNTOUCHED "<untouched>" /* what a slot holds before the call */
#define TIMEOUT_SECS 2

/* storage the parser copies words into, and the array of pointers to it */
static char storage[NSLOTS][SLOT_SIZE];
static char *cmds[NSLOTS];

/* number of failed checks in the current test */
static int failures = 0;

/* reset every slot so leftovers from another test can't make a check pass */
static void reset_slots(void){
	int i;
	for (i = 0; i < NSLOTS; i++){
		strcpy(storage[i], UNTOUCHED);
		cmds[i] = storage[i];
	}
}

/* shorthand: parse a line the same way main.c calls the parser */
static ssize_t parse(const char *line){
	return simplesh_parseCommand(line, cmds, (ssize_t)BUFFER_MAX, (ssize_t)NSLOTS);
}

#define EXPECT_COUNT(got, want) do { \
	ssize_t got_ = (got); \
	ssize_t want_ = (want); \
	if (got_ != want_){ \
		printf("    line %d: expected return %ld, got %ld\n", \
				__LINE__, (long)want_, (long)got_); \
		failures++; \
	} \
} while (0)

#define EXPECT_WORD(index, want) do { \
	if (strcmp(cmds[(index)], (want)) != 0){ \
		printf("    line %d: expected cmds[%d] = \"%s\", got \"%s\"\n", \
				__LINE__, (int)(index), (want), cmds[(index)]); \
		failures++; \
	} \
} while (0)

/* ---------- bad arguments to the function itself ---------- */

static void test_null_buf(void){
	EXPECT_COUNT(simplesh_parseCommand(NULL, cmds, BUFFER_MAX, NSLOTS), -1);
}

static void test_null_cmds(void){
	EXPECT_COUNT(simplesh_parseCommand("ls\n", NULL, BUFFER_MAX, NSLOTS), -1);
}

static void test_zero_bufsize(void){
	EXPECT_COUNT(simplesh_parseCommand("ls\n", cmds, 0, NSLOTS), -1);
}

static void test_zero_capacity(void){
	EXPECT_COUNT(simplesh_parseCommand("ls\n", cmds, BUFFER_MAX, 0), -1);
}

/* ---------- blank line ---------- */

/* the assignment allows blank lines: just enter, nothing else */
static void test_blank_line(void){
	EXPECT_COUNT(parse("\n"), 0);
}

/* ---------- command with no arguments ---------- */

static void test_ls(void){
	EXPECT_COUNT(parse("ls\n"), 1);
	EXPECT_WORD(0, "ls");
}

static void test_status(void){
	EXPECT_COUNT(parse("status\n"), 1);
	EXPECT_WORD(0, "status");
}

static void test_exit(void){
	EXPECT_COUNT(parse("exit\n"), 1);
	EXPECT_WORD(0, "exit");
}

/* the last line of piped input can end without a newline */
static void test_no_newline(void){
	EXPECT_COUNT(parse("ls"), 1);
	EXPECT_WORD(0, "ls");
}

/* ---------- command with arguments ---------- */

static void test_one_argument(void){
	EXPECT_COUNT(parse("ls -l\n"), 2);
	EXPECT_WORD(0, "ls");
	EXPECT_WORD(1, "-l");
}

static void test_cd_home(void){
	EXPECT_COUNT(parse("cd ~\n"), 2);
	EXPECT_WORD(0, "cd");
	EXPECT_WORD(1, "~");
}

static void test_two_arguments(void){
	EXPECT_COUNT(parse("kill -15 4941\n"), 3);
	EXPECT_WORD(0, "kill");
	EXPECT_WORD(1, "-15");
	EXPECT_WORD(2, "4941");
}

static void test_three_arguments(void){
	EXPECT_COUNT(parse("echo hello there world\n"), 4);
	EXPECT_WORD(0, "echo");
	EXPECT_WORD(1, "hello");
	EXPECT_WORD(2, "there");
	EXPECT_WORD(3, "world");
}

static void test_arguments_no_newline(void){
	EXPECT_COUNT(parse("ls -l /tmp"), 3);
	EXPECT_WORD(0, "ls");
	EXPECT_WORD(1, "-l");
	EXPECT_WORD(2, "/tmp");
}

/* a short word, then a longer one, then a shorter one again */
static void test_words_of_different_lengths(void){
	EXPECT_COUNT(parse("a longerword bb\n"), 3);
	EXPECT_WORD(0, "a");
	EXPECT_WORD(1, "longerword");
	EXPECT_WORD(2, "bb");
}

/* ---------- redirection ---------- */

static void test_output_redirect(void){
	EXPECT_COUNT(parse("ls > junk\n"), 3);
	EXPECT_WORD(0, "ls");
	EXPECT_WORD(1, ">");
	EXPECT_WORD(2, "junk");
}

static void test_input_redirect(void){
	EXPECT_COUNT(parse("wc < junk\n"), 3);
	EXPECT_WORD(0, "wc");
	EXPECT_WORD(1, "<");
	EXPECT_WORD(2, "junk");
}

static void test_input_then_output_redirect(void){
	EXPECT_COUNT(parse("wc < junk > out\n"), 5);
	EXPECT_WORD(0, "wc");
	EXPECT_WORD(1, "<");
	EXPECT_WORD(2, "junk");
	EXPECT_WORD(3, ">");
	EXPECT_WORD(4, "out");
}

static void test_output_then_input_redirect(void){
	EXPECT_COUNT(parse("wc > out < junk\n"), 5);
	EXPECT_WORD(0, "wc");
	EXPECT_WORD(1, ">");
	EXPECT_WORD(2, "out");
	EXPECT_WORD(3, "<");
	EXPECT_WORD(4, "junk");
}

static void test_arguments_then_redirect(void){
	EXPECT_COUNT(parse("ls -l /tmp > junk\n"), 5);
	EXPECT_WORD(0, "ls");
	EXPECT_WORD(1, "-l");
	EXPECT_WORD(2, "/tmp");
	EXPECT_WORD(3, ">");
	EXPECT_WORD(4, "junk");
}

/* ---------- background ---------- */

static void test_background(void){
	EXPECT_COUNT(parse("sleep 15 &\n"), 3);
	EXPECT_WORD(0, "sleep");
	EXPECT_WORD(1, "15");
	EXPECT_WORD(2, "&");
}

/* the whole general syntax in one line */
static void test_everything_at_once(void){
	EXPECT_COUNT(parse("wc -l < junk > out &\n"), 7);
	EXPECT_WORD(0, "wc");
	EXPECT_WORD(1, "-l");
	EXPECT_WORD(2, "<");
	EXPECT_WORD(3, "junk");
	EXPECT_WORD(4, ">");
	EXPECT_WORD(5, "out");
	EXPECT_WORD(6, "&");
}

/* ---------- the assignment's limits ---------- */

/* 512 one-letter words: the most arguments the shell has to support */
static void test_max_words(void){
	char line[LINE_MAX_LEN + 1];
	int i;
	int pos = 0;

	for (i = 0; i < CMD_ARG_MAX; i++){
		if (i > 0){
			line[pos++] = ' ';
		}
		line[pos++] = 'a' + (i % 26);
	}
	line[pos++] = '\n';
	line[pos] = '\0';

	EXPECT_COUNT(parse(line), CMD_ARG_MAX);
	for (i = 0; i < CMD_ARG_MAX; i++){
		char want[2] = { 'a' + (i % 26), '\0' };
		EXPECT_WORD(i, want);
	}
}

/* a 2048 character line: one command and one very long argument */
static void test_max_line_length(void){
	char line[LINE_MAX_LEN + 1];
	char want[LINE_MAX_LEN + 1];
	int arglen = LINE_MAX_LEN - (int)strlen("echo ") - 1;	/* -1 for the newline */

	memset(want, 'x', arglen);
	want[arglen] = '\0';

	strcpy(line, "echo ");
	strcat(line, want);
	strcat(line, "\n");

	EXPECT_COUNT(parse(line), 2);
	EXPECT_WORD(0, "echo");
	EXPECT_WORD(1, want);
}

/* ---------- things the call must leave alone ---------- */

/* slots after the last word should not be written to */
static void test_unused_slots_untouched(void){
	EXPECT_COUNT(parse("ls -l\n"), 2);
	EXPECT_WORD(2, UNTOUCHED);
	EXPECT_WORD(3, UNTOUCHED);
}

/* the shell parses one line after another into the same array */
static void test_called_twice(void){
	EXPECT_COUNT(parse("echo hello world\n"), 3);
	EXPECT_COUNT(parse("ls -l\n"), 2);
	EXPECT_WORD(0, "ls");
	EXPECT_WORD(1, "-l");
}

/* ---------- runner ---------- */

struct test {
	const char *name;
	void (*fn)(void);
};

#define TEST(fn) { #fn, fn }

static const struct test tests[] = {
	TEST(test_null_buf),
	TEST(test_null_cmds),
	TEST(test_zero_bufsize),
	TEST(test_zero_capacity),
	TEST(test_blank_line),
	TEST(test_ls),
	TEST(test_status),
	TEST(test_exit),
	TEST(test_no_newline),
	TEST(test_one_argument),
	TEST(test_cd_home),
	TEST(test_two_arguments),
	TEST(test_three_arguments),
	TEST(test_arguments_no_newline),
	TEST(test_words_of_different_lengths),
	TEST(test_output_redirect),
	TEST(test_input_redirect),
	TEST(test_input_then_output_redirect),
	TEST(test_output_then_input_redirect),
	TEST(test_arguments_then_redirect),
	TEST(test_background),
	TEST(test_everything_at_once),
	TEST(test_max_words),
	TEST(test_max_line_length),
	TEST(test_unused_slots_untouched),
	TEST(test_called_twice),
};

#define NTESTS ((int)(sizeof(tests) / sizeof(tests[0])))

/* runs one test in a child process. returns 1 if it passed, 0 otherwise */
static int run_test(const struct test *t){
	int status;
	pid_t pid;

	printf("[ RUN  ] %s\n", t->name);

	pid = fork();
	if (pid < 0){
		perror("fork");
		exit(1);
	}

	if (pid == 0){
		alarm(TIMEOUT_SECS);
		reset_slots();
		t->fn();
		_exit(failures == 0 ? 0 : 1);
	}

	if (waitpid(pid, &status, 0) < 0){
		perror("waitpid");
		exit(1);
	}

	if (WIFSIGNALED(status) && WTERMSIG(status) == SIGALRM){
		printf("[ HUNG ] %s (no return after %d seconds)\n", t->name, TIMEOUT_SECS);
		return 0;
	}
	if (WIFSIGNALED(status)){
		printf("[ CRASH] %s (%s)\n", t->name, strsignal(WTERMSIG(status)));
		return 0;
	}
	if (WEXITSTATUS(status) != 0){
		printf("[ FAIL ] %s\n", t->name);
		return 0;
	}

	printf("[  OK  ] %s\n", t->name);
	return 1;
}

int main(void){
	int passed = 0;
	int i;

	/* unbuffered, so a child's output is on screen before it can crash */
	setvbuf(stdout, NULL, _IONBF, 0);

	for (i = 0; i < NTESTS; i++){
		passed += run_test(&tests[i]);
	}

	printf("\n%d of %d tests passed\n", passed, NTESTS);

	return passed == NTESTS ? 0 : 1;
}
