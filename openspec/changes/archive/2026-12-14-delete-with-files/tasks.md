# Tasks

## 1. Import

- [x] 1.1 Move the rename's subtitle rule to `axis_import_subtitle_of()` in `axis-import-name.c`, and use it in the rename.
- [x] 1.2 The review (`axis_import_title_files_judge()`): the title's videos, their subtitles, what stays and why, the other files of the folders, the folders, the disks, the size, what is in the way, and a digest of all of it.
- [x] 1.3 The queueing (`axis_import_title_files_enqueue()`): one job of kind `import.title_files` on the maintenance queue, one attempt, deduplicated by title, with the files as reviewed.
- [x] 1.4 The job (`axis_import_title_files_run()`): each file checked again and moved by `axis_import_retire_duplicate()` in its own transaction; a subtitle only with its video; a stop on a disk that cannot be written, an import that opens, cancellation or shutdown; folders removed only when empty, only after every file was looked at; the end written to the title's history.
- [x] 1.5 The job's handler in `axis-web-imports.c`, and the job of a title for its page (`axis_import_title_files_job()`).

## 2. TV and Movies

- [x] 2.1 `axis_tv_files_review()` and `axis_tv_files_delete()`: a season's files (stopping its monitoring when asked), or the series removed with its files, in one transaction with the history; a season with a download on the way refused.
- [x] 2.2 `axis_movies_files_review()` and `axis_movies_files_delete()`: the movie removed with its files.

## 3. Pages

- [x] 3.1 `GET /series/:id/remove` and `GET /films/:id/remove`: the series (movie) only, selected, or with its files and their own tick; the review; what is in the way instead of the choice.
- [x] 3.2 `POST .../remove` with `files=yes`: both ticks and the digest; a page out of date or in the way shown again with 409; the job's page next.
- [x] 3.3 `GET` and `POST /series/:id/season/:number/delete`, with "Stop monitoring this season" ticked; back at the season with a notice.
- [x] 3.4 "Remove" under the series' name, under the movie's state and on the title's page; "Remove this series" and "Remove this movie" as links; "Delete this season's files" among a season's controls and in a folded season's body.
- [x] 3.5 The series' page says how far a deletion of its files is, with a link to its job, until an hour after it ends.
- [x] 3.6 Every post audited with the person, the count and the size.

## 4. Tests

- [x] 4.1 The store and the job against a scratch disk: a season, a whole series, what stays (a double episode across seasons, a hard link, a symbolic link), what refuses (read-only storage, a disk away, a download on the way, a digest out of date), a disk lost midway and the rest taken by a second run, a file linked again meanwhile (`/tv/files/*`).
- [x] 4.2 The pages: a viewer refused, a post without the token, without a tick, with a bad or old digest, under read-only storage; the links; the season's post and notice; the series' and the movie's removal with their files and the job's run (`/web/imports/title-files/*`).

## 5. Documents

- [x] 5.1 `docs/07-add-a-series.md`: "Remove a series, or delete the files of a season", and three rows of what can go wrong.
- [x] 5.2 `docs/04-find-and-download-a-movie.md`: "Remove a movie", and two rows of what can go wrong.
- [x] 5.3 `docs/05-imports-leftovers-and-cleanup-jobs.md` and `docs/06-identify-movies-and-series-on-disk.md`: the recycle folder and removing a title.
