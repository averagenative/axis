/*
 * axis-test-tags.c - the tests' own reader of ID3v2 tags and FLAC metadata
 * SPDX-License-Identifier: AGPL-3.0-or-later
 *
 * See axis-test-tags.h.  Deliberately plain: it trusts its input, which the
 * tests make (or which Axis's writer took), and fails the test where it does
 * not fit; text it cannot decode is no value.
 */

#include "axis-test-tags.h"

#include <string.h>

static void
item_free(gpointer data)
{
	AxisTestTagItem *item = data;

	g_free(item->id);
	g_free(item->desc);
	g_free(item->value);
	g_strfreev(item->values);
	g_bytes_unref(item->bytes);
	g_free(item);
}

void
axis_test_tags_free(AxisTestTags *tags)
{
	if (tags == NULL)
		return;
	g_ptr_array_unref(tags->items);
	if (tags->blocks != NULL)
		g_ptr_array_unref(tags->blocks);
	if (tags->vendor != NULL)
		g_bytes_unref(tags->vendor);
	g_free(tags);
}

/* Text of ID3v2 encoding @enc into UTF-8, through GLib's converters, up to
 * its first terminator; %NULL when it does not decode. */
static gchar *
decode(
	guint8        enc,
	const guint8 *p,
	gsize         n
){
	if (enc == 0) {
		gsize len = 0;

		while (len < n && p[len] != 0)
			len++;
		return g_convert((const gchar *)p, (gssize)len, "UTF-8", "ISO-8859-1", NULL, NULL, NULL);
	}
	if (enc == 3) {
		gsize len = 0;

		while (len < n && p[len] != 0)
			len++;
		if (!g_utf8_validate((const gchar *)p, (gssize)len, NULL))
			return NULL;
		return g_strndup((const gchar *)p, len);
	}
	if (enc == 1 || enc == 2) {
		g_autofree gunichar2 *units = NULL;
		gboolean le = FALSE;
		gsize i = 0;
		gsize k = 0;

		if (enc == 1) {
			if (n < 2 || !((p[0] == 0xff && p[1] == 0xfe) || (p[0] == 0xfe && p[1] == 0xff)))
				return NULL;
			le = p[0] == 0xff;
			i = 2;
		}
		units = g_new0(gunichar2, n / 2 + 1);
		for (; i + 1 < n; i += 2) {
			gunichar2 u = le ? (gunichar2)(p[i] | (p[i + 1] << 8)) : (gunichar2)((p[i] << 8) | p[i + 1]);

			if (u == 0)
				break;
			units[k++] = u;
		}
		return g_utf16_to_utf8(units, (glong)k, NULL, NULL, NULL);
	}
	return NULL;
}

/* The values of a text frame's @n bytes in encoding @enc: each up to its
 * terminator, the last to the end; %NULL when one does not decode. */
static gchar **
decode_all(
	guint8        enc,
	const guint8 *p,
	gsize         n
){
	g_autoptr(GPtrArray) all = g_ptr_array_new_with_free_func(g_free);
	gsize unit = enc == 1 || enc == 2 ? 2 : 1;
	gsize at = 0;

	for (;;) {
		gsize end = at;
		gchar *one;

		while (end + unit <= n && !(p[end] == 0 && (unit == 1 || p[end + 1] == 0)))
			end += unit;
		/* (A value of UTF-16 has its own byte order mark.) */
		one = end > at || enc != 1 ? decode(enc, p + at, end - at) : g_strdup("");
		if (one == NULL)
			return NULL;
		g_ptr_array_add(all, one);
		if (end + unit > n || end + unit == n)
			break;
		at = end + unit;
	}
	g_ptr_array_add(all, NULL);
	return (gchar **)g_ptr_array_free(g_steal_pointer(&all), FALSE);
}

/* Where a TXXX description ends in its encoding: the bytes taken with its
 * terminator (all of them without one). */
static gsize
terminator(
	guint8        enc,
	const guint8 *p,
	gsize         n
){
	gsize i;

	if (enc == 0 || enc == 3) {
		for (i = 0; i < n; i++) {
			if (p[i] == 0)
				return i + 1;
		}
	} else {
		for (i = 0; i + 1 < n; i += 2) {
			if (p[i] == 0 && p[i + 1] == 0)
				return i + 2;
		}
	}
	return n;
}

