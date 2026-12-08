/**
 * author: Emilio Scott <escott15@calpoly.edu>
 * date: 2026-12-07
 * file: cd.c
 *
 * the cd built-in command, run inside the shell. see cd.h
 */
#define _XOPEN_SOURCE 700

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <errno.h>
#include <limits.h>
#include <unistd.h>

#include "cd.h"

#ifndef PATH_MAX
#define PATH_MAX 4096
#endif

i32 cd_target(int argc, char *const argv[], char *out, size_t size){
	if (argv == NULL || out == NULL || size == 0){
		return -1;
	}
	if (argc > 2){
		fprintf(stderr, "cd: too many arguments\n");
		return -1;
	}

	const char *arg = (argc < 2) ? "~" : argv[1];
	int written;

	if (arg[0] == '~' && (arg[1] == '\0' || arg[1] == '/')){
		const char *home = getenv(CD_HOME_ENV);
		if (home == NULL || home[0] == '\0'){
			fprintf(stderr, "cd: HOME not set\n");
			return -1;
		}
		/* "~" becomes HOME, "~/sub" becomes HOME/sub */
		written = snprintf(out, size, "%s%s", home, arg + 1);
	} else {
		written = snprintf(out, size, "%s", arg);
	}

	if (written < 0 || (size_t)written >= size){
		fprintf(stderr, "cd: path too long\n");
		return -1;
	}
	return 0;
}

i32 cd_change(const char *path){
	if (path == NULL){
		return -1;
	}
	if (chdir(path) < 0){
		fprintf(stderr, "cd: %s: %s\n", path, strerror(errno));
		return -1;
	}
	return 0;
}

i32 cd_builtin(int argc, char *const argv[]){
	char path[PATH_MAX];

	if (cd_target(argc, argv, path, sizeof(path)) < 0){
		return -1;
	}
	return cd_change(path);
}
