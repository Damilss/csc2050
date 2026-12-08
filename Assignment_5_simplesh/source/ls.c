/**
 * Emilio Scott <escott15@calpoly.edu>
 * 2026-12-07
 * ls.c
 *
 * the ls built-in: lists directory contents, with -l for the long format.
 * see ls.h
 */
#define _XOPEN_SOURCE 700

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <errno.h>
#include <limits.h>
#include <unistd.h>
#include <dirent.h>
#include <pwd.h>
#include <grp.h>
#include <locale.h>
#include <sys/stat.h>
#include <sys/sysmacros.h>

#include "ls.h"

#ifndef PATH_MAX
#define PATH_MAX 4096
#endif

#define ID_TEXT_MAX 32		/* owner/group name, or the number if unknown */
#define SIZE_TEXT_MAX 32	/* size, or "major, minor" for a device */

i32 ls_parseOptions(int argc, char *argv[], LsOptions *opts){
	if (argv == NULL || opts == NULL){
		return -1;
	}
	opts->longFormat = false;
	opts->showAll = false;

	int i;
	for (i = 1; i < argc; i++){
		const char *word = argv[i];
		/* "-" alone, or anything not starting with '-', is a path */
		if (word[0] != '-' || word[1] == '\0'){
			break;
		}
		/* "--" ends the options; the next word is a path even if it's "-l" */
		if (strcmp(word, "--") == 0){
			return i + 1;
		}
		for (const char *c = word + 1; *c != '\0'; c++){
			if (*c == 'l'){
				opts->longFormat = true;
			} else if (*c == 'a'){
				opts->showAll = true;
			} else {
				fprintf(stderr, "ls: invalid option -- '%c'\n", *c);
				return -1;
			}
		}
	}
	return i;
}

void ls_formatMode(mode_t mode, char out[LS_MODE_LEN]){
	if (out == NULL){
		return;
	}

	char type = '?';
	if (S_ISREG(mode)){
		type = '-';
	} else if (S_ISDIR(mode)){
		type = 'd';
	} else if (S_ISLNK(mode)){
		type = 'l';
	} else if (S_ISCHR(mode)){
		type = 'c';
	} else if (S_ISBLK(mode)){
		type = 'b';
	} else if (S_ISFIFO(mode)){
		type = 'p';
	} else if (S_ISSOCK(mode)){
		type = 's';
	}
	out[0] = type;

	out[1] = (mode & S_IRUSR) ? 'r' : '-';
	out[2] = (mode & S_IWUSR) ? 'w' : '-';
	out[4] = (mode & S_IRGRP) ? 'r' : '-';
	out[5] = (mode & S_IWGRP) ? 'w' : '-';
	out[7] = (mode & S_IROTH) ? 'r' : '-';
	out[8] = (mode & S_IWOTH) ? 'w' : '-';

	/* the execute slot also shows setuid / setgid / sticky: lowercase when
	 * execute is also set, uppercase when it isn't */
	if (mode & S_ISUID){
		out[3] = (mode & S_IXUSR) ? 's' : 'S';
	} else {
		out[3] = (mode & S_IXUSR) ? 'x' : '-';
	}
	if (mode & S_ISGID){
		out[6] = (mode & S_IXGRP) ? 's' : 'S';
	} else {
		out[6] = (mode & S_IXGRP) ? 'x' : '-';
	}
	if (mode & S_ISVTX){
		out[9] = (mode & S_IXOTH) ? 't' : 'T';
	} else {
		out[9] = (mode & S_IXOTH) ? 'x' : '-';
	}

	out[10] = '\0';
}

i32 ls_formatTime(time_t mtime, time_t now, char *out, size_t size){
	if (out == NULL || size == 0){
		return -1;
	}

	struct tm parts;
	if (localtime_r(&mtime, &parts) == NULL){
		return -1;
	}

	/* recent: not in the future and less than six months old */
	bool recent = mtime <= now && now - mtime < LS_SIX_MONTHS;
	const char *format = recent ? "%b %e %H:%M" : "%b %e  %Y";

	if (strftime(out, size, format, &parts) == 0){
		return -1;
	}
	return 0;
}

/* the name ls shows for a uid or gid: the account name, or the number */
static void ls_userName(uid_t uid, char *out, size_t size){
	struct passwd *pw = getpwuid(uid);
	if (pw != NULL){
		snprintf(out, size, "%s", pw->pw_name);
	} else {
		snprintf(out, size, "%lu", (unsigned long)uid);
	}
}

static void ls_groupName(gid_t gid, char *out, size_t size){
	struct group *gr = getgrgid(gid);
	if (gr != NULL){
		snprintf(out, size, "%s", gr->gr_name);
	} else {
		snprintf(out, size, "%lu", (unsigned long)gid);
	}
}

