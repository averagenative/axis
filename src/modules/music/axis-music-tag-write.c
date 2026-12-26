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
 */

#include "modules/music/axis-music-tag.h"

#include <errno.h>
#include <string.h>
#include <unistd.h>

/* ── Encoding ───────────────────────────────────────────────────── */

static gboolean
ascii(const gchar *text)
{
	const guchar *p;

	for (p = (const guchar *)text; *p != '\0'; p++) {
		if (*p >= 0x80)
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

/* @text (UTF-8) in ID3v2 encoding @enc: 0 its ASCII bytes, 1 UTF-16LE
 * after its byte order mark, 3 its UTF-8 bytes. */
static void
put_text(
	GByteArray  *out,
	guint8       enc,
	const gchar *text
){
	const gchar *p;

	if (enc != 1) {
		g_byte_array_append(out, (const guint8 *)text, (guint)strlen(text));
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

	g_byte_array_append(out, (const guint8 *)value->id, 4);
	g_byte_array_append(out, (const guint8 *)"\0\0\0\0\0\0", 6);
	if (strcmp(value->id, "UFID") == 0) {
		g_byte_array_append(out, (const guint8 *)value->desc, (guint)strlen(value->desc));
		g_byte_array_append(out, (const guint8 *)"", 1);
		g_byte_array_append(out, (const guint8 *)value->value, (guint)strlen(value->value));
	} else {
		gboolean plain = ascii(value->value) && (value->desc == NULL || ascii(value->desc));

		enc = plain ? 0 : (version == 4 ? 3 : 1);
		g_byte_array_append(out, &enc, 1);
		if (value->desc != NULL) {
			put_text(out, enc, value->desc);
			g_byte_array_append(out, (const guint8 *)"\0\0", enc == 1 ? 2 : 1);
		}
		put_text(out, enc, value->value);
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
		*why = g_strdup_printf("its tag would have more than %d frames, more than Axis reads", AXIS_MUSIC_TAG_ITEMS);
		return NULL;
	}
	g_byte_array_set_size(out, out->len + AXIS_MUSIC_TAG_PADDING);
	memset(out->data + out->len - AXIS_MUSIC_TAG_PADDING, 0, AXIS_MUSIC_TAG_PADDING);
	if (out->len > AXIS_MUSIC_TAG_REGION_CAP) {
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
		g_autofree gchar *text = g_strconcat(v->id, "=", v->value, NULL);
		guint at = out->len;

		put_le32(out, (guint32)strlen(text));
		g_byte_array_append(out, (const guint8 *)text, (guint)strlen(text));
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
		*why = g_strdup_printf("its metadata would have more than %d blocks and comments, more than Axis reads",
			AXIS_MUSIC_TAG_ITEMS);
		return NULL;
	}
	body = (guint64)out->len - start - 4;
	if (body > AXIS_MUSIC_TAG_FLAC_BLOCK_MAX) {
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
	gchar                  **why
){
	*length = 0;
	*why = NULL;
	if (file->kind != plan->kind) {
		*why = g_strdup("the plan is not of the file's kind");
		return NULL;
	}
	if (file->kind == AXIS_MUSIC_TAG_MP3) {
		if (file->version != 0 && file->version != plan->version) {
			*why = g_strdup("the plan is not of the tag's version");
			return NULL;
		}
		return mp3_region(file, plan, layout, length, why);
	}
	if (file->kind == AXIS_MUSIC_TAG_FLAC)
		return flac_region(file, plan, layout, length, why);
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
	return region_new(file, plan, NULL, length, why);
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

/* The value of the owned frame @item of @after, decoded, against @value. */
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

	if (strcmp(item->id, value->id) != 0 || after->region[item->offset + 8] != 0 ||
	    after->region[item->offset + 9] != 0)
		return FALSE;
	if (strcmp(item->id, "UFID") == 0) {
		if (!axis_music_tag_id3_ufid(body, length, &desc, &text))
			return FALSE;
	} else if (strcmp(item->id, "TXXX") == 0) {
		if (!axis_music_tag_id3_user_text(body, length, &desc, &text))
			return FALSE;
	} else {
		text = axis_music_tag_id3_text(body, length);
		if (text == NULL)
			return FALSE;
	}
	return g_strcmp0(desc, value->desc) == 0 && strcmp(text, value->value) == 0;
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

	if (length < name + 1 || memcmp(text, value->id, name) != 0 || text[name] != '=')
		return FALSE;
	rest = length - name - 1;
	if (memchr(text + name + 1, 0, rest) != NULL || !g_utf8_validate_len(text + name + 1, rest, NULL))
		return FALSE;
	return rest == strlen(value->value) && memcmp(text + name + 1, value->value, rest) == 0;
}

static gchar *
prove_mp3(
	const AxisMusicTagFile *before,
	const AxisMusicTagFile *after,
	const AxisMusicTagPlan *plan
){
	g_autoptr(GPtrArray) owned = NULL;
	guint i;

	if (after->version != plan->version)
		return g_strdup_printf("the written tag is not of ID3v2.%u", plan->version);
	if (!same_kept(before, before->frames, after, after->frames, plan, frame_owned))
		return g_strdup("the written tag's frames that Axis does not own are not the download's");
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
	const AxisMusicTagPlan *plan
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
	owned = pick(after->comments, plan, comment_owned, TRUE);
	if (owned->len != plan->values->len)
		return g_strdup("the written file does not hold Axis's values once each");
	for (i = 0; i < owned->len; i++) {
		if (!comment_is(after, g_ptr_array_index(owned, i), g_ptr_array_index(plan->values, i)))
			return g_strdup("a value of the written file does not read back as written");
	}
	return NULL;
}

gchar *
axis_music_tag_prove(
	const AxisMusicTagFile *before,
	const AxisMusicTagFile *after,
	const AxisMusicTagPlan *plan
){
	if (after->kind != before->kind || after->kind != plan->kind)
		return g_strdup("the written file is not of the download's kind");
	if (after->kind == AXIS_MUSIC_TAG_MP3)
		return prove_mp3(before, after, plan);
	if (after->kind == AXIS_MUSIC_TAG_FLAC)
		return prove_flac(before, after, plan);
	return g_strdup(AXIS_MUSIC_TAG_NOT_WRITTEN);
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
		if (n <= 0)
			return FALSE;
		done += (gsize)n;
	}
	return TRUE;
}

static gboolean
stopped(
	const AxisMusicTagOptions  *options,
	gchar                     **why
){
	if (options->cancellable != NULL && g_cancellable_is_cancelled(options->cancellable)) {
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

/* The download's bytes from @from to @size into @out from @at, in pieces. */
static gboolean
copy_audio(
	const AxisMusicTagOptions  *options,
	gint                        source,
	guint64                     from,
	guint64                     size,
	gint                        out,
	guint64                     at,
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

		if (stopped(options, why))
			return FALSE;
		if (!read_fd(&source, pos, buffer, n)) {
			*why = g_strdup("the download's file could not be read");
			return FALSE;
		}
		if (options->tamper == AXIS_MUSIC_TAG_TAMPER_AUDIO_BYTE && !flipped) {
			buffer[n / 2] ^= 0x01;
			flipped = TRUE;
		}
		if (!write_all(out, buffer, n, at + (pos - from))) {
			*why = g_strdup_printf("the written file could not be written (%s)", g_strerror(errno));
			return FALSE;
		}
		pos += n;
		progress(options, "copied");
	}
	return TRUE;
}

/* The proof's first step: the audio of both, from their files. */
static gboolean
same_audio(
	const AxisMusicTagOptions  *options,
	gint                        source,
	guint64                     from,
	guint64                     size,
	gint                        out,
	guint64                     at,
	gchar                     **why
){
	g_autofree guint8 *a = g_malloc(AXIS_MUSIC_TAG_CHUNK);
	g_autofree guint8 *b = g_malloc(AXIS_MUSIC_TAG_CHUNK);
	guint64 pos = 0;

	while (from + pos < size) {
		gsize n = (gsize)MIN((guint64)AXIS_MUSIC_TAG_CHUNK, size - from - pos);

		if (stopped(options, why))
			return FALSE;
		if (!read_fd(&source, from + pos, a, n) || !read_fd(&out, at + pos, b, n)) {
			*why = g_strdup("the written file's audio could not be compared with the download's");
			return FALSE;
		}
		if (memcmp(a, b, n) != 0) {
			*why = g_strdup("the written file's audio is not the download's, byte for byte");
			return FALSE;
		}
		pos += n;
		progress(options, "compared");
	}
	return TRUE;
}

gboolean
axis_music_tag_write(
	const AxisMusicTagOptions *options,
	const AxisMusicTagFields  *fields,
	gint                       source,
	gint                       out,
	struct stat               *proven,
	gchar                    **why
){
	static const AxisMusicTagOptions none;
	g_autoptr(AxisMusicTagFile) before = NULL;
	g_autoptr(AxisMusicTagFile) after = NULL;
	g_autoptr(AxisMusicTagPlan) plan = NULL;
	g_autoptr(GArray) layout = g_array_new(FALSE, TRUE, sizeof(Placed));
	g_autofree guint8 *region = NULL;
	g_autofree gchar *problem = NULL;
	struct stat src_st;
	struct stat st;
	gsize length = 0;
	guint64 predicted;

	*why = NULL;
	memset(proven, 0, sizeof(*proven));
	if (options == NULL)
		options = &none;
	progress(options, "read");
	if (stopped(options, why))
		return FALSE;
	if (fstat(source, &src_st) != 0 || !S_ISREG(src_st.st_mode)) {
		*why = g_strdup("the download's file could not be read");
		return FALSE;
	}
	before = axis_music_tag_file_read(read_fd, &source, (guint64)src_st.st_size, why);
	if (before == NULL)
		return FALSE;
	if (options->expected != AXIS_MUSIC_TAG_NONE && before->kind != options->expected) {
		*why = g_strdup(options->expected == AXIS_MUSIC_TAG_MP3 ? "its bytes are not those of an MP3 file" :
			"its bytes are not those of a FLAC file");
		return FALSE;
	}
	plan = axis_music_tag_plan_new(before->kind, before->version, fields);
	region = region_new(before, plan, layout, &length, why);
	if (region == NULL)
		return FALSE;
	if (options->tamper != AXIS_MUSIC_TAG_TAMPER_NONE)
		tamper_region(options->tamper, region, layout);

	progress(options, "write");
	if (stopped(options, why))
		return FALSE;
	if (!write_all(out, region, length, 0)) {
		*why = g_strdup_printf("the written file could not be written (%s)", g_strerror(errno));
		return FALSE;
	}
	if (!copy_audio(options, source, before->audio, before->size, out, length, why))
		return FALSE;

	progress(options, "proof");
	if (stopped(options, why))
		return FALSE;
	/* The size predicted. */
	predicted = (guint64)length + (before->size - before->audio);
	if (fstat(out, &st) != 0 || !S_ISREG(st.st_mode)) {
		*why = g_strdup("the written file could not be read back");
		return FALSE;
	}
	if ((guint64)st.st_size != predicted) {
		*why = g_strdup_printf("the written file is of %" G_GUINT64_FORMAT " bytes, not the %" G_GUINT64_FORMAT
			" predicted", (guint64)st.st_size, predicted);
		return FALSE;
	}
	/* Its tag region read anew from the disk, by the same reader. */
	after = axis_music_tag_file_read(read_fd, &out, (guint64)st.st_size, &problem);
	if (after == NULL) {
		*why = g_strdup_printf("the written file does not read back (%s)", problem);
		return FALSE;
	}
	if (after->audio != (guint64)length) {
		*why = g_strdup("the written file's tags do not end where Axis wrote them");
		return FALSE;
	}
	*why = axis_music_tag_prove(before, after, plan);
	if (*why != NULL)
		return FALSE;
	/* Its audio, byte for byte. */
	if (!same_audio(options, source, before->audio, before->size, out, after->audio, why) || stopped(options, why))
		return FALSE;
	if (fstat(out, proven) != 0 || proven->st_size != st.st_size) {
		memset(proven, 0, sizeof(*proven));
		*why = g_strdup("the written file changed while it was proven");
		return FALSE;
	}
	progress(options, "proven");
	return TRUE;
}
