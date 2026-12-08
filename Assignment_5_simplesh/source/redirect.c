/**
 * author: Emilio Scott <escott15@calpoly.edu>
 * date: 2026-12-07
 * file: redirect.c
 *
 * standard input / output redirection for simplesh. see redirect.h
 */
#define _XOPEN_SOURCE 700

#include <stdio.h>
#include <fcntl.h>
#include <unistd.h>

#include "redirect.h"

/* opens path with flags and moves it onto target_fd. return: 0 or -1 */
static i32 redirect_to(const char *path, int flags, int target_fd){
	int fd = open(path, flags, REDIRECT_OUT_MODE);
	if (fd < 0){
		return -1;
	}
	/* fd already is the target (possible if target_fd was closed) */
	if (fd == target_fd){
		return 0;
	}
	if (dup2(fd, target_fd) < 0){
		close(fd);
		return -1;
	}
	/* the copy on target_fd stays open; the original isn't needed */
	close(fd);
	return 0;
}

i32 redirect_input(const char *path){
	if (path == NULL){
		return -1;
	}
	if (redirect_to(path, O_RDONLY, STDIN_FILENO) < 0){
		fprintf(stderr, "simplesh: cannot open %s for input\n", path);
		return -1;
	}
	return 0;
}

i32 redirect_output(const char *path){
	if (path == NULL){
		return -1;
	}
	if (redirect_to(path, O_WRONLY | O_CREAT | O_TRUNC, STDOUT_FILENO) < 0){
		fprintf(stderr, "simplesh: cannot open %s for output\n", path);
		return -1;
	}
	return 0;
}

i32 redirect_apply(const char *infile, const char *outfile, bool background){
	if (infile != NULL){
		if (redirect_input(infile) < 0){
			return -1;
		}
	} else if (background){
		/* background jobs must not read from the terminal */
		if (redirect_input(REDIRECT_NULL_DEVICE) < 0){
			return -1;
		}
	}

	if (outfile != NULL){
		if (redirect_output(outfile) < 0){
			return -1;
		}
	}
	return 0;
}

i32 redirect_save(int saved[2]){
	if (saved == NULL){
		return -1;
	}
	/* anything already buffered belongs to the old stdout */
	fflush(stdout);
	saved[0] = dup(STDIN_FILENO);
	saved[1] = dup(STDOUT_FILENO);
	if (saved[0] < 0 || saved[1] < 0){
		if (saved[0] >= 0){
			close(saved[0]);
		}
		if (saved[1] >= 0){
			close(saved[1]);
		}
		return -1;
	}
	return 0;
}

i32 redirect_restore(int saved[2]){
	if (saved == NULL){
		return -1;
	}
	/* text the built-in printed goes to the redirect's file, not the
	 * terminal, so flush it before stdout is put back */
	fflush(stdout);
	i32 result = 0;
	if (dup2(saved[0], STDIN_FILENO) < 0 || dup2(saved[1], STDOUT_FILENO) < 0){
		result = -1;
	}
	close(saved[0]);
	close(saved[1]);
	return result;
}
