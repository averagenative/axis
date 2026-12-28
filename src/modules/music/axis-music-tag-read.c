/*
 * axis-music-tag-read.c - Axis's reader of an MP3's ID3v2 tag and a FLAC
 * file's metadata: what the file is, where its tag region ends, and each
 * frame, block and comment with its bytes; and the decoder of the values
 * Axis writes, for the proof
 * SPDX-License-Identifier: AGPL-3.0-or-later
 *
 * See axis-music-tag.h (axis_music_tag_file_read()) and design.md section
 * 8, MP3 and FLAC.  The bytes are the download's, and hostile: the region
 * is read through one cap (AXIS_MUSIC_TAG_REGION_CAP, refused from the
 * header that declares it before it is read), every length is checked
 * against the bytes left before it is used, at most AXIS_MUSIC_TAG_ITEMS
 * items are read, and nothing recurses.  Anything that Axis cannot account
 * for byte for byte is refused, and the song is filed as it came.
 */

#include "modules/music/axis-music-tag.h"

#include <stdarg.h>
#include <string.h>

/* ── Reading within the bounds ──────────────────────────────────── */

typedef struct
{
	AxisMusicTagReadAt  read_at;
	gpointer            data;
	guint64             size;
	guint               items;
	AxisMusicTagRefusal refusal;
	gchar              *why;
} Reader;

static gboolean
refuse(
	Reader              *r,
	AxisMusicTagRefusal  refusal,
	const gchar         *format,
	...
) G_GNUC_PRINTF(3, 4);

/* Records the first reason and its code; always %FALSE. */
static gboolean
refuse(
	Reader              *r,
	AxisMusicTagRefusal  refusal,
	const gchar         *format,
	...
){
	va_list ap;

	if (r->why == NULL) {
		r->refusal = refusal;
		va_start(ap, format);
		r->why = g_strdup_vprintf(format, ap);
		va_end(ap);
	}
	return FALSE;
}

/* @length bytes at @offset into @buffer, within the file. */
static gboolean
take(
	Reader  *r,
	guint64  offset,
	guint8  *buffer,
	gsize    length
){
	if (offset > r->size || (guint64)length > r->size - offset)
		return refuse(r, AXIS_MUSIC_TAG_REFUSAL_OTHER, "its tags are cut short");
	if (length > 0 && !r->read_at(r->data, offset, buffer, length))
		return refuse(r, AXIS_MUSIC_TAG_REFUSAL_READ_FAILED, "its tags could not be read");
	return TRUE;
}

static gboolean
count_item(Reader *r)
{
	if (++r->items > AXIS_MUSIC_TAG_ITEMS)
		return refuse(r, AXIS_MUSIC_TAG_REFUSAL_TOO_MANY_ITEMS,
			"its tags have more than %d parts, more than Axis reads", AXIS_MUSIC_TAG_ITEMS);
	return TRUE;
}

static guint32
be32(const guint8 *p)
{
	return ((guint32)p[0] << 24) | ((guint32)p[1] << 16) | ((guint32)p[2] << 8) | (guint32)p[3];
}

static guint32
be24(const guint8 *p)
{
	return ((guint32)p[0] << 16) | ((guint32)p[1] << 8) | (guint32)p[2];
}

static guint32
le32(const guint8 *p)
{
	return ((guint32)p[3] << 24) | ((guint32)p[2] << 16) | ((guint32)p[1] << 8) | (guint32)p[0];
}

/* A synchsafe integer (seven bits a byte); %FALSE when a byte has its
 * eighth bit. */
static gboolean
synchsafe(
	const guint8 *p,
	guint32      *value
){
	if ((p[0] | p[1] | p[2] | p[3]) & 0x80)
		return FALSE;
	*value = ((guint32)p[0] << 21) | ((guint32)p[1] << 14) | ((guint32)p[2] << 7) | (guint32)p[3];
	return TRUE;
}

static void
item_clear(gpointer data)
{
	AxisMusicTagItem *item = data;

	g_clear_pointer(&item->desc, g_free);
}

static GArray *
items_new(void)
{
	GArray *items = g_array_new(FALSE, TRUE, sizeof(AxisMusicTagItem));

	g_array_set_clear_func(items, item_clear);
	return items;
}

void
axis_music_tag_file_free(AxisMusicTagFile *file)
{
	if (file == NULL)
		return;
	g_free(file->region);
	if (file->frames != NULL)
		g_array_unref(file->frames);
	if (file->blocks != NULL)
		g_array_unref(file->blocks);
	if (file->comments != NULL)
		g_array_unref(file->comments);
	g_free(file);
}

/* ── ID3v2 text ─────────────────────────────────────────────────── */

/* One UTF-16 code unit of @p. */
static guint
unit16(
	const guint8 *p,
	gboolean      le
){
	return le ? ((guint)p[0] | ((guint)p[1] << 8)) : (((guint)p[0] << 8) | (guint)p[1]);
}

