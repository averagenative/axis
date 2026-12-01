/*
 * axis-disc.c - disc folders and disc images: what they are, and a DVD's
 * titles
 * SPDX-License-Identifier: AGPL-3.0-or-later
 */

#ifndef _GNU_SOURCE
#define _GNU_SOURCE
#endif

#include "disc/axis-disc.h"

#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

/* How many packs of a title VOB the scrambling look reads, at each of
 * three places. */
#define SAMPLE_PACKS 64

const gchar *
axis_disc_kind_label(AxisDiscKind kind)
{
	switch (kind) {
	case AXIS_DISC_KIND_DVD:
		return "DVD disc folder";
	case AXIS_DISC_KIND_BLURAY:
		return "Blu-ray disc folder";
	case AXIS_DISC_KIND_IMAGE:
		return "disc image";
	default:
		return "not a disc";
	}
}

const gchar *
axis_disc_kind_refusal(AxisDiscKind kind)
{
	switch (kind) {
	case AXIS_DISC_KIND_BLURAY:
		return "A Blu-ray disc folder (BDMV): Axis recognises it, but cannot make one file of it yet. Make the file "
			"with a tool of your own (MakeMKV, for one), put it in the download's folder, and retry; or dismiss the "
			"import.";
	case AXIS_DISC_KIND_IMAGE:
		return "A disc image (.iso or .img): Axis does not open disc images. Extract the disc's folder from it (for a "
			"DVD, its VIDEO_TS folder) into the download's folder and retry, or make the film's file with a tool of "
			"your own; or dismiss the import.";
	default:
		return NULL;
	}
}

/* ── Names ──────────────────────────────────────────────────────── */

static gboolean
extension_is(
	const gchar *name,
	gsize        at,
	const gchar *extension
){
	return strlen(name) == at + 4 && name[at] == '.' && g_ascii_strncasecmp(name + at + 1, extension, 3) == 0;
}

AxisDiscFileName
axis_disc_file_name(
	const gchar *name,
	guint       *set,
	guint       *part
){
	guint s;
	guint p;

	if (set != NULL)
		*set = 0;
	if (part != NULL)
		*part = 0;
	if (name == NULL)
		return AXIS_DISC_FILE_NONE;
	if (g_ascii_strncasecmp(name, "VIDEO_TS", 8) == 0) {
		if (extension_is(name, 8, "IFO"))
			return AXIS_DISC_FILE_VMG_IFO;
		if (extension_is(name, 8, "BUP"))
			return AXIS_DISC_FILE_VMG_BUP;
		if (extension_is(name, 8, "VOB"))
			return AXIS_DISC_FILE_VMG_VOB;
		return AXIS_DISC_FILE_NONE;
	}
	/* VTS_nn_m.EXT */
	if (g_ascii_strncasecmp(name, "VTS_", 4) != 0 || strlen(name) != 12 || !g_ascii_isdigit(name[4]) ||
	    !g_ascii_isdigit(name[5]) || name[6] != '_' || !g_ascii_isdigit(name[7]))
		return AXIS_DISC_FILE_NONE;
	s = (guint)(name[4] - '0') * 10 + (guint)(name[5] - '0');
	p = (guint)(name[7] - '0');
	if (s == 0)
		return AXIS_DISC_FILE_NONE;
	if (set != NULL)
		*set = s;
	if (part != NULL)
		*part = p;
	if (p == 0 && extension_is(name, 8, "IFO"))
		return AXIS_DISC_FILE_VTS_IFO;
	if (p == 0 && extension_is(name, 8, "BUP"))
		return AXIS_DISC_FILE_VTS_BUP;
	if (p == 0 && extension_is(name, 8, "VOB"))
		return AXIS_DISC_FILE_VTS_MENU;
	if (p > 0 && extension_is(name, 8, "VOB"))
		return AXIS_DISC_FILE_VTS_PART;
	if (set != NULL)
		*set = 0;
	if (part != NULL)
		*part = 0;
	return AXIS_DISC_FILE_NONE;
}

gboolean
axis_disc_dvd_folder_name(const gchar *name)
{
	return name != NULL && g_ascii_strcasecmp(name, "VIDEO_TS") == 0;
}

gboolean
axis_disc_image_name(const gchar *name)
{
	gsize length = name != NULL ? strlen(name) : 0;

	return length > 4 && (g_ascii_strcasecmp(name + length - 4, ".iso") == 0 ||
		g_ascii_strcasecmp(name + length - 4, ".img") == 0);
}

