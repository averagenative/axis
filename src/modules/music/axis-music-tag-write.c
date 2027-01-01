/*
 * axis-music-tag-write.c - the new tag region of an MP3 or FLAC song, its
 * write beside the download's bytes, and the proof of the written file
 * SPDX-License-Identifier: AGPL-3.0-or-later
 *
 * See axis-music-tag.h and design.md section 8.  The encoder of Axis's
 * values is here; the decoder that the proof reads them back with is the
 * reader's (axis-music-tag-read.c), not this.  Every frame, block and
 * comment that Axis does not own is copied from the download's region as
 * its bytes; the audio is copied, and compared, from the files' descriptors
 * in pieces of AXIS_MUSIC_TAG_CHUNK, and a stop is looked for before each.
 * The proof reads the download's tag region again from its file, finds
 * where its audio begins by a second method of its own (audio_begins()),
 * and hashes what it proved for the volume layer's reading back.
 */

#include "modules/music/axis-music-tag.h"

#include <errno.h>
#include <string.h>
#include <unistd.h>

/* ── Encoding ───────────────────────────────────────────────────── */

static gboolean
ascii(
	const gchar *text,
	gsize        length
){
	gsize i;

	for (i = 0; i < length; i++) {
		if ((guchar)text[i] >= 0x80)
			return FALSE;
	}
	return TRUE;
}

static void
set_be32(
	guint8  *p,
	guint32  v
){
	p[0] = (guint8)(v >> 24);
	p[1] = (guint8)(v >> 16);
	p[2] = (guint8)(v >> 8);
	p[3] = (guint8)v;
}

static void
put_le32(
	GByteArray *out,
	guint32     v
){
	guint8 b[4] = { (guint8)v, (guint8)(v >> 8), (guint8)(v >> 16), (guint8)(v >> 24) };

	g_byte_array_append(out, b, 4);
}

static void
set_synchsafe(
	guint8  *p,
	guint32  v
){
	p[0] = (guint8)((v >> 21) & 0x7f);
	p[1] = (guint8)((v >> 14) & 0x7f);
	p[2] = (guint8)((v >> 7) & 0x7f);
	p[3] = (guint8)(v & 0x7f);
}

static void
set_be24(
	guint8  *p,
	guint32  v
){
	p[0] = (guint8)(v >> 16);
	p[1] = (guint8)(v >> 8);
	p[2] = (guint8)v;
}

/* @text (UTF-8, @length bytes) in ID3v2 encoding @enc: 0 its ASCII bytes,
 * 1 UTF-16LE after its byte order mark, 3 its UTF-8 bytes.  (Only a value
 * of ID3v2.4 holds a NUL, between its values, and 2.4 has no encoding 1
 * here.) */
static void
put_text(
	GByteArray  *out,
	guint8       enc,
	const gchar *text,
	gsize        length
){
	const gchar *p;

	if (enc != 1) {
		g_byte_array_append(out, (const guint8 *)text, (guint)length);
		return;
	}
	g_byte_array_append(out, (const guint8 *)"\xff\xfe", 2);
	for (p = text; *p != '\0'; p = g_utf8_next_char(p)) {
		gunichar c = g_utf8_get_char(p);
		guint8 b[4];

		if (c >= 0x10000) {
			guint hi = 0xd800 + ((c - 0x10000) >> 10);
			guint lo = 0xdc00 + ((c - 0x10000) & 0x3ff);

			b[0] = (guint8)hi;
			b[1] = (guint8)(hi >> 8);
			b[2] = (guint8)lo;
			b[3] = (guint8)(lo >> 8);
			g_byte_array_append(out, b, 4);
		} else {
			b[0] = (guint8)c;
			b[1] = (guint8)(c >> 8);
			g_byte_array_append(out, b, 2);
		}
	}
}

/* One frame of Axis's value @value in an ID3v2 tag of @version. */
static void
put_frame(
	GByteArray              *out,
	guint                    version,
	const AxisMusicTagValue *value
){
	guint start = out->len;
	guint32 size;
	guint8 enc;

	if (value->raw != NULL) {
		g_byte_array_append(out, g_bytes_get_data(value->raw, NULL), (guint)g_bytes_get_size(value->raw));
		return;
	}
	g_byte_array_append(out, (const guint8 *)value->id, 4);
	g_byte_array_append(out, (const guint8 *)"\0\0\0\0\0\0", 6);
	if (strcmp(value->id, "UFID") == 0) {
		g_byte_array_append(out, (const guint8 *)value->desc, (guint)strlen(value->desc));
		g_byte_array_append(out, (const guint8 *)"", 1);
		g_byte_array_append(out, (const guint8 *)value->value, (guint)strlen(value->value));
	} else {
		gboolean plain = ascii(value->value, value->length) && (value->desc == NULL || ascii(value->desc,
			strlen(value->desc)));

		enc = plain ? 0 : (version == 4 ? 3 : 1);
		g_byte_array_append(out, &enc, 1);
		if (value->desc != NULL) {
			put_text(out, enc, value->desc, strlen(value->desc));
			g_byte_array_append(out, (const guint8 *)"\0\0", enc == 1 ? 2 : 1);
		}
		put_text(out, enc, value->value, value->length);
	}
	size = out->len - start - 10;
	if (version == 4)
		set_synchsafe(out->data + start + 4, size);
	else
		set_be32(out->data + start + 4, size);
}

/* ── The new region ─────────────────────────────────────────────── */

/* What was placed where in the new region (for the tests' hooks). */
typedef enum
{
	P_OWNED,	/* an owned frame or comment */
	P_KEPT,		/* a frame or comment kept as it was */
	P_BLOCK		/* a metadata block kept as it was */
} PlacedKind;

typedef struct
{
	PlacedKind kind;
	guint32    offset;
	guint32    length;
	gboolean   picture;
} Placed;

static void
place(
	GArray     *layout,
	PlacedKind  kind,
	guint32     offset,
	guint32     length,
	gboolean    picture
){
	Placed p = { kind, offset, length, picture };

	if (layout != NULL)
		g_array_append_val(layout, p);
}

static guint8 *
mp3_region(
	const AxisMusicTagFile  *file,
	const AxisMusicTagPlan  *plan,
	GArray                  *layout,
	gsize                   *length,
	AxisMusicTagRefusal     *refusal,
	gchar                  **why
){
	g_autoptr(GByteArray) out = g_byte_array_new();
	guint8 header[10] = { 'I', 'D', '3', 0, 0, 0, 0, 0, 0, 0 };
	guint frames = 0;
	guint i;

	header[3] = (guint8)plan->version;
	g_byte_array_append(out, header, 10);
	for (i = 0; i < plan->values->len; i++) {
		guint start = out->len;

		put_frame(out, plan->version, g_ptr_array_index(plan->values, i));
		place(layout, P_OWNED, start, out->len - start, FALSE);
		frames++;
	}
	for (i = 0; i < file->frames->len; i++) {
		const AxisMusicTagItem *f = &g_array_index(file->frames, AxisMusicTagItem, i);

		if (axis_music_tag_plan_owns_frame(plan, f->id, f->desc))
			continue;
		place(layout, P_KEPT, out->len, f->length, strcmp(f->id, "APIC") == 0);
		g_byte_array_append(out, file->region + f->offset, f->length);
		frames++;
	}
	if (frames > AXIS_MUSIC_TAG_ITEMS) {
		*refusal = AXIS_MUSIC_TAG_REFUSAL_TOO_MANY_ITEMS;
		*why = g_strdup_printf("its tag would have more than %d frames, more than Axis reads", AXIS_MUSIC_TAG_ITEMS);
		return NULL;
	}
	g_byte_array_set_size(out, out->len + AXIS_MUSIC_TAG_PADDING);
	memset(out->data + out->len - AXIS_MUSIC_TAG_PADDING, 0, AXIS_MUSIC_TAG_PADDING);
	if (out->len > AXIS_MUSIC_TAG_REGION_CAP) {
		*refusal = AXIS_MUSIC_TAG_REFUSAL_TOO_LARGE;
		*why = g_strdup("its tag would take more than 16 MiB, more than Axis reads");
		return NULL;
	}
	set_synchsafe(out->data + 6, out->len - 10);
	*length = out->len;
	return g_byte_array_free(g_steal_pointer(&out), FALSE);
}

