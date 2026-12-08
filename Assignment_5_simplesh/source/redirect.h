/**
 * author: Emilio Scott <escott15@calpoly.edu>
 * date: 2026-12-07
 * file: redirect.h
 *
 * standard input / output redirection for simplesh.
 *
 * every function here changes the file descriptors of the process that calls
 * it. for programs (ls, wc, cat, ...) the shell calls them in the child,
 * after fork and before exec. the program that gets exec'd never knows its
 * input or output was moved: it just reads fd 0 and writes fd 1 like always.
 *
 * built-ins (cd, status, exit) run inside the shell with no child, so the
 * shell wraps them in redirect_save / redirect_restore to get its own input
 * and output back afterwards.
 */
#ifndef REDIRECT_H
#define REDIRECT_H

#include <stdbool.h>

#include "ints.h"

#define REDIRECT_NULL_DEVICE "/dev/null"	/* background stdin default */
#define REDIRECT_OUT_MODE 0644				/* rw-r--r-- before the umask */

/**
 * redirect_input - opens path for reading only and makes it standard input
 * path: file to read from
 *
 * on failure prints "simplesh: cannot open <path> for input" to stderr
 *
 * return: 0 = success, -1 = the file could not be opened or duplicated
 */
i32 redirect_input(const char *path);

/**
 * redirect_output - opens path for writing only and makes it standard
 *					 output. the file is created if it does not exist and
 *					 truncated if it does
 * path: file to write to
 *
 * on failure prints "simplesh: cannot open <path> for output" to stderr
 *
 * return: 0 = success, -1 = the file could not be opened or duplicated
 */
i32 redirect_output(const char *path);

/**
 * redirect_apply - applies every redirection one command asked for
 * infile: file after '<', or NULL if there was none
 * outfile: file after '>', or NULL if there was none
 * background: true if the command ends in '&'. a background command with no
 *			   infile reads from /dev/null so it can't steal the terminal
 *
 * return: 0 = success, -1 = a file could not be opened (message printed)
 */
i32 redirect_apply(const char *infile, const char *outfile, bool background);

/**
 * redirect_save - keeps copies of the current standard input and output.
 *				   the shell uses this around a built-in (cd, status, exit)
 *				   that has a redirect: built-ins run in the shell's own
 *				   process, so after the built-in the shell must get its
 *				   own input and output back with redirect_restore
 * saved: saved[0] gets a copy of stdin, saved[1] a copy of stdout
 *
 * return: 0 = success, -1 = saved is NULL or a copy couldn't be made
 */
i32 redirect_save(int saved[2]);

/**
 * redirect_restore - puts back the standard input and output saved by
 *					  redirect_save and closes the copies. stdout is flushed
 *					  first, so text written during the redirect goes to the
 *					  redirect's file
 * saved: the copies from redirect_save
 *
 * return: 0 = success, -1 = saved is NULL or a descriptor couldn't be put back
 */
i32 redirect_restore(int saved[2]);

#endif /* REDIRECT_H */
