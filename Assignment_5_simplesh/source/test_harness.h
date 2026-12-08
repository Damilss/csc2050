/**
 * author: Emilio Scott <escott15@calpoly.edu>
 * date: 2026-12-07
 * file: test_harness.h
 *
 * the small test harness from test_parseCommand.c, shared by the other unit
 * tests so each file only holds its tests.
 *
 * every test runs in its own child process, so a crash or an infinite loop
 * in one test is reported for that test and the rest still run. a test can
 * also change its working directory, signals, or file descriptors without
 * affecting the next one.
 *
 * use:
 *	#define _XOPEN_SOURCE 700		(before any #include)
 *	#include "test_harness.h"
 *
 *	static void test_something(void){
 *		EXPECT_INT(add(1, 2), 3);
 *	}
 *	static const struct test tests[] = { TEST(test_something) };
 *	int main(void){ return RUN_TESTS(tests); }
 */
#ifndef TEST_HARNESS_H
#define TEST_HARNESS_H

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <signal.h>
#include <unistd.h>
#include <sys/types.h>
#include <sys/wait.h>

#define TIMEOUT_SECS 2

/* number of failed checks in the current test */
static int failures = 0;

#define EXPECT_INT(got, want) do { \
	long long got_ = (long long)(got); \
	long long want_ = (long long)(want); \
	if (got_ != want_){ \
		printf("    line %d: expected %s == %lld, got %lld\n", \
				__LINE__, #got, want_, got_); \
		failures++; \
	} \
} while (0)

#define EXPECT_STR(got, want) do { \
	const char *got_ = (got); \
	const char *want_ = (want); \
	if (got_ == NULL || want_ == NULL || strcmp(got_, want_) != 0){ \
		printf("    line %d: expected %s == \"%s\", got \"%s\"\n", \
				__LINE__, #got, want_ ? want_ : "(null)", \
				got_ ? got_ : "(null)"); \
		failures++; \
	} \
} while (0)

#define EXPECT_TRUE(cond) do { \
	if (! (cond)){ \
		printf("    line %d: expected %s to be true\n", __LINE__, #cond); \
		failures++; \
	} \
} while (0)

#define EXPECT_FALSE(cond) do { \
	if (cond){ \
		printf("    line %d: expected %s to be false\n", __LINE__, #cond); \
		failures++; \
	} \
} while (0)

#define EXPECT_NULL(ptr) do { \
	if ((ptr) != NULL){ \
		printf("    line %d: expected %s to be NULL\n", __LINE__, #ptr); \
		failures++; \
	} \
} while (0)

struct test {
	const char *name;
	void (*fn)(void);
};

#define TEST(fn) { #fn, fn }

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

/* runs every test; returns 0 if all passed, 1 otherwise (main's result) */
static int run_tests(const struct test *tests, int count){
	int passed = 0;

	/* unbuffered, so a child's output is on screen before it can crash */
	setvbuf(stdout, NULL, _IONBF, 0);

	for (int i = 0; i < count; i++){
		passed += run_test(&tests[i]);
	}

	printf("\n%d of %d tests passed\n", passed, count);
	return passed == count ? 0 : 1;
}

#define RUN_TESTS(tests) \
	run_tests((tests), (int)(sizeof(tests) / sizeof((tests)[0])))

#endif /* TEST_HARNESS_H */
