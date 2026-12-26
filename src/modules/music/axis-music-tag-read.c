/*
 * axis-music-tag-read.c - Axis's own reader of what a song's tags hold that
 * ffprobe does not show as it is, so that a write by ffmpeg that would lose
 * or change it is not made
 * SPDX-License-Identifier: AGPL-3.0-or-later
 *
 * See axis-music-tag.h (axis_music_tag_survey()) and design.md section 8,
 * What ffmpeg keeps, measured.  The bytes are the download's, and hostile:
 * every read goes through one budget (AXIS_MUSIC_TAG_SURVEY_CAP bytes and
 * AXIS_MUSIC_TAG_SURVEY_ITEMS items in all), every length is checked
 * against the bytes left before it is used, nothing recurses, and a word of
 * the file that a reason names is checked or cleaned first.  The lists
 * below are what ffmpeg 7.1.6 and 9.0.3 were measured to keep; anything
 * else means the song is filed as it came.
 */

#include "modules/music/axis-music-tag.h"

#include <stdarg.h>
#include <string.h>

/* The most bytes of one ID3v2 frame or Ogg page whose content is read (a
 * picture's is never read). */
#define ITEM_CAP (1024 * 1024)

/* How many bytes after the ID3v2 tag the first MP3 frame is looked for in. */
#define SYNC_WINDOW 4096

/* The most bytes of a PRIV frame read for its owner's name. */
#define OWNER_CAP 256

/* ── Reading within the budget ──────────────────────────────────── */

typedef struct
{
	AxisMusicTagReadAt  read_at;
	gpointer            data;
	guint64             size;
	guint64             spent;
	guint               items;
	gchar              *why;
} Reader;

static gboolean
refuse(
	Reader      *r,
	const gchar *format,
	...
) G_GNUC_PRINTF(2, 3);

/* Records the first reason; always %FALSE. */
static gboolean
refuse(
	Reader      *r,
	const gchar *format,
	...
){
	va_list ap;

	if (r->why == NULL) {
		va_start(ap, format);
		r->why = g_strdup_vprintf(format, ap);
		va_end(ap);
	}
	return FALSE;
}

/* @length bytes at @offset into @buffer, within the file and the budget. */
static gboolean
take(
	Reader  *r,
	guint64  offset,
	guint8  *buffer,
	gsize    length
){
	if (offset > r->size || (guint64)length > r->size - offset)
		return refuse(r, "its tags are cut short");
	if ((guint64)length > (guint64)AXIS_MUSIC_TAG_SURVEY_CAP - r->spent)
		return refuse(r, "its tags take more than 16 MiB, more than Axis reads");
	r->spent += length;
	if (length > 0 && !r->read_at(r->data, offset, buffer, length))
		return refuse(r, "its tags could not be read");
	return TRUE;
}

/* The same into a new buffer (freed by the caller); %NULL on a refusal. */
static guint8 *
take_new(
	Reader  *r,
	guint64  offset,
	gsize    length
){
	guint8 *buffer;

	if (length > AXIS_MUSIC_TAG_SURVEY_CAP) {
		refuse(r, "its tags take more than 16 MiB, more than Axis reads");
		return NULL;
	}
	buffer = g_malloc(MAX(length, 1));
	if (!take(r, offset, buffer, length)) {
		g_free(buffer);
		return NULL;
	}
	return buffer;
}

static gboolean
count_item(Reader *r)
{
	if (++r->items > AXIS_MUSIC_TAG_SURVEY_ITEMS)
		return refuse(r, "its tags have more than %d parts, more than Axis reads", AXIS_MUSIC_TAG_SURVEY_ITEMS);
	return TRUE;
}

