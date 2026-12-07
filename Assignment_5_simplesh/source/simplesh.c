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
#include <ctype.h>
#include <string.h>
#include <stdbool.h>


#include "simplesh.h"


ssize_t dyn_get_line(int fd, char **buffer, size_t *capacity){
	size_t length = 0;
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

ssize_t simplesh_parseCommand(
		const char *buf, char *returnCmds[],
		const ssize_t bufsize, const ssize_t cmdCapacity
		){
	if (buf == NULL || returnCmds == NULL || cmdCapacity <= 0 || bufsize <= 0){
		return -1;
	}
	/* word buffer for each command */
	char word[BUFFER_MAX];
	/* word counter starts at the 0th index */
	ssize_t wordCounter = 0;
	/* cmd counters starts at the 0th index */
	ssize_t cmdCounter = 0;
	/* counter for buffer */
	ssize_t bufferCounter = 0; 
	/* for the word_handled flag, we can check if wordCounter == 0 as our flag,
	 * that's what we'll indicate to us whether word has been handled */ 
	char cur;
	cur = buf[bufferCounter];
	while (! IS_NULL(cur)){
		while (! (isspace(cur) || IS_NEWLINE(cur) || IS_NULL(cur))){
			/* increment through each char and add it to word */
			word[wordCounter++] = cur;
			cur = buf[++bufferCounter];
		}
			
		if (wordCounter > 0){
		strncpy(returnCmds[cmdCounter], word, wordCounter);
		/* null terminate the command */
		returnCmds[cmdCounter++][wordCounter] = '\0';
		wordCounter = 0;
		} 
		cur = buf[++bufferCounter];
	}
	return cmdCounter;
}