/*
 * The text at @p (@n bytes) in ID3v2 encoding @enc (0 ISO-8859-1, 1 UTF-16
 * with its byte order mark, 2 UTF-16BE, 3 UTF-8) as UTF-8.  With
 * @terminated it ends at its terminator, which must be there, and *@used
 * counts the bytes with it; without, it runs to @n and holds no
 * terminator.  Strict: %NULL for an encoding of none of these, a UTF-16
 * text without its mark (but an empty one), a lone surrogate, an odd byte,
 * or invalid UTF-8.
 */
static gchar *
id3_decode(
	guint8        enc,
	const guint8 *p,
	gsize         n,
	gboolean      terminated,
	gsize        *used
){
	g_autoptr(GString) out = g_string_new(NULL);
	gsize i = 0;

	if (enc == 0 || enc == 3) {
		gsize end = 0;

		while (end < n && p[end] != 0)
			end++;
		if (terminated ? end == n : end != n)
			return NULL;
		if (enc == 0) {
			for (i = 0; i < end; i++)
				g_string_append_unichar(out, (gunichar)p[i]);
		} else {
			if (!g_utf8_validate_len((const gchar *)p, end, NULL))
				return NULL;
			g_string_append_len(out, (const gchar *)p, (gssize)end);
		}
		if (used != NULL)
			*used = terminated ? end + 1 : end;
		return g_string_free(g_steal_pointer(&out), FALSE);
	}
	if (enc == 1 || enc == 2) {
		gboolean le = FALSE;

		if (enc == 1) {
			if (n >= 2 && p[0] == 0xff && p[1] == 0xfe) {
				le = TRUE;
				i = 2;
			} else if (n >= 2 && p[0] == 0xfe && p[1] == 0xff) {
				i = 2;
			} else if (!(n >= 2 && p[0] == 0 && p[1] == 0 && terminated) && n != 0) {
				/* Only an empty text may lack its mark. */
				return NULL;
			}
		}
		for (;;) {
			guint unit;

			if (i == n) {
				if (terminated)
					return NULL;
				break;
			}
			if (i + 1 >= n)
				return NULL;
			unit = unit16(p + i, le);
			i += 2;
			if (unit == 0) {
				if (!terminated)
					return NULL;
				break;
			}
			if (unit >= 0xd800 && unit <= 0xdbff) {
				guint low;

				if (i + 1 >= n)
					return NULL;
				low = unit16(p + i, le);
				if (low < 0xdc00 || low > 0xdfff)
					return NULL;
				i += 2;
				g_string_append_unichar(out, 0x10000 + ((unit - 0xd800) << 10) + (low - 0xdc00));
				continue;
			}
			if (unit >= 0xdc00 && unit <= 0xdfff)
				return NULL;
			g_string_append_unichar(out, (gunichar)unit);
		}
		if (used != NULL)
			*used = i;
		return g_string_free(g_steal_pointer(&out), FALSE);
	}
	return NULL;
}

gchar *
axis_music_tag_id3_text(
	const guint8 *body,
	gsize         length
){
	if (length < 1)
		return NULL;
	return id3_decode(body[0], body + 1, length - 1, FALSE, NULL);
}

gboolean
axis_music_tag_id3_user_text(
	const guint8  *body,
	gsize          length,
	gchar        **desc,
	gchar        **value
){
	gsize used = 0;

	*desc = NULL;
	*value = NULL;
	if (length < 1)
		return FALSE;
	*desc = id3_decode(body[0], body + 1, length - 1, TRUE, &used);
	if (*desc == NULL)
		return FALSE;
	*value = id3_decode(body[0], body + 1 + used, length - 1 - used, FALSE, NULL);
	if (*value == NULL) {
		g_clear_pointer(desc, g_free);
		return FALSE;
	}
	return TRUE;
}

gboolean
axis_music_tag_id3_user_list(
	const guint8  *body,
	gsize          length,
	gchar        **desc,
	gchar        **values,
	gsize         *values_length
){
	g_autoptr(GString) out = NULL;
	gsize used = 0;
	gsize at;
	guint8 enc;

	*desc = NULL;
	*values = NULL;
	*values_length = 0;
	if (length < 1)
		return FALSE;
	enc = body[0];
	if (enc != 0 && enc != 3) {
		if (!axis_music_tag_id3_user_text(body, length, desc, values))
			return FALSE;
		*values_length = strlen(*values);
		return TRUE;
	}
	*desc = id3_decode(enc, body + 1, length - 1, TRUE, &used);
	if (*desc == NULL)
		return FALSE;
	out = g_string_new(NULL);
	at = 1 + used;
	/* Each value up to its NUL; the last to the end, without one.  An empty
	 * value (two NULs, or one at the end) is read as it is, and is then no
	 * value Axis writes. */
	for (;;) {
		const guint8 *nul = at < length ? memchr(body + at, 0, length - at) : NULL;
		gsize n = nul != NULL ? (gsize)(nul - (body + at)) : length - at;
		g_autofree gchar *one = id3_decode(enc, body + at, n, FALSE, NULL);

		if (one == NULL) {
			g_clear_pointer(desc, g_free);
			return FALSE;
		}
		g_string_append(out, one);
		if (nul == NULL)
			break;
		g_string_append_c(out, '\0');
		at += n + 1;
	}
	*values_length = out->len;
	*values = g_string_free(g_steal_pointer(&out), FALSE);
	return TRUE;
}

