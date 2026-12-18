# The file systems

The virtual file system (VFS) gives all file systems one interface:
`open`, `read`, `write`, `stat`, `getdents` and the others. ginnOS has
four file systems: ext2 on the disk, and devfs, tmpfs and procfs in
memory.

The code: [`src/kernel/vfs/`](https://github.com/lassedtu/ginnOS/tree/main/src/kernel/vfs),
[`src/kernel/fs/`](https://github.com/lassedtu/ginnOS/tree/main/src/kernel/fs),
[`src/fs/ext2/`](https://github.com/lassedtu/ginnOS/tree/main/src/fs/ext2)

```mermaid
flowchart TB
    sys["system calls: open, read, write, stat, getdents, ..."] --> fd["the file descriptor table of the process"]
    fd --> file["open-file descriptions (file_t + file_ops_t)"]
    file --> vfs["the VFS: the mount table, paths, permissions"]
    file --> pipe["pipes and FIFOs"]
    file --> sock["sockets"]
    file --> tty["terminals"]
    vfs --> ext2["ext2 on /"]
    vfs --> devfs["devfs on /dev"]
    vfs --> tmpfs["tmpfs on /tmp"]
    vfs --> procfs["procfs on /proc"]
    ext2 --> cache["the block cache"]
    cache --> disk["the disk driver"]
```

## The mounts

| Path | File system | What it has |
| --- | --- | --- |
| `/` | ext2 | the root file system, from the disk or from the copy in RAM |
| `/dev` | devfs | the devices |
| `/tmp` | tmpfs | files in kernel memory, 8 MiB at most. They go at reboot. |
| `/proc` | procfs | the state of the kernel, as text |

The kernel mounts these four at boot. There is no `mount` system call.
The mount table finds the mount with the longest path that matches the
start of a path.

## Open files

A file descriptor points to an open-file description (`file_t`). `dup`,
`dup2` and `fork` share the description, so they share the file
offset and the status flags. The description closes when its last
descriptor closes.

Each kind of file (a file of a file system, a pipe end, a socket, a
terminal) gives its own `file_ops_t`, so the system calls do not look
at the kind.

`poll` and `select` ask each file if it is ready. A process in `poll`
sleeps on one shared queue. A change that can make a file ready (data in
a pipe, a key press) wakes all processes in `poll`, and each checks its
files again.

## Paths and permissions

Paths are absolute in the VFS. The kernel adds the current folder of
the process to a relative path, and removes `.` and `..`. It follows up
to 40 symbolic links in one path, then returns `ELOOP`.

The permission check uses the effective user ID: the bits of the owner,
of the group, or of the others. Root can read and write all files, and
run each file that has at least one execute bit. The kernel checks the
file and its parent folder. It does not check the folders above the
parent.

`flock` gives advisory locks on whole files.

## ext2

The ext2 driver reads and writes the ext2 format: files, folders, hard
links, symbolic links (short targets in the inode), named pipes and
device nodes. A file can use direct, indirect, double indirect and
triple indirect blocks. The driver refuses a file system with an
incompatible feature other than `filetype`, so ext3 journals and ext4
extents do not work.

File sizes and offsets are 64 bits. A regular file keeps the high 32
bits of its size in the inode field `i_dir_acl`, and the first file of
2 GiB or more sets the `large_file` feature, as Linux does. The largest
file is what the block tables can map, and at most 2 TiB (the inode
counts its blocks in 32 bits):

| Block size | Largest file |
| --- | --- |
| 1 KiB | about 16 GiB |
| 2 KiB | about 256 GiB |
| 4 KiB | 2 TiB |

A write or `ftruncate` past that size fails with `EFBIG`. A part of a
file that was never written is a hole: it uses no blocks and reads as
zeros, so a file can be larger than the disk.

The root file system is the first partition with the label
`GINNOS_EXT2` on an IDE, SATA or NVMe disk. If there is none, it is the
image that Limine loaded into RAM. The build makes the image with
[`tools/ext2/make_image.py`](https://github.com/lassedtu/ginnOS/blob/main/tools/ext2/make_image.py),
and the owners and modes of its files are in
[`tools/ext2/permissions`](https://github.com/lassedtu/ginnOS/blob/main/tools/ext2/permissions).

One mutex protects the ext2 driver, so one process uses it at a time.

### The block cache

A cache of 1024 sectors (256 sets, 4 sectors each) is between ext2 and
the disk. A read uses the cache. A write goes to the disk at once and
also updates the cache (write through), so the kernel keeps no data
that is not written.

### Sync

A SATA or NVMe drive can keep a write in its own cache before it is on
the media, and a power cut loses it. `fsync`, `fdatasync` and `sync`
send a flush command to the drive (FLUSH CACHE EXT on SATA, Flush on
NVMe) and wait for it. The ATA driver flushes after each write. The
`reboot` system call syncs before it restarts or turns off the
machine.

| Call | What it flushes |
| --- | --- |
| `fsync(fd)`, `fdatasync(fd)` | the drive of the file. A pipe or a socket gives `EINVAL` |
| `sync()` | the drive of each mounted file system |

tmpfs, procfs and devfs keep nothing that a power cut can lose, so a
sync of their files does nothing.

### The clean flag

ext2 keeps the state of the volume in the `s_state` field of the
superblock, as Linux does:

| Event | What changes on the disk |
| --- | --- |
| the root becomes writable | `EXT2_VALID_FS` is cleared, `s_mnt_count` goes up by one, `s_mtime` is set |
| `reboot`, `poweroff` | `s_state` gets back the state it had before that, and the drive is flushed. Writes after this fail with `EROFS` |
| damaged data found | `EXT2_ERROR_FS` is set at once |

So a power cut leaves the volume without `EXT2_VALID_FS`, and the next
boot checks it. If the volume becomes writable without a check, the
console and the kernel log get a warning, and the volume stays "not
clean" after the next clean shutdown too. Only a check makes it clean
again. `/proc/mounts` shows `ro` for a volume that refuses writes.

The driver marks the volume with `EXT2_ERROR_FS` and reports
`ext2: damaged data, run fsck: ...` when it finds:

- a directory entry with a bad length,
- a block or inode number past the end of the volume,
- a free of a block or inode that is free already. The free counts do
  not change.

What happens then depends on `s_errors` in the superblock. With 1
(continue), the value that `mke2fs` sets, the driver continues. With 2
(read-only) or 3 (panic), the volume refuses all writes from then on.
ginnOS does not panic.

### The check at boot

The kernel mounts the root read-only, so a write fails with `EROFS`.
Before init starts anything else, it runs `fsck.ext2 -p` on the device of
the root (`src/user/init/root.c`). A clean volume takes no time: the
check reads only the superblock. The exit status decides what comes next:

| Status | What init does |
| --- | --- |
| 0 | makes the root writable, and the boot goes on |
| 1 | restarts the computer, because the kernel can have old data of the repaired files in memory |
| other | prints the problem, and starts a root shell on the console |

In that shell the root is still read-only. `fsck.ext2 -y /dev/root`
repairs the rest, and `exit` restarts the computer. To start without a
repair, run `mount -o remount,rw /` and then `exit`.

`mount -o remount,rw /` is the system call `mount` with `MS_REMOUNT`. The
kernel reads the superblock again at that point, because the check can
have written it. No other use of `mount` is possible: the kernel makes
all the mounts itself.

There is no check if the root is in RAM, or if the kernel command line
has the option `rw`. With `rw` the root is writable from the start. A
kernel that finds no `/bin/init` also makes the root writable, and starts
`/bin/sh`.

### fsck.ext2

`fsck.ext2` (`src/user/fsck.ext2/`) checks a volume, and repairs it with
`-p` or `-y`. Only root can use the disks:

```
fsck.ext2 -f /dev/hda1
```

| Option | Effect |
| --- | --- |
| `-n` | change nothing (the default) |
| `-p` | repair what loses no data, and stop at the first other problem |
| `-y` | repair all problems |
| `-f` | check a volume that is marked clean too |

Without `-f` it checks only a volume that is not clean, or that reached
its maximum mount count. A volume that is mounted for writes can be
checked with `-n`, but a file that changes during the check can look like
a problem. `-p` and `-y` refuse such a volume: the kernel would write its
old copy of the structures over the repairs. `fsck.ext2` also accepts an
image file.

It has five passes, as `e2fsck`:

1. Each inode: the mode, the size, the block count, and block numbers
   that are outside the volume or used two times.
2. Each directory entry: the length, the name, the inode and the file
   type, and the `.` and `..` entries.
3. Each directory has a way up to the root.
4. The link count of each inode against the names found.
5. The bitmaps and the free counts against the blocks and inodes found.

After a pass that repaired something, the check starts again from pass 1,
so each pass uses maps that agree with the disk. The repair is complete
when a round finds no problem. Then the volume is marked clean.

| Exit status | Meaning |
| --- | --- |
| 0 | no problems |
| 1 | problems found, and all repaired |
| 4 | problems left |
| 8 | the check could not run, or a read or a write failed |
| 16 | wrong arguments |

What the repairs do with the files:

- A file or directory without a name goes to `/lost+found` with the name
  `#` and its inode number. The directory is made if it does not exist.
  An empty file without a name is removed.
- When two files use the same block, the second gets a copy of it.
- A file with a damaged type becomes a regular file with the mode `0600`.
- A block number outside the volume becomes a hole.

`mke2fs` puts a copy of the superblock and the group descriptors in
group 1. `fsck.ext2` compares the place of each structure with this copy.
If they differ, or the first ones are damaged, it uses the copy, and `-y`
writes it back. With a wrong inode table, every file looks damaged, and a
repair would destroy it. So on a volume with one group, which has no
copy, the check stops with status 8 if the superblock is damaged or the
root directory is not at its place.

The repairs that need a free block or inode stop with status 8 on a full
volume.

`fsck.ext2` does not check the contents of the reserved inodes (such as
the resize inode), the hash trees of directories, the contents of
extended attributes, or the journal and orphan list fields of the
superblock. ginnOS does not use these.

## devfs

devfs shows the devices that the drivers register. You cannot make or
remove files in it. Each device gives its own `read`, `write`, `ioctl`
and `mmap`. In QEMU with `make run`, `/dev` has:

| Device | What it is |
| --- | --- |
| `hda`, `hda1` | the first disk, and its partitions |
| `fb0`, `display` | the framebuffer, and the display for the window server |
| `kbd`, `input` | the keyboard, and the input events (keys and pointer) |
| `tty0` | the console |
| `ptmx`, `pts/` | the pseudo-terminals |
| `dsp` | the sound card (only with a sound card) |
| `null`, `zero`, `random`, `urandom` | the usual devices |
| `kmsg` | the kernel log: a read gives the last 64 KiB (`dmesg`), a write adds a line |
| `pit` | the timer |

The root partition (`hda1` or `root`) uses the same block cache as the
file system, so both see the same data. The whole disk (`hda`) goes to the
driver: a read sees what the file system wrote, because the cache writes
through, but the cache does not see a write. Do not write to the disk of a
file system that is mounted for writes. As on Linux, nothing stops root
from this. `fsync` flushes the drive.

The mode of the disks is `0600`, because a raw disk has the files of every
user; the other devices have `0666`. An error ends a read or a write
early, so a program must compare the length with the size of the device.

## tmpfs

tmpfs keeps each file in one buffer on the kernel heap, which grows
when you write. It has folders and symbolic links, but no hard links.
A file that is removed while it is open stays until its last close.

## procfs

| File | What it shows |
| --- | --- |
| `/proc/meminfo` | the physical memory and the kernel heap |
| `/proc/uptime` | the seconds since boot, and the idle seconds of all cores together |
| `/proc/pci` | the PCI functions |
| `/proc/interrupts` | the device interrupts: the name, the method, the vector or line, the count and the core |
| `/proc/audio` | the sound device and its counters |
| `/proc/net` | the network interfaces and their counters |
| `/proc/cpuinfo` | the cores that run, with their local APIC ids |
| `/proc/stat` | the ticks of all cores, then of each core: user, nice, system and idle, as on Linux |
| `/proc/mounts` | the mounted file systems, one line each, as on Linux: the device, the mount point, the type, `rw 0 0`. The root device is `ram0` when the root is the image in RAM. |
| `/proc/<pid>/status` | the name, state, parent and resources of a process |
| `/proc/self` | the folder of the process that reads it |

procfs makes the text of a file when you open it. A program that reads
the file in parts gets one consistent copy.
