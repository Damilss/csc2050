/**
 * author: Emilio Scott <escott15@calpoly.edu>
 * date: 2026-12-02
 * file: exit.h
 *
 * the exit built-in command of simplesh.
 *
 * exit runs as a function inside the shell, not as a separate program: a
 * child process can't end its parent. exit_builtin gets the shell ready to
 * end (back in the directory it was launched from), then the shell's main
 * loop stops and main returns EXIT_SHELL_STATUS.
 *
 * usage: exit			(takes no arguments; any given are ignored)
 */
#ifndef EXIT_H
#define EXIT_H

#include "ints.h"

#define EXIT_SHELL_STATUS 0		/* exit status the shell ends with */

/**
 * exit_builtin - the exit command: changes back to the directory simplesh
 *				  was launched from, as the assignment requires
 * launchDir: the shell's working directory at startup
 *
 * on failure to change back prints "simplesh: <dir>: <reason>" to stderr;
 * the shell still exits
 *
 * return: EXIT_SHELL_STATUS (0), the status the shell exits with
 */
i32 exit_builtin(const char *launchDir);

#endif /* EXIT_H */
