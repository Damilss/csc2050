#!/bin/sh
#
# author: Emilio Scott <escott15@calpoly.edu>
# date: 2026-12-07
# file: test_shell.sh
#
# end-to-end tests for the built simplesh: each test pipes a script of
# commands into the shell and compares everything it printed (stdout and
# stderr together) to the exact text expected, prompts included. the
# assignment's example session, redirection, background jobs, cd, status,
# exit, the line limits, and CTRL-C are all covered.
#
# build + run:
#   make && sh source/test_shell.sh ./simplesh
#   (or "make test" from the assignment directory to run every test)
#
# every test gets a fresh temp directory to run in, and its own HOME. the
# shell always runs under timeout, so a hang fails the test instead of
# blocking. the prompt ": " has no newline after it, so the expected text
# has prompts at the start of lines (": : 0" is two prompts, then "0").
# the shell's exit code is added to the end of what it printed as
# "[exit N]" (124 means timeout stopped it).
#
# tests that send signals feed the shell through a fifo instead, so they can
# read a pid from its output before sending the next line.
#
# plain POSIX sh; needs timeout, mkfifo, and pgrep. sub-second sleeps
# ("sleep 0.3") assume GNU or busybox sleep.

if [ $# -ne 1 ]; then
	echo "usage: sh $0 path/to/simplesh" >&2
	exit 2
fi

# the tests cd around, so the shell's path must be absolute
SIMPLESH=$(cd "$(dirname "$1")" && pwd -P)/$(basename "$1")
if [ ! -x "$SIMPLESH" ]; then
	echo "$0: $1 is not an executable (run make first)" >&2
	exit 2
fi

TIMEOUT_SECS=5
TMPROOT=$(mktemp -d "${TMPDIR:-/tmp}/test_shell.XXXXXX") || exit 2
TMPROOT=$(cd "$TMPROOT" && pwd -P)

passed=0
total=0
LEFTOVER_PIDS=""	# anything a test started that may still be running

cleanup(){
	exec 3>&-
	for p in $LEFTOVER_PIDS; do
		kill -9 "$p" 2>/dev/null
	done
	cd /
	rm -rf "$TMPROOT"
}
trap cleanup EXIT
trap 'exit 130' INT TERM HUP PIPE

# ---------- helpers ----------

# run_shell FORMAT [ARG...]: pipes printf FORMAT ARG... into simplesh (from
# the current directory, with HOME set) and saves what it printed in got
run_shell(){
	# shellcheck disable=SC2059	# the format is the caller's, like printf
	printf "$@" | HOME="$HOME_DIR" LC_ALL=C \
		timeout "$TIMEOUT_SECS" "$SIMPLESH" > "$T/got" 2>&1
	printf '\n[exit %d]\n' "$?" >> "$T/got"
}

# expect FORMAT [ARG...]: the text the shell should print, then exit code 0
expect(){
	# shellcheck disable=SC2059
	printf "$@" > "$T/expected"
	printf '\n[exit 0]\n' >> "$T/expected"
}

# bg_pid: the pid from the first "background pid is" line in got
bg_pid(){
	sed -n 's/.*background pid is \([0-9][0-9]*\)$/\1/p' "$T/got" | head -n 1
}

# wait_until CMD [ARG...]: reruns CMD every 0.05s until it succeeds, for up
# to 2 seconds. return: 0 = it succeeded, 1 = gave up
wait_until(){
	tries=0
	until "$@" > /dev/null 2>&1; do
		tries=$((tries + 1))
		if [ "$tries" -ge 40 ]; then
			return 1
		fi
		sleep 0.05
	done
	return 0
}

# start_shell: starts simplesh in the background reading the fifo $T/in,
# opens fd 3 to write lines to it, and sets TIMEOUT_PID and SH_PID
start_shell(){
	mkfifo "$T/in"
	HOME="$HOME_DIR" LC_ALL=C timeout "$TIMEOUT_SECS" "$SIMPLESH" \
		< "$T/in" > "$T/got" 2>&1 &
	TIMEOUT_PID=$!
	LEFTOVER_PIDS="$LEFTOVER_PIDS $TIMEOUT_PID"
	exec 3> "$T/in"
	wait_until pgrep -P "$TIMEOUT_PID"
	SH_PID=$(pgrep -P "$TIMEOUT_PID" | head -n 1)
	LEFTOVER_PIDS="$LEFTOVER_PIDS $SH_PID"
	# the first prompt means the shell is ready (and ignoring SIGINT)
	wait_until grep -q ': ' "$T/got"
}

# finish_shell: closes the fifo (EOF if no exit was sent), waits for the
# shell, and adds its exit code to got the way run_shell does
finish_shell(){
	exec 3>&-
	wait "$TIMEOUT_PID"
	printf '\n[exit %d]\n' "$?" >> "$T/got"
}

# run_test NAME: runs the function NAME inside a fresh directory and
# compares $T/got to $T/expected
run_test(){
	name=$1
	total=$((total + 1))
	printf '[ RUN  ] %s\n' "$name"

	T=$TMPROOT/$name
	mkdir -p "$T/home" "$T/work"
	HOME_DIR=$T/home
	WORK=$T/work
	: > "$T/expected"
	: > "$T/got"

	cd "$WORK" || exit 2
	"$name"
	cd "$TMPROOT" || exit 2

	if cmp -s "$T/expected" "$T/got"; then
		printf '[  OK  ] %s\n' "$name"
		passed=$((passed + 1))
	else
		# sed's l command shows every character, '$' marks each line's end
		printf '    expected:\n'
		sed -n l "$T/expected" | sed 's/^/      | /'
		printf '    got:\n'
		sed -n l "$T/got" | sed 's/^/      | /'
		printf '[ FAIL ] %s\n' "$name"
	fi
}

# ---------- the assignment's example session ----------

# the example from the brief, in a directory holding simplesh and
# simplesh.c. ls prints one name per line because its output isn't a
# terminal here, the same as Unix ls
test_example_session(){
	: > simplesh
	: > simplesh.c
	mkdir "$HOME_DIR/CSC2050"
	run_shell '%s\n' 'ls' 'ls > junk' 'status' 'cat junk' 'wc < junk' \
		'wc < badfile' 'status' 'badfile' 'status' 'pwd' 'cd ~' 'pwd' \
		'cd CSC2050' 'pwd' 'exit'
	expect ': simplesh\nsimplesh.c\n: : 0\n: junk\nsimplesh\nsimplesh.c\n: %s\n: simplesh: cannot open badfile for input\n: 1\n: badfile: no such file or directory\n: 1\n: %s\n: : %s\n: : %s\n: ' \
		"$(wc < junk)" "$WORK" "$HOME_DIR" "$HOME_DIR/CSC2050"
}

# ---------- blank lines and comments ----------

test_blank_lines(){
	run_shell '\n\n   \n\t\necho hi\n'
	expect ': : : : : hi\n: '
}

test_comments(){
	run_shell '# a comment\n#no space after it\n# echo hidden > made\necho hi\nls\n'
	expect ': : : : hi\n: : '
}

# a line that is only "&" or "> file" has no command; it just prompts again
test_line_without_command(){
	run_shell '&\n> out\n'
	expect ': : : '
}

# ---------- running commands from PATH ----------

test_path_command(){
	run_shell 'echo hello world\n/bin/echo by path\n'
	expect ': hello world\n: by path\n: '
}

test_unknown_command(){
	run_shell 'badfile\nstatus\nnosuch arg1 arg2\n./missing\n'
	expect ': badfile: no such file or directory\n: 1\n: nosuch: no such file or directory\n: ./missing: no such file or directory\n: '
}

# a command's own exit value goes to status as is
test_nonzero_exit_value(){
	printf 'exit 3\n' > three.sh
	run_shell 'sh three.sh\nstatus\ntrue\nstatus\n'
	expect ': : 3\n: : 0\n: '
}

# ls comes from simplesh's directory, and cd, status, and exit are functions
# in the shell: none of them need PATH
test_builtins_ignore_path(){
	mkdir sub
	printf 'echo hi\nstatus\nls\ncd sub\nexit\necho after\n' \
		| PATH=/nonexistent HOME="$HOME_DIR" LC_ALL=C \
		"$(command -v timeout)" "$TIMEOUT_SECS" "$SIMPLESH" > "$T/got" 2>&1
	printf '\n[exit %d]\n' "$?" >> "$T/got"
	expect ': echo: no such file or directory\n: 1\n: sub\n: : '
}

# ---------- input and output redirection ----------

test_output_redirect_creates(){
	run_shell 'echo made > out\nstatus\ncat out\n'
	expect ': : 0\n: made\n: '
}

test_output_redirect_truncates(){
	printf 'a much longer line that was here first\nand a second one\n' > out
	run_shell 'echo short > out\ncat out\n'
	expect ': : short\n: '
}

test_input_redirect(){
	printf 'b\nc\na\n' > in
	run_shell 'sort < in\nwc -l < in\n'
	expect ': a\nb\nc\n: 3\n: '
}

test_both_redirects_either_order(){
	printf 'b\nc\na\n' > in
	run_shell 'sort < in > out1\nsort > out2 < in\ncat out1\ncat out2\n'
	expect ': : : a\nb\nc\n: a\nb\nc\n: '
}

# the redirect file isn't touched when the other one fails
test_bad_input_file(){
	run_shell 'wc < badfile\nstatus\ncat < badfile > out\nls\n'
	expect ': simplesh: cannot open badfile for input\n: 1\n: simplesh: cannot open badfile for input\n: : '
}

test_bad_output_file(){
	run_shell 'echo hi > nodir/out\nstatus\n'
	expect ': simplesh: cannot open nodir/out for output\n: 1\n: '
}

test_redirect_missing_file_name(){
	run_shell 'echo hi >\nstatus\nwc <\n'
	expect ': simplesh: missing file name after >\n: 1\n: simplesh: missing file name after <\n: '
}

# ls and the built-ins can be redirected too
test_redirect_builtins(){
	run_shell 'ls > listing\nstatus > s.txt\ncat listing\ncat s.txt\n'
	expect ': : : listing\n: 0\n: '
}

# a built-in runs in the shell itself: a redirect that fails sets status 1,
# and the shell's own output is back to normal right after
test_builtin_bad_redirect(){
	run_shell 'status > nodir/x\nstatus\necho still here\n'
	expect ': simplesh: cannot open nodir/x for output\n: 1\n: still here\n: '
}

# ---------- ls ----------

test_ls_one_per_line(){
	: > b.txt
	: > a.txt
	mkdir c
	: > .hidden
	run_shell 'ls\n'
	expect ': a.txt\nb.txt\nc\n: '
}

test_ls_empty_directory(){
	run_shell 'ls\nls -l\n'
	expect ': : total 0\n: '
}

# compared to the system ls in the C locale; the times are made old so
# they print the year, not a clock time that could change
test_ls_long(){
	printf 'hello\n' > a.txt
	printf 'a bigger file, longer size\n' > big.txt
	mkdir sub
	: > sub/inside
	ln -s a.txt link
	chmod 600 big.txt
	touch -d '2020-01-02 03:04' a.txt big.txt sub sub/inside
	touch -h -d '2020-01-02 03:04' link
	sys_ls=$(LC_ALL=C ls -l)
	sys_ls_sub=$(LC_ALL=C ls -l sub)
	run_shell 'ls -l\nls -l sub\n'
	expect ': %s\n: %s\n: ' "$sys_ls" "$sys_ls_sub"
}

test_ls_all_and_directory_argument(){
	: > .hidden
	: > shown
	mkdir sub
	: > sub/x
	: > sub/y
	run_shell 'ls -a\nls sub\n'
	expect ': .\n..\n.hidden\nshown\nsub\n: x\ny\n: '
}

test_ls_missing_path(){
	run_shell 'ls nope\nstatus\n'
	expect ": ls: cannot access 'nope': No such file or directory\n: 2\n: "
}

# ---------- cd ----------

test_cd_home(){
	run_shell 'cd ~\npwd\n'
	expect ': : %s\n: ' "$HOME_DIR"
}

test_cd_no_argument_goes_home(){
	run_shell 'cd\npwd\n'
	expect ': : %s\n: ' "$HOME_DIR"
}

test_cd_home_subdirectory(){
	mkdir "$HOME_DIR/sub"
	run_shell 'cd ~/sub\npwd\n'
	expect ': : %s\n: ' "$HOME_DIR/sub"
}

# relative cd, then ls and pwd run in the new directory
test_cd_subdirectory(){
	mkdir -p sub/deeper
	: > sub/file
	run_shell 'cd sub\npwd\nls\ncd deeper\npwd\ncd ..\ncd ..\npwd\n'
	expect ': : %s\n: deeper\nfile\n: : %s\n: : : %s\n: ' \
		"$WORK/sub" "$WORK/sub/deeper" "$WORK"
}

test_cd_absolute(){
	mkdir sub
	run_shell 'cd %s\npwd\n' "$WORK/sub"
	expect ': : %s\n: ' "$WORK/sub"
}

test_cd_missing_directory(){
	run_shell 'cd nope\npwd\n'
	expect ': cd: nope: No such file or directory\n: %s\n: ' "$WORK"
}

test_cd_not_a_directory(){
	: > file
	run_shell 'cd file\npwd\n'
	expect ': cd: file: Not a directory\n: %s\n: ' "$WORK"
}

test_cd_too_many_arguments(){
	mkdir a b
	run_shell 'cd a b\npwd\n'
	expect ': cd: too many arguments\n: %s\n: ' "$WORK"
}

# ---------- status ----------

test_status_starts_at_zero(){
	run_shell 'status\n'
	expect ': 0\n: '
}

# status reports the last foreground command other than cd, status, exit
test_status_unaffected_by_cd_and_status(){
	mkdir sub
	printf 'exit 3\n' > three.sh
	run_shell 'sh three.sh\nstatus\ncd sub\nstatus\ncd nope\nstatus\nstatus\n'
	expect ': : 3\n: : 3\n: cd: nope: No such file or directory\n: 3\n: 3\n: '
}

# ---------- background commands ----------

test_background_done(){
	run_shell 'sleep 0.1 &\nsleep 0.3\necho after\n'
	pid=$(bg_pid)
	expect ': background pid is %s\n: background pid %s is done: exit value 0\n: after\n: ' \
		"${pid:-?}" "${pid:-?}"
}

test_background_exit_value(){
	printf 'sleep 0.1\nexit 3\n' > late_fail.sh
	run_shell 'sh late_fail.sh &\nsleep 0.3\nstatus\n'
	pid=$(bg_pid)
	expect ': background pid is %s\n: background pid %s is done: exit value 3\n: 0\n: ' \
		"${pid:-?}" "${pid:-?}"
}

# the shell prompts again right away; the job finishes later
# the job outlives run_shell's timeout, so a shell that waited for it would be
# killed by timeout and the output would end differently
test_background_does_not_wait(){
	run_shell 'sleep 10 &\necho right away\n'
	pid=$(bg_pid)
	LEFTOVER_PIDS="$LEFTOVER_PIDS $pid"
	expect ': background pid is %s\n: right away\n: ' "${pid:-?}"
}

# with no "<", a background cat reads /dev/null: it prints nothing and
# leaves the rest of the script for the shell. the short sleep first makes
# sure the job is still running at the next prompt
test_background_stdin_is_dev_null(){
	printf 'sleep 0.1\ncat\n' > late_cat.sh
	run_shell 'sh late_cat.sh &\nsleep 0.3\necho after\n'
	pid=$(bg_pid)
	expect ': background pid is %s\n: background pid %s is done: exit value 0\n: after\n: ' \
		"${pid:-?}" "${pid:-?}"
}

test_background_with_redirects(){
	printf 'sleep 0.1\ncat\n' > late_cat.sh
	printf 'from the file\n' > in
	run_shell 'sh late_cat.sh < in > out &\nsleep 0.3\ncat out\n'
	pid=$(bg_pid)
	expect ': background pid is %s\n: background pid %s is done: exit value 0\n: from the file\n: ' \
		"${pid:-?}" "${pid:-?}"
}

# the "is done" line comes before the prompt after kill, as in the brief.
# rarely the sleep is still dying when kill returns; then it comes before
# the next prompt instead, which is also correct
test_background_killed(){
	start_shell
	printf 'sleep 30 &\n' >&3
	wait_until grep -q 'background pid is' "$T/got"
	pid=$(bg_pid)
	LEFTOVER_PIDS="$LEFTOVER_PIDS $pid"
	printf 'kill -15 %s\necho after\nexit\n' "${pid:-0}" >&3
	finish_shell
	expect ': background pid is %s\n: background pid %s is done: terminated by signal 15\n: after\n: ' \
		"${pid:-?}" "${pid:-?}"
	if ! cmp -s "$T/expected" "$T/got"; then
		alternate=$(printf ': background pid is %s\n: : after\nbackground pid %s is done: terminated by signal 15\n: \n[exit 0]' \
			"${pid:-?}" "${pid:-?}")
		if [ "$(cat "$T/got")" = "$alternate" ]; then
			cp "$T/got" "$T/expected"
		fi
	fi
}

# ---------- reading input ----------

# the shell reads one byte at a time, so a command reading the same input
# gets the very next line, and the shell keeps everything after it
test_child_reads_next_line(){
	# shellcheck disable=SC2016	# $line is for the script, not for us
	printf 'read line\necho "read: $line"\n' > readone.sh
	run_shell 'sh readone.sh\nfirst line for the child\nhead -c 7\nsecond\necho after\n'
	expect ': read: first line for the child\n: second\n: after\n: '
}

test_last_line_without_newline(){
	run_shell 'echo one\necho two'
	expect ': one\n: two\n: '
}

# ---------- exit and end of input ----------

test_exit_stops_shell(){
	run_shell 'echo before\nexit\necho after\n'
	expect ': before\n: '
}

test_exit_after_failure_is_zero(){
	run_shell 'badfile\nexit\n'
	expect ': badfile: no such file or directory\n: '
}

test_exit_with_ampersand(){
	run_shell 'exit &\necho after\n'
	expect ': '
}

test_eof_without_exit(){
	run_shell 'echo hi\nbadfile\n'
	expect ': hi\n: badfile: no such file or directory\n: '
}

test_empty_input(){
	run_shell ''
	expect ': '
}

# ---------- limits ----------

# the most arguments: echo and 512 arguments (0 1 2 ... 9 0 1 ...), plus an
# output redirect on top, so none of the 512 may be dropped
test_512_arguments(){
	args=""
	i=0
	while [ "$i" -lt 512 ]; do
		args="$args $((i % 10))"
		i=$((i + 1))
	done
	run_shell 'echo%s > out\ncat out\n' "$args"
	expect ': : %s\n: ' "${args# }"
}

# a line of exactly 2048 characters: "echo " and one 2043 character word
test_2048_character_line(){
	word=""
	while [ "${#word}" -lt 2040 ]; do
		word="${word}abcdefghij"
	done
	word="${word}xyz"
	run_shell 'echo %s\n' "$word"
	expect ': %s\n: ' "$word"
}

# ---------- CTRL-C (SIGINT) ----------

# SIGINT stops the foreground command only; it's reported right away and
# by status
test_sigint_stops_foreground(){
	start_shell
	printf 'sleep 5\n' >&3
	wait_until pgrep -x -P "$SH_PID" sleep
	sleep_pid=$(pgrep -x -P "$SH_PID" sleep)
	kill -INT "$sleep_pid"
	wait_until grep -q 'terminated by signal 2' "$T/got"
	printf 'status\nexit\n' >&3
	finish_shell
	expect ': terminated by signal 2\n: terminated by signal 2\n: '
}

# SIGINT sent to the shell itself, at the prompt and while it waits for a
# foreground command, doesn't end it
test_sigint_does_not_end_shell(){
	start_shell
	kill -INT "$SH_PID"
	printf 'sleep 0.3\n' >&3
	wait_until pgrep -x -P "$SH_PID" sleep
	kill -INT "$SH_PID"
	printf 'echo alive\nexit\n' >&3
	finish_shell
	expect ': : alive\n: '
}

# a background command ignores SIGINT: had it died, "background pid N is
# done" would print before the prompt after the sleep
test_sigint_does_not_stop_background(){
	start_shell
	printf 'sleep 30 &\n' >&3
	wait_until grep -q 'background pid is' "$T/got"
	pid=$(bg_pid)
	LEFTOVER_PIDS="$LEFTOVER_PIDS $pid"
	kill -INT "${pid:-0}"
	printf 'sleep 0.2\nexit\n' >&3
	finish_shell
	if kill -0 "${pid:-0}" 2>/dev/null; then
		echo "sleep still running" >> "$T/got"
	else
		echo "sleep is gone" >> "$T/got"
	fi
	kill -9 "${pid:-0}" 2>/dev/null
	expect ': background pid is %s\n: : ' "${pid:-?}"
	echo "sleep still running" >> "$T/expected"
}

# ---------- run them all ----------

for t in \
	test_example_session \
	test_blank_lines \
	test_comments \
	test_line_without_command \
	test_path_command \
	test_unknown_command \
	test_nonzero_exit_value \
	test_builtins_ignore_path \
	test_output_redirect_creates \
	test_output_redirect_truncates \
	test_input_redirect \
	test_both_redirects_either_order \
	test_bad_input_file \
	test_bad_output_file \
	test_redirect_missing_file_name \
	test_redirect_builtins \
	test_builtin_bad_redirect \
	test_ls_one_per_line \
	test_ls_empty_directory \
	test_ls_long \
	test_ls_all_and_directory_argument \
	test_ls_missing_path \
	test_cd_home \
	test_cd_no_argument_goes_home \
	test_cd_home_subdirectory \
	test_cd_subdirectory \
	test_cd_absolute \
	test_cd_missing_directory \
	test_cd_not_a_directory \
	test_cd_too_many_arguments \
	test_status_starts_at_zero \
	test_status_unaffected_by_cd_and_status \
	test_background_done \
	test_background_exit_value \
	test_background_does_not_wait \
	test_background_stdin_is_dev_null \
	test_background_with_redirects \
	test_background_killed \
	test_child_reads_next_line \
	test_last_line_without_newline \
	test_exit_stops_shell \
	test_exit_after_failure_is_zero \
	test_exit_with_ampersand \
	test_eof_without_exit \
	test_empty_input \
	test_512_arguments \
	test_2048_character_line \
	test_sigint_stops_foreground \
	test_sigint_does_not_end_shell \
	test_sigint_does_not_stop_background
do
	run_test "$t"
done

printf '\n%d of %d tests passed\n' "$passed" "$total"
[ "$passed" -eq "$total" ]
