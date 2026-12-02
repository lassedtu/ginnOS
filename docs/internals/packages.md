# The package manager

The package manager has three parts:

| Part | Where | What it does |
| --- | --- | --- |
| librat | `src/lib/rat/` | reads and checks packages, keeps the database, installs and removes |
| `rat` | `src/user/rat/` | the command: options, messages, the root check |
| the tools | `tools/rat/` | `mkpkg.py` makes packages on the host; `base_files.py` writes the database of a new image |

librat uses zlib from its port (`ports/zlib/`). Without the zlib port
(`make PORTS=`) librat and `rat` are not built.

## The package file

A package is a ustar archive in gzip. The first member is `.RATINFO`, a
settings file:

```
[package]
name = lua
version = 5.4.9
release = 1
arch = i686
description = The Lua programming language interpreter
licence = MIT
installed_size = 223507
```

librat refuses GNU and pax headers, hard links, devices, a bad header
checksum, data after the end blocks, and every path or link that breaks
the rules in [Make a package](../develop/packages.md#what-goes-in-the-package).
The folder of each path must also be a folder member of the package, so
librat never makes a folder that the package does not list. A package has
at most 65536 members, and `.RATINFO` is at most 64 KiB.

## The database

The database is in `/var/lib/rat`:

| Path | Contents |
| --- | --- |
| `base.files` | every path of the image, one on each line. The build writes it with `base_files.py` |
| `installed/<name>/info` | the `.RATINFO` of the package, with `installed` (the UTC time) added |
| `installed/<name>/files` | one line for each member: type, mode, SHA-256 or link target, path |
| `lock` | an `flock` lock that an install or a remove holds |
| `transaction` | the change in progress, if there is one |
| `stage/` | the files of a change before they move into place |

A line of `files` has four fields with tabs between them:

```
d	0755	-	usr/share/doc/lua
f	0755	3c9e...	bin/lua
l	0777	lua	bin/lua5.4
```

The lua package has no link; the third line shows the form of one.

A package can share a folder with the base system and with other
packages. It cannot share a file or a link.

## Install and remove

An install has two steps:

1. The prepare step changes nothing outside `/var/lib/rat`. It unpacks
   the package into `stage/`, with each file named `f` and the SHA-256 of
   its path. It checks each path against `base.files`, the other
   packages and the disk, and writes the new record into `stage/record/`.
2. The transaction makes the folders, moves the files and links from
   `stage/` into place, and moves the record to `installed/<name>/`.

A remove is only a transaction: it removes the files and links, then each
folder that is empty and that no other package and not the base system
uses (the deepest first), then the record.

## Transactions

The `transaction` file has one operation on each line:

```
rat-transaction 1
note install lua 5.4.9-1
mkdir 0755 usr/share/doc/lua
move f3a9... bin/lua
record lua
end
```

librat writes the list to `transaction.new`, calls `fsync`, and renames
it to `transaction`, so the file is complete or not there. Then it does
the operations in order. When they are done, it removes the file and
`stage/`. Each operation gives the same result when it runs again: a
`move` whose source is gone is done, a `remove` of a missing path is
done. So when `rat_open` for writing finds a `transaction` file, it runs
all of it again and reports the `note`. A file without its first line or
its `end` line is damaged, and `rat_open` fails.

A prepare step that stops leaves only `stage/`, and nothing outside
`/var/lib/rat` changed. The next `rat_open` for writing removes it.

The host tests stop a change after each operation (`rat_test_stop_after`)
and check that the next open finishes it.

## Tests

`make host-test` runs `src/lib/rat/test/`. It makes packages with its own
tar writer (`tarball.c`), installs them into a folder on the host, and
checks the refused packages, the queries, `verify`, conflicts, remove,
the lock and the interrupted changes.
