# Check a disk before Fix tags or Rename albums works on it

Fix tags replaces a song's file by a new one. To do that safely, it depends on
two things of the disk's file system: a read lease, which keeps other programs
from the file during the write, and the exchange of two names in one step. When
the time of an original is over, it also has to find both files on the disk as
it left them, before it lets the original go. An undo exchanges the same two
names back, and has to end with each original as it was, byte for byte.

Rename albums moves an album's files and folders to other names. It depends on
a rename that never replaces a file, and it finds each file by its inode after a
crash. The check moves the folder of an album with everything in it, ends Axis
at each step of that, and moves it back. Every file has to have the same bytes
all the way.

The usual tests run in memory. This check runs the same tests in a folder on the
disk that holds your music, before you switch on **Fix tags** or **Rename
albums**.

## Before you start

- You need this repository, the tools that build Axis, and Podman or Docker.
  The check starts a throwaway PostgreSQL in a container. It doesn't use the
  database of your Axis.
- Run it as the user that Axis runs as, on the machine that has the disk. A
  network share gives another answer than the disk behind it.
- You need about 200 MB free on the disk.

## Run the check

1. Make an empty folder on the disk, outside your library folders:

   ```sh
   mkdir /mnt/music-disk/axis-check
   ```

2. From the top of the repository, run the check on that folder:

   ```sh
   sh tests/fix-tags-on-disk.sh /mnt/music-disk/axis-check
   ```

   It takes about eight minutes. One test waits for almost a minute.

3. Read the last line. If it says that every test that the disk needs ran and
   passed, the disk does what Fix tags and Rename albums need. If it doesn't,
   leave both off, and report the lines that start with `not ok` or that contain `SKIP`. A
   test that was skipped shows nothing about your disk, so the check fails when
   a test of the lease, the exchange, the write, the release of originals, the
   undo, or the moves didn't run.

4. Remove the empty folder:

   ```sh
   rmdir /mnt/music-disk/axis-check
   ```

Repeat the check for each disk that holds music, and again after you change a
disk's file system.

## What the check changes

The tests make their own files, with made-up songs, in the folder that you
give, and remove them. The check refuses a folder that isn't empty, and it
reads and writes no other file on the disk.

## What the check doesn't show

- A real power cut. The tests end Axis at each step and undo a step as a disk
  that lost it would, but they can't make a disk lose what it said it kept.
- A disk with bad sectors or a cache that ignores flushes.