gboolean
axis_music_tag_id3_ufid(
	const guint8  *body,
	gsize          length,
	gchar        **owner,
	gchar        **id
){
	const guint8 *nul = length > 0 ? memchr(body, 0, length) : NULL;
	gsize rest;
	gsize i;

	*owner = NULL;
	*id = NULL;
	if (nul == NULL)
		return FALSE;
	rest = length - (gsize)(nul - body) - 1;
	for (i = 0; i < rest; i++) {
		if (nul[1 + i] < 0x20 || nul[1 + i] > 0x7e)
			return FALSE;
	}
	*owner = g_strndup((const gchar *)body, (gsize)(nul - body));
	*id = g_strndup((const gchar *)nul + 1, rest);
	return TRUE;
}

/* The values at @p (@n bytes) in encoding @enc, each but the last ended by
 * its terminator, and the last with one or without: UTF-8, separated by NUL.
 * %NULL when one cannot be decoded. */
static gchar *
id3_values(
	guint8        enc,
	const guint8 *p,
	gsize         n,
	gsize        *length
){
	g_autoptr(GString) out = g_string_new(NULL);
	gsize wide = enc == 1 || enc == 2 ? 2 : 1;
	gsize at = 0;

	for (;;) {
		g_autofree gchar *one = NULL;
		gsize end = at;
		gboolean ended = FALSE;

		while (end + wide <= n && !ended) {
			ended = p[end] == 0 && p[end + wide - 1] == 0;
			if (!ended)
				end += wide;
		}
		one = id3_decode(enc, p + at, ended ? end - at : n - at, FALSE, NULL);
		if (one == NULL)
			return NULL;
		g_string_append(out, one);
		if (!ended || end + wide == n)
			break;
		g_string_append_c(out, '\0');
		at = end + wide;
	}
	*length = out->len;
	return g_string_free(g_steal_pointer(&out), FALSE);
}

gchar *
axis_music_tag_item_value(
	const AxisMusicTagFile *file,
	const AxisMusicTagItem *item,
	gsize                  *length
){
	const guint8 *body;
	gsize n;
	gsize used = 0;

	*length = 0;
	if (file->kind == AXIS_MUSIC_TAG_FLAC) {
		gsize name = item->desc != NULL ? strlen(item->desc) + 1 : 0;
		const gchar *text = (const gchar *)file->region + item->offset + 4 + name;

		if (name == 0 || !g_utf8_validate_len(text, item->length - 4 - name, NULL))
			return NULL;
		*length = item->length - 4 - name;
		return g_strndup(text, *length);
	}
	body = file->region + item->offset + 10;
	n = item->length - 10;
	if (strcmp(item->id, "UFID") == 0) {
		g_autofree gchar *owner = NULL;
		gchar *id = NULL;

		/* (One terminator after the id is dropped, never the owner's.) */
		if (item->desc != NULL && n > strlen(item->desc) + 1 && body[n - 1] == 0)
			n--;
		if (!axis_music_tag_id3_ufid(body, n, &owner, &id))
			return NULL;
		*length = strlen(id);
		return id;
	}
	if (item->id[0] != 'T' || n < 1)
		return NULL;
	if (strcmp(item->id, "TXXX") == 0) {
		g_autofree gchar *desc = id3_decode(body[0], body + 1, n - 1, TRUE, &used);

		if (desc == NULL)
			return NULL;
	}
	return id3_values(body[0], body + 1 + used, n - 1 - used, length);
}

/* ── MP3 ────────────────────────────────────────────────────────── */

static gboolean
frame_id_valid(const guint8 *p)
{
	guint i;

	for (i = 0; i < 4; i++) {
		if (!((p[i] >= 'A' && p[i] <= 'Z') || (p[i] >= '0' && p[i] <= '9')))
			return FALSE;
	}
	return TRUE;
}

/* The frames of the ID3v2 tag in @region (@total bytes, the header's 10
 * among them). */
