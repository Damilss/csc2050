/**
 * author: Emilio Scott <escott15@Calpoly.edu>
 * date: 2026-12-03
 * file: simplesh.c
 *
 * simple shell program; Includes the entry point for program
 *
 * Command line Usage:
 *		command [arg1 arg2 ...] [< input_file] [> output_file] [&]
 *
 * cd, status, and exit are built-ins: functions (cd.c, status.c, exit.c)
 * the shell calls in its own process, since they change or read the shell's
 * own state. ls is our own program (ls.c), run with fork + exec from the
 * directory simplesh is in. every other command is run with execvp, which
 * looks it up in PATH.
 *
 * NOTE: CORRECT SYNTAX MUST BE USED AND FOLLOW USAGE
 */
#define _XOPEN_SOURCE 700

#include <stddef.h>
#include <stdio.h>
#include <unistd.h>
#include <stdlib.h>
#include <errno.h>
#include <ctype.h>
#include <string.h>
#include <stdbool.h>
#include <signal.h>
#include <time.h>
#include <sys/types.h>
#include <sys/wait.h>


#include "simplesh.h"
#include "ints.h"
#include "cd.h"
#include "status.h"
#include "exit.h"
#include "redirect.h"

ssize_t dyn_get_line(int fd, char **buffer, size_t *capacity){
	if (buffer == NULL || capacity == NULL){
		return -1;
	}
	size_t length = 0;
	char cur;
	ssize_t status;
	/* check if buffer doesn't exist or doesn't have any capacity */
	if (*buffer == NULL || *capacity== 0){
		void *temp= realloc(*buffer, DYN_INITAL_CAPACITY);

		if (temp == NULL){
			return -1;
		}
		*buffer = (char*)temp;
		*capacity = (size_t)DYN_INITAL_CAPACITY;
	}

	for(;;){
		status = read(fd, &cur, CUR_LEN);
		if (status < 0){
			/* interrupted by a signal before reading anything: try again */
			if (errno == EINTR){
				continue;
			}
			return -1;
		}
		/* EOF */
		if (status == 0){
			break;
		}

		/* if length has grown capacity realloc and reassign */
		if ( length + 1 >= *capacity){
			void *temp = realloc(*buffer, DBL_CAPACITY(*capacity));

			if (temp == NULL){
				return -1;
			}

			*buffer = (char*)temp;
			*capacity = DBL_CAPACITY(*capacity);
		}

		/* add character to buffer */
		(*buffer)[length++] = cur;

		/* stop after the newline: the rest belongs to the next line */
		if (IS_NEWLINE(cur)){
			break;
		}
	}
	(*buffer)[length] = '\0';

	return length;
}

ssize_t get_line(int fd, char *buf, size_t capacity){
	/* you need at least two bytes to store one char */
	if (buf == NULL || capacity < 2){
		return -1;
	}
	size_t length = 0;
	char cur;

	/* -1 accounts for null character */
	while (length < capacity - 1){
		ssize_t nBytes = read(fd, &cur, CUR_LEN);
		if (nBytes < 0){
			/* interrupted by a signal before reading anything: try again */
			if (errno == EINTR){
				continue;
			}
			return -1;
		}
		/* EOF */
		if (nBytes == 0){
			break;
		}
		buf[length++] = cur;
		/* stop after the newline: the rest belongs to the next line */
		if (IS_NEWLINE(cur)){
			break;
		}
	}
	buf[length] = '\0';
	return length;
}

ssize_t simplesh_parseCommand(
		const char *buf, char *returnCmds[],
		const ssize_t bufsize, const ssize_t cmdCapacity
		){
	if (buf == NULL || returnCmds == NULL || cmdCapacity <= 0 || bufsize <= 0){
		return -1;
	}
	/* word buffer for each command */
	char word[BUFFER_MAX];
	/* word counter starts at the 0th index */
	ssize_t wordCounter = 0;
	/* cmd counters starts at the 0th index */
	ssize_t cmdCounter = 0;
	/* counter for buffer */
	ssize_t bufferCounter = 0;
	/* for the word_handled flag, we can check if wordCounter == 0 as our flag,
	 * that's what we'll indicate to us whether word has been handled */
	char cur;
	cur = buf[bufferCounter];
	while (! IS_NULL(cur) && cmdCounter < cmdCapacity){
		while (! (isspace((unsigned char)cur) || IS_NEWLINE(cur) || IS_NULL(cur))){
			/* increment through each char and add it to word */
			word[wordCounter++] = cur;
			cur = buf[++bufferCounter];
		}

		if (wordCounter > 0){
		strncpy(returnCmds[cmdCounter], word, wordCounter);
		/* null terminate the command */
		returnCmds[cmdCounter++][wordCounter] = '\0';
		wordCounter = 0;
		}
		/* don't step past the end of a line that has no newline */
		if (! IS_NULL(cur)){
			cur = buf[++bufferCounter];
		}
	}
	return cmdCounter;
}

