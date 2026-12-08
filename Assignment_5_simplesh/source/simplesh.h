/**
 * author: Emilio Scott <escott15@calpoly.edu>
 * date: 2026-12-02
 * file: simplesh.h
 *
 * simplesh.h helper functions
 *
 * how one line is handled:
 *	1. get_line reads it one byte at a time, stopping at the newline
 *	2. simplesh_parseCommand splits it into words
 *	3. simpleshHandler skips blank lines and comments, then
 *	   simplesh_buildCommand pulls "<", ">", and "&" out of the words
 *	4. cd, status, exit: built-ins. simplesh_runBuiltin calls their
 *	   function (cd.c, status.c, exit.c) in the shell's own process, because
 *	   they change or read the shell's own state; no child is made
 *	5. everything else: simplesh_launch forks; the child redirects
 *	   (redirect.c) and execs
 *		- ls: our own program, found next to simplesh
 *		- anything else: execvp, which searches PATH like bash would
 *	6. foreground: simplesh_waitForeground waits for it
 *	   background: the pid is printed, and simplesh_reportBackground reports
 *	   it before a later prompt, once it's done
 */
#ifndef SIMPLESH_H
#define SIMPLESH_H

#include <stdbool.h>
#include <stdio.h>
#include <limits.h>
#include <sys/types.h>
#include <unistd.h>

#include "ints.h"

#ifndef PATH_MAX
#define PATH_MAX 4096
#endif

#define SIMPLESH_PROMPT ": "
#define CMD_LINE_START_LEN 2
#define CUR_LEN 1				/* current character length for get_line */
#define DYN_INITAL_CAPACITY 256 /* dynamic initial capacity */
#define DBL_CAPACITY(CAP) ((CAP)*2)
#define BUFFER_MAX 4096		/*static implementation for read() posix function */
#define CMD_ARG_MAX 512 /* most arguments a command can have (not counting
						 * the command itself) */
/* most words on one line: the command, 512 arguments, "<" file, ">" file,
 * and "&" */
#define CMD_WORD_MAX (1 + CMD_ARG_MAX + 2 + 2 + 1)
/* after a command, how long to wait for a background job that is already
 * dying (e.g. one a foreground kill just signalled), so its "done" message
 * comes before the next prompt like the assignment's example */
#define BG_SETTLE_MS 50
#define STATUS_DESC_MAX 64	/* "exit value N" / "terminated by signal N" */
#define KiB(num) ((num) << 10)
#define MiB(num) ((num) << 20)
#define GiB(num) ((num) << 30)
#define IS_NULL(c) (c == '\0')
#define IS_NEWLINE(c) (c == '\n')

/* what simpleshHandler tells main to do next */
#define SIMPLESH_ERROR -1
#define SIMPLESH_CONTINUE 0
#define SIMPLESH_EXIT 1

/* exit status the shell sets when a command can't be run, or a redirect
 * file can't be opened */
#define SIMPLESH_FAIL_STATUS 1

/**
 * one command line after the special words are pulled out:
 *		command [arg1 arg2 ...] [< input_file] [> output_file] [&]
 * every pointer points into the words from simplesh_parseCommand
 */
typedef struct {
	char *argv[1 + CMD_ARG_MAX + 1];	/* command + arguments + NULL */
	u32 argc;						/* number of words in argv */
	char *infile;					/* word after '<', NULL if none */
	char *outfile;					/* word after '>', NULL if none */
	bool background;				/* line ended in '&' */
} Command;

/* what the shell remembers between commands */
typedef struct {
	int lastStatus;					/* wait status of the last foreground
									 * process; starts as 0 (exit value 0) */
	char programDir[PATH_MAX];		/* directory holding our ls program */
	char launchDir[PATH_MAX];		/* working directory at startup */
	u32 bgRunning;					/* background jobs not yet reported */
} Shell;

