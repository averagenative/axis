# Design

## How the body is sent without blocking the main loop

An answer goes through three steps.

1. The route handler checks the cap, takes a place under it, and hands the opening to a thread (`g_task_run_in_thread()`). It answers with an htmx-glib deferred response, so the server pauses the message and goes on serving others. The opening reads the database (the file's record or the trial's), takes a read guard on the volume (which checks the volume on a helper with a deadline), opens the file beneath the guard's descriptor, and releases the guard: the descriptor is what is used from then on.
2. Back on the main loop, if the client is still there, the head is put on the paused message: the status, the security headers, the content type, `Accept-Ranges`, the entity tag, `Last-Modified`, `Content-Range` for a part, and the length (`soup_message_headers_set_content_length()`). The body is set not to accumulate. The deferred response is completed with htmx-glib's streaming response, which htmx-glib does not apply over the message; it only lets the message go.
3. The first piece is read on a thread with `pread()`. When it is back, it is appended to the body and the message is unpaused. libsoup writes the head and the piece as the socket takes them, with its own non-blocking writes, and pauses the message by itself when it has nothing more to write. Each piece written emits `wrote-chunk`, which asks for the next read. One piece is read ahead, so at most one read is in flight and at most two pieces wait in libsoup for each answer: 512 KiB with the default piece of 256 KiB.

So the main loop never reads the disk and never waits for a client. A slow disk holds one thread of GLib's pool per answer, at most 8. A slow client holds two pieces in memory and its place under the cap.

This is what the code base already does for the event stream (`axis-web-hub.c`: a body that does not accumulate, appended and unpaused, `wrote-chunk` to count what the client took, and the connection stolen and closed to cut off a client that stopped reading). Posters and the static assets are small and sent whole; that way does not fit files of gigabytes.

When the client goes away, libsoup ends the message (`finished`, or `disconnected`): the answer gives back its place and disconnects its handlers. A read in flight then finds the answer ended and drops its piece; no further read is made. While the message waits for a read, libsoup does not watch the socket, so a client that leaves then is noticed at the next write, one or two pieces later.

## What is served, and from where

Nothing of a path is taken from the request: the route has a number, and the path comes from the database.

