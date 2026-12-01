/*
 * axis-disc-ifo.c - the information files of a DVD-Video disc folder,
 * read strictly from bytes
 * SPDX-License-Identifier: AGPL-3.0-or-later
 *
 * Offsets, as libdvdread's ifo_types.h lays the files out:
 *
 *   VIDEO_TS.IFO   0x000 "DVDVIDEO-VMG"   0x03E title sets (16)
 *                  0x0C4 TT_SRPT (sector): titles (16), last byte (32),
 *                        then 12 bytes each: playback type, angles,
 *                        chapters (16), parental (16), title set, its
 *                        number there, the set's sector (32)
 *   VTS_nn_0.IFO   0x000 "DVDVIDEO-VTS"
 *                  0x0C8 VTS_PTT_SRPT (sector): titles (16), last byte
 *                        (32), an offset (32) per title; between one
 *                        offset and the next, 4 bytes per part: chain (16)
 *                        and program (16)
 *                  0x0CC VTS_PGCIT (sector): chains (16), last byte (32),
 *                        8 bytes each: category (32: bit 31 entry, bits
 *                        24 to 30 the title), offset of the chain (32)
 *                  0x200 video attributes (16)   0x203 audio streams
 *                  0x204 8 audio attributes of 8 bytes
 *                  0x255 subpicture streams      0x256 32 attributes of 6
 *   a chain        0x002 programs (8) and cells (8)   0x004 playing time
 *                  0x00C audio control (8 x 16)   0x01C subpicture control
 *                        (32 x 32)   0x0A4 palette (16 x 32)
 *                  0x0E6 program map offset (16): an entry cell per program
 *                  0x0E8 cell playback offset (16): 24 bytes per cell:
 *                        flags, mode, still, command, playing time (4),
 *                        first sector, first ILVU end, last VOBU start,
 *                        last sector (32 each)
 *                  0x0EA cell position offset (16): 4 bytes per cell: VOB
 *                        id (16), 0, cell id
 *
 * All numbers are big-endian.  Offsets inside a table are from the table's
 * start, and a chain's from the chain's.
 */

#include "disc/axis-disc-ifo.h"

#include <string.h>

/* ── Reading bytes ──────────────────────────────────────────────── */

typedef struct
{
	const guint8 *data;
	gsize         length;
} Bytes;

/* Whether @count bytes at @offset are inside. */
static gboolean
inside(
	const Bytes *b,
	guint64      offset,
	guint64      count
){
	return offset <= b->length && count <= b->length - offset;
}

static guint
u8_at(
	const Bytes *b,
	guint64      offset
){
	return inside(b, offset, 1) ? b->data[offset] : 0;
}

static guint
u16_at(
	const Bytes *b,
	guint64      offset
){
	if (!inside(b, offset, 2))
		return 0;
	return ((guint)b->data[offset] << 8) | b->data[offset + 1];
}

static guint32
u32_at(
	const Bytes *b,
	guint64      offset
){
	if (!inside(b, offset, 4))
		return 0;
	return ((guint32)b->data[offset] << 24) | ((guint32)b->data[offset + 1] << 16) |
		((guint32)b->data[offset + 2] << 8) | b->data[offset + 3];
}

/* The end of a table at @start whose last byte (relative) is stored at
 * @start + @at: never past the bytes given.  A table that says 0 (some
 * releases leave the field empty, and libdvdread reads them all the same)
 * ends where @fallback says, from its start; *@open_end says so. */
static guint64
table_end(
	const Bytes *b,
	guint64      start,
	guint64      at,
	guint64      fallback,
	gboolean    *open_end
){
	guint64 last = u32_at(b, start + at);
	guint64 end = last == 0 ? start + fallback : start + last + 1;

	if (open_end != NULL)
		*open_end = last == 0;
	return MIN(end, (guint64)b->length);
}

static gint
bcd(guint value)
{
	guint high = value >> 4;
	guint low = value & 0x0F;

	if (high > 9 || low > 9)
		return -1;
	return (gint)(high * 10 + low);
}