/* A block's header: @type, @last, @length. */
static void
put_block_header(
	GByteArray *out,
	guint8      type,
	gboolean    last,
	guint32     length
){
	guint8 h[4];

	h[0] = (guint8)(type | (last ? 0x80 : 0));
	set_be24(h + 1, length);
	g_byte_array_append(out, h, 4);
}

static guint8 *
flac_region(
	const AxisMusicTagFile  *file,
	const AxisMusicTagPlan  *plan,
	GArray                  *layout,
	gsize                   *length,
	AxisMusicTagRefusal     *refusal,
	gchar                  **why
){
	g_autoptr(GByteArray) out = g_byte_array_new();
	const AxisMusicTagItem *info = &g_array_index(file->blocks, AxisMusicTagItem, 0);
	guint start;
	guint count = 0;
	guint blocks;
	guint64 body;
	guint i;

	g_byte_array_append(out, (const guint8 *)"fLaC", 4);
	put_block_header(out, 0, FALSE, info->length - 4);
	g_byte_array_append(out, file->region + info->offset + 4, info->length - 4);
	/* The comment block, its length set once it is known. */
	start = out->len;
	put_block_header(out, 4, FALSE, 0);
	if (file->comment_block >= 0)
		g_byte_array_append(out, file->region + file->vendor, file->vendor_length);
	else
		put_le32(out, 0);
	put_le32(out, 0);
	for (i = 0; i < plan->values->len; i++) {
		const AxisMusicTagValue *v = g_ptr_array_index(plan->values, i);
		guint at = out->len;

		if (v->raw != NULL) {
			g_byte_array_append(out, g_bytes_get_data(v->raw, NULL), (guint)g_bytes_get_size(v->raw));
		} else {
			put_le32(out, (guint32)(strlen(v->id) + 1 + v->length));
			g_byte_array_append(out, (const guint8 *)v->id, (guint)strlen(v->id));
			g_byte_array_append(out, (const guint8 *)"=", 1);
			g_byte_array_append(out, (const guint8 *)v->value, (guint)v->length);
		}
		place(layout, P_OWNED, at, out->len - at, FALSE);
		count++;
	}
	for (i = 0; i < file->comments->len; i++) {
		const AxisMusicTagItem *c = &g_array_index(file->comments, AxisMusicTagItem, i);

		if (axis_music_tag_plan_owns_comment(plan, c->desc))
			continue;
		place(layout, P_KEPT, out->len, c->length, FALSE);
		g_byte_array_append(out, file->region + c->offset, c->length);
		count++;
	}
	/* Read back, its blocks and comments count together. */
	blocks = 3;
	for (i = 1; i < file->blocks->len; i++) {
		guint8 type = g_array_index(file->blocks, AxisMusicTagItem, i).type;

		if (type != 1 && type != 4)
			blocks++;
	}
	if (count + blocks > AXIS_MUSIC_TAG_ITEMS) {
		*refusal = AXIS_MUSIC_TAG_REFUSAL_TOO_MANY_ITEMS;
		*why = g_strdup_printf("its metadata would have more than %d blocks and comments, more than Axis reads",
			AXIS_MUSIC_TAG_ITEMS);
		return NULL;
	}
	body = (guint64)out->len - start - 4;
	if (body > AXIS_MUSIC_TAG_FLAC_BLOCK_MAX) {
		*refusal = AXIS_MUSIC_TAG_REFUSAL_TOO_LARGE;
		*why = g_strdup("Axis's tags would make its comment block longer than FLAC allows");
		return NULL;
	}
	set_be24(out->data + start + 1, (guint32)body);
	{
		guint32 vendor_length = file->comment_block >= 0 ? file->vendor_length : 4;
		guint8 *n = out->data + start + 4 + vendor_length;

		n[0] = (guint8)count;
		n[1] = (guint8)(count >> 8);
		n[2] = (guint8)(count >> 16);
		n[3] = (guint8)(count >> 24);
	}
	for (i = 1; i < file->blocks->len; i++) {
		const AxisMusicTagItem *b = &g_array_index(file->blocks, AxisMusicTagItem, i);

		if (b->type == 1 || b->type == 4)
			continue;
		place(layout, P_BLOCK, out->len, b->length, b->type == 6);
		put_block_header(out, b->type, FALSE, b->length - 4);
		g_byte_array_append(out, file->region + b->offset + 4, b->length - 4);
	}
	put_block_header(out, 1, TRUE, AXIS_MUSIC_TAG_PADDING);
	g_byte_array_set_size(out, out->len + AXIS_MUSIC_TAG_PADDING);
	memset(out->data + out->len - AXIS_MUSIC_TAG_PADDING, 0, AXIS_MUSIC_TAG_PADDING);
	if (out->len > AXIS_MUSIC_TAG_REGION_CAP) {
		*refusal = AXIS_MUSIC_TAG_REFUSAL_TOO_LARGE;
		*why = g_strdup("its metadata would take more than 16 MiB, more than Axis reads");
		return NULL;
	}
	*length = out->len;
	return g_byte_array_free(g_steal_pointer(&out), FALSE);
}

static guint8 *
region_new(
	const AxisMusicTagFile  *file,
	const AxisMusicTagPlan  *plan,
	GArray                  *layout,
	gsize                   *length,
	AxisMusicTagRefusal     *refusal,
	gchar                  **why
){
	*length = 0;
	*refusal = AXIS_MUSIC_TAG_REFUSAL_NONE;
	*why = NULL;
	if (file->kind != plan->kind) {
		*refusal = AXIS_MUSIC_TAG_REFUSAL_OTHER;
		*why = g_strdup("the plan is not of the file's kind");
		return NULL;
	}
	if (file->kind == AXIS_MUSIC_TAG_MP3) {
		if (file->version != 0 && file->version != plan->version) {
			*refusal = AXIS_MUSIC_TAG_REFUSAL_OTHER;
			*why = g_strdup("the plan is not of the tag's version");
			return NULL;
		}
		return mp3_region(file, plan, layout, length, refusal, why);
	}
	if (file->kind == AXIS_MUSIC_TAG_FLAC)
		return flac_region(file, plan, layout, length, refusal, why);
	*refusal = AXIS_MUSIC_TAG_REFUSAL_NOT_MP3_OR_FLAC;
	*why = g_strdup(AXIS_MUSIC_TAG_NOT_WRITTEN);
	return NULL;
}

guint8 *
axis_music_tag_region_new(
	const AxisMusicTagFile  *file,
	const AxisMusicTagPlan  *plan,
	gsize                   *length,
	gchar                  **why
){
	AxisMusicTagRefusal refusal;

	return region_new(file, plan, NULL, length, &refusal, why);
}

