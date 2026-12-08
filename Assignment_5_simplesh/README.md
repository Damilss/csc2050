# simplesh

A small Unix shell written in C for CSC 2050, Assignment 5.

Author: Emilio Scott <escott15@calpoly.edu>

## Build and run

```sh
make            # builds simplesh and ls in this directory
./simplesh      # start the shell
make test       # builds everything, runs every unit test and the whole-shell test
make zip        # simplesh.zip to submit: Makefile, README, and source only
make clean      # removes everything make built
```

The two programs must stay in the same directory: simplesh runs `ls` from
the directory its own executable is in, no matter what directory you `cd` to.

## Using the shell

The prompt is `: `. Each line is one command:

```
command [arg1 arg2 ...] [< input_file] [> output_file] [&]
```

| Feature | Example | What happens |
|---|---|---|
| Run a program from `PATH` | `wc -l notes.txt` | Found with `execvp`, the same search bash uses |
| Input redirect | `wc < junk` | `junk` opened read-only as standard input |
| Output redirect | `ls > junk` | `junk` opened write-only, created or truncated |
| Both, either order | `sort < in > out` | |
| Background | `sleep 15 &` | Prints `background pid is N`, prompts right away |
| Comment | `# anything` | Ignored |
| Blank line | | Re-prompts |

Errors set the exit status to 1:

```
: wc < badfile
simplesh: cannot open badfile for input
: badfile
badfile: no such file or directory
```

Lines can be up to 2048 characters, and a command can have up to 512
arguments. There is no quoting,
no `$` expansion, and no pipes; the assignment doesn't ask for them.

## Built-in commands

| Command | File | How it runs | Behavior |
|---|---|---|---|
| `cd [dir]` | `source/cd.c` | Function in the shell | `cd`, `cd ~`, and `cd ~/sub` use `$HOME`; anything else is a path |
| `status` | `source/status.c` | Function in the shell | Prints the exit value (`0`) or `terminated by signal N` of the last foreground process |
| `exit` | `source/exit.c` | Function in the shell | Changes back to the directory simplesh was launched from and ends the shell with exit status 0 |
| `ls [-l] [-a] [path ...]` | `source/ls.c` | Separate program (`fork` + `exec`) | Names sorted in the locale's order; `-l` long format with mode, links, owner, group, size (or `major, minor` for devices), time, and a `total` line; several paths are listed in sorted order, files before directories; one name per line when output isn't a terminal, like Unix `ls` |

### Why cd, status, and exit are functions

A process can only change its *own* working directory and can only end
*itself*, and a child process can't read its parent's variables. `cd` has to
move the shell, `exit` has to end it, and `status` has to read the last status
the shell remembers, so all three run as functions in the shell's own
process (`cd_builtin`, `status_builtin`, `exit_builtin`) with no `fork`.
`ls` only reads the file system, so it stays a separate program.

- A redirect still works on a built-in (`status > s.txt`): since there is no
  child, the shell saves its own standard input and output
  (`redirect_save`), redirects, runs the built-in, and puts them back
  (`redirect_restore`). If the file can't be opened, the built-in doesn't
  run and the status becomes 1.
- `&` on a built-in is ignored; it runs right away.
- Built-ins aren't processes, so they don't replace the status that `status`
  reports: `status` twice in a row prints the same thing. Every program run
  in the foreground (including `ls`) updates it.
- End of input (CTRL-D, or the end of a piped script) ends the shell the same
  way `exit` does.

## Processes and signals

- **Foreground** commands: the shell waits with `waitpid` before prompting
  again.
- **Background** commands (`&`): the shell prints the pid and doesn't wait.
  Standard input becomes `/dev/null` unless `<` was given. Before each prompt
  the shell collects finished background commands with
  `waitpid(-1, ..., WNOHANG)` and prints
  `background pid N is done: exit value N` (or `terminated by signal N`).
- **CTRL-C**: the shell ignores `SIGINT`. A foreground child gets the default
  action back right before `exec`, so CTRL-C stops it and the shell prints
  `terminated by signal 2`. Background children keep ignoring `SIGINT`.
- **Redirection** for programs happens in the child after `fork` and before
  `exec` (`source/redirect.c`), so the shell's own input and output never
  change. Built-ins are the exception described above.
- **Reading input**: the shell reads one byte at a time up to the newline.
  When a script is piped in, a command that reads one line of standard
  input (like the `read` built-in of `sh`) gets the next line of the
  script, and the shell carries on with the line after it. With buffered
  reading, the shell would already have taken those lines.
- **Background reports**: before each prompt the shell collects finished
  background jobs. If jobs are running but none has finished, it checks
  again for up to 50 ms, so a job that a foreground `kill` just signalled is
  reported right away, as in the assignment's example.

## Source files

| File | Contents |
|---|---|
| `source/simplesh.c` / `.h` | The shell: reading, parsing, building a `Command`, running built-ins, launching programs, waiting, background reporting, `main` |
| `source/redirect.c` / `.h` | `<`, `>`, the background `/dev/null` input, and saving/restoring the shell's own input and output around built-ins |
| `source/cd.c` / `.h` | The `cd` built-in (linked into simplesh) |
| `source/status.c` / `.h` | The `status` built-in (linked into simplesh) |
| `source/exit.c` / `.h` | The `exit` built-in (linked into simplesh) |
| `source/ls.c` / `.h` | The `ls` program |
| `source/ints.h` | Short integer type names (`i32`, `u32`, ...) |
| `Makefile` | Builds `simplesh` and `ls`, the tests, and the submission zip |

The `main` functions of `simplesh.c` and `ls.c` are wrapped in
`#ifndef SIMPLESH_NO_MAIN`. The Makefile also compiles those two files with
`-DSIMPLESH_NO_MAIN` (the `build/*.lib.o` objects), so the tests can link every
function without a second `main`.

## Tests

`make test` runs:

| Test | What it covers |
|---|---|
| `source/test_parseCommand.c` | Splitting a line into words |
| `source/test_simplesh.c` | Every other shell function: reading lines, building commands, running built-ins, launching, waiting, background reporting, the handler |
| `source/test_redirect.c` | Input, output, and background redirection, and saving/restoring around built-ins |
| `source/test_ls.c` | Option parsing, mode and time formatting, listing, and the built `ls` against `/bin/ls` |
| `source/test_cd.c`, `test_status.c`, `test_exit.c` | Each built-in's functions |
| `source/test_shell.sh` | The whole shell end to end, including the assignment's example session, background jobs, and CTRL-C |

The C tests share `source/test_harness.h`: every test runs in its own child
process with a timeout, so a crash or hang is reported for that test and the
rest still run. To run one file: `make build/test_ls.out && ./build/test_ls.out`.