gint64
axis_disc_time_ms(const guint8 bytes[4])
{
	gint hours = bcd(bytes[0]);
	gint minutes = bcd(bytes[1]);
	gint seconds = bcd(bytes[2]);
	gint frames = bcd(bytes[3] & 0x3F);
	guint rate = bytes[3] >> 6;
	gint64 ms;

	if (hours < 0 || minutes < 0 || seconds < 0 || frames < 0 || minutes > 59 || seconds > 59)
		return -1;
	ms = (((gint64)hours * 60 + minutes) * 60 + seconds) * 1000;
	/* 1: 25 frames a second; 3: 30 (29.97); 0 is written with no frames. */
	if (rate == 1)
		ms += (gint64)frames * 1000 / 25;
	else if (rate == 3)
		ms += (gint64)frames * 1001 / 30;
	else if (frames != 0)
		return -1;
	return ms;
}

static gint64
time_at(
	const Bytes *b,
	guint64      offset
){
	guint8 bytes[4];

	if (!inside(b, offset, 4))
		return -1;
	memcpy(bytes, b->data + offset, 4);
	return axis_disc_time_ms(bytes);
}

/* A language code the attributes carry: two lower-case letters, or "". */
static void
language_at(
	const Bytes *b,
	guint64      offset,
	gchar        out[3]
){
	guint first = u8_at(b, offset);
	guint second = u8_at(b, offset + 1);

	out[0] = '\0';
	if (first >= 'A' && first <= 'Z')
		first += 'a' - 'A';
	if (second >= 'A' && second <= 'Z')
		second += 'a' - 'A';
	if (first < 'a' || first > 'z' || second < 'a' || second > 'z')
		return;
	out[0] = (gchar)first;
	out[1] = (gchar)second;
	out[2] = '\0';
}

/* ── VIDEO_TS.IFO ───────────────────────────────────────────────── */

gboolean
axis_disc_vmg_parse(
	const guint8  *data,
	gsize          length,
	AxisDiscVmg   *vmg,
	gchar        **problem
){
	Bytes b;
	guint64 start;
	guint64 end;
	guint count;
	guint i;

	memset(vmg, 0, sizeof(*vmg));
	*problem = NULL;
	b.data = data;
	b.length = MIN(length, (gsize)AXIS_DISC_IFO_MAX_BYTES);
	if (data == NULL || b.length < 0x100 || memcmp(data, "DVDVIDEO-VMG", 12) != 0) {
		*problem = g_strdup("It is not a DVD's video manager (VIDEO_TS.IFO).");
		return FALSE;
	}
	vmg->title_sets = MIN(u16_at(&b, 0x3E), (guint)AXIS_DISC_MAX_TITLE_SETS);
	start = (guint64)u32_at(&b, 0xC4) * AXIS_DISC_SECTOR;
	if (start == 0 || !inside(&b, start, 8)) {
		*problem = g_strdup("The disc's list of titles is not in its video manager.");
		return FALSE;
	}
	/* (libdvdread: "E-One releases don't fill this field"; the end then is
	 * the entries'.) */
	count = u16_at(&b, start);
	end = table_end(&b, start, 4, 8 + (guint64)count * 12, NULL);
	for (i = 0; i < count && vmg->n_titles < AXIS_DISC_MAX_TITLES; i++) {
		guint64 at = start + 8 + (guint64)i * 12;
		AxisDiscVmgTitle *t;

		if (at + 12 > end)
			break;
		t = &vmg->titles[vmg->n_titles];
		t->several_pgcs = (u8_at(&b, at) & 0x40) != 0;
		t->angles = u8_at(&b, at + 1);
		t->chapters = u16_at(&b, at + 2);
		t->title_set = u8_at(&b, at + 6);
		t->vts_title = u8_at(&b, at + 7);
		vmg->n_titles++;
	}
	if (vmg->n_titles == 0) {
		*problem = g_strdup("The disc's video manager lists no title.");
		return FALSE;
	}
	return TRUE;
}

/* ── VTS_nn_0.IFO ───────────────────────────────────────────────── */

static void
pgc_free(gpointer data)
{
	AxisDiscPgc *pgc = data;

	if (pgc == NULL)
		return;
	if (pgc->cells != NULL)
		g_array_unref(pgc->cells);
	if (pgc->programs != NULL)
		g_array_unref(pgc->programs);
	g_free(pgc);
}

void
axis_disc_vts_free(AxisDiscVts *vts)
{
	if (vts == NULL)
		return;
	g_clear_pointer(&vts->pgcs, g_ptr_array_unref);
	g_clear_pointer(&vts->ptts, g_ptr_array_unref);
	g_free(vts);
}

/* One chain at @at, inside the table that ends at @end; %NULL when it does
 * not fit. */
