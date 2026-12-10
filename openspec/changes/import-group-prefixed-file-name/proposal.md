# Read a file's name without the grabbed release's group in front

## Why

A scene's own file name often begins with its group and a hyphen. Axis grabbed the release `Example.Movie.2010.1080p.WEB.H264-GRP` for Example Movie (2010), and its download held one video file, `grp-example.movie.2010.en-1080p.mkv`. The release parser reads the title of that name as "grp-example movie", so the import was blocked: 'Its name reads as another movie: it says "grp-example movie" (2010), not Example Movie (2010).' A person had to select **Import anyway** (issue 40). A series' download whose files are named so is blocked too: no file is read as an episode of the series, so the import says that no file holds a wanted episode.

## What changes

- When the title read from a video file's own name is not the title the import is for, the import reads the name once more without a leading `<group>-`, where the group is the one read from the name of the release grabbed for the import, compared without case. When what is left reads as the title, by the same checks as before (the year among them), the name is accepted.
- Only that group is taken off, never any other first word, so a title with a hyphen of its own is not cut. Nothing is taken off when no release name or no group is known.
- The same holds for each file of a series' download: what is left must read as the series' name, and the episodes are read from it as before.

## What does not change

- The database. There is no migration.
- The release parser. How it reads a name, the group, the language and the quality words (`en-1080p` reads as 1080p) are as before.
- Every other check of an import: the runtime, the quality profile, samples, archives, the volume guards, and "import anyway". The reason shown for a name that is still not the title's is the one read from the whole name.
- An assignment by hand, and the import of a forced grab, which do not judge the name.

## Impact

- Code: `src/import/axis-import-decide.c` (`without_group()`, `film_name_is_title()`, `check_name()`, `match_file()`, `plan_file()`).
- Tests: `tests/test-import-name.c`, `tests/test-import.c`, `tests/test-tv.c`.
- Docs: `docs/05-imports-leftovers-and-cleanup-jobs.md`.
- Specs: import.