static gboolean
id3_frames(
	Reader           *r,
	AxisMusicTagFile *file,
	guint32           total
){
	const guint8 *region = file->region;
	guint32 pos = 10;

	while (pos < total) {
		AxisMusicTagItem item;
		guint32 size;
		guint8 status;
		guint8 format;

		if (region[pos] == 0) {
			guint32 k;

			for (k = pos; k < total; k++) {
				if (region[k] != 0)
					return refuse(r, AXIS_MUSIC_TAG_REFUSAL_OTHER,
						"its ID3v2 tag has bytes other than zero after its padding begins");
			}
			break;
		}
		if (total - pos < 10)
			return refuse(r, AXIS_MUSIC_TAG_REFUSAL_OTHER, "its ID3v2 tag ends in the middle of a frame's header");
		if (!frame_id_valid(region + pos))
			return refuse(r, AXIS_MUSIC_TAG_REFUSAL_OTHER,
				"its ID3v2 tag has a frame whose name is not four capitals or digits");
		if (file->version == 4) {
			if (!synchsafe(region + pos + 4, &size))
				return refuse(r, AXIS_MUSIC_TAG_REFUSAL_PLAIN_SIZE_24,
					"its ID3v2.4 frame %.4s has a size that is not written as ID3v2.4 writes it",
					(const gchar *)region + pos);
		} else {
			size = be32(region + pos + 4);
		}
		status = region[pos + 8];
		format = region[pos + 9];
		if (size > total - pos - 10)
			return refuse(r, AXIS_MUSIC_TAG_REFUSAL_OTHER,
				"its ID3v2 frame %.4s runs past the end of its tag", (const gchar *)region + pos);
		if (file->version == 3) {
			if (format & 0x80)
				return refuse(r, AXIS_MUSIC_TAG_REFUSAL_FRAME_FLAGS,
					"its ID3v2 frame %.4s is compressed", (const gchar *)region + pos);
			if (format & 0x40)
				return refuse(r, AXIS_MUSIC_TAG_REFUSAL_FRAME_FLAGS,
					"its ID3v2 frame %.4s is encrypted", (const gchar *)region + pos);
			if (format != 0)
				return refuse(r, AXIS_MUSIC_TAG_REFUSAL_FRAME_FLAGS,
					"its ID3v2 frame %.4s has a flag Axis does not write", (const gchar *)region + pos);
			if (status & 0x1f)
				return refuse(r, AXIS_MUSIC_TAG_REFUSAL_FRAME_FLAGS,
					"its ID3v2 frame %.4s has a flag Axis does not know", (const gchar *)region + pos);
		} else {
			if (format & 0x08)
				return refuse(r, AXIS_MUSIC_TAG_REFUSAL_FRAME_FLAGS,
					"its ID3v2 frame %.4s is compressed", (const gchar *)region + pos);
			if (format & 0x04)
				return refuse(r, AXIS_MUSIC_TAG_REFUSAL_FRAME_FLAGS,
					"its ID3v2 frame %.4s is encrypted", (const gchar *)region + pos);
			if (format & 0x02)
				return refuse(r, AXIS_MUSIC_TAG_REFUSAL_FRAME_FLAGS,
					"its ID3v2 frame %.4s is unsynchronised", (const gchar *)region + pos);
			if (format != 0)
				return refuse(r, AXIS_MUSIC_TAG_REFUSAL_FRAME_FLAGS,
					"its ID3v2 frame %.4s has a flag Axis does not write", (const gchar *)region + pos);
			if (status & 0x8f)
				return refuse(r, AXIS_MUSIC_TAG_REFUSAL_FRAME_FLAGS,
					"its ID3v2 frame %.4s has a flag Axis does not know", (const gchar *)region + pos);
		}
		/* ID3v2.4's offsets into the file (from its start, and from the end
		 * of the tag): kept as they are, they would be wrong once the tag
		 * has another size.  (Neither belongs in 2.3; one there is refused
		 * the same.) */
		if (memcmp(region + pos, "ASPI", 4) == 0 || memcmp(region + pos, "SEEK", 4) == 0)
			return refuse(r, AXIS_MUSIC_TAG_REFUSAL_ASPI_SEEK,
				"its ID3v2 tag has a %.4s frame, whose offsets into the file would be wrong once its tag "
				"changes size", (const gchar *)region + pos);
		if (!count_item(r))
			return FALSE;
		memset(&item, 0, sizeof(item));
		item.offset = pos;
		item.length = 10 + size;
		memcpy(item.id, region + pos, 4);
		if (strcmp(item.id, "TXXX") == 0) {
			gsize used = 0;

			if (size < 1)
				return refuse(r, AXIS_MUSIC_TAG_REFUSAL_OTHER, "its TXXX frame is empty");
			item.desc = id3_decode(region[pos + 10], region + pos + 11, size - 1, TRUE, &used);
			if (item.desc == NULL)
				return refuse(r, AXIS_MUSIC_TAG_REFUSAL_OTHER,
					"it has a TXXX frame whose description Axis cannot read");
		} else if (strcmp(item.id, "UFID") == 0) {
			const guint8 *nul = size > 0 ? memchr(region + pos + 10, 0, size) : NULL;

			if (nul == NULL)
				return refuse(r, AXIS_MUSIC_TAG_REFUSAL_OTHER,
					"it has a UFID frame without the end of its owner's name");
			item.desc = g_strndup((const gchar *)region + pos + 10, (gsize)(nul - (region + pos + 10)));
		}
		g_array_append_val(file->frames, item);
		pos += 10 + size;
	}
	return TRUE;
}

