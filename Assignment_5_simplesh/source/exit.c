/**
 * author: Emilio Scott <escott15@calpoly.edu>
 * date: 2026-12-07
 * file: exit.c
 *
 * the exit built-in command, run inside the shell. see exit.h
 */
#define _XOPEN_SOURCE 700

#include <stdio.h>
#include <string.h>
#include <errno.h>
#include <unistd.h>

#include "exit.h"

i32 exit_builtin(const char *launchDir){
	if (launchDir != NULL && chdir(launchDir) < 0){
		fprintf(stderr, "simplesh: %s: %s\n", launchDir, strerror(errno));
	}
	return EXIT_SHELL_STATUS;
}