gboolean
axis_disc_bluray_index(
	const gchar *dir,
	const gchar *name
){
	const gchar *last;

	if (dir == NULL || name == NULL || g_ascii_strcasecmp(name, "index.bdmv") != 0)
		return FALSE;
	last = strrchr(dir, '/');
	last = last != NULL ? last + 1 : dir;
	return g_ascii_strcasecmp(last, "BDMV") == 0;
}

/* ── The model ──────────────────────────────────────────────────── */

AxisDiscIfo *
axis_disc_ifo_copy(const AxisDiscIfo *ifo)
{
	AxisDiscIfo *copy;

	if (ifo == NULL)
		return NULL;
	copy = g_new0(AxisDiscIfo, 1);
	*copy = *ifo;
	copy->name = g_strdup(ifo->name);
	return copy;
}

void
axis_disc_ifo_free(AxisDiscIfo *ifo)
{
	if (ifo == NULL)
		return;
	g_free(ifo->name);
	g_free(ifo);
}

void
axis_disc_title_free(AxisDiscTitle *title)
{
	if (title == NULL)
		return;
	g_clear_pointer(&title->chapters, g_array_unref);
	g_clear_pointer(&title->ranges, g_array_unref);
	g_clear_pointer(&title->audio, g_array_unref);
	g_clear_pointer(&title->subtitles, g_array_unref);
	g_clear_pointer(&title->dvd_subtitles, g_array_unref);
	g_free(title);
}

static void
part_free(gpointer data)
{
	AxisDiscPart *part = data;

	g_free(part->name);
	g_free(part);
}

static void
set_free(gpointer data)
{
	AxisDiscSet *set = data;

	if (set == NULL)
		return;
	g_clear_pointer(&set->parts, g_ptr_array_unref);
	g_free(set->problem);
	axis_disc_ifo_free(set->ifo);
	g_free(set);
}

AxisDisc *
axis_disc_new(AxisDiscKind kind)
{
	AxisDisc *disc = g_new0(AxisDisc, 1);

	disc->kind = kind;
	disc->titles = g_ptr_array_new_with_free_func((GDestroyNotify)axis_disc_title_free);
	disc->sets = g_ptr_array_new_with_free_func(set_free);
	return disc;
}

void
axis_disc_free(AxisDisc *disc)
{
	if (disc == NULL)
		return;
	g_clear_pointer(&disc->titles, g_ptr_array_unref);
	g_clear_pointer(&disc->sets, g_ptr_array_unref);
	g_free(disc->problem);
	axis_disc_ifo_free(disc->vmg);
	g_free(disc);
}

static const AxisDiscSet *
set_numbered(
	GPtrArray *sets,
	guint      number
){
	guint i;

	for (i = 0; sets != NULL && i < sets->len; i++) {
		const AxisDiscSet *set = g_ptr_array_index(sets, i);

		if (set != NULL && set->number == number)
			return set;
	}
	return NULL;
}

/* The part of @set that holds @sector, 0 when none does. */
static guint
part_of(
	const AxisDiscSet *set,
	guint64            sector
){
	guint i;

	for (i = 0; set != NULL && set->parts != NULL && i < set->parts->len; i++) {
		const AxisDiscPart *part = g_ptr_array_index(set->parts, i);

		if (sector >= part->first_sector && sector < part->first_sector + part->size / AXIS_DISC_SECTOR)
			return part->number;
	}
	return 0;
}

static void
add_stream(
	GArray      *streams,
	guint        ps_id,
	guint        coding,
	guint        channels,
	const gchar *language,
	guint        purpose
){
	AxisDiscStream stream;
	const gchar *three = axis_disc_language_code(language);

	memset(&stream, 0, sizeof(stream));
	stream.ps_id = ps_id;
	stream.coding = coding;
	stream.channels = channels;
	if (three != NULL)
		g_strlcpy(stream.language, three, sizeof(stream.language));
	stream.purpose = purpose;
	g_array_append_val(streams, stream);
}

static gint
compare_ms(
	gconstpointer a,
	gconstpointer b
){
	gint64 x = *(const gint64 *)a;
	gint64 y = *(const gint64 *)b;

	return x < y ? -1 : x > y ? 1 : 0;
}

