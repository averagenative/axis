# Filter, delay and protect

This page shows you three plugins that have a say in what Axis does: **Release
rules**, **Quiet hours** and **Keep list**. Each is off until you switch it
on ([Use plugins](24-use-plugins.md)), and does nothing until you set it up.

They apply to movies, series, books and music: a book or an album is searched
and grabbed through the same steps, so **Release rules** and **Quiet hours**
apply to its releases and its grabs. For a book, **Keep list** only holds back the
deleting of files from the recycle folder, because Axis never replaces or
changes a book's file. For a MOBI, AZW or AZW3 book, Axis makes an EPUB
copy in the folder `.axis-converted` at the top of the book's disk, and
the book's own file stays as it is. **Never converted** doesn't hold back
that copy: Axis makes it for a book on the list too. See
[Read or download a book](31-read-or-download-a-book.md#read-a-mobi-azw-or-azw3-book).

For music:

- **Keep list** holds back two things: an import that would replace a song's
  file, when you replace an album's files with those of a download, and the
  deleting of a song's file from the recycle folder. Axis doesn't convert
  music, so **Never converted** has nothing to hold back. What you change by
  hand isn't held back: **Fix tags**, renaming albums, and deleting a copy.
- **Release rules** also judges the folders that Soulseek answers with. Axis
  decides whether to ask Soulseek before your rules are applied. So a release
  from an indexer that only your rules refuse can keep Axis from asking
  Soulseek.
- **Quiet hours** is asked when Axis chooses a release. A folder on Soulseek
  that Axis chose before the quiet hours, and that waits for its turn, can
  still be downloaded during them.

They make Axis more careful, never less. None of them can make it take a
release that your quality profile rejects.

## Refuse or prefer releases

1. Go to **System**, then **General**, then **Plugins**, **Release rules**, and switch it on.
2. Fill in what you need:

   - **Refuse names with**: one pattern a line. A pattern is a regular
     expression, without regard to case. `\bHDCAM\b` refuses a name with that
     word. A plain word is a pattern too.
   - **Take only names with**: a name must fit one of these.
   - **Prefer names with**: of two releases of the same quality, the one that
     fits is taken. It never prefers a lower quality to a higher one.
   - **Refuse release groups** and **Refuse what these indexers find**: one
     name a line.
   - **Smallest size (MiB)**, **Largest size (MiB)**, **Oldest (days)**,
     **Fewest seeders**: 0 for no limit. What the indexer does not say is no
     reason to refuse.

3. Save. A line that is not a pattern is named, and the settings are not
   taken.

A title's page then shows "The plugin Release rules refuses it" with the
reason, beside the reasons of the quality profile.

You don't need a rule against fake releases that carry a program. Axis takes
a download that holds a program, a script or a shortcut for a fake when
nothing else in it would be imported, the program is larger than 16 MiB, or
its name carries the release's or the title's name. It then imports nothing
from the download, puts the release on the blocklist and searches again, with
or without this plugin. A small program of another name, such as
`RARBG_DO_NOT_MIRROR.exe`, is left alone. "Fake releases" in *Imports,
leftovers and your own cleanup jobs* lists the rules and the extensions.

## Hold back grabs and conversions at certain hours

1. Switch **Quiet hours** on.
2. Set **Quiet from** and **Quiet until**, as `22:30`. If the end is before the
   start, the hours go past midnight, and belong to the day they began on.
3. Choose the **Days**, and the **Time zone** if Axis's is not yours, such as
   `Europe/London`.
4. Choose what to hold back: **Hold back automatic grabs**, **Hold back
   conversions**. Save.

- A release that is held back is not reserved, and nothing below it is taken
  instead. The title waits, without needing you, and is searched again when
  the hours end (an hour from then at the soonest): that search may choose it
  again, or a better one.
- A YouTube fetch that is held back is queued for when the hours end.
- What you grab by hand is never held back.
- A conversion run waits. Conversions that are running go on. One that you
  ask for by hand is refused, with the reason.
- The hours are a wall clock's. In the night the clock is put forward, 02:30
  does not exist; in the night it is put back, it comes twice, and both are
  quiet.

To try the hours out, set **Pretend it is (seconds since 1970)**. Set it back
to 0 afterward.

## Keep files from being replaced, converted or deleted

1. Switch **Keep list** on.
2. Under **Files and folders to keep**, write one path a line, as Axis sees it, such as
   `/media/disk1/films/The Lantern Keepers (2031)`. Everything in it is kept.
   `/media/film` does not keep `/media/films`.
3. Under **Titles to keep**, write a part of a title, one a line. It is looked for in
   the title and in the path, without regard to case. Save.

   Three switches say what it is kept from. All three are on unless you
   change them: **Never replaced by another file**, **Never converted**, and
   **Never deleted from the recycle folder**.

Then, for what is on the list:

- A better release is not put in its place. The import waits for you, and you
  can import it anyway.
- It is not converted, and a conversion that is done is not put in its place.
  A book's EPUB copy is still made, because it never takes the place of
  the book's file.
- It is not deleted from the recycle folder when its time comes.

A change that you make by hand (rename, restore, remove a duplicate) is not
stopped, and neither is anything that another program does.

If **Keep list** is switched on and cannot answer, nothing is replaced,
converted or deleted until you repair it or switch it off: see
[Release what is held](24-use-plugins.md#release-what-is-held).

## What can go wrong

| What you see | Why |
| --- | --- |
| "is not a pattern" | A regular expression has an open bracket, for example. The message names the line. |
| A pattern that should fit does not | Look for `.` and `(`: they have a meaning. A pattern that would take too long is taken as not fitting. |
| Nothing is grabbed at all | **Take only names with** has a pattern that nothing fits, or it is within the quiet hours. The title's page says which. |
| A file on the keep list was deleted | It was not Axis, or a person did it, or the path is not the one Axis sees. |

## Verified

- The rules, with patterns that are wrong or would never end, the hours across
  midnight and across both changes of the clock, and the folders and titles
  are covered by the test suite (`tests/test-plugin-builtins.c`) and by fuzz
  targets.
- That a file whose replacement or deletion a plugin refuses, or cannot answer
  for, is the same file with the same bytes is covered with real files
  (`tests/test-import.c`, `tests/test-conversion.c`).
- Not run on a real server.