guint8 *
axis_music_tag_region_new_full(
	const AxisMusicTagFile  *file,
	const AxisMusicTagPlan  *plan,
	gsize                   *length,
	AxisMusicTagRefusal     *refusal,
	gchar                  **why
){
	return region_new(file, plan, NULL, length, refusal, why);
}

/* ── The proof of the region ────────────────────────────────────── */

/* Whether item @a of @fa and item @b of @fb are the same bytes. */
static gboolean
same_bytes(
	const AxisMusicTagFile *fa,
	const AxisMusicTagItem *a,
	const AxisMusicTagFile *fb,
	const AxisMusicTagItem *b
){
	return a->length == b->length && memcmp(fa->region + a->offset, fb->region + b->offset, a->length) == 0;
}

static gboolean
frame_owned(
	const AxisMusicTagPlan *plan,
	const AxisMusicTagItem *item
){
	return axis_music_tag_plan_owns_frame(plan, item->id, item->desc);
}

static gboolean
comment_owned(
	const AxisMusicTagPlan *plan,
	const AxisMusicTagItem *item
){
	return axis_music_tag_plan_owns_comment(plan, item->desc);
}

/* The items of @items that are not owned (when @owned is %FALSE) or are
 * (%TRUE), in order. */
static GPtrArray *
pick(
	GArray                 *items,
	const AxisMusicTagPlan *plan,
	gboolean              (*owns)(const AxisMusicTagPlan *, const AxisMusicTagItem *),
	gboolean                owned
){
	GPtrArray *out = g_ptr_array_new();
	guint i;

	for (i = 0; i < items->len; i++) {
		AxisMusicTagItem *item = &g_array_index(items, AxisMusicTagItem, i);

		if (owns(plan, item) == owned)
			g_ptr_array_add(out, item);
	}
	return out;
}

/* The kept items of both, the same bytes in the same order. */
static gboolean
same_kept(
	const AxisMusicTagFile *before,
	GArray                 *before_items,
	const AxisMusicTagFile *after,
	GArray                 *after_items,
	const AxisMusicTagPlan *plan,
	gboolean              (*owns)(const AxisMusicTagPlan *, const AxisMusicTagItem *)
){
	g_autoptr(GPtrArray) a = pick(before_items, plan, owns, FALSE);
	g_autoptr(GPtrArray) b = pick(after_items, plan, owns, FALSE);
	guint i;

	if (a->len != b->len)
		return FALSE;
	for (i = 0; i < a->len; i++) {
		if (!same_bytes(before, g_ptr_array_index(a, i), after, g_ptr_array_index(b, i)))
			return FALSE;
	}
	return TRUE;
}

/* An old frame or comment: the same bytes, whole. */
static gboolean
raw_is(
	const AxisMusicTagFile  *after,
	const AxisMusicTagItem  *item,
	const AxisMusicTagValue *value
){
	return item->length == g_bytes_get_size(value->raw) && memcmp(after->region + item->offset,
		g_bytes_get_data(value->raw, NULL), item->length) == 0;
}

/* The value of the owned frame @item of @after, decoded, against @value
 * (a TXXX frame of ID3v2.4 by the decoder of 2.4's several values). */
static gboolean
frame_is(
	const AxisMusicTagFile  *after,
	const AxisMusicTagItem  *item,
	const AxisMusicTagValue *value
){
	const guint8 *body = after->region + item->offset + 10;
	gsize length = item->length - 10;
	g_autofree gchar *desc = NULL;
	g_autofree gchar *text = NULL;
	gsize text_length = 0;

	if (value->raw != NULL)
		return raw_is(after, item, value);
	if (strcmp(item->id, value->id) != 0 || after->region[item->offset + 8] != 0 ||
	    after->region[item->offset + 9] != 0)
		return FALSE;
	if (strcmp(item->id, "UFID") == 0) {
		if (!axis_music_tag_id3_ufid(body, length, &desc, &text))
			return FALSE;
		text_length = strlen(text);
	} else if (strcmp(item->id, "TXXX") == 0 && after->version == 4) {
		if (!axis_music_tag_id3_user_list(body, length, &desc, &text, &text_length))
			return FALSE;
	} else if (strcmp(item->id, "TXXX") == 0) {
		if (!axis_music_tag_id3_user_text(body, length, &desc, &text))
			return FALSE;
		text_length = strlen(text);
	} else {
		text = axis_music_tag_id3_text(body, length);
		if (text == NULL)
			return FALSE;
		text_length = strlen(text);
	}
	return g_strcmp0(desc, value->desc) == 0 && text_length == value->length && memcmp(text, value->value,
		text_length) == 0;
}

/* The owned comment @item of @after against @value: "NAME=value", the
 * value valid UTF-8 without a NUL. */
static gboolean
comment_is(
	const AxisMusicTagFile  *after,
	const AxisMusicTagItem  *item,
	const AxisMusicTagValue *value
){
	const gchar *text = (const gchar *)after->region + item->offset + 4;
	gsize length = item->length - 4;
	gsize name = strlen(value->id);
	gsize rest;

	if (value->raw != NULL)
		return raw_is(after, item, value);
	if (length < name + 1 || memcmp(text, value->id, name) != 0 || text[name] != '=')
		return FALSE;
	rest = length - name - 1;
	if (memchr(text + name + 1, 0, rest) != NULL || !g_utf8_validate_len(text + name + 1, rest, NULL))
		return FALSE;
	return rest == value->length && memcmp(text + name + 1, value->value, rest) == 0;
}

static gchar *
prove_mp3(
	const AxisMusicTagFile *before,
	const AxisMusicTagFile *after,
	const AxisMusicTagPlan *plan,
	AxisMusicTagRefusal    *refusal
){
	g_autoptr(GPtrArray) owned = NULL;
	guint i;

	if (after->version != plan->version)
		return g_strdup_printf("the written tag is not of ID3v2.%u", plan->version);
	if (!same_kept(before, before->frames, after, after->frames, plan, frame_owned))
		return g_strdup("the written tag's frames that Axis does not own are not the download's");
	/* Everything not owned is proven; what is left is Axis's. */
	*refusal = AXIS_MUSIC_TAG_REFUSAL_PROOF_VALUES;
	owned = pick(after->frames, plan, frame_owned, TRUE);
	if (owned->len != plan->values->len)
		return g_strdup("the written tag does not hold Axis's values once each");
	for (i = 0; i < owned->len; i++) {
		if (!frame_is(after, g_ptr_array_index(owned, i), g_ptr_array_index(plan->values, i)))
			return g_strdup("a value of the written tag does not read back as written");
	}
	return NULL;
}