| Kind | Record | Opened |
| --- | --- | --- |
| A library file (`/library/file/:id/play`) | `library_file` through `axis_probe_get_file_view()`: its volume, its library folder, its stored path, its kind. Only `video` and `audio`. Its library folder must be known (`axis_storage_get_root()`) and on the file's own volume. | A read guard on the volume, then `axis_storage_open_file_beneath()`: the folder and each part of the path one at a time, `O_NOFOLLOW`, never onto another filesystem or mount, the stored form checked (no `..`, nothing absolute, canonical escapes), and only a regular file at the end, opened with `O_NONBLOCK` so that a FIFO put there is never waited on. |
| A kept trial (`/conversions/:id/play`) | `conversion` where `outcome = 'trial'`, `state = 'done'`, `trial_state = 'kept'`: its volume, its `trial_name`, its `output_inode` (`axis_conversions_trial_file()`). | A read guard on the volume; the work area as `axis_conversion_work_area()` proves it (a folder of the daemon's own on that filesystem, not writable by others); the name, which must be one of Axis's (`axis_volume_write_work_name_valid()`), with `O_NOFOLLOW`; a regular file on the guard's device with the recorded inode (`axis_conversions_open_trial_file()`). |

A file that is not there answers 404 with a page that says so, once the guard's check says that the volume is still the one proven; else 503 with `Retry-After`, as for a volume that is offline. A link, another disk or something that is not a regular file in the way answers 403. Nothing is written, and no record is changed.

## Who

The routes that play and the ones that make a link are `AXIS_WEB_ROUTE_ADMIN`, so the shell's own checks hold: the session of the main web interface, an administrator's role, the CSRF token for the POST. They are registered by the probe module (files) and the conversions module (trials), through `axis_web_preview_register_files()` and `axis_web_preview_register_trials()`, so a module switched off has none of them.

They are on the main listener only. The portal API has a listener and a router of its own, and so does the request portal; the worker API's prefix accepts only worker routes, and a worker's token is never read on another path. `tests/test-portal-api.c` asks the portal listener for these paths.

## The link for a media player

Many browsers cannot play Matroska or HEVC, and an outside player cannot log in. So an administrator can make a link: `/play/file/<id>.<until>.<signature>` or `/play/trial/...`, where `<until>` is when it ends (seconds since 1970) and `<signature>` is a keyed BLAKE2b (`crypto_generichash`, 32 bytes, URL-safe base64) of `"axis preview link v1:" + kind + "." + id + "." + until`. This is the construction of the remembered-device cookie (`axis-web-auth-device.c`): libsodium's keyed hash is a MAC, so no separate HMAC is built.

The key is 32 random bytes made when the daemon starts and held in memory only (wiped when it is freed). A restart ends every link, which is the safe side for a credential in an address, and a standby that takes over does not accept the links of the daemon before it. A link made by one daemon is not accepted by another on the same database.

The handler reads the text strictly (`axis_preview_link_parse()`), computes the signature it expects, compares the two in constant time (`axis_secret_equal()`), and only then looks at the end: 410 for a link that has ended, 404 for one that ends further ahead than a link is made for, or for a wrong signature (which looks the same as no link). A link is for its kind and number only; another number, or the same text under the other kind, is a wrong signature. A request from one of the request portal's addresses (`server.portal_peers`, by the same rule and the same inputs as a login) is answered 404 before the signature is looked at. Then the file is served as for an administrator, under the cap (see below). Nothing else of the request is looked at; a session counts for nothing there.

The link is in the request's path, so a reverse proxy's access log records it. The daemon does not log the path of a link (a failed open is logged by kind and number). A link is made only for a video or audio file, or a kept trial, that is in the records when it is made (404 otherwise).

The prefix `/play/` is the only one added to the paths answered without a session (`axis-web-auth.c`): exactly `/play/file/<one segment>` and `/play/trial/<one segment>` (non-empty, no further `/`) are public, and any other path under it is treated as any unknown path is without a session.

A link is valid for 4 hours. The page that shows it says when it ends, that anyone with the address can play the file until then, and that a restart ends it. Making one is logged as an audit line with the account and the client's address.

## Ranges

`axis_preview_range_parse()` reads `bytes=a-b`, `bytes=a-` and `bytes=-n`, the unit in any case, white space around the range, empty list elements ignored (RFC 9110 sections 14.1 and 5.6.1). A number beyond 64 bits saturates: as a first position it is beyond the end, as a last position or a suffix it reaches the end. Anything else (another unit, a last position before the first, text after the range, a header longer than 1 KiB) is ignored and the whole file is sent, which a server may do.

Several ranges are answered with the whole file and 200, never with a multipart body: a browser's player asks for one range at a time, and a multipart answer is code that nothing here would use. A range with no byte in the file (it starts at or beyond the end, `bytes=-0`, or the file is empty) is 416 with `Content-Range: bytes */<size>`.

`If-Range` is honoured with the file's strong entity tag (inode, size, modification time) only: the range applies when the header is that tag, and otherwise the whole file is sent. A date never holds, even the exact `Last-Modified`, because a conversion's replacement is given the original's modification time, so a date cannot tell the old file from the new one. So a player that resumes after the file was replaced does not stitch two files together.

The answers carry the shell's security headers and `Cache-Control: no-store`, like every other answer.

## The cap

At most 8 answers are being opened or sent at once, in all. A browser opens two or three range requests for one player (the start, the index at the end, a seek), so one page with two players fits. The 9th request is answered 503 with `Retry-After: 5` and a page that says why. Answers through links take at most the cap less two places (at least one), so that two places stay for an administrator's session whatever a holder of a link does. An answer through a link also ends when the link does: the tick cuts it off once the time is past the link's end, so a player cannot keep a place for longer than the 4 hours.

A player that is paused keeps its connection, and libsoup holds what it has queued until the client reads it. So an answer whose client has taken nothing for two minutes while a piece waits for it is cut off: the connection is stolen and closed, as the hub does. A browser asks again with a range when it plays on.

## The cards

The file page gets **Play** after the file's own card, for an administrator and a video or audio file the last scan found. A conversion's page gets **Play the original and the trial** when the conversion has a kept trial: the original (while the last scan finds it) and the trial's file, each with a player and a button for a link. The Conversions list's row of a kept trial says "Trial: play it", a link to that card.

The player is `<video controls preload="metadata">`, or `<audio>` for a file with no picture, with a sentence inside for a browser that shows none. No script.

What a browser can probably play is said from the probe's record, without asking which browser it is (`axis_preview_playable_note()`):

- most browsers play H.264 of 8 bits, VP8, VP9 and AV1 in MP4 or WebM, with AAC, MP3, Opus, Vorbis, FLAC or PCM sound: nothing is said;
- HEVC in Matroska: "Most browsers cannot play HEVC in Matroska. Use a link for a media player, such as VLC or mpv.";
- HEVC in MP4: Safari can, Chrome and Edge on hardware that decodes it;
- H.264 or VP9 in Matroska: some browsers cannot, Chrome and Edge usually can;
- H.264 of more than 8 bits, another picture codec, or AVI, MPEG transport streams, Windows Media and the like: browsers cannot;
- sound that browsers do not play (DTS, AC-3, TrueHD, ...): the picture may play without it.

A trial's file is described by its container and its profile's codec and bit depth; its sound is the original's unless the profile puts a stereo AAC track first.

## What was left out

- An answer is not ended when its administrator logs out or stops being one; it ends when the file is sent or the client goes away. A link is not tied to the account that made it: it works until it ends, or until a restart.
- A client that leaves while its answer waits for the disk is noticed one or two pieces later. A read on a disk that hangs cannot be cancelled; it holds a thread and its place until the disk answers.
- Several ranges are answered whole, not as a multipart body.
- Seeking needs the browser's player to ask for ranges, which every current one does; a player that does not gets the file from its start.
- The run's unit page does not link to the trials' players; the conversion's page does.
- A core dump of the daemon holds the link key, so anyone who can read a core dump can sign links until the daemon restarts.
- Stopping waits for the openings on a thread with no deadline, and a database or disk that does not answer holds the stop.
- A read that hangs on a disk keeps its thread after its place under the cap was given back (stopping waits 10 seconds for such reads and goes on).
- Whether a browser plays a file is said from the probe's record only. Nothing was looked at in a browser here.
