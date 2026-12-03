/**
 * author: Emilio Scott <escott15@Calpoly.edu>
 * date: 2026-12-03
 * file: simplesh.c
 */
#include <stddef.h>
#include <stdio.h>
#include <unistd.h>
#include <stdlib.h>
#include <errno.h>

#include "simplesh.h"

ssize_t dyn_get_line(int fd, char **buffer, size_t *capacity){
	size_t length;
	char cur;
	ssize_t status;
	/* check if buffer doesn't exist or doesn't have any capacity */
	if (*buffer == NULL || *capacity== 0){
		void *temp= realloc(*buffer, DYN_INITAL_CAPACITY);

		if (temp == NULL){
			return -1;
		}
		*buffer = (char*)temp;
		*capacity = (size_t)DYN_INITAL_CAPACITY;
	}

	for(;;){
		status = read(fd, &cur, CUR_LEN);
		if (status < 0){
		/* possible if errno == EINTR; continue implementation */
			return -1;
		}
		/* EOF */
		if (status == 0){
			break;
		}

		/* if length has grown capacity realloc and reassign */
		if ( length + 1 >= *capacity){
			void *temp = realloc(*buffer, DBL_CAPACITY(*capacity));

			if (temp == NULL){
				return -1;
			}

			*buffer = (char*)temp;
			*capacity = DBL_CAPACITY(*capacity);
		}

		/* add character to buffer */
		(*buffer)[length++] = cur;
	}
	(*buffer)[length] = '\0';

	return length;
}

ssize_t get_line(int fd, char *buf, size_t capacity){
	/* you need at least two bytes to store one char */
	if (capacity < 2){
		return -1;
	}
	/* -1 accounts for null character */
	ssize_t nBytes = read(fd, buf, capacity - 1);
		if (nBytes < 0 && errno != EINTR){
			return -1;
		}

		if (nBytes < 0){
			return -1;
		
		}		
		buf[nBytes] = '\0';
		return nBytes;
	
	}