static guint32
syncsafe(const guint8 *p)
{
	return ((guint32)p[0] << 21) | ((guint32)p[1] << 14) | ((guint32)p[2] << 7) | p[3];
}

static void
read_mp3(
	AxisTestTags *tags,
	const guint8 *data,
	gsize         length
){
	gsize pos = 10;

	if (length < 10 || memcmp(data, "ID3", 3) != 0)
		return;
	tags->version = data[3];
	g_assert_true(tags->version == 3 || tags->version == 4);
	g_assert_cmpuint(data[5], ==, 0);
	tags->region = 10 + syncsafe(data + 6);
	g_assert_cmpuint(tags->region, <=, length);
	while (pos + 10 <= tags->region && data[pos] != 0) {
		AxisTestTagItem *item = g_new0(AxisTestTagItem, 1);
		guint32 size = tags->version == 4 ? syncsafe(data + pos + 4) : ((guint32)data[pos + 4] << 24 |
			(guint32)data[pos + 5] << 16 | (guint32)data[pos + 6] << 8 | data[pos + 7]);
		const guint8 *body = data + pos + 10;

		g_assert_cmpuint(pos + 10 + size, <=, tags->region);
		item->id = g_strndup((const gchar *)data + pos, 4);
		item->bytes = g_bytes_new(data + pos, 10 + size);
		if (strcmp(item->id, "TXXX") == 0 && size > 0) {
			gsize t = terminator(body[0], body + 1, size - 1);

			item->desc = decode(body[0], body + 1, t);
			item->values = decode_all(body[0], body + 1 + t, size - 1 - t);
		} else if (strcmp(item->id, "UFID") == 0) {
			const guint8 *nul = memchr(body, 0, size);

			g_assert_nonnull(nul);
			item->desc = g_strndup((const gchar *)body, (gsize)(nul - body));
			item->values = g_new0(gchar *, 2);
			item->values[0] = g_strndup((const gchar *)nul + 1, size - (gsize)(nul - body) - 1);
		} else if (item->id[0] == 'T' && size > 0) {
			item->values = decode_all(body[0], body + 1, size - 1);
		}
		if (item->values != NULL)
			item->value = g_strdup(item->values[0]);
		g_ptr_array_add(tags->items, item);
		pos += 10 + size;
	}
}

static guint32
le(const guint8 *p)
{
	return (guint32)p[0] | (guint32)p[1] << 8 | (guint32)p[2] << 16 | (guint32)p[3] << 24;
}

static void
read_comments(
	AxisTestTags *tags,
	const guint8 *p,
	gsize         n
){
	guint32 vendor = le(p);
	guint32 count;
	gsize at;
	guint32 i;

	g_assert_cmpuint(4 + vendor + 4, <=, n);
	tags->vendor = g_bytes_new(p + 4, vendor);
	count = le(p + 4 + vendor);
	at = 8 + vendor;
	for (i = 0; i < count; i++) {
		AxisTestTagItem *item = g_new0(AxisTestTagItem, 1);
		guint32 len = le(p + at);
		const gchar *text = (const gchar *)p + at + 4;
		const gchar *eq;

		g_assert_cmpuint(at + 4 + len, <=, n);
		item->bytes = g_bytes_new(p + at, 4 + len);
		eq = memchr(text, '=', len);
		if (eq != NULL) {
			item->id = g_strndup(text, (gsize)(eq - text));
			item->value = g_strndup(eq + 1, len - (gsize)(eq - text) - 1);
			item->values = g_new0(gchar *, 2);
			item->values[0] = g_strdup(item->value);
		} else {
			item->id = g_strndup(text, len);
		}
		g_ptr_array_add(tags->items, item);
		at += 4 + len;
	}
	g_assert_cmpuint(at, ==, n);
}

static void
read_flac(
	AxisTestTags *tags,
	const guint8 *data,
	gsize         length
){
	gsize pos = 4;
	gboolean last = FALSE;

	tags->flac = TRUE;
	tags->blocks = g_ptr_array_new_with_free_func((GDestroyNotify)g_bytes_unref);
	while (!last) {
		guint8 type;
		guint32 len;
		g_autoptr(GByteArray) block = g_byte_array_new();

		g_assert_cmpuint(pos + 4, <=, length);
		last = (data[pos] & 0x80) != 0;
		type = data[pos] & 0x7f;
		len = (guint32)data[pos + 1] << 16 | (guint32)data[pos + 2] << 8 | data[pos + 3];
		g_assert_cmpuint(pos + 4 + len, <=, length);
		g_byte_array_append(block, &type, 1);
		g_byte_array_append(block, data + pos + 4, len);
		g_ptr_array_add(tags->blocks, g_byte_array_free_to_bytes(g_steal_pointer(&block)));
		if (type == 4)
			read_comments(tags, data + pos + 4, len);
		pos += 4 + len;
	}
	tags->region = pos;
}