/* One title of the disc, or %NULL when what it needs cannot be read. */
static AxisDiscTitle *
title_build(
	guint                   number,
	const AxisDiscVmgTitle *t,
	const AxisDiscVts      *vts,
	const AxisDiscSet      *set
){
	g_autoptr(GArray) ptts = NULL;
	const AxisDiscPgc *pgc;
	const AxisDiscPtt *first;
	AxisDiscTitle *title;
	gboolean several = t->several_pgcs;
	gboolean angle_cells = FALSE;
	gboolean interleaved = FALSE;
	gboolean unknown_audio = FALSE;
	gboolean held = TRUE;
	gint64 cells_ms = 0;
	guint i;

	if (t->vts_title == 0 || t->vts_title > vts->ptts->len)
		return NULL;
	ptts = g_array_ref(g_ptr_array_index(vts->ptts, t->vts_title - 1));
	/* A table of parts that gave no end was read to the end of the file: the
	 * title has the parts the disc's list of titles gives it. */
	if (vts->ptt_open_end && t->chapters > 0 && ptts->len > t->chapters) {
		GArray *cut = g_array_sized_new(FALSE, TRUE, sizeof(AxisDiscPtt), t->chapters);

		g_array_append_vals(cut, ptts->data, t->chapters);
		g_array_unref(ptts);
		ptts = cut;
	}
	if (ptts->len == 0)
		return NULL;
	first = &g_array_index(ptts, AxisDiscPtt, 0);
	if (first->pgc == 0 || first->pgc > vts->pgcs->len)
		return NULL;
	pgc = g_ptr_array_index(vts->pgcs, first->pgc - 1);
	if (pgc == NULL || pgc->cells->len == 0)
		return NULL;
	for (i = 1; i < ptts->len; i++) {
		if (g_array_index(ptts, AxisDiscPtt, i).pgc != first->pgc)
			several = TRUE;
	}

	title = g_new0(AxisDiscTitle, 1);
	title->number = number;
	title->title_set = t->title_set;
	title->vts_title = t->vts_title;
	title->angles = MAX(t->angles, 1u);
	title->chapters = g_array_new(FALSE, TRUE, sizeof(gint64));
	title->ranges = g_array_new(FALSE, TRUE, sizeof(AxisDiscRange));
	title->audio = g_array_new(FALSE, TRUE, sizeof(AxisDiscStream));
	title->subtitles = g_array_new(FALSE, TRUE, sizeof(AxisDiscStream));
	title->mpeg = vts->mpeg;
	title->pal = vts->pal;
	title->wide = vts->wide;
	title->width = vts->width;
	title->height = vts->height;
	memcpy(title->palette, pgc->palette, sizeof(title->palette));

	/* The cells, in the order they play. */
	for (i = 0; i < pgc->cells->len; i++) {
		const AxisDiscCell *cell = &g_array_index(pgc->cells, AxisDiscCell, i);
		AxisDiscRange range;
		guint first_part;
		guint last_part;

		if ((cell->flags & AXIS_DISC_CELL_BLOCK_TYPE) == AXIS_DISC_CELL_ANGLE_BLOCK)
			angle_cells = TRUE;
		if ((cell->flags & AXIS_DISC_CELL_INTERLEAVED) != 0)
			interleaved = TRUE;
		if (i > 0 && (cell->flags & AXIS_DISC_CELL_STC_BREAK) != 0)
			title->stc_breaks++;
		range.first = cell->first_sector;
		range.last = cell->last_sector;
		g_array_append_val(title->ranges, range);
		title->bytes += ((guint64)range.last - range.first + 1) * AXIS_DISC_SECTOR;
		cells_ms += cell->duration_ms;
		/* (With no folder to look at, where they are is not known.) */
		if (set == NULL)
			continue;
		first_part = part_of(set, range.first);
		last_part = part_of(set, range.last);
		if (first_part == 0 || last_part == 0) {
			held = FALSE;
			continue;
		}
		if (title->first_part == 0 || first_part < title->first_part)
			title->first_part = first_part;
		title->last_part = MAX(title->last_part, last_part);
	}
	if (!held || set == NULL) {
		title->first_part = 0;
		title->last_part = 0;
	}
	title->duration_ms = pgc->duration_ms > 0 ? pgc->duration_ms : cells_ms;

	/* The chapters: each part of the title in this chain starts at its
	 * program's entry cell. */
	for (i = 0; i < ptts->len; i++) {
		const AxisDiscPtt *ptt = &g_array_index(ptts, AxisDiscPtt, i);
		gint64 at = 0;
		guint entry;
		guint k;

		if (ptt->pgc != first->pgc || ptt->program == 0 || ptt->program > pgc->programs->len)
			continue;
		entry = g_array_index(pgc->programs, guint8, ptt->program - 1);
		for (k = 0; k + 1 < entry && k < pgc->cells->len; k++)
			at += g_array_index(pgc->cells, AxisDiscCell, k).duration_ms;
		g_array_append_val(title->chapters, at);
	}
	g_array_sort(title->chapters, compare_ms);
	for (i = title->chapters->len; i > 1; i--) {
		if (g_array_index(title->chapters, gint64, i - 1) == g_array_index(title->chapters, gint64, i - 2))
			g_array_remove_index(title->chapters, i - 1);
	}
	if (title->chapters->len > 0 && g_array_index(title->chapters, gint64, 0) != 0) {
		gint64 zero = 0;

		g_array_prepend_val(title->chapters, zero);
	}

	/* The streams the chain plays. */
	for (i = 0; i < AXIS_DISC_MAX_AUDIO; i++) {
		guint control = pgc->audio_control[i];
		guint n = (control >> 8) & 7;
		const AxisDiscAudioAttr *a;
		guint id;

		if ((control & 0x8000) == 0 || i >= vts->n_audio)
			continue;
		a = &vts->audio[i];
		switch (a->coding) {
		case AXIS_DISC_AUDIO_AC3:
			id = 0x80 + n;
			break;
		case AXIS_DISC_AUDIO_DTS:
			id = 0x88 + n;
			break;
		case AXIS_DISC_AUDIO_LPCM:
			id = 0xA0 + n;
			break;
		case AXIS_DISC_AUDIO_MPEG1:
		case AXIS_DISC_AUDIO_MPEG2:
			id = 0x1C0 + n;
			break;
		default:
			unknown_audio = TRUE;
			continue;
		}
		add_stream(title->audio, id, a->coding, a->channels, a->language, a->purpose);
	}
	for (i = 0; i < AXIS_DISC_MAX_SUBPICTURES; i++) {
		guint32 control = pgc->subp_control[i];
		guint n = vts->wide ? (control >> 16) & 0x1F : (control >> 24) & 0x1F;

		if ((control & 0x80000000u) == 0 || i >= vts->n_subp)
			continue;
		add_stream(title->subtitles, 0x20 + n, 0, 0, vts->subp[i].language, vts->subp[i].purpose);
	}

	/* What ffmpeg's DVD reader makes of the same files (dvdvideodec.c of
	 * ffmpeg 7.1, dvdvideo_subp_stream_add_all()): each subpicture stream in
	 * every presentation the picture has, an id once. */
	title->dvd_subtitles = g_array_new(FALSE, TRUE, sizeof(AxisDiscStream));
	for (i = 0; i < AXIS_DISC_MAX_SUBPICTURES && i < vts->n_subp; i++) {
		guint32 control = pgc->subp_control[i];
		guint ids[3];
		guint n = 0;
		guint k;

		if ((control & 0x80000000u) == 0)
			continue;
		if (vts->aspect == 0) {
			ids[n++] = (control >> 24) & 0x1F;
		} else {
			ids[n++] = (control >> 16) & 0x1F;
			if (vts->permitted_df == 0 || vts->permitted_df == 2)
				ids[n++] = (control >> 8) & 0x1F;
			if (vts->permitted_df == 0 || vts->permitted_df == 1)
				ids[n++] = control & 0x1F;
		}
		for (k = 0; k < n; k++) {
			gboolean seen = FALSE;
			guint j;

			for (j = 0; j < title->dvd_subtitles->len; j++)
				seen |= g_array_index(title->dvd_subtitles, AxisDiscStream, j).ps_id == 0x20 + ids[k];
			if (!seen)
				add_stream(title->dvd_subtitles, 0x20 + ids[k], 0, 0, vts->subp[i].language, vts->subp[i].purpose);
		}
	}
	/* And its chapters (dvdvideo_chapters_setup_simple() over libdvdnav's
	 * dvdnav_describe_title_chapters()): the parts of title the disc's list
	 * gives, each adding its program's cells (the last program only its
	 * first), a chapter for each that adds time, none for a single part. */
	{
		guint parts = MIN(t->chapters, ptts->len);
		guint programs = pgc->programs->len;

		for (i = 0; parts > 1 && i < parts; i++) {
			const AxisDiscPtt *ptt = &g_array_index(ptts, AxisDiscPtt, i);
			guint cell;
			guint end;
			gint64 added = 0;

			if (ptt->program == 0 || ptt->program > programs) {
				title->dvd_chapters = 0;
				break;
			}
			cell = g_array_index(pgc->programs, guint8, ptt->program - 1);
			end = ptt->program < programs ? g_array_index(pgc->programs, guint8, ptt->program) : 0;
			do {
				if (cell >= 1 && cell <= pgc->cells->len)
					added += g_array_index(pgc->cells, AxisDiscCell, cell - 1).duration_ms;
				cell++;
			} while (cell < end);
			if (added != 0)
				title->dvd_chapters++;
		}
	}

	if (title->angles > 1 || angle_cells)
		title->refusal = "It has several angles (a multi-angle title): Axis does not assemble such a title, because "
			"one file would mix them.";
	else if (several)
		title->refusal = "It is made of several program chains (it branches, or plays in a random order): Axis "
			"assembles only a title that plays straight through.";
	else if (interleaved)
		title->refusal = "Its cells are interleaved with another title's (seamless branching): read in order they "
			"would mix two versions, so Axis does not assemble it.";
	else if (unknown_audio)
		title->refusal = "One of its audio streams is of a kind Axis does not know.";
	else if (!held)
		title->refusal = "Its sectors are not all in the folder's VOB files: a part is missing or shorter than the "
			"disc says.";
	return title;
}