bool simplesh_isBlankOrComment(char *words[], ssize_t count){
	if (words == NULL || count <= 0){
		return true;
	}
	return words[0][0] == '#';
}

i32 simplesh_buildCommand(char *words[], u32 count, Command *cmd){
	if (words == NULL || cmd == NULL){
		return -1;
	}
	cmd->argc = 0;
	cmd->infile = NULL;
	cmd->outfile = NULL;
	cmd->background = false;

	/* '&' only means background when it is the very last word */
	u32 end = count;
	if (end > 0 && strcmp(words[end - 1], "&") == 0){
		cmd->background = true;
		end--;
	}

	for (u32 i = 0; i < end; i++){
		bool isIn = strcmp(words[i], "<") == 0;
		bool isOut = strcmp(words[i], ">") == 0;

		if (isIn || isOut){
			/* the file name is the next word */
			if (i + 1 >= end){
				fprintf(stderr, "simplesh: missing file name after %s\n",
						words[i]);
				return -1;
			}
			if (isIn){
				cmd->infile = words[++i];
			} else {
				cmd->outfile = words[++i];
			}
		} else if (cmd->argc < 1 + CMD_ARG_MAX){
			cmd->argv[cmd->argc++] = words[i];
		}
	}
	/* exec needs the argument list to end with NULL */
	cmd->argv[cmd->argc] = NULL;
	return 0;
}

/* built-ins: functions run inside the shell */
static const char *const BUILTINS[] = { "cd", "status", "exit" };
#define NBUILTINS (sizeof(BUILTINS) / sizeof(BUILTINS[0]))

/* our own programs, run from the directory simplesh is in */
static const char *const OWN_PROGRAMS[] = { "ls" };
#define NOWN_PROGRAMS (sizeof(OWN_PROGRAMS) / sizeof(OWN_PROGRAMS[0]))

/* true if name is one of the count names in list */
static bool simplesh_inList(const char *name, const char *const list[],
		size_t count){
	if (name == NULL){
		return false;
	}
	for (size_t i = 0; i < count; i++){
		if (strcmp(name, list[i]) == 0){
			return true;
		}
	}
	return false;
}

bool simplesh_isBuiltin(const char *name){
	return simplesh_inList(name, BUILTINS, NBUILTINS);
}

bool simplesh_isOwnProgram(const char *name){
	return simplesh_inList(name, OWN_PROGRAMS, NOWN_PROGRAMS);
}

i32 simplesh_describeStatus(int wstatus, char *out, size_t size){
	if (out == NULL || size == 0){
		return -1;
	}
	int written;
	if (WIFSIGNALED(wstatus)){
		written = snprintf(out, size, "terminated by signal %d",
				WTERMSIG(wstatus));
	} else {
		written = snprintf(out, size, "exit value %d", WEXITSTATUS(wstatus));
	}
	if (written < 0 || (size_t)written >= size){
		return -1;
	}
	return 0;
}

i32 simplesh_dirOf(const char *path, char *out, size_t size){
	if (path == NULL || out == NULL || size == 0){
		return -1;
	}
	const char *slash = strrchr(path, '/');
	int written;
	if (slash == NULL){
		/* no directory part: it's relative to the current directory */
		written = snprintf(out, size, ".");
	} else if (slash == path){
		/* "/simplesh": the directory is the root */
		written = snprintf(out, size, "/");
	} else {
		written = snprintf(out, size, "%.*s", (int)(slash - path), path);
	}
	if (written < 0 || (size_t)written >= size){
		return -1;
	}
	return 0;
}

i32 simplesh_findProgramDir(const char *argv0, char *out, size_t size){
	char exe[PATH_MAX];

	/* Linux: the kernel knows the full path of the running program */
	ssize_t len = readlink("/proc/self/exe", exe, sizeof(exe) - 1);
	if (len > 0){
		exe[len] = '\0';
	} else if (argv0 == NULL || realpath(argv0, exe) == NULL){
		return -1;
	}
	return simplesh_dirOf(exe, out, size);
}

i32 simplesh_init(Shell *sh, const char *argv0){
	if (sh == NULL){
		return -1;
	}
	sh->lastStatus = 0;
	sh->bgRunning = 0;
	if (getcwd(sh->launchDir, sizeof(sh->launchDir)) == NULL){
		return -1;
	}
	if (simplesh_findProgramDir(argv0, sh->programDir,
				sizeof(sh->programDir)) < 0){
		return -1;
	}
	return 0;
}