/**
 * dyn_get_line - custom dynamic get_line function for simplesh. reads one
 *				  byte at a time and stops after the newline, so it never
 *				  takes input that belongs to the next command (or to a child
 *				  process reading the same input). grows the buffer as needed
 * fd: specified file descriptor to get line from
 * buffer: the buffer were going to put the read bytes in. may point to NULL,
 *		   then a buffer is allocated. caller frees it
 * capacity: capacity of buffer, updated when the buffer grows
 *
 * return: -1 = error, 0 = EOF, n = length of line (newline included)
 */
ssize_t dyn_get_line(int fd, char **buffer, size_t *capacity);
/**
 * get_line - custom static get_line function for simplesh, reads one byte at
 *			  a time and stops after the newline. a line longer than
 *			  capacity - 1 is cut there; the rest comes back on the next call
 * fd: specified file descriptor to get line from
 * buf: the buffer were going to use to put the read bytes
 * capacity: capacity of buf, the line is always '\0' terminated
 *
 * return: -1 = error, 0 = EOF, n = length of line (newline included)
 */
ssize_t get_line(int fd, char *buf, size_t capacity);

/**
 * simplesh_parseCommand - parses a buffer into an array of cmds + arguments.
 *				   cmds[0] is always the first command. followed by
 *				   everything else. whether that's a redirect, a flag, an
 *				   argument for a flag. etc
 * buf: the specified buffer to pull the raw characters from
 * returnCmds: the array of words for the command. every slot must already
 *			   point at BUFFER_MAX bytes of storage
 * bufsize: The maximum size of the buffer being checked
 * cmdCapacity: The number of slots in returnCmds; parsing stops when full
 *
 * return: the number of words found, -1 = bad arguments
 */
ssize_t simplesh_parseCommand(
		const char *buf, char *returnCmds[],
		const ssize_t bufsize, const ssize_t cmdCapacity
		);

/**
 * simplesh_isBlankOrComment - true for a line the shell should skip: no
 *							   words, or a first word starting with '#'
 * words: words from simplesh_parseCommand
 * count: number of words
 */
bool simplesh_isBlankOrComment(char *words[], ssize_t count);

/**
 * simplesh_buildCommand - sorts parsed words into a Command. "<" and ">"
 *						   take the next word as their file; "&" is special
 *						   only as the last word. all other words are the
 *						   command and its arguments, in order
 * words: words from simplesh_parseCommand
 * count: number of words
 * cmd: filled in. points into words, so words must outlive it
 *
 * on a "<" or ">" with no file after it prints
 * "simplesh: missing file name after <" (or >) to stderr
 *
 * return: 0 = success, -1 = NULL argument or missing redirect file
 */
i32 simplesh_buildCommand(char *words[], u32 count, Command *cmd);

/**
 * simplesh_isBuiltin - true if name is a built-in that runs as a function
 *						inside the shell: cd, status, exit
 * name: command name, may be NULL
 */
bool simplesh_isBuiltin(const char *name);

/**
 * simplesh_isOwnProgram - true if name is one of our own programs, run from
 *						   the directory simplesh is in instead of PATH: ls
 * name: command name, may be NULL
 */
bool simplesh_isOwnProgram(const char *name);

/**
 * simplesh_runBuiltin - runs cd, status, or exit in the shell's own process.
 *						 a redirect on the line is applied to the shell
 *						 around the built-in and undone afterwards; if its
 *						 file can't be opened the built-in doesn't run and
 *						 the last status becomes 1. '&' is ignored: built-ins
 *						 always run right away. built-ins don't change the
 *						 last status otherwise, since they aren't processes
 * sh: shell state (lastStatus for status, launchDir for exit)
 * cmd: the command; cmd->argv[0] must be cd, status, or exit
 *
 * return: SIMPLESH_EXIT for exit, SIMPLESH_CONTINUE otherwise,
 *		   SIMPLESH_ERROR = NULL argument or not a built-in
 */
i32 simplesh_runBuiltin(Shell *sh, const Command *cmd);

/**
 * simplesh_describeStatus - the text simplesh prints for a wait status:
 *							 "exit value N" or "terminated by signal N"
 * wstatus: wait status from waitpid
 * out: buffer for the text, STATUS_DESC_MAX is enough
 * size: size of out
 *
 * return: 0 = success, -1 = out is NULL or too small
 */