static const guint mp3_rates[3][3] = {
	{ 44100, 48000, 32000 },	/* MPEG-1 */
	{ 22050, 24000, 16000 },	/* MPEG-2 */
	{ 11025, 12000, 8000 },		/* MPEG-2.5 */
};

static const guint mp3_kbps[2][16] = {
	{ 0, 32, 40, 48, 56, 64, 80, 96, 112, 128, 160, 192, 224, 256, 320, 0 },	/* MPEG-1 Layer III */
	{ 0, 8, 16, 24, 32, 40, 48, 56, 64, 80, 96, 112, 128, 144, 160, 0 },	/* MPEG-2 and 2.5 Layer III */
};

/* The length of the MPEG audio Layer III frame whose header is at @p, or 0
 * when it is no such header. */
static guint
layer3_frame(const guint8 *p)
{
	guint version;
	guint bitrate;
	guint rate;
	guint row;

	if (p[0] != 0xff || (p[1] & 0xe0) != 0xe0)
		return 0;
	version = (p[1] >> 3) & 3;	/* 3 MPEG-1, 2 MPEG-2, 0 MPEG-2.5, 1 reserved */
	if (version == 1 || ((p[1] >> 1) & 3) != 1)
		return 0;
	bitrate = p[2] >> 4;
	rate = (p[2] >> 2) & 3;
	if (bitrate == 0 || bitrate == 15 || rate == 3)
		return 0;
	row = version == 3 ? 0 : (version == 2 ? 1 : 2);
	if (version == 3)
		return 144000 * mp3_kbps[0][bitrate] / mp3_rates[row][rate] + ((p[2] >> 1) & 1);
	return 72000 * mp3_kbps[1][bitrate] / mp3_rates[row][rate] + ((p[2] >> 1) & 1);
}

/* The code of bytes (@w, @n of them, after a tag or, when not @tagged, from
 * the file's start) that do not begin with zeros and MP3 audio: whether two
 * frames, one after the other, are found further on, so that there is junk
 * before the audio; else there is none, and a file without a tag either is
 * no MP3 file. */
static AxisMusicTagRefusal
no_mp3_audio(
	const guint8 *w,
	gsize         n,
	gboolean      tagged
){
	gsize i;

	for (i = 0; i + 4 <= n; i++) {
		guint length = layer3_frame(w + i);

		if (length > 0 && i + length + 4 <= n && layer3_frame(w + i + length) != 0)
			return AXIS_MUSIC_TAG_REFUSAL_JUNK_BEFORE_AUDIO;
	}
	return tagged ? AXIS_MUSIC_TAG_REFUSAL_NO_AUDIO : AXIS_MUSIC_TAG_REFUSAL_NOT_MP3_OR_FLAC;
}

/* After the tag (at @start): zeros, then MPEG audio Layer III frames, the
 * next one where the first ends, within AXIS_MUSIC_TAG_SYNC_WINDOW. */
static gboolean
mp3_audio(
	Reader  *r,
	guint64  start
){
	g_autofree guint8 *w = NULL;
	gsize n;
	gsize i = 0;
	guint length;

	if (start >= r->size)
		return refuse(r, AXIS_MUSIC_TAG_REFUSAL_NO_AUDIO, "no MP3 audio follows its tag");
	n = (gsize)MIN((guint64)AXIS_MUSIC_TAG_SYNC_WINDOW, r->size - start);
	w = g_malloc(n);
	if (!take(r, start, w, n))
		return FALSE;
	while (i < n && w[i] == 0)
		i++;
	if (i + 4 > n || (length = layer3_frame(w + i)) == 0)
		return refuse(r, no_mp3_audio(w, n, start > 0), "its bytes after the tag are not MP3 audio");
	if (i + length + 4 <= n && layer3_frame(w + i + length) == 0)
		return refuse(r, no_mp3_audio(w, n, start > 0), "its bytes after the tag are not MP3 audio");
	return TRUE;
}

