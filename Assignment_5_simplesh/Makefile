# Makefile for simplesh and its built-in programs
#
#   make            build simplesh and ls (in this directory)
#   make test       build everything, then run every unit test and the
#                   whole-shell test script
#   make zip        simplesh.zip to submit: Makefile, README, source only
#   make clean      remove everything make built
#
# cd, status, and exit are built-ins: functions linked into simplesh
# (cd.c, status.c, exit.c), because they change or read the shell's own
# state. ls is a separate program, which simplesh runs from the directory
# its own executable is in, so the two are built side by side here.
#
# simplesh.c and ls.c also get a "lib" object: the same code compiled with
# -DSIMPLESH_NO_MAIN, which leaves main() out, so the unit tests can link
# every function without a second main.

CC = gcc
CFLAGS = -Wall -Wextra -std=c99 -O0 -g -MMD -MP
SRC = source
OBJ = build

PROGRAMS = simplesh ls

# every function, without any main(), for the unit tests
BUILTIN_OBJS = $(OBJ)/redirect.o $(OBJ)/cd.o $(OBJ)/status.o $(OBJ)/exit.o
LIBOBJS = $(OBJ)/simplesh.lib.o $(OBJ)/ls.lib.o $(BUILTIN_OBJS)

UNIT_TESTS = test_parseCommand test_simplesh test_redirect test_ls \
             test_cd test_status test_exit
UNIT_BINS = $(addprefix $(OBJ)/,$(addsuffix .out,$(UNIT_TESTS)))

all: $(PROGRAMS)

# ---------- programs ----------

simplesh: $(OBJ)/simplesh.o $(BUILTIN_OBJS)
	$(CC) $(CFLAGS) -o $@ $^

ls: $(OBJ)/ls.o
	$(CC) $(CFLAGS) -o $@ $^

# ---------- objects ----------

$(OBJ):
	mkdir -p $(OBJ)

# with main()
$(OBJ)/%.o: $(SRC)/%.c | $(OBJ)
	$(CC) $(CFLAGS) -c $< -o $@

# without main()
$(OBJ)/%.lib.o: $(SRC)/%.c | $(OBJ)
	$(CC) $(CFLAGS) -DSIMPLESH_NO_MAIN -c $< -o $@

# ---------- tests ----------

# only the .c and .o files: the .d files add headers as prerequisites, and
# gcc would turn a header on the command line into a precompiled header
$(OBJ)/test_%.out: $(SRC)/test_%.c $(LIBOBJS) | $(OBJ)
	$(CC) $(CFLAGS) -o $@ $(filter %.c %.o,$^)

test: all $(UNIT_BINS)
	@failed=0; \
	for t in $(UNIT_BINS); do \
		echo "===== $$t"; \
		./$$t || failed=1; \
	done; \
	echo "===== $(SRC)/test_shell.sh"; \
	sh $(SRC)/test_shell.sh ./simplesh || failed=1; \
	if [ $$failed -ne 0 ]; then echo "SOME TESTS FAILED"; exit 1; fi; \
	echo "ALL TESTS PASSED"

# the submission: one zip with the Makefile, README, and source code only
# (no binaries, no editor files)
ZIP = simplesh.zip
zip:
	rm -f $(ZIP)
	zip $(ZIP) Makefile README.md $(SRC)/*.c $(SRC)/*.h $(SRC)/test_shell.sh

clean:
	rm -rf $(OBJ) $(PROGRAMS) $(ZIP)

.PHONY: all test zip clean

-include $(wildcard $(OBJ)/*.d)