AxisDisc *
axis_disc_build(
	const AxisDiscVmg   *vmg,
	AxisDiscVts *const  *vts,
	guint                n_vts,
	GPtrArray           *sets
){
	AxisDisc *disc = axis_disc_new(AXIS_DISC_KIND_DVD);
	guint i;

	for (i = 0; i < vmg->n_titles; i++) {
		const AxisDiscVmgTitle *t = &vmg->titles[i];
		AxisDiscTitle *title;

		if (t->title_set == 0 || t->title_set > n_vts || vts[t->title_set - 1] == NULL)
			continue;
		title = title_build(i + 1, t, vts[t->title_set - 1], set_numbered(sets, t->title_set));
		if (title != NULL)
			g_ptr_array_add(disc->titles, title);
	}
	return disc;
}

/* ── Scrambling ─────────────────────────────────────────────────── */

void
axis_disc_packs_scrambled(
	const guint8 *data,
	gsize         length,
	guint        *scrambled,
	guint        *packets
){
	gsize at;

	for (at = 0; at + AXIS_DISC_SECTOR <= length; at += AXIS_DISC_SECTOR) {
		const guint8 *pack = data + at;
		gsize pes;
		guint id;

		/* An MPEG-2 pack header: 00 00 01 BA, '01' in the top bits, its
		 * stuffing in the low three bits of byte 13. */
		if (pack[0] != 0 || pack[1] != 0 || pack[2] != 1 || pack[3] != 0xBA || (pack[4] & 0xC0) != 0x40)
			continue;
		pes = 14 + (pack[13] & 7);
		if (pes + 7 > AXIS_DISC_SECTOR || pack[pes] != 0 || pack[pes + 1] != 0 || pack[pes + 2] != 1)
			continue;
		id = pack[pes + 3];
		/* Video, MPEG audio and private stream 1 (AC-3, DTS, LPCM,
		 * subpictures) carry the bits; the navigation packs, padding and
		 * the system header do not. */
		if (!(id == 0xBD || (id >= 0xC0 && id <= 0xEF)))
			continue;
		/* '10' then the two scrambling-control bits. */
		if ((pack[pes + 6] & 0xC0) != 0x80)
			continue;
		(*packets)++;
		if ((pack[pes + 6] & 0x30) != 0)
			(*scrambled)++;
	}
}

