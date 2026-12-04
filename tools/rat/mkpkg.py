#!/usr/bin/env python3
"""Make a rat package from the root folder of a port.

usage: mkpkg.py <port folder> <port root> <arch> <output folder>

  <port folder>    ports/<name>: its package.conf and build.sh
  <port root>      the files the port installs (build/<arch>/ports/<name>/root)
  <arch>           i686 or x86_64 (package.conf can say "arch = any")
  <output folder>  the package goes here, as <name>-<version>-<release>-<arch>.rat

package.conf is a libconf file:

    [package]
    description = The Lua programming language interpreter
    licence = MIT
    release = 1
    depends = zlib, lua (>= 5.4)

depends is optional: the packages that this one needs, each with an
optional oldest version ("name (>= version)" or "name (>= version-release)").

The name is the name of the port folder unless package.conf has "name".
The version is the value of the <NAME>_VERSION="..." line in build.sh.

The package is a ustar archive in gzip, the same bytes for the same files:
the members are sorted, every time is 0, and every owner is root. The
script checks the files with the rules of the reader in src/lib/rat, so a
package that it makes is one that rat installs.
"""

import gzip
import io
import os
import re
import stat
import sys
import tarfile

NAME_RE = re.compile(r"^[a-z0-9][a-z0-9+.-]{0,31}$")
VERSION_RE = re.compile(r"^[0-9A-Za-z.+~_]{1,32}$")
DEPEND_RE = re.compile(r"^([a-z0-9][a-z0-9+.-]{0,31})"
                       r"(?:\s*\(>=\s*[0-9A-Za-z.+~_]{1,32}(?:-[1-9][0-9]{0,5})?\s*\))?$")
DEPENDS_MAX = 64
RESERVED = ("var/lib/rat", "dev", "proc", "tmp")
TEXT_MAX = 512


class PackageError(Exception):
    """a port that cannot be a package"""


def read_conf(path):
    """the keys of the [package] section of a libconf file"""
    values = {}
    section = ""
    with open(path, encoding="utf-8") as f:
        for line in f:
            line = line.strip()
            if not line or line[0] in "#;":
                continue
            if line.startswith("[") and line.endswith("]"):
                section = line[1:-1].strip()
                continue
            if "=" not in line:
                raise PackageError(f"{path}: a line without '=': {line}")
            key, value = (part.strip() for part in line.split("=", 1))
            if len(value) >= 2 and value[0] == value[-1] == '"':
                value = value[1:-1]
            if section == "package":
                values[key] = value
    return values


def check_depends(name, text):
    """the rules of the depends field in src/lib/rat/info.c. @return the normal text"""
    if not text.strip():
        return ""
    items = [item.strip() for item in text.split(",")]
    if len(items) > DEPENDS_MAX:
        raise PackageError(f"depends: more than {DEPENDS_MAX} packages")
    seen = set()
    for item in items:
        match = DEPEND_RE.match(item)
        if not match:
            raise PackageError(f"depends: \"{item}\" is not \"name\" or \"name (>= version)\"")
        if match.group(1) == name:
            raise PackageError("depends: the package needs itself")
        if match.group(1) in seen:
            raise PackageError(f"depends: {match.group(1)} two times")
        seen.add(match.group(1))
    return ", ".join(items)


def read_version(build_sh):
    """the value of the first <NAME>_VERSION="..." line"""
    with open(build_sh, encoding="utf-8") as f:
        for line in f:
            match = re.match(r'^[A-Z0-9_]+_VERSION="([^"]*)"', line)
            if match:
                return match.group(1)
    raise PackageError(f"{build_sh}: no <NAME>_VERSION=\"...\" line")


def check_path(rel):
    """the rules of rat_check_path, and the paths a package must not have"""
    if len(rel.encode()) > 255:
        raise PackageError(f"{rel}: the path is longer than 255 bytes")
    if any(ord(c) < 0x20 or c == "\x7f" for c in rel):
        raise PackageError(f"{rel!r}: the path has a control character")
    if any(part in ("", ".", "..") for part in rel.split("/")):
        raise PackageError(f"{rel}: the path has an empty, \".\" or \"..\" part")
    if any(rel == r or rel.startswith(r + "/") for r in RESERVED):
        raise PackageError(f"{rel}: the path is not allowed in a package")


def check_link(rel, target):
    """the rules of rat_check_link"""
    if not target or len(target.encode()) > 100 or target.startswith("/"):
        raise PackageError(f"{rel}: the link target must be relative, 1 to 100 bytes")
    depth = rel.count("/")
    for part in target.split("/"):
        if part == "..":
            depth -= 1
            if depth < 0:
                raise PackageError(f"{rel}: the link target is outside the package")
        elif part not in ("", "."):
            depth += 1