/* number of characters needed to print value in decimal */
static int ls_digits(unsigned long long value){
	int count = 1;
	while (value >= 10){
		value /= 10;
		count++;
	}
	return count;
}

/* the size column: bytes, or "major, minor" for a device file like ls */
static void ls_sizeText(const struct stat *st, char *out, size_t size){
	if (S_ISCHR(st->st_mode) || S_ISBLK(st->st_mode)){
		snprintf(out, size, "%u, %u",
				(unsigned)major(st->st_rdev), (unsigned)minor(st->st_rdev));
	} else {
		snprintf(out, size, "%lld", (long long)st->st_size);
	}
}

/* one entry to print: the name shown and the full path used to stat it */
typedef struct {
	const char *name;
	char path[PATH_MAX];
	struct stat st;
} LsEntry;

/* prints entries in the long format, with every column lined up */
static void ls_printLong(const LsEntry *entries, size_t count, FILE *out){
	int linkWidth = 1, ownerWidth = 1, groupWidth = 1, sizeWidth = 1;
	char owner[ID_TEXT_MAX];
	char group[ID_TEXT_MAX];
	char sizeText[SIZE_TEXT_MAX];
	time_t now = time(NULL);

	/* first pass: widest value in each column */
	for (size_t i = 0; i < count; i++){
		const struct stat *st = &entries[i].st;
		ls_userName(st->st_uid, owner, sizeof(owner));
		ls_groupName(st->st_gid, group, sizeof(group));

		linkWidth = MAX(linkWidth, ls_digits((unsigned long long)st->st_nlink));
		ownerWidth = MAX(ownerWidth, (int)strlen(owner));
		groupWidth = MAX(groupWidth, (int)strlen(group));
		ls_sizeText(st, sizeText, sizeof(sizeText));
		sizeWidth = MAX(sizeWidth, (int)strlen(sizeText));
	}

	/* second pass: print */
	for (size_t i = 0; i < count; i++){
		const struct stat *st = &entries[i].st;
		char mode[LS_MODE_LEN];
		char when[LS_TIME_LEN];

		ls_formatMode(st->st_mode, mode);
		ls_userName(st->st_uid, owner, sizeof(owner));
		ls_groupName(st->st_gid, group, sizeof(group));
		ls_sizeText(st, sizeText, sizeof(sizeText));
		if (ls_formatTime(st->st_mtime, now, when, sizeof(when)) < 0){
			snprintf(when, sizeof(when), "?");
		}

		fprintf(out, "%s %*lu %-*s %-*s %*s %s %s",
				mode,
				linkWidth, (unsigned long)st->st_nlink,
				ownerWidth, owner,
				groupWidth, group,
				sizeWidth, sizeText,
				when, entries[i].name);

		/* symbolic links also show what they point to */
		if (S_ISLNK(st->st_mode)){
			char target[PATH_MAX];
			ssize_t len = readlink(entries[i].path, target, sizeof(target) - 1);
			if (len >= 0){
				target[len] = '\0';
				fprintf(out, " -> %s", target);
			}
		}
		fputc('\n', out);
	}
}

/* prints entries in the short format: one per line, or all on one line */
static void ls_printShort(const LsEntry *entries, size_t count,
		const LsOptions *opts, FILE *out){
	for (size_t i = 0; i < count; i++){
		if (opts->onePerLine){
			fprintf(out, "%s\n", entries[i].name);
		} else {
			fprintf(out, "%s%s", i > 0 ? LS_SEPARATOR : "", entries[i].name);
		}
	}
	if (! opts->onePerLine && count > 0){
		fputc('\n', out);
	}
}

static void ls_print(const LsEntry *entries, size_t count,
		const LsOptions *opts, FILE *out){
	if (opts->longFormat){
		ls_printLong(entries, count, out);
	} else {
		ls_printShort(entries, count, opts, out);
	}
}