static guint32
be32(const guint8 *p)
{
	return ((guint32)p[0] << 24) | ((guint32)p[1] << 16) | ((guint32)p[2] << 8) | (guint32)p[3];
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

/* A name from the file, for a reason: valid UTF-8, cleaned, at most 60
 * bytes. */
static gchar *
shown(
	const gchar *name,
	gssize       length
){
	g_autofree gchar *valid = g_utf8_make_valid(name, length);
	gchar *clean = axis_music_tag_clean(valid);
	const gchar *end;

	if (clean == NULL)
		return g_strdup("(without a name)");
	if (strlen(clean) <= 60)
		return clean;
	end = clean + 60;
	while (end > clean && (*end & 0xc0) == 0x80)
		end--;
	clean[end - clean] = '\0';
	return clean;
}

/* Whether @key is one of the pairs' (ASCII case ignored). */
static gboolean
owned(
	GPtrArray   *pairs,
	const gchar *key
){
	guint i;

	for (i = 0; pairs != NULL && i < pairs->len; i++) {
		const AxisMusicTagPair *pair = g_ptr_array_index(pairs, i);

		if (g_ascii_strcasecmp(pair->key, key) == 0)
			return TRUE;
	}
	return FALSE;
}

static gboolean
listed(
	const gchar *const *list,
	const gchar        *word
){
	guint i;

	for (i = 0; list[i] != NULL; i++) {
		if (strcmp(list[i], word) == 0)
			return TRUE;
	}
	return FALSE;
}

/* ── ID3v2 ──────────────────────────────────────────────────────── */

/* The keys ffmpeg reads these frames as, where they are Axis's (the
 * "date" of the ID3v2.3 frames of a date being one key). */
static const struct
{
	const gchar *id;
	const gchar *key;
} id3_keys[] = {
	{ "TIT2", "title" }, { "TPE1", "artist" }, { "TPE2", "album_artist" }, { "TALB", "album" },
	{ "TRCK", "track" }, { "TPOS", "disc" }, { "TYER", "date" }, { "TDAT", "date" }, { "TIME", "date" },
	{ "TDRC", "date" }, { "TDRL", "date" }, { "TORY", "TORY" }, { "TDOR", "TDOR" }, { "TMED", "TMED" },
	{ "TPUB", "publisher" },
	{ "TT2", "title" }, { "TP1", "artist" }, { "TP2", "album_artist" }, { "TAL", "album" }, { "TRK", "track" },
	{ "TYE", "date" },
};

/* The text frames of ID3v2.3 and 2.4 that ffmpeg 7.1.6 and 9.0.3 keep as
 * they are in the ID3v2.3 tag they write (measured, design.md section 8),
 * TSSE among them, which ffmpeg sets to its own name. */
static const gchar *const id3_kept[] = {
	"TALB", "TBPM", "TCOM", "TCON", "TCOP", "TDLY", "TENC", "TEXT", "TFLT", "TIT2", "TIT3", "TKEY", "TLAN",
	"TLEN", "TMED", "TOAL", "TOFN", "TOLY", "TOPE", "TOWN", "TPE1", "TPE2", "TPE3", "TPE4", "TPOS", "TPUB",
	"TRCK", "TRSN", "TRSO", "TSRC", "TSSE", NULL
};

/* Those of ID3v2.3 alone, and of 2.4 alone (TDRC a year or a day). */
static const gchar *const id3v23_kept[] = { "TYER", "TDAT", "TORY", "TRDA", "TSIZ", NULL };
static const gchar *const id3v24_kept[] = { "TDRC", NULL };

/* Those of ID3v2.2 that come out as their ID3v2.3 frame. */
static const gchar *const id3v22_kept[] = { "TT2", "TP1", "TP2", "TAL", "TRK", "TYE", "TCO", "TEN", "TP3", NULL };

/* ffmpeg's own names of ID3v2 frames: a TXXX frame of one of them is
 * written as that frame, or lost beside it (measured with composer, date
 * and title); "lyrics" and "id3v2_priv." are prefixes. */
static const gchar *const ffmpeg_names[] = {
	"album", "album_artist", "album-sort", "artist", "artist-sort", "comment", "compilation", "composer",
	"copyright", "creation_time", "date", "disc", "disc_subtitle", "encoded_by", "encoder", "genre", "grouping",
	"language", "performer", "publisher", "title", "title-sort", "track", NULL
};

/* Removes the unsynchronisation of @data (each 0xFF 0x00 back to 0xFF), in
 * place; its new length. */
static gsize
deunsync(
	guint8 *data,
	gsize   length
){
	gsize in;
	gsize out = 0;

	for (in = 0; in < length; in++) {
		data[out++] = data[in];
		if (data[in] == 0xff && in + 1 < length && data[in + 1] == 0x00)
			in++;
	}
	return out;
}

/*
 * The first string of an ID3v2 text in encoding @enc (0 ISO-8859-1, 1
 * UTF-16 with its byte order mark, 2 UTF-16BE, 3 UTF-8) as UTF-8 into @out
 * (an invalid sequence replaced), and in *@used the bytes it took with its
 * end.  %FALSE when the encoding is none of these, or a UTF-16 text has no
 * byte order mark.
 */
static gboolean
id3_string(
	guint8        enc,
	const guint8 *p,
	gsize         n,
	GString      *out,
	gsize        *used
){
	gsize i = 0;

	g_string_truncate(out, 0);
	*used = n;
	if (enc == 0 || enc == 3) {
		while (i < n && p[i] != 0)
			i++;
		if (enc == 0) {
			gsize k;

			for (k = 0; k < i; k++)
				g_string_append_unichar(out, (gunichar)p[k]);
		} else {
			g_autofree gchar *valid = g_utf8_make_valid((const gchar *)p, (gssize)i);

			g_string_append(out, valid);
		}
		*used = i < n ? i + 1 : n;
		return TRUE;
	}
	if (enc == 1 || enc == 2) {
		gboolean le = FALSE;

		if (enc == 1) {
			if (n >= 2 && p[0] == 0xff && p[1] == 0xfe) {
				le = TRUE;
				i = 2;
			} else if (n >= 2 && p[0] == 0xfe && p[1] == 0xff) {
				i = 2;
			} else if (n < 2 || (p[0] == 0 && p[1] == 0)) {
				/* An empty text. */
				*used = MIN(n, 2);
				return TRUE;
			} else {
				return FALSE;
			}
		}
		while (i + 1 < n) {
			guint unit = le ? ((guint)p[i] | ((guint)p[i + 1] << 8)) : (((guint)p[i] << 8) | (guint)p[i + 1]);

			i += 2;
			if (unit == 0) {
				*used = i;
				return TRUE;
			}
			if (unit >= 0xd800 && unit <= 0xdbff && i + 1 < n) {
				guint low = le ? ((guint)p[i] | ((guint)p[i + 1] << 8)) : (((guint)p[i] << 8) | (guint)p[i + 1]);

				if (low >= 0xdc00 && low <= 0xdfff) {
					i += 2;
					g_string_append_unichar(out, 0x10000 + ((unit - 0xd800) << 10) + (low - 0xdc00));
					continue;
				}
			}
			g_string_append_unichar(out, unit >= 0xd800 && unit <= 0xdfff ? 0xfffd : (gunichar)unit);
		}
		*used = n;
		return TRUE;
	}
	return FALSE;
}

/* Whether nothing but zeros follows @used in @n bytes (one value). */
static gboolean
nothing_after(
	const guint8 *p,
	gsize         used,
	gsize         n
){
	gsize i;

	for (i = used; i < n; i++) {
		if (p[i] != 0)
			return FALSE;
	}
	return TRUE;
}

/* The key ffmpeg reads frame @id as, where it is one of Axis's, else
 * %NULL. */
static const gchar *
id3_key(const gchar *id)
{
	guint i;

	for (i = 0; i < G_N_ELEMENTS(id3_keys); i++) {
		if (strcmp(id3_keys[i].id, id) == 0)
			return id3_keys[i].key;
	}
	return NULL;
}

/* A TXXX frame (TXX in ID3v2.2): its name read; Axis's own, or one name
 * of one value, once, that ffmpeg writes back as a TXXX frame. */
static gboolean
id3_user_text(
	Reader       *r,
	const guint8 *p,
	gsize         n,
	GPtrArray    *pairs,
	GHashTable   *seen
){
	g_autoptr(GString) name = g_string_new(NULL);
	g_autoptr(GString) value = g_string_new(NULL);
	g_autofree gchar *lower = NULL;
	g_autofree gchar *said = NULL;
	gsize used = 0;
	gsize more = 0;
	guint i;

	if (n == 0)
		return TRUE;
	if (!id3_string(p[0], p + 1, n - 1, name, &used))
		return refuse(r, "its ID3v2 frame TXXX is of a text encoding Axis cannot read");
	if (owned(pairs, name->str))
		return TRUE;
	said = shown(name->str, -1);
	lower = g_ascii_strdown(name->str, -1);
	if (listed(ffmpeg_names, lower) || g_str_has_prefix(lower, "lyrics") || g_str_has_prefix(lower, "id3v2_priv."))
		return refuse(r, "ffmpeg would write its ID3v2 frame TXXX named %s as another frame", said);
	/* A name of a text frame's form (or USLT's), which ffmpeg may write as
	 * that frame (measured: TBPM and tcom were; ASIN, Mood and WOAR were
	 * kept). */
	if (strlen(lower) == 4 && (lower[0] == 't' || strcmp(lower, "uslt") == 0)) {
		gboolean id = TRUE;

		for (i = 0; i < 4; i++)
			id = id && g_ascii_isalnum(lower[i]);
		if (id)
			return refuse(r, "ffmpeg would write its ID3v2 frame TXXX named %s as another frame", said);
	}
	if (g_hash_table_contains(seen, lower))
		return refuse(r, "it has two ID3v2 frames TXXX named %s, and ffmpeg would keep only one", said);
	if (!id3_string(p[0], p + 1 + used, n - 1 - used, value, &more))
		return refuse(r, "its ID3v2 frame TXXX is of a text encoding Axis cannot read");
	if (!nothing_after(p + 1 + used, more, n - 1 - used))
		return refuse(r, "its ID3v2 frame TXXX named %s holds several values, and ffmpeg would keep only the first",
			said);
	g_hash_table_add(seen, g_steal_pointer(&lower));
	return TRUE;
}

/* A text frame that is not Axis's: one ffmpeg keeps, holding one value,
 * once. */
static gboolean
id3_text(
	Reader       *r,
	guint         version,
	const gchar  *id,
	const guint8 *p,
	gsize         n,
	GHashTable   *seen
){
	g_autoptr(GString) value = g_string_new(NULL);
	gsize used = 0;

	if (g_hash_table_contains(seen, id))
		return refuse(r, "it has two ID3v2 frames %s, and ffmpeg would keep only one", id);
	g_hash_table_add(seen, g_strdup(id));
	if (n == 0)
		return TRUE;
	if (!id3_string(p[0], p + 1, n - 1, value, &used))
		return refuse(r, "its ID3v2 frame %s is of a text encoding Axis cannot read", id);
	if (!nothing_after(p + 1, used, n - 1))
		return refuse(r, "its ID3v2 frame %s holds several values, and ffmpeg would keep only the first", id);
	/* ID3v2.4's date of recording comes out as TYER and TDAT: a year, or a
	 * day; a month or a time would be lost. */
	if (version == 4 && strcmp(id, "TDRC") == 0 && value->len > 0 &&
	    (!axis_music_tag_date_valid(value->str) || value->len == 7)) {
		g_autofree gchar *said = shown(value->str, -1);

		return refuse(r, "ffmpeg would not keep its ID3v2 frame TDRC as it is (it holds %s, not a year or a day)",
			said);
	}
	return TRUE;
}

/* A frame's header, as read from @h: its id (letters and digits) into
 * @id, its size and its format flags.  %FALSE when it is not a frame's. */
static gboolean
id3_header(
	guint         version,
	const guint8 *h,
	gchar        *id,
	guint32      *size,
	guint8       *flags
){
	guint idlen = version == 2 ? 3 : 4;
	guint k;

	for (k = 0; k < idlen; k++) {
		if (!g_ascii_isupper(h[k]) && !g_ascii_isdigit(h[k]))
			return FALSE;
		id[k] = (gchar)h[k];
	}
	id[idlen] = '\0';
	*flags = 0;
	if (version == 2) {
		*size = ((guint32)h[3] << 16) | ((guint32)h[4] << 8) | (guint32)h[5];
		return TRUE;
	}
	*flags = h[9];
	if (version == 3) {
		*size = be32(h + 4);
		return TRUE;
	}
	return synchsafe(h + 4, size);
}

/* A chapter (CHAP), in memory: its element's name, its times, then only
 * a title (TIT2) and a subtitle (TIT3), which ffmpeg keeps; a title it
 * must have, or ffmpeg gives it one.  One level, read in a loop. */
static gboolean
id3_chapter(
	Reader       *r,
	guint         version,
	const guint8 *p,
	gsize         n
){
	const guint8 *end = memchr(p, 0, n);
	gboolean title = FALSE;
	gsize at;

	if (end == NULL || n - (gsize)(end - p) - 1 < 16)
		return refuse(r, "its ID3v2 frame CHAP cannot be read");
	at = (gsize)(end - p) + 1 + 16;
	while (at < n) {
		gchar id[5];
		guint32 size = 0;
		guint8 flags = 0;

		if (!count_item(r))
			return FALSE;
		if (n - at < 10 || !id3_header(version, p + at, id, &size, &flags) || size > n - at - 10)
			return refuse(r, "its ID3v2 frame CHAP cannot be read");
		if (strcmp(id, "TIT2") == 0)
			title = TRUE;
		else if (strcmp(id, "TIT3") != 0)
			return refuse(r, "ffmpeg would drop the frame %s inside its chapter (CHAP)", id);
		at += 10 + size;
	}
	if (!title)
		return refuse(r, "a chapter (CHAP) of it has no title, and ffmpeg would give it one");
	return TRUE;
}

/* The table of contents (CTOC), in memory: its name, its flags and its
 * chapters' names, and nothing inside, which ffmpeg would drop. */
static gboolean
id3_contents(
	Reader       *r,
	const guint8 *p,
	gsize         n
){
	const guint8 *end = memchr(p, 0, n);
	gsize at;
	guint count;
	guint i;

	if (end == NULL || n - (gsize)(end - p) - 1 < 2)
		return refuse(r, "its ID3v2 frame CTOC cannot be read");
	at = (gsize)(end - p) + 1;
	count = p[at + 1];
	at += 2;
	for (i = 0; i < count; i++) {
		end = at < n ? memchr(p + at, 0, n - at) : NULL;
		if (end == NULL)
			return refuse(r, "its ID3v2 frame CTOC cannot be read");
		at = (gsize)(end - p) + 1;
	}
	if (at < n)
		return refuse(r, "ffmpeg would drop the frames inside its table of contents (CTOC)");
	return TRUE;
}

/* The body of an ID3v2 tag: in memory (@mem, unsynchronised already), or
 * read at @base in the file; @length bytes. */
typedef struct
{
	Reader       *r;
	const guint8 *mem;
	guint64       base;
	gsize         length;
} Body;

static gboolean
body_take(
	Body   *b,
	gsize   offset,
	guint8 *buffer,
	gsize   length
){
	if (offset > b->length || length > b->length - offset)
		return refuse(b->r, "its ID3v2 tag is cut short");
	if (b->mem != NULL) {
		memcpy(buffer, b->mem + offset, length);
		return TRUE;
	}
	return take(b->r, b->base + offset, buffer, length);
}

/* The content of a frame of @length bytes at @offset of @b, unsynchronised
 * when @unsync (ID3v2.4's frames); *@n its length. */
static guint8 *
frame_content(
	Body     *b,
	const gchar *id,
	gsize     offset,
	gsize     length,
	gboolean  unsync,
	gsize    *n
){
	guint8 *data;

	if (length > ITEM_CAP) {
		refuse(b->r, "its ID3v2 frame %s is larger than 1 MiB", id);
		return NULL;
	}
	data = g_malloc(MAX(length, 1));
	if (!body_take(b, offset, data, length)) {
		g_free(data);
		return NULL;
	}
	*n = unsync ? deunsync(data, length) : length;
	return data;
}

/* Every frame of the tag, from @start of its body. */
static gboolean
id3_frames(
	Reader    *r,
	Body      *b,
	gsize      start,
	guint      version,
	gboolean   unsync_all,
	GPtrArray *pairs
){
	g_autoptr(GHashTable) seen = g_hash_table_new_full(g_str_hash, g_str_equal, g_free, NULL);
	g_autoptr(GHashTable) users = g_hash_table_new_full(g_str_hash, g_str_equal, g_free, NULL);
	g_autoptr(GHashTable) owners = g_hash_table_new_full(g_str_hash, g_str_equal, g_free, NULL);
	gsize hl = version == 2 ? 6 : 10;
	gsize pos = start;

	while (pos <= b->length && b->length - pos >= hl) {
		g_autofree guint8 *data = NULL;
		guint8 h[10];
		gchar id[5];
		guint32 size = 0;
		guint8 flags = 0;
		gboolean unsync = FALSE;
		const gchar *key;
		gsize at;
		gsize length;
		gsize n = 0;

		if (!body_take(b, pos, h, hl))
			return FALSE;
		/* Padding. */
		if (h[0] == 0)
			break;
		if (!count_item(r))
			return FALSE;
		if (!id3_header(version, h, id, &size, &flags))
			return refuse(r, "it has an ID3v2 frame Axis cannot read");
		if (size > b->length - pos - hl)
			return refuse(r, "its ID3v2 frame %s is longer than its tag", id);
		at = pos + hl;
		length = size;
		pos += hl + size;
		if (version == 3) {
			if (flags & 0xc0)
				return refuse(r, "its ID3v2 frame %s is compressed or encrypted", id);
			if (flags & 0x20) {
				if (length < 1)
					return refuse(r, "its ID3v2 frame %s cannot be read", id);
				at++;
				length--;
			}
		} else if (version == 4) {
			if (flags & 0x0c)
				return refuse(r, "its ID3v2 frame %s is compressed or encrypted", id);
			if (flags & 0x40) {
				if (length < 1)
					return refuse(r, "its ID3v2 frame %s cannot be read", id);
				at++;
				length--;
			}
			if (flags & 0x01) {
				if (length < 4)
					return refuse(r, "its ID3v2 frame %s cannot be read", id);
				at += 4;
				length -= 4;
			}
			unsync = unsync_all || (flags & 0x02) != 0;
		}
		key = id3_key(id);
		/* Axis's own: written or cleared, whatever it holds. */
		if (key != NULL && owned(pairs, key))
			continue;
		if (strcmp(id, "TXXX") == 0 || strcmp(id, "TXX") == 0) {
			data = frame_content(b, id, at, length, unsync, &n);
			if (data == NULL || !id3_user_text(r, data, n, pairs, users))
				return FALSE;
		} else if (id[0] == 'T') {
			if (version == 2 ? !listed(id3v22_kept, id) : (!listed(id3_kept, id) &&
			    !listed(version == 3 ? id3v23_kept : id3v24_kept, id)))
				return refuse(r, "ffmpeg would not keep its ID3v2 frame %s as it is", id);
			data = frame_content(b, id, at, length, unsync, &n);
			if (data == NULL || !id3_text(r, version, id, data, n, seen))
				return FALSE;
		} else if (strcmp(id, "APIC") == 0 || strcmp(id, "PIC") == 0) {
			/* Every picture is kept, with its type and description. */
			continue;
		} else if (version > 2 && strcmp(id, "PRIV") == 0) {
			guint8 owner[OWNER_CAP];
			gsize want = MIN(length, (gsize)OWNER_CAP);
			const guint8 *end;
			gchar *name;

			if (!body_take(b, at, owner, want))
				return FALSE;
			if (unsync)
				want = deunsync(owner, want);
			end = memchr(owner, 0, want);
			if (end == NULL)
				return refuse(r, "its ID3v2 frame PRIV cannot be read");
			name = g_strndup((const gchar *)owner, (gsize)(end - owner));
			if (g_hash_table_contains(owners, name)) {
				g_autofree gchar *said = shown(name, -1);

				g_free(name);
				return refuse(r, "it has two ID3v2 frames PRIV of %s, and ffmpeg would keep only one", said);
			}
			g_hash_table_add(owners, name);
		} else if (version > 2 && (strcmp(id, "CHAP") == 0 || strcmp(id, "CTOC") == 0)) {
			if (strcmp(id, "CTOC") == 0) {
				if (g_hash_table_contains(seen, id))
					return refuse(r, "it has two ID3v2 frames CTOC, and ffmpeg would keep only one");
				g_hash_table_add(seen, g_strdup(id));
			}
			data = frame_content(b, id, at, length, unsync, &n);
			if (data == NULL || !(strcmp(id, "CHAP") == 0 ? id3_chapter(r, version, data, n) :
			    id3_contents(r, data, n)))
				return FALSE;
		} else {
			return refuse(r, "ffmpeg would not keep its ID3v2 frame %s as it is", id);
		}
	}
	return TRUE;
}

/*
 * The ID3v2 tag at the start of an MP3, if it has one: *@audio where the
 * audio begins after it.  With @judge, its every frame is judged.
 */
static gboolean
mp3_tag(
	Reader    *r,
	GPtrArray *pairs,
	gboolean   judge,
	guint64   *audio
){
	g_autofree guint8 *mem = NULL;
	guint8 h[10];
	guint32 size = 0;
	guint64 end;
	guint version;
	guint flags;
	gsize start = 0;
	Body b;

	*audio = 0;
	if (r->size < 10)
		return TRUE;
	if (!take(r, 0, h, 10))
		return FALSE;
	if (memcmp(h, "ID3", 3) != 0)
		return TRUE;
	version = h[3];
	flags = h[5];
	if (version < 2 || version > 4 || h[4] == 0xff)
		return refuse(r, "its ID3v2 tag is of a version Axis does not read (2.%u)", version);
	if (!synchsafe(h + 6, &size))
		return refuse(r, "its ID3v2 tag's size cannot be read");
	end = 10 + (guint64)size + (version == 4 && (flags & 0x10) ? 10 : 0);
	if (end > r->size)
		return refuse(r, "its ID3v2 tag is longer than the file");
	*audio = end;
	if (!judge)
		return TRUE;
	if (version == 2 && (flags & 0x40))
		return refuse(r, "its ID3v2.2 tag is compressed");
	b.r = r;
	b.mem = NULL;
	b.base = 10;
	b.length = size;
	/* ID3v2.2 and 2.3 unsynchronise the whole tag, frame headers too. */
	if (version <= 3 && (flags & 0x80)) {
		mem = take_new(r, 10, size);
		if (mem == NULL)
			return FALSE;
		b.mem = mem;
		b.length = deunsync(mem, size);
	}
	if (version == 3 && (flags & 0x40)) {
		guint8 x[4];
		guint32 ext;

		if (!body_take(&b, 0, x, 4))
			return FALSE;
		ext = be32(x);
		if (ext != 6 && ext != 10)
			return refuse(r, "its ID3v2 tag's extended header cannot be read");
		start = 4 + ext;
	} else if (version == 4 && (flags & 0x40)) {
		guint8 x[4];
		guint32 ext = 0;

		if (!body_take(&b, 0, x, 4))
			return FALSE;
		if (!synchsafe(x, &ext) || ext < 6)
			return refuse(r, "its ID3v2 tag's extended header cannot be read");
		start = ext;
	}
	if (start > b.length)
		return refuse(r, "its ID3v2 tag's extended header cannot be read");
	if (!id3_frames(r, &b, start, version, version == 4 && (flags & 0x80), pairs))
		return FALSE;
	/* A second tag after the first, which ffmpeg reads as well. */
	if (end + 3 <= r->size) {
		guint8 next[3];

		if (!take(r, end, next, 3))
			return FALSE;
		if (memcmp(next, "ID3", 3) == 0)
			return refuse(r, "it has a second ID3v2 tag");
	}
	return TRUE;
}

/* The first MP3 frame after @start: whether it is a Xing or Info frame,
 * and LAME's delay and padding in it (LAME's tag, as LAME and ffmpeg
 * write it, and as ffmpeg reads it); and whether an ID3v1 tag ends the
 * file. */
static gboolean
mp3_gapless(
	Reader             *r,
	guint64             start,
	AxisMusicTagSurvey *survey
){
	g_autofree guint8 *w = NULL;
	gsize n;
	gsize i;

	if (r->size >= 128 && r->size - 128 >= start) {
		guint8 tag[3];

		if (!take(r, r->size - 128, tag, 3))
			return FALSE;
		survey->id3v1 = memcmp(tag, "TAG", 3) == 0;
	}
	if (start >= r->size)
		return TRUE;
	n = (gsize)MIN((guint64)SYNC_WINDOW, r->size - start);
	w = take_new(r, start, n);
	if (w == NULL)
		return FALSE;
	for (i = 0; i + 4 <= n; i++) {
		guint version;
		guint layer;
		guint bitrate;
		guint rate;
		gboolean mono;
		gsize at;

		if (w[i] != 0xff || (w[i + 1] & 0xe0) != 0xe0)
			continue;
		version = (w[i + 1] >> 3) & 3;
		layer = (w[i + 1] >> 1) & 3;
		bitrate = w[i + 2] >> 4;
		rate = (w[i + 2] >> 2) & 3;
		if (version == 1 || layer != 1 || bitrate == 0 || bitrate == 15 || rate == 3)
			continue;
		mono = (w[i + 3] >> 6) == 3;
		at = i + 4 + (version == 3 ? (mono ? 17 : 32) : (mono ? 9 : 17));
		if (at + 8 <= n && (memcmp(w + at, "Xing", 4) == 0 || memcmp(w + at, "Info", 4) == 0)) {
			guint32 flags = be32(w + at + 4);
			gsize p = at + 8 + (flags & 1 ? 4 : 0) + (flags & 2 ? 4 : 0) + (flags & 4 ? 100 : 0) +
				(flags & 8 ? 4 : 0);

			survey->xing = TRUE;
			if (p + 24 <= n && (memcmp(w + p, "LAME", 4) == 0 || memcmp(w + p, "Lavf", 4) == 0 ||
			    memcmp(w + p, "Lavc", 4) == 0)) {
				survey->lame = TRUE;
				survey->lame_delay = ((guint)w[p + 21] << 4) | ((guint)w[p + 22] >> 4);
				survey->lame_padding = (((guint)w[p + 22] & 0x0f) << 8) | (guint)w[p + 23];
			}
		}
		/* The first frame alone. */
		return TRUE;
	}
	return TRUE;
}

/* ── Vorbis comments, FLAC and Ogg ──────────────────────────────── */

/* Whether the comment @key (in lower case) is one of Axis's: written,
 * cleared, or the writer's own (ENCODER). */
static gboolean
vorbis_owned(
	GPtrArray   *pairs,
	const gchar *key
){
	guint i;

	if (strcmp(key, "encoder") == 0)
		return TRUE;
	for (i = 0; pairs != NULL && i < pairs->len; i++) {
		const AxisMusicTagPair *pair = g_ptr_array_index(pairs, i);
		/* ffmpeg's names of the Vorbis comments. */
		const gchar *name = g_ascii_strcasecmp(pair->key, "album_artist") == 0 ? "albumartist" :
			g_ascii_strcasecmp(pair->key, "track") == 0 ? "tracknumber" :
			g_ascii_strcasecmp(pair->key, "disc") == 0 ? "discnumber" : pair->key;

		if (g_ascii_strcasecmp(name, key) == 0 || g_ascii_strcasecmp(pair->key, key) == 0)
			return TRUE;
	}
	return FALSE;
}

/* A block of Vorbis comments (@n bytes at @p): every comment NAME=value,
 * and no name, that is not Axis's, twice or one that ffmpeg renames or
 * takes for something else. */
static gboolean
vorbis_comments(
	Reader       *r,
	const guint8 *p,
	gsize         n,
	GPtrArray    *pairs
){
	g_autoptr(GHashTable) seen = g_hash_table_new_full(g_str_hash, g_str_equal, g_free, NULL);
	gsize at = 0;
	guint32 count;
	guint32 i;

	if (n < 4 || le32(p) > n - 4)
		return refuse(r, "its comments are cut short");
	at = 4 + le32(p);
	if (n - at < 4)
		return refuse(r, "its comments are cut short");
	count = le32(p + at);
	at += 4;
	for (i = 0; i < count; i++) {
		g_autofree gchar *key = NULL;
		g_autofree gchar *said = NULL;
		const guint8 *c;
		const guint8 *eq;
		guint32 length;
		gsize k;

		if (!count_item(r))
			return FALSE;
		if (n - at < 4 || le32(p + at) > n - at - 4)
			return refuse(r, "its comments are cut short");
		length = le32(p + at);
		c = p + at + 4;
		at += 4 + (gsize)length;
		eq = memchr(c, '=', length);
		if (eq == NULL || eq == c)
			return refuse(r, "it has a comment that is not NAME=value, which ffmpeg would drop");
		for (k = 0; k < (gsize)(eq - c); k++) {
			if (c[k] < 0x20 || c[k] > 0x7d)
				return refuse(r, "it has a comment whose name is not as a Vorbis comment's name is written");
		}
		key = g_ascii_strdown((const gchar *)c, eq - c);
		if (vorbis_owned(pairs, key))
			continue;
		said = shown((const gchar *)c, eq - c);
		if (strcmp(key, "comment") == 0)
			return refuse(r, "ffmpeg would rename its comment %s to DESCRIPTION", said);
		if (strcmp(key, "metadata_block_picture") == 0)
			return refuse(r, "ffmpeg would turn its comment %s into a picture of another kind", said);
		if (strcmp(key, "waveformatextensible_channel_mask") == 0)
			return refuse(r, "ffmpeg would not keep its comment %s as it is", said);
		if (g_hash_table_contains(seen, key))
			return refuse(r, "its comment %s appears more than once, and ffmpeg would join the values into one",
				said);
		g_hash_table_add(seen, g_steal_pointer(&key));
	}
	return TRUE;
}

/* A FLAC file's metadata blocks: none that ffmpeg drops (APPLICATION, a
 * cue sheet, one of a kind it does not know), and one block of comments,
 * read. */
static gboolean
flac_tags(
	Reader    *r,
	GPtrArray *pairs
){
	guint8 h[4];
	guint64 pos = 4;
	gboolean comments = FALSE;
	gboolean last = FALSE;

	if (!take(r, 0, h, 4))
		return FALSE;
	if (memcmp(h, "fLaC", 4) != 0)
		return refuse(r, "it does not begin as a FLAC file does (another tag is before it)");
	while (!last) {
		guint type;
		guint32 length;

		if (!count_item(r) || !take(r, pos, h, 4))
			return FALSE;
		last = (h[0] & 0x80) != 0;
		type = h[0] & 0x7f;
		length = ((guint32)h[1] << 16) | ((guint32)h[2] << 8) | (guint32)h[3];
		if ((guint64)length > r->size - pos - 4)
			return refuse(r, "its FLAC metadata is cut short");
		switch (type) {
		case 0:
			if (pos != 4)
				return refuse(r, "its FLAC file has a second STREAMINFO block");
			break;
		case 1:
		case 3:
		case 6:
			/* Padding, the seek table (written anew without it: seeking
			 * still works) and a picture (kept). */
			break;
		case 2:
			return refuse(r, "ffmpeg would drop its FLAC APPLICATION block");
		case 4: {
			g_autofree guint8 *data = NULL;

			if (comments)
				return refuse(r, "its FLAC file has two blocks of comments");
			comments = TRUE;
			data = take_new(r, pos + 4, length);
			if (data == NULL || !vorbis_comments(r, data, length, pairs))
				return FALSE;
			break;
		}
		case 5:
			return refuse(r, "ffmpeg would drop its FLAC CUESHEET block");
		default:
			return refuse(r, "its FLAC file has a metadata block of type %u, which ffmpeg would not keep", type);
		}
		pos += 4 + (guint64)length;
	}
	return TRUE;
}

/* The comments of an Ogg file's first stream: its second packet, in
 * Vorbis's, Opus's or FLAC's form (the kind told by its first). */
static gboolean
ogg_packet(
	Reader       *r,
	guint         index,
	gchar        *kind,
	const guint8 *p,
	gsize         n,
	GPtrArray    *pairs
){
	if (index == 0) {
		if (n >= 7 && memcmp(p, "\001vorbis", 7) == 0)
			*kind = 'v';
		else if (n >= 8 && memcmp(p, "OpusHead", 8) == 0)
			*kind = 'o';
		else if (n >= 5 && memcmp(p, "\177FLAC", 5) == 0)
			*kind = 'f';
		else
			return refuse(r, "its Ogg stream is of a kind Axis does not read");
		return TRUE;
	}
	if (*kind == 'v') {
		if (n < 7 || memcmp(p, "\003vorbis", 7) != 0)
			return refuse(r, "its Ogg comments cannot be read");
		return vorbis_comments(r, p + 7, n - 7, pairs);
	}
	if (*kind == 'o') {
		if (n < 8 || memcmp(p, "OpusTags", 8) != 0)
			return refuse(r, "its Ogg comments cannot be read");
		return vorbis_comments(r, p + 8, n - 8, pairs);
	}
	/* FLAC in Ogg: a metadata block of comments, its header first. */
	if (n < 4 || (p[0] & 0x7f) != 4)
		return refuse(r, "its Ogg comments cannot be read");
	return vorbis_comments(r, p + 4, n - 4, pairs);
}

static gboolean
ogg_tags(
	Reader    *r,
	GPtrArray *pairs
){
	g_autoptr(GByteArray) packet = g_byte_array_new();
	guint64 pos = 0;
	guint32 serial = 0;
	guint index = 0;
	gchar kind = 0;
	gboolean first = TRUE;

	for (;;) {
		g_autofree guint8 *page = NULL;
		guint8 h[27];
		guint8 lacing[255];
		guint64 body = 0;
		gsize at = 0;
		guint nseg;
		guint k;

		if (!count_item(r))
			return FALSE;
		if (!take(r, pos, h, 27))
			return FALSE;
		if (memcmp(h, "OggS", 4) != 0 || h[4] != 0)
			return refuse(r, "its Ogg pages cannot be read");
		nseg = h[26];
		if (!take(r, pos + 27, lacing, nseg))
			return FALSE;
		for (k = 0; k < nseg; k++)
			body += lacing[k];
		if (first) {
			if (!(h[5] & 0x02))
				return refuse(r, "its first Ogg page does not begin a stream");
			serial = le32(h + 14);
			first = FALSE;
		}
		if (le32(h + 14) != serial) {
			/* Another stream's page. */
			if (body > r->size - pos - 27 - nseg)
				return refuse(r, "its Ogg pages are cut short");
			pos += 27 + nseg + body;
			continue;
		}
		page = take_new(r, pos + 27 + nseg, (gsize)body);
		if (page == NULL)
			return FALSE;
		for (k = 0; k < nseg; k++) {
			if (packet->len + lacing[k] > ITEM_CAP * 16)
				return refuse(r, "its tags take more than 16 MiB, more than Axis reads");
			g_byte_array_append(packet, page + at, lacing[k]);
			at += lacing[k];
			if (lacing[k] < 255) {
				if (!ogg_packet(r, index, &kind, packet->data, packet->len, pairs))
					return FALSE;
				if (index == 1)
					return TRUE;
				index++;
				g_byte_array_set_size(packet, 0);
			}
		}
		pos += 27 + nseg + body;
	}
}

/* ── The survey ─────────────────────────────────────────────────── */

gboolean
axis_music_tag_survey(
	AxisMusicTagKind     kind,
	AxisMusicTagReadAt   read_at,
	gpointer             read_data,
	guint64              size,
	GPtrArray           *pairs,
	AxisMusicTagSurvey  *survey,
	gchar              **why
){
	Reader r;
	gboolean ok = TRUE;
	guint64 audio = 0;

	memset(survey, 0, sizeof(*survey));
	memset(&r, 0, sizeof(r));
	*why = NULL;
	r.read_at = read_at;
	r.data = read_data;
	r.size = size;
	switch (kind) {
	case AXIS_MUSIC_TAG_MP3:
		ok = mp3_tag(&r, pairs, TRUE, &audio) && mp3_gapless(&r, audio, survey);
		break;
	case AXIS_MUSIC_TAG_FLAC:
		ok = flac_tags(&r, pairs);
		break;
	case AXIS_MUSIC_TAG_OGG:
		ok = ogg_tags(&r, pairs);
		break;
	case AXIS_MUSIC_TAG_M4A:
	case AXIS_MUSIC_TAG_NONE:
	default:
		break;
	}
	if (!ok) {
		*why = r.why != NULL ? g_steal_pointer(&r.why) : g_strdup("its tags could not be read");
		return FALSE;
	}
	g_free(r.why);
	return TRUE;
}

gboolean
axis_music_tag_survey_gapless(
	AxisMusicTagReadAt   read_at,
	gpointer             read_data,
	guint64              size,
	AxisMusicTagSurvey  *survey
){
	Reader r;
	guint64 audio = 0;
	gboolean ok;

	memset(survey, 0, sizeof(*survey));
	memset(&r, 0, sizeof(r));
	r.read_at = read_at;
	r.data = read_data;
	r.size = size;
	ok = mp3_tag(&r, NULL, FALSE, &audio) && mp3_gapless(&r, audio, survey);
	g_free(r.why);
	return ok;
}

gchar *
axis_music_tag_gapless_differ(
	const AxisMusicTagSurvey *before,
	const AxisMusicTagSurvey *after
){
	if (before->lame != after->lame || (before->lame && (before->lame_delay != after->lame_delay ||
	    before->lame_padding != after->lame_padding)))
		return g_strdup("the written file's audio would start or end at another point (its gapless information "
			"differs)");
	return NULL;
}