def collect(root):
    """the members of the root folder, sorted: (path, lstat, link target)"""
    members = []
    for folder, dirs, files in os.walk(root):
        dirs.sort()
        for name in sorted(dirs + files):
            full = os.path.join(folder, name)
            rel = os.path.relpath(full, root).replace(os.sep, "/")
            st = os.lstat(full)
            check_path(rel)
            if stat.S_IMODE(st.st_mode) & ~0o777:
                raise PackageError(f"{rel}: a setuid, setgid or sticky bit")
            target = None
            if stat.S_ISLNK(st.st_mode):
                target = os.readlink(full)
                check_link(rel, target)
            elif not (stat.S_ISDIR(st.st_mode) or stat.S_ISREG(st.st_mode)):
                raise PackageError(f"{rel}: only files, folders and symbolic links")
            members.append((rel, st, target))
    members.sort(key=lambda m: m[0])
    return members


def tar_info(rel, st, target):
    """a ustar header with no times and root as the owner"""
    info = tarfile.TarInfo(rel)
    info.mode = stat.S_IMODE(st.st_mode)
    info.mtime = 0
    info.uid = info.gid = 0
    info.uname = info.gname = "root"
    if target is not None:
        info.type = tarfile.SYMTYPE
        info.linkname = target
    elif stat.S_ISDIR(st.st_mode):
        info.type = tarfile.DIRTYPE
    else:
        info.type = tarfile.REGTYPE
        info.size = st.st_size
    return info


def make_package(port_dir, port_root, arch, out_dir):
    """write the package. @return its path"""
    conf_path = os.path.join(port_dir, "package.conf")
    conf = read_conf(conf_path)
    name = conf.get("name", os.path.basename(os.path.normpath(port_dir)))
    version = read_version(os.path.join(port_dir, "build.sh"))
    release = conf.get("release", "")
    arch = conf.get("arch", arch)
    description = conf.get("description", "")
    licence = conf.get("licence", "")
    depends = check_depends(name, conf.get("depends", ""))
    if not NAME_RE.match(name):
        raise PackageError(f"{name}: not a package name")
    if not VERSION_RE.match(version):
        raise PackageError(f"{version}: not a version")
    if not release.isdigit() or int(release) == 0:
        raise PackageError(f"{conf_path}: release must be a positive number")
    if arch not in ("i686", "x86_64", "any"):
        raise PackageError(f"{arch}: not an architecture")
    for text in (description, licence):
        if len(text) > TEXT_MAX or any(ord(c) < 0x20 for c in text):
            raise PackageError(f"{conf_path}: a text field is too long or has a control character")

    members = collect(port_root)
    if not members:
        raise PackageError(f"{port_root}: the port installs no files")
    installed_size = sum(st.st_size for _, st, target in members
                         if target is None and stat.S_ISREG(st.st_mode))
    ratinfo = (
        "[package]\n"
        f"name = {name}\n"
        f"version = {version}\n"
        f"release = {int(release)}\n"
        f"arch = {arch}\n"
        f"description = {description}\n"
        f"licence = {licence}\n"
        f"installed_size = {installed_size}\n"
        + (f"depends = {depends}\n" if depends else "")
    ).encode()

    os.makedirs(out_dir, exist_ok=True)
    # an older file of this package only: a version has no '-', so the
    # file of "hello-lib" does not match "hello"
    own = re.compile(re.escape(name) + r"-[0-9A-Za-z.+~_]+-[0-9]+-" + re.escape(arch) + r"\.rat")
    for old in os.listdir(out_dir):
        if own.fullmatch(old):
            os.remove(os.path.join(out_dir, old))
    path = os.path.join(out_dir, f"{name}-{version}-{int(release)}-{arch}.rat")
    temp = path + ".new"
    with open(temp, "wb") as raw:
        with gzip.GzipFile(filename="", mode="wb", fileobj=raw, mtime=0) as gz:
            with tarfile.open(fileobj=gz, mode="w", format=tarfile.USTAR_FORMAT) as tar:
                info = tarfile.TarInfo(".RATINFO")
                info.size = len(ratinfo)
                info.mode = 0o644
                info.mtime = 0
                info.uname = info.gname = "root"
                tar.addfile(info, io.BytesIO(ratinfo))
                for rel, st, target in members:
                    info = tar_info(rel, st, target)
                    if info.type == tarfile.REGTYPE:
                        with open(os.path.join(port_root, rel), "rb") as data:
                            tar.addfile(info, data)
                    else:
                        tar.addfile(info)
    os.replace(temp, path)
    return path


def main():
    if len(sys.argv) != 5:
        print("usage: mkpkg.py <port folder> <port root> <arch> <output folder>", file=sys.stderr)
        return 2
    try:
        path = make_package(*sys.argv[1:])
    except (PackageError, OSError) as error:
        print(f"mkpkg: {error}", file=sys.stderr)
        return 1
    print(f"mkpkg: {path}")
    return 0


if __name__ == "__main__":
    sys.exit(main())
