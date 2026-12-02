#!/usr/bin/env python3
"""Write the rat database of a new root filesystem.

usage: base_files.py <root folder>

base.files gets every path of the root folder (folders, files and links),
relative to the root and sorted, so that rat never lets a package replace
a file of the base system. installed/ is made empty.
"""

import os
import sys

DB_DIR = os.path.join("var", "lib", "rat")


def main() -> int:
    if len(sys.argv) != 2:
        print(__doc__.strip().splitlines()[2], file=sys.stderr)
        return 2
    root = sys.argv[1]
    db = os.path.join(root, DB_DIR)
    os.makedirs(os.path.join(db, "installed"), exist_ok=True)

    paths = []
    for folder, dirs, files in os.walk(root):
        rel_folder = os.path.relpath(folder, root)
        for name in dirs + files:
            rel = name if rel_folder == "." else os.path.join(rel_folder, name)
            if rel == DB_DIR or rel.startswith(DB_DIR + os.sep):
                continue
            if any(ord(c) < 0x20 or c == "\x7f" for c in rel):
                print(f"base_files: {rel!r} has a control character", file=sys.stderr)
                return 1
            paths.append(rel)
    paths.sort()
    with open(os.path.join(db, "base.files"), "w", encoding="utf-8") as out:
        out.write("# the paths of the base system; rat does not let a package replace them\n")
        for rel in paths:
            out.write(rel + "\n")
    return 0


if __name__ == "__main__":
    sys.exit(main())