AxisTestTags *
axis_test_tags_read(
	const guint8 *data,
	gsize         length
){
	AxisTestTags *tags = g_new0(AxisTestTags, 1);

	tags->items = g_ptr_array_new_with_free_func(item_free);
	if (length >= 4 && memcmp(data, "fLaC", 4) == 0)
		read_flac(tags, data, length);
	else
		read_mp3(tags, data, length);
	return tags;
}

/* The keys Axis owns, every field with a value (design.md section 8). */
static const gchar *const owned_frames[] = {
	"TIT2", "TPE1", "TPE2", "TALB", "TRCK", "TPOS", "TYER", "TDAT", "TIME", "TDRC", "TORY", "TDOR", "TMED",
	"TPUB", NULL
};

static const gchar *const owned_txxx[] = {
	"MusicBrainz Album Id", "MusicBrainz Release Group Id", "MusicBrainz Track Id",
	"MusicBrainz Release Track Id", "MusicBrainz Artist Id", "MusicBrainz Album Artist Id", "MusicBrainz Album Type",
	"MusicBrainz Album Status", "BARCODE", "CATALOGNUMBER", "MUSICBRAINZ_ALBUMID", "MUSICBRAINZ_RELEASEGROUPID",
	"MUSICBRAINZ_TRACKID", "MUSICBRAINZ_RELEASETRACKID", "MUSICBRAINZ_ARTISTID", "MUSICBRAINZ_ALBUMARTISTID",
	"originalyear", NULL
};

/* (With the names of the MP3's TXXX as comments, "MUSICBRAINZ ALBUM ID" and
 * the others, which some taggers write in FLAC.) */
static const gchar *const owned_comments[] = {
	"TITLE", "ARTIST", "ALBUMARTIST", "ALBUM ARTIST", "ALBUM_ARTIST", "ALBUM", "TRACKNUMBER", "TRACKTOTAL",
	"TOTALTRACKS", "DISCNUMBER", "DISCTOTAL", "TOTALDISCS", "DATE", "YEAR", "ORIGINALDATE", "ORIGINALYEAR",
	"MUSICBRAINZ_ALBUMID", "MUSICBRAINZ_RELEASEGROUPID", "MUSICBRAINZ_TRACKID", "MUSICBRAINZ_RELEASETRACKID",
	"MUSICBRAINZ_ARTISTID", "MUSICBRAINZ_ALBUMARTISTID", "RELEASETYPE", "RELEASESTATUS", "MEDIA", "BARCODE",
	"CATALOGNUMBER", "LABEL", "MusicBrainz Album Id", "MusicBrainz Release Group Id", "MusicBrainz Track Id",
	"MusicBrainz Release Track Id", "MusicBrainz Artist Id", "MusicBrainz Album Artist Id", "MusicBrainz Album Type",
	"MusicBrainz Album Status", NULL
};

/* The facts of a release Axis has no value for: owned in a file of another
 * release only. */
static const gchar *const other_txxx[] = {
	"MusicBrainz Album Release Country", "RELEASECOUNTRY", "ASIN", "SCRIPT", "MusicBrainz Disc Id",
	"MUSICBRAINZ_DISCID", NULL
};

static const gchar *const other_comments[] = {
	"RELEASECOUNTRY", "ASIN", "SCRIPT", "MUSICBRAINZ_DISCID", "MusicBrainz Album Release Country",
	"MusicBrainz Disc Id", NULL
};

static gboolean
listed(
	const gchar *const *list,
	const gchar        *word,
	gboolean            fold
){
	guint i;

	for (i = 0; word != NULL && list[i] != NULL; i++) {
		if (fold ? g_ascii_strcasecmp(list[i], word) == 0 : strcmp(list[i], word) == 0)
			return TRUE;
	}
	return FALSE;
}