/* lists the sorted contents of directory path */
static i32 ls_listDirectory(const char *path, const LsOptions *opts, FILE *out){
	struct dirent **names;
	/* alphasort sorts by name with strcoll, so the order follows the
	 * locale's collation the way GNU ls does (main calls setlocale) */
	int found = scandir(path, &names, NULL, alphasort);
	if (found < 0){
		fprintf(stderr, "ls: cannot open directory '%s': %s\n",
				path, strerror(errno));
		return LS_EXIT_MINOR;
	}

	LsEntry *entries = calloc((size_t)found + 1, sizeof(*entries));
	if (entries == NULL){
		for (int i = 0; i < found; i++){
			free(names[i]);
		}
		free(names);
		fprintf(stderr, "ls: out of memory\n");
		return LS_EXIT_MINOR;
	}

	size_t count = 0;
	long long blocks = 0;
	i32 result = LS_EXIT_OK;

	for (int i = 0; i < found; i++){
		const char *name = names[i]->d_name;
		/* names starting with '.' are hidden unless -a */
		if (name[0] == '.' && ! opts->showAll){
			continue;
		}

		LsEntry *entry = &entries[count];
		entry->name = name;
		snprintf(entry->path, sizeof(entry->path), "%s/%s", path, name);

		if (opts->longFormat){
			if (lstat(entry->path, &entry->st) < 0){
				fprintf(stderr, "ls: cannot access '%s': %s\n",
						entry->path, strerror(errno));
				result = LS_EXIT_MINOR;
				continue;
			}
			/* st_blocks counts 512 byte blocks; "total" counts 1024 byte
			 * blocks, rounded up for each file */
			blocks += ((long long)entry->st.st_blocks + 1) / 2;
		}
		count++;
	}

	if (opts->longFormat){
		fprintf(out, "total %lld\n", blocks);
	}
	ls_print(entries, count, opts, out);

	free(entries);
	for (int i = 0; i < found; i++){
		free(names[i]);
	}
	free(names);
	return result;
}

i32 ls_listPath(const char *path, const LsOptions *opts, bool header, FILE *out){
	if (path == NULL || opts == NULL || out == NULL){
		return LS_EXIT_SERIOUS;
	}

	LsEntry entry;
	if (lstat(path, &entry.st) < 0){
		fprintf(stderr, "ls: cannot access '%s': %s\n", path, strerror(errno));
		return LS_EXIT_SERIOUS;
	}

	/* a symbolic link to a directory named on the command line is followed */
	struct stat target;
	bool isDir = S_ISDIR(entry.st.st_mode)
		|| (S_ISLNK(entry.st.st_mode) && ! opts->longFormat
				&& stat(path, &target) == 0 && S_ISDIR(target.st_mode));

	if (! isDir){
		entry.name = path;
		snprintf(entry.path, sizeof(entry.path), "%s", path);
		ls_print(&entry, 1, opts, out);
		return LS_EXIT_OK;
	}

	if (header){
		fprintf(out, "%s:\n", path);
	}
	return ls_listDirectory(path, opts, out);
}

#ifndef SIMPLESH_NO_MAIN
/* qsort comparison for path arguments: the same order as directory names */
static int ls_comparePaths(const void *a, const void *b){
	return strcoll(*(char *const *)a, *(char *const *)b);
}

/* true if path exists and is a directory to list (rather than a file) */
static bool ls_isDirectoryArg(const char *path, const LsOptions *opts){
	struct stat st;
	if (opts->longFormat){
		return lstat(path, &st) == 0 && S_ISDIR(st.st_mode);
	}
	return stat(path, &st) == 0 && S_ISDIR(st.st_mode);
}

int main(int argc, char *argv[]){
	/* sort names the way the user's locale does, like GNU ls. only the
	 * collation changes; messages and dates stay in the C format */
	setlocale(LC_COLLATE, "");

	LsOptions opts;
	int first = ls_parseOptions(argc, argv, &opts);
	if (first < 0){
		return LS_EXIT_SERIOUS;
	}
	opts.onePerLine = ! isatty(STDOUT_FILENO);

	/* no path given: list the current directory */
	if (first >= argc){
		return ls_listPath(".", &opts, false, stdout);
	}

	int paths = argc - first;
	/* like Unix ls, paths are listed in sorted order, not the order typed */
	qsort(&argv[first], (size_t)paths, sizeof(argv[0]), ls_comparePaths);
	i32 result = LS_EXIT_OK;
	bool printedSomething = false;

	/* like Unix ls: files (and missing paths) first, then directories */
	for (int i = first; i < argc; i++){
		if (! ls_isDirectoryArg(argv[i], &opts)){
			i32 r = ls_listPath(argv[i], &opts, false, stdout);
			result = MAX(result, r);
			printedSomething = printedSomething || r == LS_EXIT_OK;
		}
	}
	for (int i = first; i < argc; i++){
		if (ls_isDirectoryArg(argv[i], &opts)){
			/* blank line between groups when several paths are listed */
			if (printedSomething){
				fputc('\n', stdout);
			}
			i32 r = ls_listPath(argv[i], &opts, paths > 1, stdout);
			result = MAX(result, r);
			printedSomething = true;
		}
	}
	return result;
}
#endif /* SIMPLESH_NO_MAIN */