/* An ID3v2 tag at the end of the file, alone or before an ID3v1 tag. */
static gboolean
appended_tag(
	Reader  *r,
	guint64  start
){
	guint8 b[10];

	if (r->size >= start + 10) {
		if (!take(r, r->size - 10, b, 10))
			return FALSE;
		if (memcmp(b, "3DI", 3) == 0)
			return refuse(r, AXIS_MUSIC_TAG_REFUSAL_TAG_AT_END, "it has an ID3v2 tag at its end");
	}
	if (r->size >= start + 138) {
		if (!take(r, r->size - 128, b, 3))
			return FALSE;
		if (memcmp(b, "TAG", 3) == 0) {
			if (!take(r, r->size - 138, b, 10))
				return FALSE;
			if (memcmp(b, "3DI", 3) == 0)
				return refuse(r, AXIS_MUSIC_TAG_REFUSAL_TAG_AT_END, "it has an ID3v2 tag at its end");
		}
	}
	return TRUE;
}

static gboolean
mp3_read(
	Reader           *r,
	AxisMusicTagFile *file,
	const guint8     *head,
	gsize             have
){
	guint32 size = 0;
	guint64 total = 0;

	file->kind = AXIS_MUSIC_TAG_MP3;
	file->frames = items_new();
	if (have >= 10 && memcmp(head, "ID3", 3) == 0) {
		guint8 next[4];

		if (head[3] == 2)
			return refuse(r, AXIS_MUSIC_TAG_REFUSAL_ID3V22, "it has an ID3v2.2 tag, which Axis does not write");
		if (head[3] != 3 && head[3] != 4)
			return refuse(r, AXIS_MUSIC_TAG_REFUSAL_OTHER, "it has an ID3v2 tag of a version Axis does not know");
		if (head[4] == 0xff)
			return refuse(r, AXIS_MUSIC_TAG_REFUSAL_OTHER, "it has an ID3v2 tag of a version Axis does not know");
		file->version = head[3];
		if (head[5] & 0x80)
			return refuse(r, AXIS_MUSIC_TAG_REFUSAL_UNSYNCHRONISED, "its ID3v2 tag is unsynchronised");
		if (head[5] & 0x40)
			return refuse(r, AXIS_MUSIC_TAG_REFUSAL_EXTENDED_HEADER, "its ID3v2 tag has an extended header");
		if (file->version == 4 && (head[5] & 0x10))
			return refuse(r, AXIS_MUSIC_TAG_REFUSAL_FOOTER, "its ID3v2 tag has a footer");
		if (head[5] & 0x20)
			return refuse(r, AXIS_MUSIC_TAG_REFUSAL_TAG_FLAGS, "its ID3v2 tag is marked experimental");
		if (head[5] != 0)
			return refuse(r, AXIS_MUSIC_TAG_REFUSAL_TAG_FLAGS, "its ID3v2 tag has a flag Axis does not know");
		if (!synchsafe(head + 6, &size))
			return refuse(r, AXIS_MUSIC_TAG_REFUSAL_OTHER, "its ID3v2 tag's size is not written as ID3v2 writes it");
		total = 10 + (guint64)size;
		if (total > AXIS_MUSIC_TAG_REGION_CAP)
			return refuse(r, AXIS_MUSIC_TAG_REFUSAL_TOO_LARGE,
				"its ID3v2 tag takes more than 16 MiB, more than Axis reads");
		if (total > r->size)
			return refuse(r, AXIS_MUSIC_TAG_REFUSAL_OTHER, "its ID3v2 tag is cut short");
		file->region = g_malloc((gsize)total);
		if (!take(r, 0, file->region, (gsize)total))
			return FALSE;
		if (r->size - total >= 4) {
			if (!take(r, total, next, 4))
				return FALSE;
			if (memcmp(next, "fLaC", 4) == 0)
				return refuse(r, AXIS_MUSIC_TAG_REFUSAL_FLAC_ID3_BEFORE,
					"it is a FLAC file with an ID3v2 tag before it");
			if (memcmp(next, "ID3", 3) == 0)
				return refuse(r, AXIS_MUSIC_TAG_REFUSAL_SECOND_TAG, "it has a second ID3v2 tag after the first");
		}
		if (!id3_frames(r, file, (guint32)total))
			return FALSE;
	} else {
		file->region = g_malloc(1);
	}
	file->audio = total;
	if (!appended_tag(r, total))
		return FALSE;
	return mp3_audio(r, total);
}

/* ── FLAC ───────────────────────────────────────────────────────── */

/* Whether the @n bytes at @p are a Vorbis comment's name. */
static gboolean
comment_name(
	const guint8 *p,
	gsize         n
){
	gsize i;

	if (n == 0)
		return FALSE;
	for (i = 0; i < n; i++) {
		if (p[i] < 0x20 || p[i] > 0x7d || p[i] == '=')
			return FALSE;
	}
	return TRUE;
}