gboolean
axis_test_tags_owned(
	const AxisTestTags    *tags,
	const AxisTestTagItem *item,
	gboolean               compilation,
	gboolean               other_release
){
	if (tags->flac) {
		if (compilation && g_ascii_strcasecmp(item->id, "COMPILATION") == 0)
			return TRUE;
		if (other_release && item->value != NULL && listed(other_comments, item->id, TRUE))
			return TRUE;
		return item->value != NULL && listed(owned_comments, item->id, TRUE);
	}
	if (compilation && strcmp(item->id, "TCMP") == 0)
		return TRUE;
	if (strcmp(item->id, "TXXX") == 0)
		return listed(owned_txxx, item->desc, TRUE) || (other_release && listed(other_txxx, item->desc, TRUE));
	if (strcmp(item->id, "UFID") == 0)
		return g_strcmp0(item->desc, "http://musicbrainz.org") == 0;
	return listed(owned_frames, item->id, FALSE);
}

static gboolean
is(
	const AxisTestTagItem *item,
	const gchar           *id,
	const gchar           *desc
){
	if (g_ascii_strcasecmp(item->id, id) != 0)
		return FALSE;
	return desc == NULL || (item->desc != NULL && g_ascii_strcasecmp(item->desc, desc) == 0);
}

const gchar *
axis_test_tags_value(
	const AxisTestTags *tags,
	const gchar        *id,
	const gchar        *desc
){
	guint i;

	for (i = 0; i < tags->items->len; i++) {
		const AxisTestTagItem *item = g_ptr_array_index(tags->items, i);

		if (is(item, id, desc))
			return item->value;
	}
	return NULL;
}

/* The release-id items of @tags. */
static GPtrArray *
release_ids(const AxisTestTags *tags)
{
	GPtrArray *ids = g_ptr_array_new();
	guint i;

	for (i = 0; i < tags->items->len; i++) {
		AxisTestTagItem *item = g_ptr_array_index(tags->items, i);
		gboolean id = tags->flac ? (g_ascii_strcasecmp(item->id, "MUSICBRAINZ_ALBUMID") == 0 ||
			g_ascii_strcasecmp(item->id, "MusicBrainz Album Id") == 0) :
			(strcmp(item->id, "TXXX") == 0 && item->desc != NULL &&
			 (g_ascii_strcasecmp(item->desc, "MusicBrainz Album Id") == 0 ||
			  g_ascii_strcasecmp(item->desc, "MUSICBRAINZ_ALBUMID") == 0));

		if (id)
			g_ptr_array_add(ids, item);
	}
	return ids;
}

/* Whether @item's value is the 36 bytes of @id exactly as a tagger writes
 * them: in a TXXX of ISO-8859-1 or UTF-8, with one NUL after them or none;
 * in a comment, alone after its "=". */
static gboolean
id_is(
	const AxisTestTags    *tags,
	const AxisTestTagItem *item,
	const gchar           *id
){
	gsize n = 0;
	const guint8 *p = g_bytes_get_data(item->bytes, &n);
	gsize at;

	if (id == NULL || strlen(id) != 36)
		return FALSE;
	if (tags->flac) {
		at = 4 + strlen(item->id) + 1;
		return n == at + 36 && memcmp(p + at, id, 36) == 0;
	}
	if (n < 11 || (p[10] != 0 && p[10] != 3))
		return FALSE;
	at = 11;
	while (at < n && p[at] != 0)
		at++;
	at++;
	return (n == at + 36 || (n == at + 37 && p[n - 1] == 0)) && at + 36 <= n && memcmp(p + at, id, 36) == 0;
}

gboolean
axis_test_tags_other_release(
	const AxisTestTags *in,
	const AxisTestTags *out
){
	g_autoptr(GPtrArray) a = release_ids(in);
	g_autoptr(GPtrArray) b = release_ids(out);
	const AxisTestTagItem *written;
	guint i;

	if (b->len == 0 || a->len == 0)
		return TRUE;
	written = g_ptr_array_index(b, 0);
	for (i = 0; i < a->len; i++) {
		if (!id_is(in, g_ptr_array_index(a, i), written->value))
			return TRUE;
	}
	return FALSE;
}

