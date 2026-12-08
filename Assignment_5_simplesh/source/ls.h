/**
 * author: Emilio Scott <escott15@calpoly.edu>
 * date: 2026-12-02
 * file: ls.h
 *
 * helper functions for the ls command in simplesh.
 *
 * usage: ls [-l] [-a] [path ...]
 *		-l	long format: mode, links, owner, group, size, time, name
 *		-a	also show names starting with '.'
 *		path	directory to list (its contents) or file to list (itself).
 *			defaults to "." when no path is given
 *
 * like Unix ls, names are sorted, and they go one per line when standard
 * output isn't a terminal (so "ls > junk" puts one name on each line).
 *
 * exit status: 0 = everything listed, 1 = a directory couldn't be read,
 *				2 = bad option or a path that doesn't exist (same as GNU ls)
 */
#ifndef LS_H
#define LS_H

#include <stdbool.h>
#include <stdio.h>
#include <time.h>
#include <sys/types.h>

#include "ints.h"

#define LS_MODE_LEN 11				/* "drwxr-xr-x" plus '\0' */
#define LS_TIME_LEN 32				/* "Dec  7 22:04" or "Dec  7  2025" */
#define LS_SIX_MONTHS 15778476L		/* seconds in half a year (365.2425/2 days) */
#define LS_SEPARATOR "  "			/* between names on a terminal */

#define LS_EXIT_OK 0
#define LS_EXIT_MINOR 1				/* a directory could not be read */
#define LS_EXIT_SERIOUS 2			/* bad option, or a path doesn't exist */

typedef struct {
	bool longFormat;	/* -l */
	bool showAll;		/* -a */
	bool onePerLine;	/* output isn't a terminal: one name per line */
} LsOptions;

/**
 * ls_parseOptions - reads the leading "-l", "-a", "-la", ... words. option
 *					 words stop at the first word that doesn't start with
 *					 '-' (a lone "-" counts as a path), or after "--"
 * argc: number of words in argv
 * argv: the words, argv[0] is "ls"
 * opts: filled in with the options found. onePerLine is left alone
 *
 * on a bad option prints "ls: invalid option -- 'x'" to stderr
 *
 * return: index of the first path in argv (argc if there are none),
 *		   -1 = bad option or a NULL argument
 */
i32 ls_parseOptions(int argc, char *argv[], LsOptions *opts);

/**
 * ls_formatMode - writes the 10 character mode string ls -l shows, like
 *				   "drwxr-xr-x", including setuid/setgid/sticky letters
 * mode: st_mode from stat
 * out: buffer of at least LS_MODE_LEN bytes
 */
void ls_formatMode(mode_t mode, char out[LS_MODE_LEN]);

/**
 * ls_formatTime - writes the time column of ls -l. times within the last six
 *				   months show the clock ("Dec  7 22:04"); older or future
 *				   times show the year instead ("Dec  7  2025")
 * mtime: modification time of the file
 * now: the current time
 * out: buffer for the text
 * size: size of out, LS_TIME_LEN is enough
 *
 * return: 0 = success, -1 = out is NULL/too small or the time can't be
 *		   converted
 */
i32 ls_formatTime(time_t mtime, time_t now, char *out, size_t size);

/**
 * ls_listPath - lists one path. a directory lists its sorted contents; any
 *				 other file lists just itself under the name given
 * path: the path to list
 * opts: options from ls_parseOptions (plus onePerLine)
 * header: true to print "path:" first, used when several paths are listed
 * out: stream to print to
 *
 * on failure prints "ls: cannot access '<path>': <reason>" or "ls: cannot
 * open directory '<path>': <reason>" to stderr
 *
 * return: LS_EXIT_OK, LS_EXIT_MINOR (directory unreadable), or
 *		   LS_EXIT_SERIOUS (path doesn't exist or a NULL argument)
 */
i32 ls_listPath(const char *path, const LsOptions *opts, bool header, FILE *out);

#endif /* LS_H */