static gchar *
prove_flac(
	const AxisMusicTagFile *before,
	const AxisMusicTagFile *after,
	const AxisMusicTagPlan *plan,
	AxisMusicTagRefusal    *refusal
){
	g_autoptr(GPtrArray) owned = NULL;
	const AxisMusicTagItem *a;
	const AxisMusicTagItem *b;
	guint ia;
	guint ib;
	guint i;

	/* The STREAMINFO block, the same bytes. */
	a = &g_array_index(before->blocks, AxisMusicTagItem, 0);
	b = &g_array_index(after->blocks, AxisMusicTagItem, 0);
	if (a->length != b->length || memcmp(before->region + a->offset + 4, after->region + b->offset + 4,
	        a->length - 4) != 0)
		return g_strdup("the written file's STREAMINFO block is not the download's");
	/* One comment block, second, and one padding block, last. */
	if (after->comment_block != 1)
		return g_strdup("the written file's comment block is not where Axis writes it");
	b = &g_array_index(after->blocks, AxisMusicTagItem, after->blocks->len - 1);
	if (b->type != 1 || b->length != 4 + AXIS_MUSIC_TAG_PADDING)
		return g_strdup("the written file's padding is not where Axis writes it");
	/* Every other block, the same bytes in the same order. */
	ia = 1;
	ib = 2;
	for (;;) {
		while (ia < before->blocks->len && (g_array_index(before->blocks, AxisMusicTagItem, ia).type == 1 ||
		       g_array_index(before->blocks, AxisMusicTagItem, ia).type == 4))
			ia++;
		if (ib + 1 >= after->blocks->len || ia >= before->blocks->len)
			break;
		a = &g_array_index(before->blocks, AxisMusicTagItem, ia);
		b = &g_array_index(after->blocks, AxisMusicTagItem, ib);
		if (a->type != b->type || a->length != b->length || memcmp(before->region + a->offset + 4,
		        after->region + b->offset + 4, a->length - 4) != 0)
			return g_strdup("the written file's metadata blocks are not the download's");
		ia++;
		ib++;
	}
	if (ia < before->blocks->len || ib + 1 != after->blocks->len)
		return g_strdup("the written file's metadata blocks are not the download's");
	/* The vendor string. */
	if (before->comment_block >= 0) {
		if (after->vendor_length != before->vendor_length || memcmp(before->region + before->vendor,
		        after->region + after->vendor, before->vendor_length) != 0)
			return g_strdup("the written file's vendor string is not the download's");
	} else if (after->vendor_length != 4) {
		return g_strdup("the written file's vendor string is not empty");
	}
	if (!same_kept(before, before->comments, after, after->comments, plan, comment_owned))
		return g_strdup("the written file's comments that Axis does not own are not the download's");
	/* Everything not owned is proven; what is left is Axis's. */
	*refusal = AXIS_MUSIC_TAG_REFUSAL_PROOF_VALUES;
	owned = pick(after->comments, plan, comment_owned, TRUE);
	if (owned->len != plan->values->len)
		return g_strdup("the written file does not hold Axis's values once each");
	for (i = 0; i < owned->len; i++) {
		if (!comment_is(after, g_ptr_array_index(owned, i), g_ptr_array_index(plan->values, i)))
			return g_strdup("a value of the written file does not read back as written");
	}
	return NULL;
}

/* axis_music_tag_prove(), with the step that failed in *@refusal when it
 * returns a reason (and only then to be read). */
static gchar *
prove(
	const AxisMusicTagFile *before,
	const AxisMusicTagFile *after,
	const AxisMusicTagPlan *plan,
	AxisMusicTagRefusal    *refusal
){
	*refusal = AXIS_MUSIC_TAG_REFUSAL_PROOF_ITEMS;
	if (after->kind != before->kind || after->kind != plan->kind)
		return g_strdup("the written file is not of the download's kind");
	if (after->kind == AXIS_MUSIC_TAG_MP3)
		return prove_mp3(before, after, plan, refusal);
	if (after->kind == AXIS_MUSIC_TAG_FLAC)
		return prove_flac(before, after, plan, refusal);
	return g_strdup(AXIS_MUSIC_TAG_NOT_WRITTEN);
}

gchar *
axis_music_tag_prove(
	const AxisMusicTagFile *before,
	const AxisMusicTagFile *after,
	const AxisMusicTagPlan *plan
){
	AxisMusicTagRefusal refusal;

	return prove(before, after, plan, &refusal);
}

/* ── The write ──────────────────────────────────────────────────── */

static gboolean
read_fd(
	gpointer  data,
	guint64   offset,
	guint8   *buffer,
	gsize     length
){
	gint fd = *(const gint *)data;
	gsize done = 0;

	while (done < length) {
		gssize n = pread(fd, buffer + done, length - done, (off_t)(offset + done));

		if (n < 0 && errno == EINTR)
			continue;
		if (n <= 0)
			return FALSE;
		done += (gsize)n;
	}
	return TRUE;
}

/* read_fd() for a caller that is only told yes or no: whether a read
 * failed is kept beside the descriptor. */
typedef struct
{
	gint     fd;
	gboolean failed;
} NotedFd;

static gboolean
read_noted(
	gpointer  data,
	guint64   offset,
	guint8   *buffer,
	gsize     length
){
	NotedFd *noted = data;

	if (read_fd(&noted->fd, offset, buffer, length))
		return TRUE;
	noted->failed = TRUE;
	return FALSE;
}

static gboolean
write_all(
	gint          fd,
	const guint8 *data,
	gsize         length,
	guint64       offset
){
	gsize done = 0;

	while (done < length) {
		gssize n = pwrite(fd, data + done, length - done, (off_t)(offset + done));

		if (n < 0 && errno == EINTR)
			continue;
		/* Nothing written and no error said: the disk took no byte, which
		 * is said as a failure of its own, never with an earlier errno. */
		if (n == 0)
			errno = EIO;
		if (n <= 0)
			return FALSE;
		done += (gsize)n;
	}
	return TRUE;
}

static gboolean
stopped(
	const AxisMusicTagOptions  *options,
	AxisMusicTagRefusal        *refusal,
	gchar                     **why
){
	if (options->cancellable != NULL && g_cancellable_is_cancelled(options->cancellable)) {
		*refusal = AXIS_MUSIC_TAG_REFUSAL_STOPPED;
		g_free(*why);
		*why = g_strdup("it was stopped");
		return TRUE;
	}
	return FALSE;
}

static void
progress(
	const AxisMusicTagOptions *options,
	const gchar               *step
){
	if (options->progress != NULL)
		options->progress(options->progress_data, step);
}

/* The tests' hooks that spoil the region (design.md section 8, As built). */
static void
tamper_region(
	AxisMusicTagTamper  tamper,
	guint8             *region,
	GArray             *layout
){
	guint i;

	for (i = 0; i < layout->len; i++) {
		const Placed *p = &g_array_index(layout, Placed, i);

		if (tamper == AXIS_MUSIC_TAG_TAMPER_OWNED_VALUE && p->kind == P_OWNED) {
			region[p->offset + p->length - 1] ^= 0x01;
			return;
		}
		if (tamper == AXIS_MUSIC_TAG_TAMPER_PICTURE_BYTE && p->picture) {
			region[p->offset + p->length - 1] ^= 0x01;
			return;
		}
		if (tamper == AXIS_MUSIC_TAG_TAMPER_SWAP && p->kind == P_KEPT && i + 1 < layout->len) {
			const Placed *q = &g_array_index(layout, Placed, i + 1);

			if (q->kind == P_KEPT && q->offset == p->offset + p->length && (p->length != q->length ||
			    memcmp(region + p->offset, region + q->offset, p->length) != 0)) {
				g_autofree guint8 *first = g_memdup2(region + p->offset, p->length);

				memmove(region + p->offset, region + q->offset, q->length);
				memcpy(region + p->offset + q->length, first, p->length);
				return;
			}
		}
	}
}

/* The tests' hook that spoils the reader's copy of the download (the
 * buffer the new region is copied from), as a bug that wrote into it would:
 * the last byte of the first frame or comment Axis does not own. */
static void
tamper_source(
	AxisMusicTagFile       *file,
	const AxisMusicTagPlan *plan
){
	GArray *items = file->kind == AXIS_MUSIC_TAG_MP3 ? file->frames : file->comments;
	guint i;

	for (i = 0; items != NULL && i < items->len; i++) {
		const AxisMusicTagItem *item = &g_array_index(items, AxisMusicTagItem, i);
		gboolean owned = file->kind == AXIS_MUSIC_TAG_MP3 ? frame_owned(plan, item) : comment_owned(plan, item);

		if (!owned && item->length > 10) {
			file->region[item->offset + item->length - 1] ^= 0x01;
			return;
		}
	}
}