/* ── Reading a folder ───────────────────────────────────────────── */

typedef struct
{
	gchar           *name;
	AxisDiscFileName kind;
	guint            set;
	guint            part;
	struct stat      st;
} Entry;

static void
entry_free(gpointer data)
{
	Entry *entry = data;

	g_free(entry->name);
	g_free(entry);
}

static const Entry *
entry_find(
	GPtrArray       *entries,
	AxisDiscFileName kind,
	guint            set,
	guint            part
){
	guint i;

	for (i = 0; i < entries->len; i++) {
		const Entry *e = g_ptr_array_index(entries, i);

		if (e->kind == kind && e->set == set && e->part == part)
			return e;
	}
	return NULL;
}

/* Opens @name in @dir read-only as the regular file the listing saw. */
static gint
open_entry(
	gint         dir,
	const Entry *entry
){
	struct stat st;
	gint fd = openat(dir, entry->name, O_RDONLY | O_NOFOLLOW | O_NONBLOCK | O_NOCTTY | O_CLOEXEC);

	if (fd < 0)
		return -1;
	if (fstat(fd, &st) != 0 || !S_ISREG(st.st_mode) || st.st_ino != entry->st.st_ino || st.st_dev != entry->st.st_dev) {
		close(fd);
		return -1;
	}
	return fd;
}