static AxisDiscPgc *
pgc_read(
	const Bytes *b,
	guint64      at,
	guint64      end
){
	AxisDiscPgc *pgc;
	guint programs;
	guint cells;
	guint64 map;
	guint64 playback;
	guint64 position;
	guint i;

	if (at + 0xEC > end)
		return NULL;
	programs = u8_at(b, at + 2);
	cells = u8_at(b, at + 3);
	if (programs > cells)
		return NULL;
	pgc = g_new0(AxisDiscPgc, 1);
	pgc->cells = g_array_new(FALSE, TRUE, sizeof(AxisDiscCell));
	pgc->programs = g_array_new(FALSE, TRUE, sizeof(guint8));
	pgc->duration_ms = time_at(b, at + 4);
	for (i = 0; i < AXIS_DISC_MAX_AUDIO; i++)
		pgc->audio_control[i] = (guint16)u16_at(b, at + 0x0C + (guint64)i * 2);
	for (i = 0; i < AXIS_DISC_MAX_SUBPICTURES; i++)
		pgc->subp_control[i] = u32_at(b, at + 0x1C + (guint64)i * 4);
	for (i = 0; i < 16; i++)
		pgc->palette[i] = u32_at(b, at + 0xA4 + (guint64)i * 4);
	if (cells == 0)
		return pgc;
	map = u16_at(b, at + 0xE6);
	playback = u16_at(b, at + 0xE8);
	position = u16_at(b, at + 0xEA);
	if (map == 0 || playback == 0 || position == 0 || at + map + programs > end ||
	    at + playback + (guint64)cells * 24 > end || at + position + (guint64)cells * 4 > end) {
		pgc_free(pgc);
		return NULL;
	}
	for (i = 0; i < programs; i++) {
		guint8 entry = (guint8)u8_at(b, at + map + i);

		/* An entry cell outside the chain, or going back: not a chain
		 * that can be played in order. */
		if (entry == 0 || entry > cells ||
		    (i > 0 && entry <= g_array_index(pgc->programs, guint8, i - 1))) {
			pgc_free(pgc);
			return NULL;
		}
		g_array_append_val(pgc->programs, entry);
	}
	for (i = 0; i < cells; i++) {
		guint64 c = at + playback + (guint64)i * 24;
		guint64 p = at + position + (guint64)i * 4;
		AxisDiscCell cell;

		memset(&cell, 0, sizeof(cell));
		cell.flags = u8_at(b, c);
		cell.duration_ms = time_at(b, c + 4);
		cell.first_sector = u32_at(b, c + 8);
		cell.last_sector = u32_at(b, c + 20);
		cell.vob_id = u16_at(b, p);
		cell.cell_id = u8_at(b, p + 3);
		if (cell.last_sector < cell.first_sector || cell.duration_ms < 0) {
			pgc_free(pgc);
			return NULL;
		}
		g_array_append_val(pgc->cells, cell);
	}
	return pgc;
}

static void
ptts_free(gpointer data)
{
	if (data != NULL)
		g_array_unref(data);
}

