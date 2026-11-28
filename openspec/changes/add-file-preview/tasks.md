# Tasks

## 1. What is read from a request

- [x] 1.1 `axis_preview_range_parse()`: one range of bytes, suffixes, beyond the end, an empty file, several ranges answered whole, saturation beyond 64 bits, a header too long (`src/web/axis-web-preview-parse.c`).
- [x] 1.2 `axis_preview_if_range_holds()`: a strong tag or the exact date; a weak tag never.
- [x] 1.3 `axis_preview_link_parse()`: "<id>.<until>.<signature>", strictly.
- [x] 1.4 `axis_preview_content_type()` from ffprobe's container and the extension; `axis_preview_playable_note()`.
- [x] 1.5 A fuzz target for the range and the link's text (`tests/fuzz/fuzz-preview-range.c`, its seeds and dictionary), and the file in `FUZZ_LIB_SOURCES`.

## 2. What is opened

- [x] 2.1 A library file: its record, a known library folder on its own volume, a read guard, `axis_storage_open_file_beneath()`; video and audio only.
- [x] 2.2 A kept trial: `axis_conversions_trial_file()` and `axis_conversions_open_trial_file()` (the work area as `axis_conversion_work_area()` proves it, the name of Axis's, `O_NOFOLLOW`, a regular file with the recorded inode) in `src/transcode/axis-conversion-trial-file.c`.
- [x] 2.3 404 for a file that is gone (after the guard's check), 503 with `Retry-After` for a volume away, 403 for a link, another disk or something that is not a regular file.

## 3. The handler

- [x] 3.1 The opening on a thread behind a deferred response; the head on the paused message; a streaming response.
- [x] 3.2 The body in pieces: `pread()` on a thread, one piece read ahead, `wrote-chunk` for the next, a body that does not accumulate; `finished` and `disconnected` end the answer.
- [x] 3.3 200, 206, 416 and HEAD; `Accept-Ranges`, the content type, the length, `ETag`, `Last-Modified`, `Content-Range`; the security headers and `no-store`.
- [x] 3.4 The cap (8) with 503 and `Retry-After: 5`; a client that takes nothing for two minutes while a piece waits is cut off.
- [x] 3.5 `axis_web_preview_stop()`: cuts every answer off and waits for the openings (and, for a while, the reads) in flight; called by the daemon before the storage stops.

## 4. Who

- [x] 4.1 The routes an administrator's (`AXIS_WEB_ROUTE_ADMIN`), registered by the probe module and the conversions module.
- [x] 4.2 The link: a keyed BLAKE2b under a key made at random at start, compared in constant time, 4 hours; 404 for a wrong one, 410 for one ended; the page with the full address and when it ends; an audit line.
- [x] 4.3 `/play/` answered without a session, its two patterns only (`axis-web-auth.c`, `axis-web.h`, `axis-web-auth.h`).
- [x] 4.4 The content security policy says `media-src 'self'` (`axis-web-headers.h`).

## 5. Pages

- [x] 5.1 **Play** on the file page (`axis-web-probe.c`).
- [x] 5.2 **Play the original and the trial** on a conversion's page, and "Trial: play it" in the list (`axis-web-conversions.c`).
- [x] 5.3 The note of what most browsers cannot play; the sentence that playing depends on the browser; the player's styles in `data/web/axis.css` (no colour).

## 6. Tests

- [x] 6.1 The readers, table-driven (`tests/test-web-preview-unit.c`).
- [x] 6.2 Ranges end to end: 200, 206, the suffix, beyond the end, 416, several ranges, not a range, HEAD, If-Range, many pieces (`/web/preview/ranges`, `/web/preview/empty-file`).
- [x] 6.3 Gone, not a media file, no such file (`/web/preview/gone`).
- [x] 6.4 A link in the file's place, a link on the way, a FIFO, a recorded path that leaves its folder, a folder of another volume (`/web/preview/path-safety`).
- [x] 6.5 Without a session, not an administrator, a worker's token, the CSRF token, the links' prefix (`/web/preview/who`); the portal's listener (`tests/test-portal-api.c`, `/portal/api/listener/only-the-api`).
- [x] 6.6 The link: without a cookie, ranges, HEAD, a changed byte, another file, another kind, too far ahead, ended (`/web/preview/link`).
- [x] 6.7 The cap and a place given back (`/web/preview/cap`); a client that stops reading (`/web/preview/stall`).
- [x] 6.8 A trial's file, its link, another file under its name, a link under its name, a work area anyone may write in, gone, removed (`/web/preview/trial`).
- [x] 6.9 The cards: the player, the notes, audio, not for a viewer, the conversion's two players, the list's link, the policy (`/web/preview/file-card`, `/web/preview/trial-card`).
- [x] 6.10 Each new security check switched off once by hand and its test seen to fail: the signature's comparison, the end, a link too far ahead, the library folder's volume, the kind (video and audio only), the cap, the cut-off of a client that stopped reading, the administrators' flag on the route, the trial's inode, and `O_NOFOLLOW` on the trial's name.

## 7. Docs

- [x] 7.1 `docs/09-prove-a-profile-with-trials.md`: play a trial and its original, the link for a media player, what the notes mean.
- [x] 7.2 `deploy/README.md`: a proxy's write timeout and buffering for the players' paths.

## 8. Not done here

- [ ] 8.1 Played in a real browser and in VLC and mpv against a real library.
- [ ] 8.2 An answer is not ended when its administrator logs out or loses the role; a link is not tied to its maker.
- [ ] 8.3 Several ranges as a multipart body.
- [ ] 8.4 The run's unit page linking to the trials' players.
