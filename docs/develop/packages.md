# Make a package

A port with a `package.conf` file becomes a rat package. `make packages`
builds the ports and writes one package for each into
`build/packages/` (i686) or `build/x86_64/packages/` (x86_64):

```
make packages
make packages ARCH=x86_64
```

To install a package, see [Packages](../use/packages.md).

## package.conf

`ports/<name>/package.conf` is a settings file with a `[package]`
section:

```
[package]
description = The Lua programming language interpreter
licence = MIT
release = 1
```

| Key | Value |
| --- | --- |
| `description` | one line, at most 512 bytes |
| `licence` | the licence of the program, at most 512 bytes |
| `release` | a number from 1. Make it larger when the package changes and the version does not |
| `name` | the package name, if it is not the name of the port folder |
| `arch` | `any` for a package with no machine code; else leave it out |

The version comes from the `<NAME>_VERSION="..."` line in the port's
`build.sh`. A name has 1 to 32 characters from `a-z`, `0-9`, `+`, `.` and
`-`, and starts with a letter or a digit. A version has 1 to 32
characters from `A-Z`, `a-z`, `0-9`, `.`, `+`, `~` and `_`.

## What goes in the package

The package has every file, folder and symbolic link in the port's root
folder, `build/ports/<name>/root/` (`build/x86_64/ports/<name>/root/`
for x86_64). `tools/rat/mkpkg.py` checks the same rules as rat, so a
package that it makes is one that rat installs:

- only files, folders and symbolic links, with no setuid, setgid or
  sticky bit,
- paths of at most 255 bytes, with no `.`, `..` or empty parts and no
  control characters,
- link targets that are relative, at most 100 bytes, and inside the
  package,
- no path in `var/lib/rat`, `dev`, `proc` or `tmp`.

`mkpkg.py` makes the same bytes from the same files: it sorts the
members, sets every time to 0 and every owner to root.

A file that is also in the ginnOS image is a conflict. A port that
becomes a package must not also install its files into the image.
