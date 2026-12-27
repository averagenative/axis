-- 20261226221014_probe_tagged_audio_again.sql - audio files that ffprobe
-- may have taken for video are read again
-- SPDX-License-Identifier: AGPL-3.0-or-later
--
-- (probe-large-id3.)  ffmpeg guesses a file's container from its first
-- megabyte, skipping an ID3v2 tag at the start.  An MP3 whose tag fills most
-- of that megabyte (a large cover picture) left it a few hundred bytes of
-- audio, and it could guess wrong in two ways:
--
--  - raw H.263, which the probe's whitelist refuses, so that ffprobe stopped
--    with error -22 and the file, which plays everywhere, was recorded as
--    "ffprobe could not read the file: Invalid argument.";
--  - a raw video stream that the whitelist allows (VVC, for an ordinary MP3
--    of ffmpeg's own at 192 kbit/s whose tag ends 934 bytes before the end of
--    the megabyte), so that the file was recorded as read: a video stream
--    and no sound.
--
-- The probe now names the demuxer itself when an ID3v2 tag is followed by
-- MPEG audio, FLAC or ADTS AAC (src/probe/axis-probe-sniff.h).
--
-- A probed file is not read again until it changes or an administrator asks,
-- so the audio files recorded either way are asked for here, as "Read this
-- file again" asks (axis_probe_request_file()): library_file.changed is set,
-- which the background probing takes as not yet read (it is cleared when the
-- new result is stored), and a put-off probe (media_probe_defer) is let go.
-- The old record stays until the new one replaces it.  The probe version is
-- not raised: that would read every file of the library again.  An audio
-- file recorded as read with no sound stream is wrong whatever the cause, so
-- reading each such file once more costs little.
--
-- Video files are left alone: a film or episode does not start with an ID3v2
-- tag, so the probe names nothing for one and its result would not change;
-- the same failure there has another cause.  A file that fails again for
-- another reason is recorded again and not retried after that.
--
-- Safe on a live database: one scan of media_info (no index is needed for a
-- few seconds' scan of a large library), and row locks on the files it
-- marks, of which there are a handful; no table lock, nothing rewritten.

UPDATE library_file f SET changed = true
FROM media_info m
WHERE m.file_id = f.id
	AND f.kind = 'audio'
	AND f.state = 'present'
	AND NOT f.changed
	AND ((m.status = 'failed' AND m.error = 'ffprobe could not read the file: Invalid argument.')
		OR (m.status = 'ok' AND m.audio_streams = 0));

DELETE FROM media_probe_defer d
USING library_file f, media_info m
WHERE d.file_id = f.id
	AND m.file_id = f.id
	AND f.kind = 'audio'
	AND f.state = 'present'
	AND ((m.status = 'failed' AND m.error = 'ffprobe could not read the file: Invalid argument.')
		OR (m.status = 'ok' AND m.audio_streams = 0));
