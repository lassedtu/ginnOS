# Packages

`rat` installs and removes packages: programs that are not part of the
ginnOS image. A package is one file, `<name>-<version>-<release>-<arch>.rat`,
for example `lua-5.4.9-1-x86_64.rat`. rat does not download packages:
copy the file to the computer first.

```
$ rat install lua-5.4.9-1-x86_64.rat
Installed lua 5.4.9-1.
$ lua -v
Lua 5.4.9  Copyright (C) 1994-2026 Lua.org, PUC-Rio
$ rat remove lua
Removed lua 5.4.9-1.
```

`install` and `remove` need root. In the text session the shell is root
already; on the desktop, use `su`. The other commands work for every user.

## The commands

| Command | What it does |
| --- | --- |
| `rat install FILE.rat...` | install package files |
| `rat install --force FILE.rat...` | install, and replace files that no package owns |
| `rat remove NAME...` | remove installed packages |
| `rat list` | list the installed packages, with version and description |
| `rat info NAME` | show the details of an installed package |
| `rat info FILE.rat` | show the details of a package file, without installing it |
| `rat files NAME` | list the folders, files and links of an installed package |
| `rat owner PATH...` | show the package that owns a path, or `base system` |
| `rat verify [NAME...]` | compare the installed files with the record; all packages without a name |
| `rat --root DIR COMMAND` | work on the root file system in `DIR`, not on `/` |
| `rat --help` | show the commands |

rat exits with status 0 on success, 1 when a command fails or `verify`
finds a difference, and 2 for a wrong command line.

## What rat refuses

rat checks the whole package before it changes a file. It refuses a
package when:

- the file is damaged or is not a rat package,
- the package is for the other architecture (`i686` or `x86_64`),
- a path in the package is a file of the base system or of another
  package,
- a file in the package is already on the disk and no package owns it.
  `--force` replaces such a file,
- the same package, or another version of it, is installed. Remove the
  old version first.

## Changed files

`rat verify` reports each file that is missing, changed, of another type
or with other permissions:

```
$ rat verify lua
lua: /bin/lua: changed
lua: /usr/share/doc/lua/COPYRIGHT: permissions 0700, not 0644
```

`rat remove` removes a changed file too, and says so. A folder stays when
another package or the base system uses it, or when it has other files
in it.

## Power cuts

If the power goes off during an install or a remove, the next `rat
install` or `rat remove` finishes the change first and tells you which
one it was. Until then, the other commands show a warning.

## The image in RAM

When ginnOS starts from the image in RAM (no disk), rat warns before
`install` and `remove`: the change is lost at the next boot.
