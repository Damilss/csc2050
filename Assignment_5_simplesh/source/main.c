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
int main (int argc, char *argv[]){
	char buffer[BUFFER_MAX];
	char *cmd;

	printf("welcome to simplesh!\n");
	printf("Usage: commmand [arg1 arg2 ...] [< input file ] [>output file]\n");

	for (;;){
	printf(":");
	ssize_t n  = read(STDIN_FILENO, buffer, sizeof(buffer));

	}
	return 0;
}