/* The whole of a small file, at most AXIS_DISC_IFO_MAX_BYTES. */
static guint8 *
read_small(
	gint         dir,
	const Entry *entry,
	gsize       *length
){
	g_autofree guint8 *data = NULL;
	gsize have = 0;
	gint fd;

	*length = 0;
	if (entry == NULL || entry->st.st_size <= 0 || entry->st.st_size > AXIS_DISC_IFO_MAX_BYTES)
		return NULL;
	fd = open_entry(dir, entry);
	if (fd < 0)
		return NULL;
	data = g_malloc((gsize)entry->st.st_size);
	while (have < (gsize)entry->st.st_size) {
		gssize got = pread(fd, data + have, (gsize)entry->st.st_size - have, (off_t)have);

		if (got < 0 && errno == EINTR)
			continue;
		if (got <= 0)
			break;
		have += (gsize)got;
	}
	close(fd);
	if (have == 0)
		return NULL;
	*length = have;
	return g_steal_pointer(&data);
}

/* What was read of an information file, for the DVD reader to be given the
 * same bytes. */
static AxisDiscIfo *
ifo_of(
	const Entry  *entry,
	const guint8 *data,
	gsize         length
){
	AxisDiscIfo *ifo = g_new0(AxisDiscIfo, 1);
	g_autofree gchar *digest = g_compute_checksum_for_data(G_CHECKSUM_SHA256, data, length);

	ifo->name = g_strdup(entry->name);
	ifo->size = length;
	g_strlcpy(ifo->digest, digest, sizeof(ifo->digest));
	return ifo;
}

static gboolean
read_vmg(
	gint          dir,
	GPtrArray    *entries,
	AxisDiscVmg  *vmg,
	AxisDiscIfo **ifo,
	gchar       **problem
){
	static const AxisDiscFileName order[] = { AXIS_DISC_FILE_VMG_IFO, AXIS_DISC_FILE_VMG_BUP };
	guint i;

	for (i = 0; i < G_N_ELEMENTS(order); i++) {
		const Entry *entry = entry_find(entries, order[i], 0, 0);
		g_autofree guint8 *data = NULL;
		g_autofree gchar *why = NULL;
		gsize length = 0;

		data = read_small(dir, entry, &length);
		if (data == NULL)
			continue;
		if (axis_disc_vmg_parse(data, length, vmg, &why)) {
			*ifo = ifo_of(entry, data, length);
			return TRUE;
		}
		if (*problem == NULL)
			*problem = g_steal_pointer(&why);
	}
	if (*problem == NULL)
		*problem = g_strdup("VIDEO_TS.IFO (and its backup VIDEO_TS.BUP) cannot be read.");
	return FALSE;
}

static AxisDiscVts *
read_vts(
	gint          dir,
	GPtrArray    *entries,
	guint         set,
	AxisDiscIfo **ifo,
	gchar       **problem
){
	static const AxisDiscFileName order[] = { AXIS_DISC_FILE_VTS_IFO, AXIS_DISC_FILE_VTS_BUP };
	guint i;

	for (i = 0; i < G_N_ELEMENTS(order); i++) {
		const Entry *entry = entry_find(entries, order[i], set, 0);
		g_autofree guint8 *data = NULL;
		g_autofree gchar *why = NULL;
		AxisDiscVts *vts;
		gsize length = 0;

		data = read_small(dir, entry, &length);
		if (data == NULL)
			continue;
		vts = axis_disc_vts_parse(data, length, &why);
		if (vts != NULL) {
			*ifo = ifo_of(entry, data, length);
			return vts;
		}
		if (*problem == NULL)
			*problem = g_steal_pointer(&why);
	}
	if (*problem == NULL)
		*problem = g_strdup_printf("VTS_%02u_0.IFO (and its backup) cannot be read.", set);
	return NULL;
}

/* The set's title VOBs, from part 1 on while they follow each other. */
static AxisDiscSet *
read_set(
	GPtrArray *entries,
	guint      number
){
	AxisDiscSet *set = g_new0(AxisDiscSet, 1);
	guint64 sector = 0;
	guint part;

	set->number = number;
	set->parts = g_ptr_array_new_with_free_func(part_free);
	for (part = 1; part <= AXIS_DISC_MAX_PARTS; part++) {
		const Entry *e = entry_find(entries, AXIS_DISC_FILE_VTS_PART, number, part);
		AxisDiscPart *p;

		if (e == NULL || e->st.st_size <= 0 || (guint64)e->st.st_size > AXIS_DISC_MAX_PART_BYTES)
			break;
		p = g_new0(AxisDiscPart, 1);
		p->number = part;
		p->name = g_strdup(e->name);
		p->size = (guint64)e->st.st_size;
		p->inode = (guint64)e->st.st_ino;
		p->mtime_sec = (gint64)e->st.st_mtim.tv_sec;
		p->mtime_nsec = (gint)e->st.st_mtim.tv_nsec;
		p->first_sector = sector;
		sector += p->size / AXIS_DISC_SECTOR;
		g_ptr_array_add(set->parts, p);
	}
	return set;
}