i32 simplesh_describeStatus(int wstatus, char *out, size_t size);

/**
 * simplesh_dirOf - copies the directory part of a path: "/a/b/simplesh"
 *					gives "/a/b", "/simplesh" gives "/", "simplesh" gives "."
 * path: the path
 * out: buffer for the directory
 * size: size of out
 *
 * return: 0 = success, -1 = NULL argument or out too small
 */
i32 simplesh_dirOf(const char *path, char *out, size_t size);

/**
 * simplesh_findProgramDir - finds the directory simplesh's executable is in,
 *							 where make puts the ls program. uses
 *							 /proc/self/exe, or realpath(argv0) without /proc
 * argv0: argv[0] of simplesh
 * out: buffer for the directory
 * size: size of out
 *
 * return: 0 = success, -1 = the directory couldn't be found
 */
i32 simplesh_findProgramDir(const char *argv0, char *out, size_t size);

/**
 * simplesh_init - sets up the shell's state: last status 0, the launch
 *				   directory, and the program directory
 * sh: state to fill in
 * argv0: argv[0] of simplesh
 *
 * return: 0 = success, -1 = sh is NULL or a directory couldn't be found
 */
i32 simplesh_init(Shell *sh, const char *argv0);

/**
 * simplesh_setupSignals - makes the shell ignore CTRL-C (SIGINT). children
 *						   inherit that; simplesh_launch gives foreground
 *						   children the default action back before exec, so
 *						   CTRL-C stops them but never the shell or a
 *						   background command
 *
 * return: 0 = success, -1 = sigaction failed
 */
i32 simplesh_setupSignals(void);

/**
 * simplesh_launch - forks and runs one program. in the child, before exec:
 *					 foreground commands get the default CTRL-C action back,
 *					 and the redirects are applied. if a redirect file can't be
 *					 opened or the command can't be found, the child prints
 *					 an error and exits with status 1
 * sh: shell state (program directory)
 * cmd: the command; cmd->argc must be at least 1
 *
 * return: pid of the child, -1 = bad argument or fork failed
 */
pid_t simplesh_launch(const Shell *sh, const Command *cmd);

/**
 * simplesh_waitForeground - waits for one child to finish
 * pid: the child
 * wstatus: where its wait status goes
 *
 * return: 0 = success, -1 = waitpid failed or wstatus is NULL
 */
i32 simplesh_waitForeground(pid_t pid, int *wstatus);

/**
 * simplesh_reapBackground - collects every finished child without waiting,
 *							 and prints "background pid N is done: exit
 *							 value N" (or "terminated by signal N") for each
 * out: stream to print to
 *
 * return: number of children collected
 */
i32 simplesh_reapBackground(FILE *out);

/**
 * simplesh_reportBackground - what main calls before each prompt. reaps
 *							   like simplesh_reapBackground; if background
 *							   jobs are still running and none had finished,
 *							   checks again for up to BG_SETTLE_MS, so a job
 *							   that was just killed is reported now instead
 *							   of one prompt late. sh->bgRunning goes down by
 *							   the number reported
 * sh: shell state
 * out: stream to print to
 *
 * return: number of children collected, -1 = sh is NULL
 */
i32 simplesh_reportBackground(Shell *sh, FILE *out);

/**
 * simpleshHandler - handles and sends the received commands and calles the
 *					 appropiate commands based of off the command input.
 *					 unknown commands are run from PATH; they never end the
 *					 shell
 * cmdsv: array of variables in order. Follows the command line usage
 *		   syntax:
 *				command [arg1 arg2 ...] [< input_file] [> output_file] [&]
 * cmdc: count of command arguments in cmdsv
 * sh: shell state; lastStatus is updated after every foreground program
 *	   (not after the built-ins cd, status, and exit)
 *
 * return: SIMPLESH_CONTINUE = prompt again, SIMPLESH_EXIT = the user ran
 *		   exit, SIMPLESH_ERROR = NULL argument
 */
i32 simpleshHandler(char *cmdsv[], u32 cmdc, Shell *sh);

#endif /* SIMPLESH_H */