/* The download's bytes from @from to @size into @out from @at, in pieces. */
static gboolean
copy_audio(
	const AxisMusicTagOptions  *options,
	gint                        source,
	guint64                     from,
	guint64                     size,
	gint                        out,
	guint64                     at,
	AxisMusicTagRefusal        *refusal,
	gchar                     **why
){
	g_autofree guint8 *buffer = g_malloc(AXIS_MUSIC_TAG_CHUNK);
	guint64 end = size;
	guint64 pos = from;
	gboolean flipped = FALSE;

	if (options->tamper == AXIS_MUSIC_TAG_TAMPER_AUDIO_END)
		end = size - MIN((guint64)1024, size - from);
	while (pos < end) {
		gsize n = (gsize)MIN((guint64)AXIS_MUSIC_TAG_CHUNK, end - pos);

		if (stopped(options, refusal, why))
			return FALSE;
		if (!read_fd(&source, pos, buffer, n)) {
			*refusal = AXIS_MUSIC_TAG_REFUSAL_READ_FAILED;
			*why = g_strdup("the download's file could not be read");
			return FALSE;
		}
		if (options->tamper == AXIS_MUSIC_TAG_TAMPER_AUDIO_BYTE && !flipped) {
			buffer[n / 2] ^= 0x01;
			flipped = TRUE;
		}
		if (!write_all(out, buffer, n, at + (pos - from))) {
			*refusal = AXIS_MUSIC_TAG_REFUSAL_WRITE_FAILED;
			*why = g_strdup_printf("the written file could not be written (%s)", g_strerror(errno));
			return FALSE;
		}
		pos += n;
		progress(options, "copied");
	}
	return TRUE;
}

/* The proof's first step: the audio of both, from their files, each piece
 * of the download's added to @sum, and to @source_sum (nullable), once it is
 * found the same; what of it is before @audio_end, to @audio_sum (nullable). */
static gboolean
same_audio(
	const AxisMusicTagOptions  *options,
	gint                        source,
	guint64                     from,
	guint64                     size,
	gint                        out,
	guint64                     at,
	GChecksum                  *sum,
	GChecksum                  *source_sum,
	GChecksum                  *audio_sum,
	guint64                     audio_end,
	AxisMusicTagRefusal        *refusal,
	gchar                     **why
){
	g_autofree guint8 *a = g_malloc(AXIS_MUSIC_TAG_CHUNK);
	g_autofree guint8 *b = g_malloc(AXIS_MUSIC_TAG_CHUNK);
	guint64 pos = 0;

	while (from + pos < size) {
		gsize n = (gsize)MIN((guint64)AXIS_MUSIC_TAG_CHUNK, size - from - pos);

		if (stopped(options, refusal, why))
			return FALSE;
		if (!read_fd(&source, from + pos, a, n)) {
			*refusal = AXIS_MUSIC_TAG_REFUSAL_READ_FAILED;
			*why = g_strdup("the written file's audio could not be compared with the download's");
			return FALSE;
		}
		if (!read_fd(&out, at + pos, b, n)) {
			*refusal = AXIS_MUSIC_TAG_REFUSAL_WRITTEN_UNREADABLE;
			*why = g_strdup("the written file's audio could not be read back");
			return FALSE;
		}
		if (memcmp(a, b, n) != 0) {
			*refusal = AXIS_MUSIC_TAG_REFUSAL_PROOF_AUDIO;
			*why = g_strdup("the written file's audio is not the download's, byte for byte");
			return FALSE;
		}
		g_checksum_update(sum, a, n);
		if (source_sum != NULL)
			g_checksum_update(source_sum, a, n);
		if (audio_sum != NULL && from + pos < audio_end)
			g_checksum_update(audio_sum, a, (gssize)MIN((guint64)n, audio_end - from - pos));
		pos += n;
		progress(options, "compared");
	}
	return TRUE;
}

/* ── Where the audio begins, found a second way ─────────────────── */

/*
 * The proof does not take the reader's word for where the download's audio
 * begins (AxisMusicTagFile.audio, where the copy began): it finds it again
 * from the download's file, by code of its own that shares nothing with the
 * reader but the standards, and refuses the file when the two differ.
 */

/* The length of the MPEG audio Layer III frame whose 4 bytes of header are
 * at @h, or 0 when they are not one: the sync's 11 bits, a version that is
 * not the reserved one, Layer III, a bit rate that is neither "free" nor
 * the bad one, a sampling rate that is not reserved, and an emphasis that
 * is not reserved.  A frame is 1,152 samples (MPEG-1) or 576 (MPEG-2 and
 * 2.5), so its bytes are the samples over 8, times the bit rate, over the
 * sampling rate, and its padding byte. */
static guint
mpeg_frame_bytes(const guint8 *h)
{
	/* By the version bits: 0 MPEG-2.5, 1 reserved, 2 MPEG-2, 3 MPEG-1. */
	static const guint hz[4][3] = {
		{ 11025, 12000, 8000 }, { 0, 0, 0 }, { 22050, 24000, 16000 }, { 44100, 48000, 32000 }
	};
	static const guint kbit_v1[16] = { 0, 32, 40, 48, 56, 64, 80, 96, 112, 128, 160, 192, 224, 256, 320, 0 };
	static const guint kbit_v2[16] = { 0, 8, 16, 24, 32, 40, 48, 56, 64, 80, 96, 112, 128, 144, 160, 0 };
	guint version = (h[1] >> 3) & 0x03;
	guint layer = (h[1] >> 1) & 0x03;
	guint rate_index = (h[2] >> 2) & 0x03;
	guint bit_index = (h[2] >> 4) & 0x0f;
	guint emphasis = h[3] & 0x03;
	guint samples;
	guint bits;

	if (h[0] != 0xff || (h[1] & 0xe0) != 0xe0 || version == 1 || layer != 1 || bit_index == 0 || bit_index == 15 ||
	    rate_index == 3 || emphasis == 2)
		return 0;
	samples = version == 3 ? 1152 : 576;
	bits = (version == 3 ? kbit_v1 : kbit_v2)[bit_index] * 1000;
	return (guint)((guint64)(samples / 8) * bits / hz[version][rate_index]) + ((h[2] >> 1) & 0x01);
}

/* The MP3's audio: the end of its ID3v2 tag by the tag's own 10 bytes of
 * header (0 without "ID3"), which must be @audio; then, within
 * AXIS_MUSIC_TAG_SYNC_WINDOW, zeros and a frame's header, and the next
 * frame's header where that frame ends. */
static gboolean
mp3_begins(
	AxisMusicTagReadAt  read_at,
	gpointer            data,
	guint64             size,
	guint64             audio
){
	g_autofree guint8 *w = NULL;
	guint64 end = 0;
	guint8 head[10];
	gsize n;
	gsize i = 0;
	guint length;

	if (size >= 3) {
		if (!read_at(data, 0, head, size >= 10 ? 10 : 3))
			return FALSE;
		if (memcmp(head, "ID3", 3) == 0) {
			if (size < 10 || ((head[6] | head[7] | head[8] | head[9]) & 0x80) != 0)
				return FALSE;
			end = 10 + (((guint64)head[6] << 21) | ((guint64)head[7] << 14) | ((guint64)head[8] << 7) |
				(guint64)head[9]);
		}
	}
	if (end != audio || end >= size)
		return FALSE;
	n = (gsize)MIN((guint64)AXIS_MUSIC_TAG_SYNC_WINDOW, size - end);
	w = g_malloc(n);
	if (!read_at(data, end, w, n))
		return FALSE;
	while (i < n && w[i] == 0)
		i++;
	if (n - i < 4 || (length = mpeg_frame_bytes(w + i)) == 0)
		return FALSE;
	return length > n - i - 4 || mpeg_frame_bytes(w + i + length) != 0;
}