/* The comments of the block @block. */
static gboolean
flac_comments(
	Reader                 *r,
	AxisMusicTagFile       *file,
	const AxisMusicTagItem *block
){
	const guint8 *p = file->region + block->offset + 4;
	guint32 left = block->length - 4;
	guint32 at = block->offset + 4;
	guint32 vendor;
	guint32 count;
	guint32 i;

	if (left < 4)
		return refuse(r, AXIS_MUSIC_TAG_REFUSAL_FLAC_BLOCKS, "its comment block is cut short");
	vendor = le32(p);
	if (vendor > left - 4)
		return refuse(r, AXIS_MUSIC_TAG_REFUSAL_FLAC_BLOCKS, "its comment block's vendor string runs past the block");
	file->vendor = at;
	file->vendor_length = 4 + vendor;
	at += 4 + vendor;
	left -= 4 + vendor;
	if (left < 4)
		return refuse(r, AXIS_MUSIC_TAG_REFUSAL_FLAC_BLOCKS, "its comment block is cut short");
	count = le32(file->region + at);
	at += 4;
	left -= 4;
	if (count > AXIS_MUSIC_TAG_ITEMS)
		return refuse(r, AXIS_MUSIC_TAG_REFUSAL_TOO_MANY_ITEMS,
			"its comment block has more than %d comments, more than Axis reads", AXIS_MUSIC_TAG_ITEMS);
	for (i = 0; i < count; i++) {
		AxisMusicTagItem item;
		guint32 length;
		const guint8 *text;
		const guint8 *eq;

		if (left < 4)
			return refuse(r, AXIS_MUSIC_TAG_REFUSAL_FLAC_BLOCKS, "its comment block is cut short");
		length = le32(file->region + at);
		if (length > left - 4)
			return refuse(r, AXIS_MUSIC_TAG_REFUSAL_FLAC_BLOCKS, "a comment runs past the end of its comment block");
		if (!count_item(r))
			return FALSE;
		memset(&item, 0, sizeof(item));
		item.offset = at;
		item.length = 4 + length;
		text = file->region + at + 4;
		eq = length > 0 ? memchr(text, '=', length) : NULL;
		if (eq != NULL && comment_name(text, (gsize)(eq - text)))
			item.desc = g_strndup((const gchar *)text, (gsize)(eq - text));
		g_array_append_val(file->comments, item);
		at += 4 + length;
		left -= 4 + length;
	}
	if (left != 0)
		return refuse(r, AXIS_MUSIC_TAG_REFUSAL_FLAC_BLOCKS, "its comment block has bytes after its last comment");
	return TRUE;
}

static gboolean
flac_read(
	Reader           *r,
	AxisMusicTagFile *file
){
	guint64 pos = 4;
	gboolean last = FALSE;
	guint i;

	file->kind = AXIS_MUSIC_TAG_FLAC;
	file->blocks = items_new();
	file->comments = items_new();
	file->comment_block = -1;
	while (!last) {
		AxisMusicTagItem item;
		guint8 h[4];
		guint32 length;
		guint8 type;

		if (pos + 4 > AXIS_MUSIC_TAG_REGION_CAP)
			return refuse(r, AXIS_MUSIC_TAG_REFUSAL_TOO_LARGE,
				"its metadata takes more than 16 MiB, more than Axis reads");
		if (pos + 4 > r->size)
			return refuse(r, AXIS_MUSIC_TAG_REFUSAL_FLAC_BLOCKS, "its metadata is cut short");
		if (!take(r, pos, h, 4))
			return FALSE;
		last = (h[0] & 0x80) != 0;
		type = h[0] & 0x7f;
		length = be24(h + 1);
		if (type == 127)
			return refuse(r, AXIS_MUSIC_TAG_REFUSAL_FLAC_BLOCKS, "it has a metadata block of the invalid type 127");
		if (file->blocks->len == 0 && (type != 0 || length != 34))
			return refuse(r, AXIS_MUSIC_TAG_REFUSAL_FLAC_BLOCKS, "its first metadata block is not a STREAMINFO block");
		if (file->blocks->len > 0 && type == 0)
			return refuse(r, AXIS_MUSIC_TAG_REFUSAL_FLAC_BLOCKS, "it has two STREAMINFO blocks");
		if (type == 4 && file->comment_block >= 0)
			return refuse(r, AXIS_MUSIC_TAG_REFUSAL_FLAC_BLOCKS, "it has two comment blocks");
		if (pos + 4 + length > r->size)
			return refuse(r, AXIS_MUSIC_TAG_REFUSAL_FLAC_BLOCKS, "a metadata block runs past the end of the file");
		if (pos + 4 + length > AXIS_MUSIC_TAG_REGION_CAP)
			return refuse(r, AXIS_MUSIC_TAG_REFUSAL_TOO_LARGE,
				"its metadata takes more than 16 MiB, more than Axis reads");
		if (!count_item(r))
			return FALSE;
		memset(&item, 0, sizeof(item));
		item.offset = (guint32)pos;
		item.length = 4 + length;
		item.type = type;
		if (type == 4)
			file->comment_block = (gint)file->blocks->len;
		g_array_append_val(file->blocks, item);
		pos += 4 + length;
	}
	file->audio = pos;
	file->region = g_malloc((gsize)pos);
	if (!take(r, 0, file->region, (gsize)pos))
		return FALSE;
	/* The headers read again from the region: the same bytes. */
	for (i = 0; i < file->blocks->len; i++) {
		const AxisMusicTagItem *b = &g_array_index(file->blocks, AxisMusicTagItem, i);
		const guint8 *h = file->region + b->offset;

		if ((h[0] & 0x7f) != b->type || be24(h + 1) != b->length - 4 || ((h[0] & 0x80) != 0) != (i + 1 ==
		    file->blocks->len))
			return refuse(r, AXIS_MUSIC_TAG_REFUSAL_READ_FAILED, "its metadata changed while it was read");
	}
	if (memcmp(file->region, "fLaC", 4) != 0)
		return refuse(r, AXIS_MUSIC_TAG_REFUSAL_READ_FAILED, "its metadata changed while it was read");
	/* A PADDING block is dropped from the written file: only zeros may go.
	 * (One that holds anything else, such as audio frames it covers by a
	 * wrong length, would take those bytes with it.) */
	for (i = 0; i < file->blocks->len; i++) {
		const AxisMusicTagItem *b = &g_array_index(file->blocks, AxisMusicTagItem, i);
		guint32 k;

		if (b->type != 1)
			continue;
		for (k = 4; k < b->length; k++) {
			if (file->region[b->offset + k] != 0)
				return refuse(r, AXIS_MUSIC_TAG_REFUSAL_FLAC_PADDING,
					"its metadata has a padding block whose bytes are not all zero");
		}
	}
	/* FLAC audio after the metadata, beginning with a frame's sync code. */
	{
		guint8 sync[2];

		if (pos >= r->size)
			return refuse(r, AXIS_MUSIC_TAG_REFUSAL_NO_AUDIO, "no FLAC audio follows its metadata");
		if (r->size - pos < 2)
			return refuse(r, AXIS_MUSIC_TAG_REFUSAL_NO_AUDIO, "the bytes after its metadata are not FLAC audio");
		if (!take(r, pos, sync, 2))
			return FALSE;
		if (sync[0] != 0xff || (sync[1] & 0xfe) != 0xf8)
			return refuse(r, AXIS_MUSIC_TAG_REFUSAL_NO_AUDIO, "the bytes after its metadata are not FLAC audio");
	}
	if (file->comment_block >= 0)
		return flac_comments(r, file, &g_array_index(file->blocks, AxisMusicTagItem, file->comment_block));
	return TRUE;
}

