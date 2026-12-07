/**
 * auhtor: Emilio Scott <escott15@calpoly.edu>
 * date: 2026-12-02
 * file: main.c
 *
 * entry point of program for simplesh
 */

#include <stdio.h>
#include <syscall.h>
#include <unistd.h>

#include "cd.h"
#include "ls.h"
#include "status.h"
#include "exit.h"
#include "ints.h"
#include "simplesh.h"



/* entry point of program */
int main(int argc, char *argv[]){
	u8 init_cmd_flag = 0;
	if (argc < 0){
	 init_cmd_flag = 1;
	}

	/* set buffer for commands */
	char buf[BUFFER_MAX];
	/* array of pointers to string literalsto be parsed commands */
	char *cmds[CMD_ARG_MAX];
	/*begin program */

	/**
	 * ADD FIRST CHECK HERE
	 */
	if (init_cmd_flag){

	}
	printf("welcome to simplesh!\n");
	printf("Usage: commmand [arg1 arg2 ...] [< input file ] [>output file]\n");

	/**
	 * implementation: we need set a buffer for each line, call the command,
	 * wait for command to return
	 */

	for (;;){
		write(STDOUT_FILENO, ": ",CMD_LINE_START_LEN);
		if (fgets(buf, sizeof(buf), stdin) == NULL){
			perror("fgets failed\n");
			return -1;
		}

		/* call to helper function to parse commands */
		simplesh_parseCommand(buf, cmds, (ssize_t)BUFFER_MAX, (ssize_t)CMD_ARG_MAX);

		/* go through each command and identify */
	}
	printf("Exiting simplesh...\n");

	return 0;
}