/* FLAC's CRC-8 of a frame's header: the polynomial x^8 + x^2 + x + 1, from
 * 0, its bits from the highest. */
static guint8
crc8(
	const guint8 *p,
	gsize         n
){
	guint8 crc = 0;
	gsize i;
	guint bit;

	for (i = 0; i < n; i++) {
		crc ^= p[i];
		for (bit = 0; bit < 8; bit++)
			crc = (guint8)((crc & 0x80) != 0 ? (crc << 1) ^ 0x07 : crc << 1);
	}
	return crc;
}

/* The FLAC file's audio: the end of its metadata by the blocks' headers
 * alone, which must be @audio; there, its first frame: the sync code, a
 * header whose fields are allowed values, the number 0 (the first frame's,
 * or its first sample's), a sampling rate, channels and sample size that are
 * STREAMINFO's when the header gives them, a block size within STREAMINFO's
 * largest, and the header's CRC-8. */
static gboolean
flac_begins(
	AxisMusicTagReadAt  read_at,
	gpointer            data,
	guint64             size,
	guint64             audio
){
	static const guint coded_hz[12] = { 0, 88200, 176400, 192000, 8000, 16000, 22050, 24000, 32000, 44100, 48000,
		96000 };
	static const guint coded_bits[8] = { 0, 8, 12, 0, 16, 20, 24, 32 };
	guint8 info[34];
	guint8 h[4];
	guint8 f[16];
	guint64 pos = 4;
	gboolean last = FALSE;
	guint blocks = 0;
	guint max_block;
	guint hz;
	guint channels;
	guint bits;
	guint block_code;
	guint hz_code;
	guint assignment;
	guint bits_code;
	guint block = 0;
	guint frame_hz = 0;
	gsize n;
	gsize at = 5;

	while (!last) {
		guint32 length;

		if (pos + 4 > size || pos > AXIS_MUSIC_TAG_REGION_CAP || ++blocks > AXIS_MUSIC_TAG_ITEMS ||
		    !read_at(data, pos, h, 4))
			return FALSE;
		length = ((guint32)h[1] << 16) | ((guint32)h[2] << 8) | (guint32)h[3];
		if (blocks == 1) {
			if ((h[0] & 0x7f) != 0 || length != 34 || pos + 4 + 34 > size || !read_at(data, pos + 4, info, 34))
				return FALSE;
		}
		last = (h[0] & 0x80) != 0;
		pos += 4 + (guint64)length;
	}
	if (pos != audio || pos >= size)
		return FALSE;
	/* STREAMINFO: the largest block (16 bits from byte 2), the sampling rate
	 * (20 bits from byte 10), the channels less one (3 bits), the bits of a
	 * sample less one (5 bits). */
	max_block = ((guint)info[2] << 8) | (guint)info[3];
	hz = ((guint)info[10] << 12) | ((guint)info[11] << 4) | ((guint)info[12] >> 4);
	channels = (((guint)info[12] >> 1) & 0x07) + 1;
	bits = ((((guint)info[12] & 0x01) << 4) | ((guint)info[13] >> 4)) + 1;
	memset(f, 0, sizeof(f));
	n = (gsize)MIN((guint64)sizeof(f), size - pos);
	if (n < 6 || !read_at(data, pos, f, n))
		return FALSE;
	block_code = f[2] >> 4;
	hz_code = f[2] & 0x0f;
	assignment = f[3] >> 4;
	bits_code = (f[3] >> 1) & 0x07;
	/* The sync (14 bits), its reserved bit 0; then no reserved value. */
	if (f[0] != 0xff || (f[1] & 0xfe) != 0xf8 || block_code == 0 || hz_code == 15 || assignment > 10 ||
	    bits_code == 3 || (f[3] & 0x01) != 0)
		return FALSE;
	/* The number, coded as UTF-8: the first frame's is one byte, 0. */
	if (f[4] != 0x00)
		return FALSE;
	if (block_code == 1)
		block = 192;
	else if (block_code <= 5)
		block = 576u << (block_code - 2);
	else if (block_code == 6)
		block = (guint)f[at++] + 1;
	else if (block_code == 7) {
		block = (((guint)f[at] << 8) | (guint)f[at + 1]) + 1;
		at += 2;
	} else
		block = 256u << (block_code - 8);
	if (hz_code == 0)
		frame_hz = hz;
	else if (hz_code <= 11)
		frame_hz = coded_hz[hz_code];
	else if (hz_code == 12)
		frame_hz = (guint)f[at++] * 1000;
	else {
		frame_hz = ((guint)f[at] << 8) | (guint)f[at + 1];
		if (hz_code == 14)
			frame_hz *= 10;
		at += 2;
	}
	if (at >= n || crc8(f, at) != f[at])
		return FALSE;
	if (frame_hz != hz || (assignment <= 7 ? assignment + 1 : 2) != channels ||
	    (bits_code != 0 && coded_bits[bits_code] != bits))
		return FALSE;
	return max_block < 16 || block <= max_block;
}

/* Whether the download's audio begins where @file says, found again. */
static gboolean
audio_begins(
	AxisMusicTagReadAt      read_at,
	gpointer                data,
	guint64                 size,
	const AxisMusicTagFile *file
){
	if (file->kind == AXIS_MUSIC_TAG_MP3)
		return mp3_begins(read_at, data, size, file->audio);
	if (file->kind == AXIS_MUSIC_TAG_FLAC)
		return flac_begins(read_at, data, size, file->audio);
	return FALSE;
}

gboolean
axis_music_tag_audio_begins(
	AxisMusicTagReadAt      read_at,
	gpointer                read_data,
	guint64                 size,
	const AxisMusicTagFile *file
){
	return audio_begins(read_at, read_data, size, file);
}

/* ── The audio alone ────────────────────────────────────────────── */

/* Each of the next three: in *@length how long the tag of its kind is that ends
 * at @end, 0 when there is none.  %FALSE when the file cannot be read. */
static gboolean
id3v1_before(
	AxisMusicTagReadAt  read_at,
	gpointer            read_data,
	guint64             from,
	guint64             end,
	guint64            *length
){
	guint8 mark[3];

	if (end < from + 128)
		return TRUE;
	if (!read_at(read_data, end - 128, mark, sizeof(mark)))
		return FALSE;
	*length = memcmp(mark, "TAG", 3) == 0 ? 128 : 0;
	return TRUE;
}

static gboolean
apev2_before(
	AxisMusicTagReadAt  read_at,
	gpointer            read_data,
	guint64             from,
	guint64             end,
	guint64            *length
){
	guint8 foot[32];
	guint64 size;

	if (end < from + sizeof(foot))
		return TRUE;
	if (!read_at(read_data, end - sizeof(foot), foot, sizeof(foot)))
		return FALSE;
	if (memcmp(foot, "APETAGEX", 8) != 0)
		return TRUE;
	/* (Its size is that of its items and of these 32 bytes; a flag says that
	 * there are 32 more before them.  One that the file has no room for is no
	 * tag.) */
	size = (guint64)foot[12] | (guint64)foot[13] << 8 | (guint64)foot[14] << 16 | (guint64)foot[15] << 24;
	if ((foot[23] & 0x80) != 0)
		size += sizeof(foot);
	if (size >= sizeof(foot) && size <= end - from)
		*length = size;
	return TRUE;
}

