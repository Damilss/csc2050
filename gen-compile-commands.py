#!/usr/bin/env python3
"""Write a compile_commands.json into every folder of this repo that has .c files.

clangd (and Vim's ALE, VS Code's clangd extension) reads it to index every
source file in that folder, so go-to-definition lands on a function's body in
the .c file instead of its declaration in the .h file.

Each folder gets its own file, and so its own index, because many folders
define the same function names (src/ next to original/, one main() per
assignment); a single index for the whole repo could jump to the wrong copy.

The files hold absolute paths, so they are ignored by git: run this script
again on each machine, and after adding a new assignment or .c file.
No -std flag is given, so the compiler's default (gnu17) applies, the same as
compiling with plain `cc`.
"""
import json
import os

ROOT = os.path.dirname(os.path.abspath(__file__))
SKIP = {".git", ".cache"}
FLAGS = ["-Wall"]


def main():
    for dirpath, dirnames, filenames in os.walk(ROOT):
        dirnames[:] = sorted(d for d in dirnames if d not in SKIP)
        sources = sorted(f for f in filenames if f.endswith(".c"))
        if not sources:
            continue
        entries = [
            {
                "directory": dirpath,
                "file": os.path.join(dirpath, name),
                "arguments": ["cc", *FLAGS, "-c", name],
            }
            for name in sources
        ]
        path = os.path.join(dirpath, "compile_commands.json")
        with open(path, "w") as out:
            json.dump(entries, out, indent=2)
            out.write("\n")
        print(os.path.relpath(path, ROOT))


if __name__ == "__main__":
    main()