/* Reads SAMPLE_PACKS packs at @offset of @fd into the counts. */
static void
sample_packs(
	gint     fd,
	guint64  offset,
	guint   *scrambled,
	guint   *packets
){
	g_autofree guint8 *buffer = g_malloc(SAMPLE_PACKS * AXIS_DISC_SECTOR);
	gssize got;

	offset -= offset % AXIS_DISC_SECTOR;
	do
		got = pread(fd, buffer, SAMPLE_PACKS * AXIS_DISC_SECTOR, (off_t)offset);
	while (got < 0 && errno == EINTR);
	if (got > 0)
		axis_disc_packs_scrambled(buffer, (gsize)got, scrambled, packets);
}

static gboolean
scrambled_set(
	gint               dir,
	GPtrArray         *entries,
	const AxisDiscSet *set
){
	guint scrambled = 0;
	guint packets = 0;
	guint i;

	for (i = 0; i < set->parts->len && i < 2; i++) {
		const AxisDiscPart *part = g_ptr_array_index(set->parts, i);
		const Entry *e = entry_find(entries, AXIS_DISC_FILE_VTS_PART, set->number, part->number);
		gint fd = e != NULL ? open_entry(dir, e) : -1;

		if (fd < 0)
			continue;
		sample_packs(fd, 0, &scrambled, &packets);
		sample_packs(fd, part->size / 2, &scrambled, &packets);
		if (part->size > (guint64)SAMPLE_PACKS * AXIS_DISC_SECTOR)
			sample_packs(fd, part->size - (guint64)SAMPLE_PACKS * AXIS_DISC_SECTOR, &scrambled, &packets);
		close(fd);
	}
	/* A copy that was decrypted has every bit clear; an encrypted one has
	 * nearly all of them set.  A handful is enough, a stray one is not. */
	return scrambled >= 4 && scrambled * 20 >= packets;
}

AxisDisc *
axis_disc_read(gint dir)
{
	g_autoptr(GPtrArray) entries = g_ptr_array_new_with_free_func(entry_free);
	g_autoptr(GPtrArray) sets = g_ptr_array_new_with_free_func(set_free);
	g_autofree gchar *problem = NULL;
	g_autofree gchar *odd = NULL;
	AxisDiscIfo *vmg_ifo = NULL;
	AxisDiscVts *vts[AXIS_DISC_MAX_TITLE_SETS];
	AxisDiscVmg vmg;
	AxisDisc *disc;
	DIR *listing;
	gint copy;
	guint seen = 0;
	guint i;

	memset(vts, 0, sizeof(vts));
	copy = openat(dir, ".", O_RDONLY | O_DIRECTORY | O_CLOEXEC);
	listing = copy >= 0 ? fdopendir(copy) : NULL;
	if (listing == NULL) {
		if (copy >= 0)
			close(copy);
		disc = axis_disc_new(AXIS_DISC_KIND_DVD);
		disc->problem = g_strdup_printf("The disc's folder cannot be read: %s.", g_strerror(errno));
		return disc;
	}
	for (;;) {
		struct dirent *d = readdir(listing);
		Entry *e;
		guint set = 0;
		guint part = 0;
		AxisDiscFileName kind;

		if (d == NULL || seen >= AXIS_DISC_MAX_ENTRIES)
			break;
		seen++;
		kind = axis_disc_file_name(d->d_name, &set, &part);
		if (kind == AXIS_DISC_FILE_NONE)
			continue;
		e = g_new0(Entry, 1);
		if (fstatat(dirfd(listing), d->d_name, &e->st, AT_SYMLINK_NOFOLLOW) != 0) {
			g_free(e);
			continue;
		}
		/* A file of the disc that is a link (or not a file at all) could
		 * stand for anything anywhere: such a disc is not read. */
		if (!S_ISREG(e->st.st_mode)) {
			if (odd == NULL)
				odd = g_strdup_printf("%s is %s", d->d_name, S_ISLNK(e->st.st_mode) ? "a symbolic link" :
					"not a plain file");
			g_free(e);
			continue;
		}
		if (entry_find(entries, kind, set, part) != NULL) {
			g_free(e);
			continue;
		}
		e->name = g_strdup(d->d_name);
		e->kind = kind;
		e->set = set;
		e->part = part;
		g_ptr_array_add(entries, e);
	}
	closedir(listing);
	if (odd != NULL) {
		disc = axis_disc_new(AXIS_DISC_KIND_DVD);
		disc->problem = g_strdup_printf("%s: Axis follows no link in a disc folder and reads only plain files, so it "
			"does not read this disc. Put the file itself in the folder and retry the import.", odd);
		return disc;
	}

	if (!read_vmg(dir, entries, &vmg, &vmg_ifo, &problem)) {
		disc = axis_disc_new(AXIS_DISC_KIND_DVD);
		disc->problem = g_steal_pointer(&problem);
		return disc;
	}
	for (i = 1; i <= vmg.title_sets && i <= AXIS_DISC_MAX_TITLE_SETS; i++) {
		AxisDiscSet *set = read_set(entries, i);

		vts[i - 1] = read_vts(dir, entries, i, &set->ifo, &set->problem);
		g_ptr_array_add(sets, set);
	}
	disc = axis_disc_build(&vmg, vts, MIN(vmg.title_sets, (guint)AXIS_DISC_MAX_TITLE_SETS), sets);
	disc->vmg = g_steal_pointer(&vmg_ifo);
	for (i = 0; i < AXIS_DISC_MAX_TITLE_SETS; i++)
		axis_disc_vts_free(vts[i]);
	for (i = 0; i < sets->len; i++) {
		const AxisDiscSet *set = g_ptr_array_index(sets, i);

		if (set->parts->len > 0 && scrambled_set(dir, entries, set)) {
			disc->scrambled = TRUE;
			break;
		}
	}
	g_ptr_array_unref(disc->sets);
	disc->sets = g_steal_pointer(&sets);
	if (disc->titles->len == 0 && disc->problem == NULL)
		disc->problem = g_strdup("None of the disc's titles could be read from its information files.");
	return disc;
}

