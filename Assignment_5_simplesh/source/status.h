/**
 * author: Emilio Scott <escott15@calpoly.edu>
 * date: 2026-12-02
 * file: status.h
 *
 * the status built-in command of simplesh.
 *
 * status runs as a function inside the shell, not as a separate program,
 * because the last status lives in the shell's own memory (Shell.lastStatus)
 * and a child process can't read it.
 *
 * usage: status
 * prints: "<exit value>" or "terminated by signal <n>" for the last
 *		   foreground process (0 if none has run yet)
 */
#ifndef STATUS_H
#define STATUS_H

#include <stddef.h>
#include <stdio.h>

#include "ints.h"

#define STATUS_TEXT_MAX 64				/* big enough for any message */

/**
 * status_format - writes the message status prints for a wait status
 * wstatus: wait status filled in by waitpid
 * out: buffer for the message, without a newline
 * size: size of out
 *
 * return: 0 = success, -1 = out is NULL or too small
 */
i32 status_format(int wstatus, char *out, size_t size);

/**
 * status_builtin - the whole status command: prints the message for
 *					wstatus and a newline, then flushes
 * wstatus: wait status of the last foreground process
 * out: stream to print to (the shell passes stdout)
 *
 * return: 0 = success, -1 = out is NULL or the message couldn't be written
 */
i32 status_builtin(int wstatus, FILE *out);

#endif /* STATUS_H */
