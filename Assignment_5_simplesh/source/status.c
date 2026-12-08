/**
 * author: Emilio Scott <escott15@calpoly.edu>
 * date: 2026-12-02
 * file: status.c
 *
 * the status built-in command, run inside the shell. see status.h
 */
#define _XOPEN_SOURCE 700

#include <stdio.h>
#include <sys/wait.h>

#include "status.h"

i32 status_format(int wstatus, char *out, size_t size){
	if (out == NULL || size == 0){
		return -1;
	}

	int written;
	if (WIFSIGNALED(wstatus)){
		written = snprintf(out, size, "terminated by signal %d",
				WTERMSIG(wstatus));
	} else {
		written = snprintf(out, size, "%d", WEXITSTATUS(wstatus));
	}

	if (written < 0 || (size_t)written >= size){
		return -1;
	}
	return 0;
}

i32 status_builtin(int wstatus, FILE *out){
	char message[STATUS_TEXT_MAX];

	if (out == NULL){
		return -1;
	}
	if (status_format(wstatus, message, sizeof(message)) < 0){
		return -1;
	}
	if (fprintf(out, "%s\n", message) < 0 || fflush(out) == EOF){
		return -1;
	}
	return 0;
}
