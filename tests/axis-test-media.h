/*
 * axis-test-media.h - test support: small media files made with ffmpeg's
 * test sources, once per test program
 * SPDX-License-Identifier: AGPL-3.0-or-later
 *
 * The clips are a second or two long and live in a scratch directory that
 * is removed when the program exits.  Without ffmpeg and ffprobe
 * installed, axis_test_media_available() says so and a test skips.
 *
 * The clips: sdr.mkv (H.264 and AAC), multi.mkv (H.264, two AAC tracks, two
 * SubRip tracks), hdr10.mkv (HEVC, PQ with mastering display metadata),
 * pq-bare.mkv (PQ without it), unsig10.mkv (10-bit with no colour
 * signalling), tone1.flac and tone2.flac (tagged, one with cover art),
 * tone.mp3, short.mp4, other.ts (AAC at 12000 Hz, distinct from the rest)
 * and cover.png; bare320.mp3 (three seconds at 320 kbit/s, its first frame
 * the encoder's Info frame), bare192.mp3 (three seconds at 192 kbit/s) and
 * tone.aac (ADTS), which have no tag, for axis_test_media_write_id3v2().  axis_test_media_damage() damages packets
 * of any file, of these or a test's own.
 */

#ifndef AXIS_TEST_MEDIA_H
#define AXIS_TEST_MEDIA_H

#include <glib.h>

G_BEGIN_DECLS

/* Makes the clips on first use. */
gboolean
axis_test_media_available(void);

/* Returns: (transfer full): the path of a clip; only after
 * axis_test_media_available() said yes */
gchar *
axis_test_media_path(const gchar *name);

/*
 * Damages the file at @path in place: the bytes inside @count packets of
 * @stream (an ffprobe stream specifier, "a:0"), from its packet @first
 * (counted from 0), are overwritten with a pattern of @seed; each packet's
 * first and last 20 bytes are kept, so that the container still reads
 * packets of the same sizes and only their decoder finds the fault.  Uses
 * ffprobe; FALSE when it could not, or the stream has too few packets.
 */
gboolean
axis_test_media_damage(
	const gchar *path,
	const gchar *stream,
	guint        first,
	guint        count,
	guint        seed
);

/*
 * Writes the file @out: an ID3v2.3 tag of @tag_length bytes in all (its
 * header included; 4 KiB leaves room for the picture), then the
 * @audio_length bytes of @audio, a file without a tag of its own.  The tag
 * holds a title, the clip cover.png as the front cover, and an
 * encapsulated object (GEOB) of pseudo-random bytes (the same each time)
 * that fills it but for 64 bytes of padding, as a large cover picture
 * would.  Only after axis_test_media_available() said yes.
 */
void
axis_test_media_write_id3v2(
	const gchar  *out,
	gsize         tag_length,
	const guint8 *audio,
	gsize         audio_length
);

/*
 * Writes forty H.263 picture start codes into the unused end of the first
 * frame (the encoder's Info frame, 1044 bytes) of @mp3, the bytes of
 * bare320.mp3: what ffmpeg takes for raw H.263 when it is given only the
 * 1454 bytes after a tag that ends that far before the end of the
 * megabyte it guesses from, as it did with an MP3 whose audio happened to
 * hold such a code.  An Info frame is not played.
 */
void
axis_test_media_plant_h263(
	guint8 *mp3,
	gsize   length
);

G_END_DECLS

#endif /* AXIS_TEST_MEDIA_H */
