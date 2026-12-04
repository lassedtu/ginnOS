#!/usr/bin/env python3
"""Write the package index of a folder of rat packages.

usage: mkindex.py <package folder> <arch> [<sequence>]

  <package folder>  the .rat files (build/<arch>/packages); index.conf goes here
  <arch>            i686 or x86_64: the packages of this architecture and "any"
  <sequence>        a number larger than the one of the last index that was
                    published. The default is the time now in seconds, which
                    grows by itself.

The index is a libconf file that librat reads (src/lib/rat/index.c):
the date, the sequence and the architecture, then one section for each
package with the fields of its .RATINFO (depends only when it has one)
and the file name, size and SHA-256 of the file. tools/rat/sign.sh
signs it.
"""

import datetime
import gzip
import hashlib
import os
import re
import sys
import tarfile
import time

FIELDS = ("name", "version", "release", "arch", "installed_size", "description", "licence")


class BadPackage(Exception):
    """a package file that cannot be in the index"""


def read_ratinfo(path):
    """the [package] fields of the .RATINFO of a package file"""
    with gzip.open(path, "rb") as gz, tarfile.open(fileobj=gz, mode="r|") as tar:
        first = tar.next()
        if first is None or first.name != ".RATINFO" or not first.isfile():
            raise BadPackage(f"{path}: .RATINFO is not the first member")
        text = tar.extractfile(first).read().decode("utf-8")
    values = {}
    section = ""
    for line in text.splitlines():
        line = line.strip()
        if not line or line[0] in "#;":
            continue
        if line.startswith("[") and line.endswith("]"):
            section = line[1:-1].strip()
        elif "=" in line and section == "package":
            key, value = (part.strip() for part in line.split("=", 1))
            values[key] = value
    for field in FIELDS:
        if field not in values and field not in ("description", "licence"):
            raise BadPackage(f"{path}: .RATINFO has no {field}")
    return values


def file_facts(path):
    """the size and the SHA-256 of a file"""
    digest = hashlib.sha256()
    size = 0
    with open(path, "rb") as f:
        for block in iter(lambda: f.read(1 << 16), b""):
            digest.update(block)
            size += len(block)
    return size, digest.hexdigest()


def make_index(folder, arch, sequence):
    """write <folder>/index.conf. @return the number of packages"""
    sections = []
    names = set()
    for file in sorted(os.listdir(folder)):
        if not file.endswith(".rat"):
            continue
        info = read_ratinfo(os.path.join(folder, file))
        if info["arch"] not in (arch, "any"):
            continue
        expected = f"{info['name']}-{info['version']}-{info['release']}-{info['arch']}.rat"
        if file != expected:
            raise BadPackage(f"{file}: the name must be {expected}")
        if info["name"] in names:
            raise BadPackage(f"{info['name']}: two files of this package in {folder}")
        names.add(info["name"])
        size, sha = file_facts(os.path.join(folder, file))
        lines = [f"[{info['name']}]"]
        lines += [f"{field} = {info.get(field, '')}" for field in FIELDS]
        if info.get("depends"):
            lines.append(f"depends = {info['depends']}")
        lines += [f"file = {file}", f"size = {size}", f"sha256 = {sha}"]
        sections.append("\n".join(lines))

    today = datetime.datetime.now(datetime.timezone.utc).strftime("%Y-%m-%d")
    head = f"generated = {today}\nsequence = {sequence}\narch = {arch}\n"
    text = head + "".join("\n" + s + "\n" for s in sections)
    temp = os.path.join(folder, "index.conf.new")
    with open(temp, "w", encoding="utf-8") as f:
        f.write(text)
    os.replace(temp, os.path.join(folder, "index.conf"))
    return len(sections)


def main():
    if len(sys.argv) not in (3, 4):
        print("usage: mkindex.py <package folder> <arch> [<sequence>]", file=sys.stderr)
        return 2
    folder, arch = sys.argv[1], sys.argv[2]
    sequence = sys.argv[3] if len(sys.argv) == 4 else str(int(time.time()))
    if arch not in ("i686", "x86_64") or not re.fullmatch(r"[1-9][0-9]{0,18}", sequence):
        print("mkindex: the arch must be i686 or x86_64 and the sequence a positive number",
              file=sys.stderr)
        return 2
    try:
        count = make_index(folder, arch, sequence)
    except (BadPackage, OSError, tarfile.TarError) as error:
        print(f"mkindex: {error}", file=sys.stderr)
        return 1
    plural = "" if count == 1 else "s"
    print(f"mkindex: {os.path.join(folder, 'index.conf')}: {count} package{plural}, "
          f"sequence {sequence}")
    return 0


if __name__ == "__main__":
    sys.exit(main())