i32 simplesh_setupSignals(void){
	struct sigaction ignore;
	memset(&ignore, 0, sizeof(ignore));
	ignore.sa_handler = SIG_IGN;
	sigemptyset(&ignore.sa_mask);
	return sigaction(SIGINT, &ignore, NULL) < 0 ? -1 : 0;
}

/* runs in the child: sets everything up and execs. never returns */
static void simplesh_child(const Shell *sh, const Command *cmd){
	const char *name = cmd->argv[0];

	/* foreground commands can be stopped with CTRL-C again. background
	 * ones keep ignoring it, inherited from the shell */
	if (! cmd->background){
		struct sigaction dfl;
		memset(&dfl, 0, sizeof(dfl));
		dfl.sa_handler = SIG_DFL;
		sigemptyset(&dfl.sa_mask);
		sigaction(SIGINT, &dfl, NULL);
	}

	/* redirects go after fork and before exec */
	if (redirect_apply(cmd->infile, cmd->outfile, cmd->background) < 0){
		_exit(SIMPLESH_FAIL_STATUS);
	}

	if (simplesh_isOwnProgram(name)){
		char path[PATH_MAX];
		int written = snprintf(path, sizeof(path), "%s/%s",
				sh->programDir, name);
		if (written > 0 && (size_t)written < sizeof(path)){
			execv(path, cmd->argv);
		}
	} else {
		/* execvp searches PATH, the same way bash finds commands */
		execvp(name, cmd->argv);
	}

	/* exec only returns if it failed */
	if (errno == ENOENT){
		fprintf(stderr, "%s: no such file or directory\n", name);
	} else {
		fprintf(stderr, "%s: %s\n", name, strerror(errno));
	}
	_exit(SIMPLESH_FAIL_STATUS);
}

pid_t simplesh_launch(const Shell *sh, const Command *cmd){
	if (sh == NULL || cmd == NULL || cmd->argc == 0){
		return -1;
	}
	/* anything still in stdout's buffer would print twice: once from us,
	 * once from the child's copy of the buffer */
	fflush(stdout);
	fflush(stderr);

	pid_t pid = fork();
	if (pid < 0){
		perror("simplesh: fork");
		return -1;
	}
	if (pid == 0){
		simplesh_child(sh, cmd);
	}
	return pid;
}

i32 simplesh_waitForeground(pid_t pid, int *wstatus){
	if (wstatus == NULL){
		return -1;
	}
	while (waitpid(pid, wstatus, 0) < 0){
		if (errno != EINTR){
			return -1;
		}
	}
	return 0;
}

i32 simplesh_reapBackground(FILE *out){
	i32 reaped = 0;
	int wstatus;
	pid_t pid;
	char text[STATUS_DESC_MAX];

	/* WNOHANG: only collect children that are already done */
	while ((pid = waitpid(-1, &wstatus, WNOHANG)) > 0){
		simplesh_describeStatus(wstatus, text, sizeof(text));
		if (out != NULL){
			fprintf(out, "background pid %d is done: %s\n", (int)pid, text);
			fflush(out);
		}
		reaped++;
	}
	return reaped;
}

i32 simplesh_reportBackground(Shell *sh, FILE *out){
	if (sh == NULL){
		return -1;
	}
	i32 reaped = simplesh_reapBackground(out);

	/* nothing finished yet, but jobs are running: one may be in the middle
	 * of dying (e.g. a foreground "kill" just signalled it). check again a
	 * few times, 1 ms apart, before giving up until the next prompt */
	struct timespec oneMs = { 0, 1000000L };
	for (int i = 0; reaped == 0 && sh->bgRunning > 0 && i < BG_SETTLE_MS; i++){
		nanosleep(&oneMs, NULL);
		reaped = simplesh_reapBackground(out);
	}

	sh->bgRunning = (u32)reaped > sh->bgRunning ? 0 : sh->bgRunning - (u32)reaped;
	return reaped;
}

i32 simplesh_runBuiltin(Shell *sh, const Command *cmd){
	if (sh == NULL || cmd == NULL || cmd->argc == 0
			|| ! simplesh_isBuiltin(cmd->argv[0])){
		return SIMPLESH_ERROR;
	}
	const char *name = cmd->argv[0];

	/* no child here, so a redirect moves the shell's own input/output:
	 * keep copies to put back once the built-in is done */
	bool redirected = cmd->infile != NULL || cmd->outfile != NULL;
	int saved[2];
	if (redirected){
		if (redirect_save(saved) < 0){
			perror("simplesh: dup");
			return SIMPLESH_CONTINUE;
		}
		if (redirect_apply(cmd->infile, cmd->outfile, false) < 0){
			/* the file couldn't be opened: don't run it, status is 1 */
			redirect_restore(saved);
			sh->lastStatus = SIMPLESH_FAIL_STATUS << 8;
			return SIMPLESH_CONTINUE;
		}
	}

	i32 result = SIMPLESH_CONTINUE;
	if (strcmp(name, "cd") == 0){
		cd_builtin((int)cmd->argc, cmd->argv);
	} else if (strcmp(name, "status") == 0){
		status_builtin(sh->lastStatus, stdout);
	} else {
		exit_builtin(sh->launchDir);
		result = SIMPLESH_EXIT;
	}

	if (redirected){
		redirect_restore(saved);
	}
	return result;
}