gchar *
axis_test_tags_values(
	const AxisTestTags *tags,
	const gchar        *id,
	const gchar        *desc
){
	g_autoptr(GString) out = NULL;
	guint i;
	guint k;

	for (i = 0; i < tags->items->len; i++) {
		const AxisTestTagItem *item = g_ptr_array_index(tags->items, i);

		if (!is(item, id, desc) || item->values == NULL)
			continue;
		for (k = 0; item->values[k] != NULL; k++) {
			if (out == NULL)
				out = g_string_new(NULL);
			else
				g_string_append_c(out, '|');
			g_string_append(out, item->values[k]);
		}
	}
	return out != NULL ? g_string_free(g_steal_pointer(&out), FALSE) : NULL;
}

guint
axis_test_tags_count(
	const AxisTestTags *tags,
	const gchar        *id,
	const gchar        *desc
){
	guint n = 0;
	guint i;

	for (i = 0; i < tags->items->len; i++) {
		if (is(g_ptr_array_index(tags->items, i), id, desc))
			n++;
	}
	return n;
}

/* The items of @tags that Axis does not own, in order. */
static GPtrArray *
kept_of(
	const AxisTestTags *tags,
	gboolean            compilation,
	gboolean            other_release
){
	GPtrArray *kept = g_ptr_array_new();
	guint i;

	for (i = 0; i < tags->items->len; i++) {
		AxisTestTagItem *item = g_ptr_array_index(tags->items, i);

		if (!axis_test_tags_owned(tags, item, compilation, other_release))
			g_ptr_array_add(kept, item->bytes);
	}
	return kept;
}

/* The blocks of a FLAC file that Axis keeps: all but the padding and the
 * comments. */
static GPtrArray *
blocks_of(const AxisTestTags *tags)
{
	GPtrArray *kept = g_ptr_array_new();
	guint i;

	for (i = 0; i < tags->blocks->len; i++) {
		GBytes *b = g_ptr_array_index(tags->blocks, i);
		const guint8 *p = g_bytes_get_data(b, NULL);

		if (p[0] != 1 && p[0] != 4)
			g_ptr_array_add(kept, b);
	}
	return kept;
}

static void
assert_same_list(
	GPtrArray   *a,
	GPtrArray   *b,
	const gchar *what
){
	guint i;

	if (a->len != b->len)
		g_error("%s: %u in the download, %u in the written file", what, a->len, b->len);
	for (i = 0; i < a->len; i++) {
		if (!g_bytes_equal(g_ptr_array_index(a, i), g_ptr_array_index(b, i)))
			g_error("%s: item %u differs", what, i);
	}
}

void
axis_test_tags_assert_kept(
	const guint8 *in,
	gsize         in_length,
	const guint8 *out,
	gsize         out_length,
	gboolean      compilation
){
	g_autoptr(AxisTestTags) a = axis_test_tags_read(in, in_length);
	g_autoptr(AxisTestTags) b = axis_test_tags_read(out, out_length);
	gboolean other = axis_test_tags_other_release(a, b);
	g_autoptr(GPtrArray) ka = kept_of(a, compilation, other);
	g_autoptr(GPtrArray) kb = kept_of(b, compilation, other);

	g_assert_cmpint(a->flac, ==, b->flac);
	/* The bytes after the tag region, byte for byte. */
	g_assert_cmpuint(in_length - a->region, ==, out_length - b->region);
	g_assert_true(memcmp(in + a->region, out + b->region, in_length - a->region) == 0);
	assert_same_list(ka, kb, a->flac ? "the comments Axis does not own" : "the frames Axis does not own");
	if (a->flac) {
		g_autoptr(GPtrArray) ba = blocks_of(a);
		g_autoptr(GPtrArray) bb = blocks_of(b);
		guint i;

		assert_same_list(ba, bb, "the metadata blocks");
		/* The padding of the download, which is not kept: zeros only. */
		for (i = 0; i < a->blocks->len; i++) {
			gsize n = 0;
			const guint8 *p = g_bytes_get_data(g_ptr_array_index(a->blocks, i), &n);
			gsize k;

			for (k = 1; p[0] == 1 && k < n; k++) {
				if (p[k] != 0)
					g_error("the download's padding block %u, which is not kept, holds a byte that is not zero", i);
			}
		}
		if (a->vendor != NULL)
			g_assert_true(g_bytes_equal(a->vendor, b->vendor));
		else
			g_assert_cmpuint(g_bytes_get_size(b->vendor), ==, 0);
	} else {
		/* The version kept, 2.3 without a tag. */
		g_assert_cmpuint(b->version, ==, a->version != 0 ? a->version : 3);
	}
}