/* ── Words ──────────────────────────────────────────────────────── */

gchar *
axis_disc_duration_text(gint64 ms)
{
	gint64 minutes = (ms + 30000) / 60000;

	if (ms >= 0 && ms < 60000)
		return g_strdup_printf("%" G_GINT64_FORMAT " seconds", (ms + 500) / 1000);
	if (minutes >= 60)
		return g_strdup_printf("%" G_GINT64_FORMAT " h %02" G_GINT64_FORMAT " min", minutes / 60, minutes % 60);
	return g_strdup_printf("%" G_GINT64_FORMAT " min", minutes);
}

static const gchar *
coding_text(guint coding)
{
	switch (coding) {
	case AXIS_DISC_AUDIO_AC3:
		return "AC-3";
	case AXIS_DISC_AUDIO_DTS:
		return "DTS";
	case AXIS_DISC_AUDIO_LPCM:
		return "LPCM";
	case AXIS_DISC_AUDIO_MPEG1:
	case AXIS_DISC_AUDIO_MPEG2:
		return "MPEG audio";
	default:
		return "audio";
	}
}

static const gchar *
language_text(const AxisDiscStream *stream)
{
	const gchar *name = axis_disc_language_name(stream->language);

	return name != NULL ? name : "Unknown language";
}

gchar *
axis_disc_title_streams_text(const AxisDiscTitle *title)
{
	GString *text = g_string_new(NULL);
	guint i;

	for (i = 0; i < title->audio->len; i++) {
		const AxisDiscStream *a = &g_array_index(title->audio, AxisDiscStream, i);

		if (i > 0)
			g_string_append(text, ", ");
		g_string_append_printf(text, "%s %s %s", language_text(a), coding_text(a->coding),
			a->channels >= 6 ? "5.1" : a->channels == 1 ? "mono" : a->channels == 2 ? "2.0" : "surround");
		if (a->purpose == 3 || a->purpose == 4)
			g_string_append(text, " (commentary)");
	}
	if (title->audio->len == 0)
		g_string_append(text, "no audio");
	if (title->subtitles->len > 0) {
		g_string_append(text, "; subtitles ");
		for (i = 0; i < title->subtitles->len; i++) {
			const AxisDiscStream *s = &g_array_index(title->subtitles, AxisDiscStream, i);

			if (i > 0)
				g_string_append(text, ", ");
			g_string_append(text, language_text(s));
		}
	}
	return g_string_free(text, FALSE);
}

gchar *
axis_disc_title_text(const AxisDiscTitle *title)
{
	g_autofree gchar *runs = axis_disc_duration_text(title->duration_ms);
	g_autofree gchar *streams = axis_disc_title_streams_text(title);
	g_autofree gchar *parts = NULL;
	guint n = title->first_part > 0 ? title->last_part - title->first_part + 1 : 0;

	parts = n == 0 ? g_strdup("") : g_strdup_printf(" in %u part%s", n, n == 1 ? "" : "s");
	return g_strdup_printf("Title %u: %s%s, %u chapter%s, %s", title->number, runs, parts, title->chapters->len,
		title->chapters->len == 1 ? "" : "s", streams);
}