/* Lyrics3v2: "LYRICSBEGIN", its fields, the size of both in six digits, and
 * "LYRICS200".  (The first version of Lyrics3 has no size, and is not
 * looked for.) */
static gboolean
lyrics3_before(
	AxisMusicTagReadAt  read_at,
	gpointer            read_data,
	guint64             from,
	guint64             end,
	guint64            *length
){
	guint8 foot[15];
	guint8 begin[11];
	guint64 size = 0;
	guint i;

	if (end < from + sizeof(begin) + sizeof(foot))
		return TRUE;
	if (!read_at(read_data, end - sizeof(foot), foot, sizeof(foot)))
		return FALSE;
	if (memcmp(foot + 6, "LYRICS200", 9) != 0)
		return TRUE;
	for (i = 0; i < 6; i++) {
		if (!g_ascii_isdigit(foot[i]))
			return TRUE;
		size = 10 * size + (guint64)(foot[i] - '0');
	}
	if (size < sizeof(begin) || size > end - from - sizeof(foot))
		return TRUE;
	if (!read_at(read_data, end - sizeof(foot) - size, begin, sizeof(begin)))
		return FALSE;
	if (memcmp(begin, "LYRICSBEGIN", sizeof(begin)) == 0)
		*length = size + sizeof(foot);
	return TRUE;
}

gboolean
axis_music_tag_audio_end(
	AxisMusicTagReadAt  read_at,
	gpointer            read_data,
	guint64             from,
	guint64             size,
	guint64            *end
){
	guint left = 7;	/* the kinds that were not met yet */

	*end = size;
	while (left != 0) {
		guint64 length = 0;
		guint kind;

		for (kind = 1; kind <= 4 && length == 0; kind <<= 1) {
			if ((left & kind) == 0)
				continue;
			if (!(kind == 1 ? id3v1_before : kind == 2 ? apev2_before : lyrics3_before)(read_at, read_data, from, *end, &length))
				return FALSE;
			if (length != 0)
				left &= ~kind;
		}
		if (length == 0)
			break;
		*end -= length;
	}
	return TRUE;
}

gchar *
axis_music_tag_audio_sum(
	AxisMusicTagReadAt  read_at,
	gpointer            read_data,
	guint64             from,
	guint64             size,
	GCancellable       *cancellable
){
	g_autoptr(GChecksum) sum = g_checksum_new(G_CHECKSUM_SHA256);
	g_autofree guint8 *buffer = g_malloc(AXIS_MUSIC_TAG_CHUNK);
	guint64 end = 0;
	guint64 pos = from;

	if (!axis_music_tag_audio_end(read_at, read_data, from, size, &end))
		return NULL;
	while (pos < end) {
		const gsize n = (gsize)MIN((guint64)AXIS_MUSIC_TAG_CHUNK, end - pos);

		if (g_cancellable_is_cancelled(cancellable) || !read_at(read_data, pos, buffer, n))
			return NULL;
		g_checksum_update(sum, buffer, (gssize)n);
		pos += n;
	}
	return g_strdup(g_checksum_get_string(sum));
}

/* ── The write ──────────────────────────────────────────────────── */

/* The file's bytes before its audio, never %NULL. */
static const guint8 *
region_bytes(const AxisMusicTagFile *file)
{
	return file->region != NULL ? file->region : (const guint8 *)"";
}

