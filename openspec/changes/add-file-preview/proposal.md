# Play a file or a trial in the browser, or in a media player

## Why

A trial keeps its converted file in `.axis-work` at the top of a disk. To judge it before proving a profile, the owner has to find that folder on the disk and copy or open the file with something else, and then find the original to compare. The roadmap has "File preview. A file handler with byte ranges, to play a file or a trial in the browser. It needs no script." It is item 11 of the 1.0 release.

Many browsers cannot play Matroska or HEVC, which is what most of a library and every Space saver trial is. So a player in the page alone is not enough: an outside player (VLC, mpv) needs an address it can open without a login.

## What changes

- A file handler that sends a file's bytes with HTTP byte ranges: one range (`bytes=a-b`, `a-`, `-n`) is 206 with `Content-Range`, a range with no byte in the file is 416, several ranges or a Range header that is not read get the whole file with 200, and HEAD gets the head alone. `Accept-Ranges`, the container's content type, the length, an entity tag and `Last-Modified` are sent, and `If-Range` is honoured. The body is read from the disk in pieces on a thread and handed to libsoup as the client takes it; the main loop never waits for the disk or the client.
- What is sent is named by a database identifier: an indexed video or audio file (`GET /library/file/:id/play`) or a conversion's kept trial (`GET /conversions/:id/play`). The path comes from the database and is opened beneath the proven top of its volume with the code base's own helpers (`axis_storage_open_file_beneath()`, the work area of `axis_conversion_work_area()`); no link is followed, nothing on another filesystem is opened, only a regular file is sent, and a trial's file must have the recorded inode.
- These routes are an administrator's, on the main listener, with the session of the main web interface. They are registered by the module whose page shows them (probe, conversions), so they are switched with it.
- **Make a link for a media player** makes a link that carries a keyed BLAKE2b signature over the kind, the identifier and the end, under a key made at random at start and held in memory only. It works for 4 hours, for GET and HEAD of that one file, without a cookie (`/play/file/...`, `/play/trial/...`). A restart ends every link. Making one is a POST with the CSRF token and an audit line.
- At most 8 answers are opened or sent at once; beyond that a request is answered 503 with `Retry-After: 5`. A client that takes nothing for two minutes while a piece waits for it is cut off.
- The file page has a **Play** card with a `<video controls preload="metadata">` (an `<audio>` for sound only). A conversion's page has **Play the original and the trial**, with a player for each. From the probe's record (container, picture codec, bit depth, sound codec) the cards say when most browsers probably cannot play the file, and point at the link. The Conversions list links a kept trial to that card.
- The content security policy says `media-src 'self'` outright.
- Nothing is converted or remuxed, and no script is added.

## What does not change

- The portal listener and the worker API: their routers know none of these routes.
- Who may see a file page: everyone logged in, as before; only the card is an administrator's.
- A trial, its checks, its removal, and proving a profile.

## Impact

- Capabilities: `file-preview` (new), `web-auth` (the links are the one new path answered without a session).
- Code: `src/web/axis-web-preview.c`, `axis-web-preview-pages.c`, `axis-web-preview-parse.c` (new); `src/transcode/axis-conversion-trial-file.c` (new); `src/web/axis-web-auth.c` (the public paths), `axis-web-headers.h` (the policy), `axis-web-probe.c`, `axis-web-conversions.c` (the cards and the routes), `src/axisd/main.c`; `data/web/axis.css`.
- Tests: `tests/test-web-preview-unit.c`, `tests/test-web-preview.c` (new), `tests/fuzz/fuzz-preview-range.c` (new), `tests/test-portal-api.c` (the portal listener's half).
- Docs: `docs/09-prove-a-profile-with-trials.md`, `deploy/README.md` (a proxy's timeouts and buffering), the known limits in `openspec/project.md` ("File preview").
- Risk: a new path answered without a session. It answers only a link whose signature holds, for the one file it names, for 4 hours; everything else under it has no route.
