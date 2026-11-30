CC = gcc
CFLAGS = -Wall -std=c99 -O0 -o
OCFLAGS = -Wall -std=c99 -O0

all: smallsh ls

smallsh.o: smallsh.c
	$(CC) $(OCFLAGS) -c smallsh.c

smallsh: smallsh.o
	$(CC) $(CFLAGS) smallsh smallsh.o

ls.o: ls.c
	$(CC) $(OCFLAGS) -c ls.c

ls: ls.o
	$(CC) $(CFLAGS) ls ls.o

clean:
	rm smallsh
	rm smallsh.o
	rm ls
	rm ls.o