/* ── The file ───────────────────────────────────────────────────── */

AxisMusicTagFile *
axis_music_tag_file_read_full(
	AxisMusicTagReadAt    read_at,
	gpointer              read_data,
	guint64               size,
	AxisMusicTagRefusal  *refusal,
	gchar               **why
){
	g_autoptr(AxisMusicTagFile) file = g_new0(AxisMusicTagFile, 1);
	Reader r;
	guint8 head[12];
	gsize have = (gsize)MIN((guint64)sizeof(head), size);
	gboolean ok;

	*refusal = AXIS_MUSIC_TAG_REFUSAL_NONE;
	*why = NULL;
	memset(&r, 0, sizeof(r));
	r.read_at = read_at;
	r.data = read_data;
	r.size = size;
	file->size = size;
	file->comment_block = -1;
	memset(head, 0, sizeof(head));
	if (!take(&r, 0, head, have)) {
		*refusal = r.refusal;
		*why = r.why;
		return NULL;
	}
	if (have >= 4 && memcmp(head, "fLaC", 4) == 0) {
		ok = flac_read(&r, file);
	} else if ((have >= 4 && memcmp(head, "OggS", 4) == 0) || (have >= 8 && memcmp(head + 4, "ftyp", 4) == 0) ||
	           (have >= 4 && memcmp(head, "RIFF", 4) == 0)) {
		ok = refuse(&r, AXIS_MUSIC_TAG_REFUSAL_NOT_MP3_OR_FLAC, "%s", AXIS_MUSIC_TAG_NOT_WRITTEN);
	} else {
		ok = mp3_read(&r, file, head, have);
	}
	if (!ok) {
		*refusal = r.why != NULL ? r.refusal : AXIS_MUSIC_TAG_REFUSAL_OTHER;
		*why = r.why != NULL ? r.why : g_strdup("its tags could not be read");
		return NULL;
	}
	g_free(r.why);
	return g_steal_pointer(&file);
}

AxisMusicTagFile *
axis_music_tag_file_read(
	AxisMusicTagReadAt   read_at,
	gpointer             read_data,
	guint64              size,
	gchar              **why
){
	AxisMusicTagRefusal refusal;

	return axis_music_tag_file_read_full(read_at, read_data, size, &refusal, why);
}
