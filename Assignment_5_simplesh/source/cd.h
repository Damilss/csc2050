/**
 * author: Emilio Scott <escott15@calpoly.edu>
 * date: 2026-12-02
 * file: cd.h
 *
 * the cd built-in command of simplesh.
 *
 * cd runs as a function inside the shell, not as a separate program: a
 * process can only change its own working directory, so cd has to run in
 * the shell's own process to move the shell.
 *
 * usage: cd [dir]
 *		cd			go to $HOME
 *		cd ~		go to $HOME
 *		cd ~/sub	go to $HOME/sub
 *		cd dir		go to dir
 */
#ifndef CD_H
#define CD_H

#include <stddef.h>

#include "ints.h"

#define CD_HOME_ENV "HOME"

/**
 * cd_target - works out which directory cd should change to
 * argc: number of words in argv (including "cd")
 * argv: the words of the command, argv[0] is "cd"
 * out: buffer the path is written to
 * size: size of out
 *
 * on failure prints a message starting with "cd: " to stderr
 *
 * return: 0 = success, -1 = too many arguments, HOME isn't set, the path is
 *		   too long, or a pointer argument is NULL
 */
i32 cd_target(int argc, char *const argv[], char *out, size_t size);

/**
 * cd_change - changes the working directory of the calling process
 * path: directory to change to
 *
 * on failure prints "cd: <path>: <reason>" to stderr
 *
 * return: 0 = success, -1 = chdir failed or path is NULL
 */
i32 cd_change(const char *path);

/**
 * cd_builtin - the whole cd command: cd_target, then cd_change. the shell
 *				calls this directly, so the shell itself moves
 * argc: number of words in argv (including "cd")
 * argv: the words of the command, argv[0] is "cd"
 *
 * return: 0 = success, -1 = the directory wasn't changed (message printed)
 */
i32 cd_builtin(int argc, char *const argv[]);

#endif /* CD_H */
