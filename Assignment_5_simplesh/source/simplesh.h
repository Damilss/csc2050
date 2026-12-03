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
#define KiB(num) ((num) << 20)
#define MiB(num) ((num) << 30))
#define GiB(num) ((num) << 40))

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

#endif /* SIMPLESH_H */
