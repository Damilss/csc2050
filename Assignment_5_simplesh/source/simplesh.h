/**
 * author: Emilio Scott <escott15@calpoly.edu>
 * date: 2026-12-02
 * file: simplesh.h
 *
 * simplesh.h helper functions
 */
#ifndef SIMPLESH_H
#define SIMPLESH_H

#include <unistd.h>

#define CMD_LINE_START_LEN 2
#define CUR_LEN 1				/* current character length for get_line */
#define DYN_INITAL_CAPACITY 256 /* dynamic initial capcaity */
#define DBL_CAPACITY(CAP) ((CAP)*2)
#define BUFFER_MAX 4096		/*static implementation for read() posix function */
#define CMD_ARG_MAX 512 /* MAX command length (command plus arguments) */
#define KiB(num) ((num) << 20))
#define MiB(num) ((num) << 30))
#define GiB(num) ((num) << 40))
#define IS_NULL(c) (c == '\0')
#define IS_NEWLINE(c) (c == '\n')

/**
 * dyn_get_line - custom dynamic get_line function for simplesh. reades one byte at
 *			  byte at a time. Prevents accidently getting next command
 * fd: specified file descriptor to get line from
 * buffer: the buffer werre going to get use to put the read byte from
 * capacity: capacity of buffer
 *
 * return: -1 = error, 0 = EOF, n = length of line
 */
ssize_t dyn_get_line(int fd, char **buffer, size_t *capacity);
/**
 * get_line - custom static get_line function for simplesh, reads one byte at a
 *			  time.
 * fd: specified file descriptor to get line from
 * buffer: the buffer were going to use to put the read byte
 * capacity: cpacaity of buffer
 *
 * return; -1 = error, 0 = EOF, n = length of line
 */
ssize_t get_line(int fd, char *buf, size_t capacity);

/**
 * parse_command - parses a buffer into an array of cmds + arguments. cmds[0]
 *				   is always the first command. followed by everything else.
 *				   whether that's a rediriect, a flag, an argumet for a flag.
 *				   etc
 * buf: the specified buffer to pull the raw characters from
 * cmds: the array of words for the commmand
 * bufsize: The maximum size of the buffer being checked
 * capacity: The maximum size of the buffer being checked
 *
 * return: the number of commands starting from the 0th index! 0th lenght is real
 *		   of 1 command in the commands
 *
 */
ssize_t simplesh_parseCommand(
		const char *buf, char *returnCmds[],
		const ssize_t bufsize, ssize_t capacity
		);


#endif /* SIMPLESH_H */
