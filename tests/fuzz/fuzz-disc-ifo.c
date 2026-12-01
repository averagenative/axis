/*
 * fuzz-disc-ifo.c - libFuzzer target for a DVD's information files and the
 * titles made of them
 * SPDX-License-Identifier: AGPL-3.0-or-later
 *
 * The first byte says what the rest is: 0 a video manager (VIDEO_TS.IFO),
 * 1 a title set (VTS_nn_0.IFO), read with a manager that lists each of its
 * titles; anything else both, the manager first, split where a 0x1f byte
 * after the first 256 bytes is.  The packs' scrambling look reads the bytes
 * too.  What comes out: at most AXIS_DISC_MAX_TITLES titles, each with at
 * most AXIS_DISC_MAX_CELLS cells whose ends are in order, at most 8 audio
 * and 32 subtitle streams with ids of their kinds and three-letter or empty
 * languages, chapters in order from 0, and a description that is valid
 * UTF-8.
 */

#include <glib.h>
#include <stddef.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#include "disc/axis-disc.h"

int
LLVMFuzzerTestOneInput(const uint8_t *data, size_t size);

static void
check_disc(AxisDisc *disc)
{
	guint i;
	guint k;

	if (disc->titles->len > AXIS_DISC_MAX_TITLES)
		abort();
	for (i = 0; i < disc->titles->len; i++) {
		const AxisDiscTitle *t = g_ptr_array_index(disc->titles, i);
		g_autofree gchar *text = axis_disc_title_text(t);
		gint64 last = -1;

		if (t->ranges->len == 0 || t->ranges->len > AXIS_DISC_MAX_CELLS || t->audio->len > AXIS_DISC_MAX_AUDIO ||
		    t->subtitles->len > AXIS_DISC_MAX_SUBPICTURES || t->duration_ms < 0 || t->angles == 0)
			abort();
		for (k = 0; k < t->ranges->len; k++) {
			const AxisDiscRange *r = &g_array_index(t->ranges, AxisDiscRange, k);

			if (r->last < r->first)
				abort();
		}
		for (k = 0; k < t->chapters->len; k++) {
			gint64 at = g_array_index(t->chapters, gint64, k);

			if (at <= last || (k == 0 && at != 0))
				abort();
			last = at;
		}
		for (k = 0; k < t->audio->len; k++) {
			const AxisDiscStream *a = &g_array_index(t->audio, AxisDiscStream, k);

			if (!(a->ps_id >= 0x80 && a->ps_id <= 0x8F) && !(a->ps_id >= 0xA0 && a->ps_id <= 0xA7) &&
			    !(a->ps_id >= 0x1C0 && a->ps_id <= 0x1C7))
				abort();
			if (strlen(a->language) != 0 && strlen(a->language) != 3)
				abort();
		}
		for (k = 0; k < t->subtitles->len; k++) {
			const AxisDiscStream *s = &g_array_index(t->subtitles, AxisDiscStream, k);

			if (s->ps_id < 0x20 || s->ps_id > 0x3F)
				abort();
		}
		if (!g_utf8_validate(text, -1, NULL))
			abort();
	}
}

int
LLVMFuzzerTestOneInput(const uint8_t *data, size_t size)
{
	g_autofree gchar *problem = NULL;
	AxisDiscVmg vmg;
	guint scrambled = 0;
	guint packets = 0;

	if (size < 1 || size > AXIS_DISC_IFO_MAX_BYTES)
		return 0;
	axis_disc_packs_scrambled(data + 1, size - 1, &scrambled, &packets);
	if (scrambled > packets)
		abort();

	if (data[0] == 0) {
		if (axis_disc_vmg_parse(data + 1, size - 1, &vmg, &problem) && (vmg.n_titles == 0 ||
		    vmg.n_titles > AXIS_DISC_MAX_TITLES))
			abort();
		return 0;
	}
	if (data[0] == 1) {
		g_autoptr(AxisDiscVts) vts = axis_disc_vts_parse(data + 1, size - 1, &problem);
		AxisDiscVts *list[1];
		guint i;

		if (vts == NULL)
			return 0;
		if (vts->pgcs->len > AXIS_DISC_MAX_PGCS || vts->ptts->len > AXIS_DISC_MAX_TITLES ||
		    vts->n_audio > AXIS_DISC_MAX_AUDIO || vts->n_subp > AXIS_DISC_MAX_SUBPICTURES)
			abort();
		memset(&vmg, 0, sizeof(vmg));
		vmg.title_sets = 1;
		for (i = 0; i < vts->ptts->len && i < AXIS_DISC_MAX_TITLES; i++) {
			vmg.titles[i].angles = 1;
			vmg.titles[i].title_set = 1;
			vmg.titles[i].vts_title = i + 1;
			vmg.n_titles++;
		}
		list[0] = vts;
		{
			g_autoptr(AxisDisc) disc = axis_disc_build(&vmg, list, 1, NULL);

			check_disc(disc);
		}
		return 0;
	}
	{
		const uint8_t *split = size > 257 ? memchr(data + 257, 0x1f, size - 257) : NULL;
		g_autoptr(AxisDiscVts) vts = NULL;
		AxisDiscVts *list[1];

		if (split == NULL)
			return 0;
		if (!axis_disc_vmg_parse(data + 1, (gsize)(split - data - 1), &vmg, &problem))
			return 0;
		g_clear_pointer(&problem, g_free);
		vts = axis_disc_vts_parse(split + 1, size - (gsize)(split - data) - 1, &problem);
		if (vts == NULL)
			return 0;
		list[0] = vts;
		{
			g_autoptr(AxisDisc) disc = axis_disc_build(&vmg, list, 1, NULL);

			check_disc(disc);
		}
	}
	return 0;
}