AxisDiscVts *
axis_disc_vts_parse(
	const guint8  *data,
	gsize          length,
	gchar        **problem
){
	g_autoptr(AxisDiscVts) vts = NULL;
	Bytes b;
	guint video;
	guint64 start;
	guint64 end;
	guint count;
	guint i;

	*problem = NULL;
	b.data = data;
	b.length = MIN(length, (gsize)AXIS_DISC_IFO_MAX_BYTES);
	if (data == NULL || b.length < 0x318 || memcmp(data, "DVDVIDEO-VTS", 12) != 0) {
		*problem = g_strdup("It is not a DVD's title set (VTS_nn_0.IFO).");
		return NULL;
	}
	vts = g_new0(AxisDiscVts, 1);
	vts->pgcs = g_ptr_array_new_with_free_func(pgc_free);
	vts->ptts = g_ptr_array_new_with_free_func(ptts_free);

	/* The picture: MPEG-1 or -2, 525 or 625 lines, 4:3 or 16:9, the display
	 * formats, the size (libdvdread's read_video_attr(): mpeg_version 2 bits,
	 * video_format 2, display_aspect_ratio 2, permitted_df 2, line21_cc_1,
	 * line21_cc_2, unknown1, bit_rate, picture_size 2, letterboxed,
	 * film_mode). */
	video = u16_at(&b, 0x200);
	vts->mpeg = ((video >> 14) & 3) == 0 ? 1 : 2;
	vts->pal = ((video >> 12) & 3) == 1;
	vts->aspect = (video >> 10) & 3;
	vts->wide = vts->aspect == 3;
	vts->permitted_df = (video >> 8) & 3;
	vts->height = vts->pal ? 576 : 480;
	switch ((video >> 2) & 3) {
	case 0:
		vts->width = 720;
		break;
	case 1:
		vts->width = 704;
		break;
	case 2:
		vts->width = 352;
		break;
	default:
		vts->width = 352;
		vts->height /= 2;
		break;
	}

	/* The streams. */
	vts->n_audio = MIN(u8_at(&b, 0x203), (guint)AXIS_DISC_MAX_AUDIO);
	for (i = 0; i < vts->n_audio; i++) {
		guint64 at = 0x204 + (guint64)i * 8;
		AxisDiscAudioAttr *a = &vts->audio[i];
		guint first = u8_at(&b, at);

		a->coding = first >> 5;
		a->channels = (u8_at(&b, at + 1) & 7) + 1;
		if (((first >> 2) & 3) == 1)
			language_at(&b, at + 2, a->language);
		a->purpose = u8_at(&b, at + 5);
	}
	vts->n_subp = MIN(u8_at(&b, 0x255), (guint)AXIS_DISC_MAX_SUBPICTURES);
	for (i = 0; i < vts->n_subp; i++) {
		guint64 at = 0x256 + (guint64)i * 6;
		AxisDiscSubpAttr *s = &vts->subp[i];

		if ((u8_at(&b, at) & 3) == 1)
			language_at(&b, at + 2, s->language);
		s->purpose = u8_at(&b, at + 5);
	}

	/* The parts of titles. */
	start = (guint64)u32_at(&b, 0xC8) * AXIS_DISC_SECTOR;
	if (start != 0 && inside(&b, start, 8)) {
		guint64 offsets[AXIS_DISC_MAX_TITLES + 1];
		guint n = 0;

		/* An empty last byte: read to the end of what was given (each title's
		 * parts are bounded below, and the last one's by the disc's list of
		 * titles, axis_disc_build()). */
		end = table_end(&b, start, 4, (guint64)b.length, &vts->ptt_open_end);
		count = MIN(u16_at(&b, start), (guint)AXIS_DISC_MAX_TITLES);
		for (i = 0; i < count; i++) {
			guint64 at = start + 8 + (guint64)i * 4;

			if (at + 4 > end)
				break;
			offsets[n++] = start + u32_at(&b, at);
		}
		for (i = 0; i < n; i++) {
			guint64 from = offsets[i];
			guint64 to = i + 1 < n ? offsets[i + 1] : end;
			GArray *parts = g_array_new(FALSE, TRUE, sizeof(AxisDiscPtt));
			guint64 at;

			/* Out of order or outside: a title with no parts. */
			for (at = from; from >= start + 8 && to <= end && at + 4 <= to && parts->len < AXIS_DISC_MAX_CHAPTERS;
			     at += 4) {
				AxisDiscPtt ptt;

				ptt.pgc = u16_at(&b, at);
				ptt.program = u16_at(&b, at + 2);
				g_array_append_val(parts, ptt);
			}
			g_ptr_array_add(vts->ptts, parts);
		}
	}

	/* The program chains. */
	start = (guint64)u32_at(&b, 0xCC) * AXIS_DISC_SECTOR;
	if (start != 0 && inside(&b, start, 8)) {
		end = table_end(&b, start, 4, 0, NULL);
		count = MIN(u16_at(&b, start), (guint)AXIS_DISC_MAX_PGCS);
		for (i = 0; i < count; i++) {
			guint64 at = start + 8 + (guint64)i * 8;
			guint32 category;
			AxisDiscPgc *pgc;

			if (at + 8 > end)
				break;
			category = u32_at(&b, at);
			pgc = pgc_read(&b, start + u32_at(&b, at + 4), end);
			if (pgc != NULL) {
				pgc->entry = (category & 0x80000000u) != 0;
				pgc->title = (category >> 24) & 0x7F;
			}
			g_ptr_array_add(vts->pgcs, pgc);
		}
	}
	if (vts->ptts->len == 0 || vts->pgcs->len == 0) {
		*problem = g_strdup("The title set lists no title or no program chain that can be read.");
		return NULL;
	}
	return g_steal_pointer(&vts);
}