i32 simpleshHandler(char *cmdsv[], u32 cmdc, Shell *sh){
	if (cmdsv == NULL || sh == NULL){
		return SIMPLESH_ERROR;
	}
	/* blank lines and comments: just prompt again */
	if (simplesh_isBlankOrComment(cmdsv, (ssize_t)cmdc)){
		return SIMPLESH_CONTINUE;
	}

	Command cmd;
	if (simplesh_buildCommand(cmdsv, cmdc, &cmd) < 0){
		sh->lastStatus = SIMPLESH_FAIL_STATUS << 8;	/* exit value 1 */
		return SIMPLESH_CONTINUE;
	}
	/* a line like "&" or "> out" alone has no command to run */
	if (cmd.argc == 0){
		return SIMPLESH_CONTINUE;
	}

	/* cd, status, exit: run as functions in the shell itself */
	if (simplesh_isBuiltin(cmd.argv[0])){
		return simplesh_runBuiltin(sh, &cmd);
	}

	pid_t pid = simplesh_launch(sh, &cmd);
	if (pid < 0){
		sh->lastStatus = SIMPLESH_FAIL_STATUS << 8;
		return SIMPLESH_CONTINUE;
	}

	if (cmd.background){
		sh->bgRunning++;
		printf("background pid is %d\n", (int)pid);
		fflush(stdout);
		return SIMPLESH_CONTINUE;
	}

	int wstatus;
	if (simplesh_waitForeground(pid, &wstatus) < 0){
		perror("simplesh: waitpid");
		return SIMPLESH_CONTINUE;
	}

	/* a foreground command killed by a signal (like CTRL-C) is reported
	 * right away */
	if (WIFSIGNALED(wstatus)){
		char text[STATUS_DESC_MAX];
		simplesh_describeStatus(wstatus, text, sizeof(text));
		printf("%s\n", text);
		fflush(stdout);
	}

	sh->lastStatus = wstatus;
	return SIMPLESH_CONTINUE;
}

#ifndef SIMPLESH_NO_MAIN
/* entry point of program */
int main(int argc, char *argv[]){
	(void)argc;
	Shell sh;

	if (simplesh_init(&sh, argv[0]) < 0){
		perror("simplesh: could not start");
		return 1;
	}
	if (simplesh_setupSignals() < 0){
		perror("simplesh: sigaction");
		return 1;
	}

	/* set buffer for commands */
	char buf[BUFFER_MAX];
	/* the actual memory for the words: one row per word */
	static char storage[CMD_WORD_MAX][BUFFER_MAX];
	/* array of pointers, one to each row */
	char *cmds[CMD_WORD_MAX];
	for (size_t i = 0; i < CMD_WORD_MAX; i++){
		cmds[i] = storage[i];
	}

	/* the banner only shows for a person typing, so the output of a test
	 * script piped into simplesh matches the assignment's example */
	bool interactive = isatty(STDIN_FILENO);
	if (interactive){
		printf("welcome to simplesh!\n");
		printf("Usage: command [arg1 arg2 ...] [< input_file] [> output_file] [&]\n");
	}

	for (;;){
		/* report background commands that finished since the last prompt */
		simplesh_reportBackground(&sh, stdout);

		printf(SIMPLESH_PROMPT);
		fflush(stdout);

		ssize_t length = get_line(STDIN_FILENO, buf, sizeof(buf));
		if (length == 0){
			/* EOF (CTRL-D, or the end of a piped script): leave like exit */
			if (interactive){
				printf("\n");
			}
			exit_builtin(sh.launchDir);
			break;
		}
		if (length < 0){
			perror("simplesh: read");
			exit_builtin(sh.launchDir);
			break;
		}

		/* call to helper function to parse commands. Function returns very
		 * similarly to a regular *argv[] in main */
		ssize_t cmdc = simplesh_parseCommand(
				buf, cmds, (ssize_t)BUFFER_MAX,
				(ssize_t)CMD_WORD_MAX
				);
		if (cmdc < 0){
			continue;
		}

		if (simpleshHandler(cmds, (u32)cmdc, &sh) == SIMPLESH_EXIT){
			break;
		}
	}

	if (interactive){
		printf("Exiting simplesh...\n");
	}

	/* exit_builtin already put the shell back in its launch directory */
	return EXIT_SHELL_STATUS;
}
#endif /* SIMPLESH_NO_MAIN */