/* axis_music_tag_write(), with the reason's code. */
static gboolean
write_song(
	const AxisMusicTagOptions *options,
	const AxisMusicTagFields  *fields,
	gint                       source,
	gint                       out,
	struct stat               *proven,
	gchar                    **sha256,
	AxisMusicTagRefusal       *refusal,
	gchar                    **why
){
	g_autoptr(AxisMusicTagFile) before = NULL;
	g_autoptr(AxisMusicTagFile) again = NULL;
	g_autoptr(AxisMusicTagFile) after = NULL;
	g_autoptr(AxisMusicTagPlan) plan = NULL;
	g_autoptr(GArray) layout = g_array_new(FALSE, TRUE, sizeof(Placed));
	g_autoptr(GChecksum) sum = g_checksum_new(G_CHECKSUM_SHA256);
	g_autoptr(GChecksum) source_sum = options->source_sha256 != NULL ? g_checksum_new(G_CHECKSUM_SHA256) : NULL;
	g_autoptr(GChecksum) audio_sum = options->audio_sha256 != NULL ? g_checksum_new(G_CHECKSUM_SHA256) : NULL;
	g_autofree guint8 *region = NULL;
	g_autofree gchar *problem = NULL;
	AxisMusicTagRefusal cause = AXIS_MUSIC_TAG_REFUSAL_NONE;
	NotedFd noted = { source, FALSE };
	struct stat src_st;
	struct stat st;
	gsize length = 0;
	guint64 predicted;
	guint64 audio_end = 0;

	progress(options, "read");
	if (stopped(options, refusal, why))
		return FALSE;
	if (fstat(source, &src_st) != 0 || !S_ISREG(src_st.st_mode)) {
		*refusal = AXIS_MUSIC_TAG_REFUSAL_READ_FAILED;
		*why = g_strdup("the download's file could not be read");
		return FALSE;
	}
	before = axis_music_tag_file_read_full(read_fd, &source, (guint64)src_st.st_size, refusal, why);
	if (before == NULL)
		return FALSE;
	/* The plan's file, by the bytes that the write goes by. */
	if (options->region_sha256 != NULL) {
		g_autofree gchar *read = g_compute_checksum_for_data(G_CHECKSUM_SHA256, region_bytes(before),
			(gsize)before->audio);

		if (strcmp(read, options->region_sha256) != 0) {
			*refusal = AXIS_MUSIC_TAG_REFUSAL_REGION_CHANGED;
			*why = g_strdup("its tags are not those that Axis compared");
			return FALSE;
		}
	}
	if (options->expected != AXIS_MUSIC_TAG_NONE && before->kind != options->expected) {
		*refusal = AXIS_MUSIC_TAG_REFUSAL_OTHER;
		*why = g_strdup(options->expected == AXIS_MUSIC_TAG_MP3 ? "its bytes are not those of an MP3 file" :
			"its bytes are not those of a FLAC file");
		return FALSE;
	}
	/* Where its audio begins, found again a second way from its file, before
	 * anything is written: the copy starts there, and the proof compares from
	 * there. */
	if (!audio_begins(read_noted, &noted, before->size, before)) {
		*refusal = noted.failed ? AXIS_MUSIC_TAG_REFUSAL_READ_FAILED : AXIS_MUSIC_TAG_REFUSAL_PROOF_AUDIO_START;
		*why = g_strdup("its audio does not begin, by a second reading, where its tags were found to end");
		return FALSE;
	}
	plan = options->old != NULL ? axis_music_tag_plan_old(before, options->old, why) :
		axis_music_tag_plan_for_file(before, fields, &options->keep);
	if (plan == NULL) {
		*refusal = AXIS_MUSIC_TAG_REFUSAL_OTHER;
		return FALSE;
	}
	if (options->tamper == AXIS_MUSIC_TAG_TAMPER_KEPT_SOURCE)
		tamper_source(before, plan);
	region = region_new(before, plan, layout, &length, refusal, why);
	if (region == NULL)
		return FALSE;
	if (options->tamper != AXIS_MUSIC_TAG_TAMPER_NONE)
		tamper_region(options->tamper, region, layout);

	progress(options, "write");
	if (stopped(options, refusal, why))
		return FALSE;
	if (!write_all(out, region, length, 0)) {
		*refusal = AXIS_MUSIC_TAG_REFUSAL_WRITE_FAILED;
		*why = g_strdup_printf("the written file could not be written (%s)", g_strerror(errno));
		return FALSE;
	}
	if (!copy_audio(options, source, before->audio, before->size, out, length, refusal, why))
		return FALSE;

	progress(options, "proof");
	if (stopped(options, refusal, why))
		return FALSE;
	/* The size predicted. */
	predicted = (guint64)length + (before->size - before->audio);
	if (fstat(out, &st) != 0 || !S_ISREG(st.st_mode)) {
		*refusal = AXIS_MUSIC_TAG_REFUSAL_WRITTEN_UNREADABLE;
		*why = g_strdup("the written file could not be read back");
		return FALSE;
	}
	if ((guint64)st.st_size != predicted) {
		*refusal = AXIS_MUSIC_TAG_REFUSAL_PROOF_SIZE;
		*why = g_strdup_printf("the written file is of %" G_GUINT64_FORMAT " bytes, not the %" G_GUINT64_FORMAT
			" predicted", (guint64)st.st_size, predicted);
		return FALSE;
	}
	/* The download's tag region read anew from its file (not the buffer the
	 * region was copied from), ending where it did, where its audio was found
	 * to begin a second way. */
	again = axis_music_tag_file_read_full(read_fd, &source, before->size, &cause, &problem);
	if (again == NULL) {
		*refusal = cause == AXIS_MUSIC_TAG_REFUSAL_READ_FAILED ? cause : AXIS_MUSIC_TAG_REFUSAL_PROOF_SOURCE_REGION;
		*why = g_strdup_printf("the download's file does not read the same a second time (%s)", problem);
		return FALSE;
	}
	if (again->kind != before->kind || again->version != before->version || again->audio != before->audio) {
		*refusal = AXIS_MUSIC_TAG_REFUSAL_PROOF_SOURCE_REGION;
		*why = g_strdup("the download's file does not read the same a second time");
		return FALSE;
	}
	/* The written file's tag region read anew from the disk, by the same
	 * reader. */
	after = axis_music_tag_file_read_full(read_fd, &out, (guint64)st.st_size, &cause, &problem);
	if (after == NULL) {
		*refusal = cause == AXIS_MUSIC_TAG_REFUSAL_READ_FAILED ? AXIS_MUSIC_TAG_REFUSAL_WRITTEN_UNREADABLE :
			AXIS_MUSIC_TAG_REFUSAL_PROOF_ITEMS;
		*why = g_strdup_printf("the written file does not read back (%s)", problem);
		return FALSE;
	}
	if (after->audio != (guint64)length || memcmp(after->region, region, length) != 0) {
		*refusal = AXIS_MUSIC_TAG_REFUSAL_PROOF_ITEMS;
		*why = g_strdup("the written file's tags do not read back as Axis wrote them");
		return FALSE;
	}
	*why = prove(again, after, plan, &cause);
	if (*why != NULL) {
		/* When the file's region, read anew, is not the bytes that were
		 * copied, that is what the step found, whatever it found first. */
		*refusal = memcmp(again->region, before->region, (gsize)before->audio) != 0 ?
			AXIS_MUSIC_TAG_REFUSAL_PROOF_SOURCE_REGION : cause;
		return FALSE;
	}
	/* The source's own checksum: of its region as it was copied and, a second
	 * time, read (prove() looks at what is kept only), then of its audio as it
	 * is compared below. */
	if (source_sum != NULL) {
		if (memcmp(region_bytes(again), region_bytes(before), (gsize)before->audio) != 0) {
			*refusal = AXIS_MUSIC_TAG_REFUSAL_PROOF_SOURCE_REGION;
			*why = g_strdup("the file's tags do not read the same a second time");
			return FALSE;
		}
		g_checksum_update(source_sum, region_bytes(again), (gssize)again->audio);
	}
	/* What is proven is hashed in the file's order: the region as it was read
	 * back, then the audio as it was compared, for the volume layer to
	 * compare with what it reads back from the disk. */
	g_checksum_update(sum, after->region, (gssize)length);
	if (audio_sum != NULL && !axis_music_tag_audio_end(read_fd, &source, again->audio, again->size, &audio_end)) {
		*refusal = AXIS_MUSIC_TAG_REFUSAL_READ_FAILED;
		*why = g_strdup("the end of the file could not be read");
		return FALSE;
	}
	/* Its audio, byte for byte. */
	if (!same_audio(options, source, again->audio, again->size, out, after->audio, sum, source_sum, audio_sum, audio_end,
	    refusal, why) ||
	    stopped(options, refusal, why))
		return FALSE;
	if (source_sum != NULL && (fstat(source, &src_st) != 0 || (guint64)src_st.st_size != again->size)) {
		*refusal = AXIS_MUSIC_TAG_REFUSAL_READ_FAILED;
		*why = g_strdup("the file changed while it was read");
		return FALSE;
	}
	/* (Tests only: a byte changed after the proof, whose fstat() below then
	 * shows nothing, as a fault of the memory or the disk would not.) */
	if (options->tamper == AXIS_MUSIC_TAG_TAMPER_AFTER_PROOF && st.st_size > (off_t)length) {
		guint8 b = 0;

		if (pread(out, &b, 1, st.st_size - 1) == 1) {
			b ^= 0x01;
			if (pwrite(out, &b, 1, st.st_size - 1) != 1) {
				*refusal = AXIS_MUSIC_TAG_REFUSAL_OTHER;
				*why = g_strdup("the tests' hook could not change the written file");
				return FALSE;
			}
		}
	}
	if (fstat(out, proven) != 0 || proven->st_size != st.st_size) {
		memset(proven, 0, sizeof(*proven));
		*refusal = AXIS_MUSIC_TAG_REFUSAL_PROOF_SIZE;
		*why = g_strdup("the written file changed while it was proven");
		return FALSE;
	}
	*sha256 = g_strdup(g_checksum_get_string(sum));
	if (source_sum != NULL)
		*options->source_sha256 = g_strdup(g_checksum_get_string(source_sum));
	if (audio_sum != NULL)
		*options->audio_sha256 = g_strdup(g_checksum_get_string(audio_sum));
	progress(options, "proven");
	return TRUE;
}

gboolean
axis_music_tag_write(
	const AxisMusicTagOptions *options,
	const AxisMusicTagFields  *fields,
	gint                       source,
	gint                       out,
	struct stat               *proven,
	gchar                    **sha256,
	gchar                    **why
){
	static const AxisMusicTagOptions none;
	AxisMusicTagRefusal refusal = AXIS_MUSIC_TAG_REFUSAL_NONE;
	gboolean ok;

	if (options == NULL)
		options = &none;
	*why = NULL;
	*sha256 = NULL;
	if (options->source_sha256 != NULL)
		*options->source_sha256 = NULL;
	if (options->audio_sha256 != NULL)
		*options->audio_sha256 = NULL;
	memset(proven, 0, sizeof(*proven));
	ok = write_song(options, fields, source, out, proven, sha256, &refusal, why);
	if (options->refusal != NULL)
		*options->refusal = refusal;
	return ok;
}
