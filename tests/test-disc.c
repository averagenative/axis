/*
 * test-disc.c - DVD disc folders: names, the information files read
 * strictly, a folder's titles, scrambling, languages
 * SPDX-License-Identifier: AGPL-3.0-or-later
 *
 * Every disc here is made up (tests/axis-test-dvd.c): the information files
 * by the test support, the VOBs by ffmpeg at test time (those tests skip
 * without it).
 */

#ifndef _GNU_SOURCE
#define _GNU_SOURCE
#endif

#include <fcntl.h>
#include <string.h>
#include <unistd.h>

#include <glib.h>
#include <glib/gstdio.h>

#include "axis-test-dvd.h"
#include "axis-test-storage.h"
#include "disc/axis-disc.h"

/* ── Names ──────────────────────────────────────────────────────── */

static void
test_names(void)
{
	guint set = 99;
	guint part = 99;

	g_assert_cmpint(axis_disc_file_name("VIDEO_TS.IFO", &set, &part), ==, AXIS_DISC_FILE_VMG_IFO);
	g_assert_cmpint(axis_disc_file_name("video_ts.bup", NULL, NULL), ==, AXIS_DISC_FILE_VMG_BUP);
	g_assert_cmpint(axis_disc_file_name("Video_Ts.Vob", NULL, NULL), ==, AXIS_DISC_FILE_VMG_VOB);
	g_assert_cmpint(axis_disc_file_name("VTS_01_0.IFO", &set, &part), ==, AXIS_DISC_FILE_VTS_IFO);
	g_assert_cmpuint(set, ==, 1);
	g_assert_cmpuint(part, ==, 0);
	g_assert_cmpint(axis_disc_file_name("vts_12_0.bup", &set, &part), ==, AXIS_DISC_FILE_VTS_BUP);
	g_assert_cmpuint(set, ==, 12);
	g_assert_cmpint(axis_disc_file_name("VTS_01_0.VOB", NULL, NULL), ==, AXIS_DISC_FILE_VTS_MENU);
	g_assert_cmpint(axis_disc_file_name("VTS_03_4.VOB", &set, &part), ==, AXIS_DISC_FILE_VTS_PART);
	g_assert_cmpuint(set, ==, 3);
	g_assert_cmpuint(part, ==, 4);
	/* Not a disc's. */
	g_assert_cmpint(axis_disc_file_name("VTS_00_1.VOB", &set, &part), ==, AXIS_DISC_FILE_NONE);
	g_assert_cmpuint(set, ==, 0);
	g_assert_cmpint(axis_disc_file_name("VTS_01_1.IFO", &set, &part), ==, AXIS_DISC_FILE_NONE);
	g_assert_cmpuint(part, ==, 0);
	g_assert_cmpint(axis_disc_file_name("VTS_1_1.VOB", NULL, NULL), ==, AXIS_DISC_FILE_NONE);
	g_assert_cmpint(axis_disc_file_name("VTS_01_1.VOB.part", NULL, NULL), ==, AXIS_DISC_FILE_NONE);
	g_assert_cmpint(axis_disc_file_name("Movie.vob", NULL, NULL), ==, AXIS_DISC_FILE_NONE);
	g_assert_cmpint(axis_disc_file_name("VIDEO_TS.IFOX", NULL, NULL), ==, AXIS_DISC_FILE_NONE);
	g_assert_cmpint(axis_disc_file_name(NULL, NULL, NULL), ==, AXIS_DISC_FILE_NONE);

	g_assert_true(axis_disc_dvd_folder_name("VIDEO_TS"));
	g_assert_true(axis_disc_dvd_folder_name("video_ts"));
	g_assert_false(axis_disc_dvd_folder_name("VIDEO_TS2"));
	g_assert_true(axis_disc_image_name("Lantern.Hollow.2004.PAL.DVD9.iso"));
	g_assert_true(axis_disc_image_name("disc.IMG"));
	g_assert_false(axis_disc_image_name("iso"));
	g_assert_false(axis_disc_image_name("film.mkv"));
	g_assert_true(axis_disc_bluray_index("Lantern.Hollow.2004/BDMV", "index.bdmv"));
	g_assert_true(axis_disc_bluray_index("bdmv", "INDEX.BDMV"));
	g_assert_false(axis_disc_bluray_index("Lantern.Hollow.2004", "index.bdmv"));
	g_assert_false(axis_disc_bluray_index("BDMV", "MovieObject.bdmv"));
	g_assert_nonnull(axis_disc_kind_refusal(AXIS_DISC_KIND_BLURAY));
	g_assert_nonnull(axis_disc_kind_refusal(AXIS_DISC_KIND_IMAGE));
	g_assert_null(axis_disc_kind_refusal(AXIS_DISC_KIND_DVD));
}

static void
test_time(void)
{
	static const guint8 hour[4] = { 0x01, 0x05, 0x30, 0x40 | 0x12 };
	static const guint8 ntsc[4] = { 0x00, 0x00, 0x01, 0xC0 | 0x15 };
	static const guint8 bad_digit[4] = { 0x00, 0x5A, 0x00, 0x40 };
	static const guint8 bad_minute[4] = { 0x00, 0x60, 0x00, 0x40 };
	static const guint8 no_rate_frames[4] = { 0x00, 0x00, 0x05, 0x03 };
	static const guint8 no_rate[4] = { 0x00, 0x00, 0x05, 0x00 };

	g_assert_cmpint(axis_disc_time_ms(hour), ==, (3600 + 5 * 60 + 30) * 1000 + 12 * 40);
	g_assert_cmpint(axis_disc_time_ms(ntsc), ==, 1000 + 15 * 1001 / 30);
	g_assert_cmpint(axis_disc_time_ms(bad_digit), ==, -1);
	g_assert_cmpint(axis_disc_time_ms(bad_minute), ==, -1);
	g_assert_cmpint(axis_disc_time_ms(no_rate_frames), ==, -1);
	g_assert_cmpint(axis_disc_time_ms(no_rate), ==, 5000);
}

static void
test_languages(void)
{
	g_assert_cmpstr(axis_disc_language_code("en"), ==, "eng");
	g_assert_cmpstr(axis_disc_language_code("DE"), ==, "ger");
	g_assert_cmpstr(axis_disc_language_code("iw"), ==, "heb");
	g_assert_null(axis_disc_language_code("xx"));
	g_assert_null(axis_disc_language_code("eng"));
	g_assert_cmpstr(axis_disc_language_name("fre"), ==, "French");
	g_assert_cmpstr(axis_disc_language_name("fra"), ==, "French");
	g_assert_cmpstr(axis_disc_language_name("fr"), ==, "French");
	g_assert_null(axis_disc_language_name("zzz"));
	g_assert_true(axis_disc_language_same("ger", "deu"));
	g_assert_true(axis_disc_language_same("eng", "ENG"));
	g_assert_false(axis_disc_language_same("eng", "fre"));
	g_assert_true(axis_disc_language_same("", "und"));
	g_assert_false(axis_disc_language_same("eng", ""));
}

/* ── The information files, without VOBs ────────────────────────── */

/* VOBUs every ten sectors: what the files say of a disc that is not
 * there. */
static void
fake_vobus(
	guint    n,
	guint32 *vobus
){
	guint i;

	for (i = 0; i < n; i++)
		vobus[i] = i * 10;
}

/* A title set's parts: @n parts of @sectors each. */
static GPtrArray *
fake_sets(
	guint n,
	guint sectors
){
	GPtrArray *sets = g_ptr_array_new();
	AxisDiscSet *set = g_new0(AxisDiscSet, 1);
	guint i;

	set->number = 1;
	set->parts = g_ptr_array_new();
	for (i = 0; i < n; i++) {
		AxisDiscPart *part = g_new0(AxisDiscPart, 1);

		part->number = i + 1;
		part->name = g_strdup_printf("VTS_01_%u.VOB", i + 1);
		part->size = (guint64)sectors * AXIS_DISC_SECTOR;
		part->first_sector = (guint64)i * sectors;
		g_ptr_array_add(set->parts, part);
	}
	g_ptr_array_add(sets, set);
	return sets;
}

static void
fake_sets_free(GPtrArray *sets)
{
	AxisDiscSet *set = g_ptr_array_index(sets, 0);
	guint i;

	for (i = 0; i < set->parts->len; i++) {
		AxisDiscPart *part = g_ptr_array_index(set->parts, i);

		g_free(part->name);
		g_free(part);
	}
	g_ptr_array_unref(set->parts);
	g_free(set);
	g_ptr_array_unref(sets);
}

/* The disc @spec describes, read back from its bytes. */
static AxisDisc *
read_back(
	const AxisTestDvdSpec *spec,
	GPtrArray             *sets
){
	guint32 vobus[64];
	guint n = axis_test_dvd_vobus(spec->seconds);
	g_autoptr(GBytes) vmg_bytes = axis_test_dvd_vmg_bytes(spec);
	g_autoptr(GBytes) vts_bytes = NULL;
	g_autoptr(AxisDiscVts) vts = NULL;
	g_autofree gchar *problem = NULL;
	AxisDiscVts *list[1];
	AxisDiscVmg vmg;
	gsize length;
	const guint8 *data;

	fake_vobus(n, vobus);
	vts_bytes = axis_test_dvd_vts_bytes(spec, vobus, n, n * 10);
	data = g_bytes_get_data(vmg_bytes, &length);
	g_assert_true(axis_disc_vmg_parse(data, length, &vmg, &problem));
	g_assert_null(problem);
	data = g_bytes_get_data(vts_bytes, &length);
	vts = axis_disc_vts_parse(data, length, &problem);
	g_assert_nonnull(vts);
	list[0] = vts;
	return axis_disc_build(&vmg, list, 1, sets);
}

static void
test_ifo_one_title(void)
{
	AxisTestDvdSpec spec;
	g_autoptr(AxisDisc) disc = NULL;
	GPtrArray *sets = fake_sets(2, 70);
	const AxisDiscTitle *title;
	const AxisDiscStream *a;
	const AxisDiscRange *r;
	g_autofree gchar *text = NULL;
	guint n;

	axis_test_dvd_spec_one(&spec);
	n = axis_test_dvd_vobus(spec.seconds);
	disc = read_back(&spec, sets);
	g_assert_cmpuint(disc->titles->len, ==, 1);
	title = g_ptr_array_index(disc->titles, 0);
	g_assert_cmpuint(title->number, ==, 1);
	g_assert_cmpuint(title->title_set, ==, 1);
	g_assert_cmpint(title->duration_ms, ==, 6000);
	g_assert_null(title->refusal);
	g_assert_cmpuint(title->angles, ==, 1);
	g_assert_true(title->pal);
	g_assert_false(title->wide);
	g_assert_cmpuint(title->width, ==, 720);
	g_assert_cmpuint(title->height, ==, 576);
	/* Two cells, which are its two chapters. */
	g_assert_cmpuint(title->ranges->len, ==, 2);
	r = &g_array_index(title->ranges, AxisDiscRange, 0);
	g_assert_cmpuint(r->first, ==, 0);
	g_assert_cmpuint(r->last, ==, (n / 2) * 10 - 1);
	r = &g_array_index(title->ranges, AxisDiscRange, 1);
	g_assert_cmpuint(r->first, ==, (n / 2) * 10);
	g_assert_cmpuint(r->last, ==, n * 10 - 1);
	g_assert_cmpuint(title->bytes, ==, (guint64)n * 10 * AXIS_DISC_SECTOR);
	g_assert_cmpuint(title->chapters->len, ==, 2);
	g_assert_cmpint(g_array_index(title->chapters, gint64, 0), ==, 0);
	g_assert_cmpint(g_array_index(title->chapters, gint64, 1), ==, axis_test_dvd_vobus_ms(6, 0, n / 2 - 1));
	/* Its sectors are in both parts. */
	g_assert_cmpuint(title->first_part, ==, 1);
	g_assert_cmpuint(title->last_part, ==, 2);
	/* The streams, by their ids in the VOBs and their languages. */
	g_assert_cmpuint(title->audio->len, ==, 2);
	a = &g_array_index(title->audio, AxisDiscStream, 0);
	g_assert_cmpuint(a->ps_id, ==, 0x80);
	g_assert_cmpstr(a->language, ==, "eng");
	g_assert_cmpuint(a->channels, ==, 2);
	a = &g_array_index(title->audio, AxisDiscStream, 1);
	g_assert_cmpuint(a->ps_id, ==, 0x81);
	g_assert_cmpstr(a->language, ==, "fre");
	g_assert_cmpuint(title->subtitles->len, ==, 0);
	text = axis_disc_title_text(title);
	g_assert_cmpstr(text, ==, "Title 1: 6 seconds in 2 parts, 2 chapters, English AC-3 2.0, French AC-3 2.0");
	fake_sets_free(sets);
}

static void
test_ifo_variants(void)
{
	AxisTestDvdSpec spec;
	guint n;

	axis_test_dvd_spec_one(&spec);
	n = axis_test_dvd_vobus(spec.seconds);
	/* Five titles: the film, an extra over its first half, then three that
	 * cannot be assembled; and two subpicture streams listed, none played. */
	spec.n_titles = 5;
	spec.n_subp_declared = 2;
	spec.titles[1].n_cells = 1;
	spec.titles[1].cells[0].first_vobu = 0;
	spec.titles[1].cells[0].last_vobu = n / 2 - 1;
	spec.titles[1].claimed_ms = 95 * 60 * 1000;
	spec.titles[2] = spec.titles[0];
	spec.titles[2].angles = 2;
	spec.titles[3] = spec.titles[0];
	spec.titles[3].several_pgcs = TRUE;
	spec.titles[4] = spec.titles[0];
	spec.titles[4].interleaved = TRUE;
	{
		g_autoptr(AxisDisc) disc = read_back(&spec, NULL);
		const AxisDiscTitle *t;

		g_assert_cmpuint(disc->titles->len, ==, 5);
		t = g_ptr_array_index(disc->titles, 0);
		g_assert_null(t->refusal);
		/* No parts known: where its sectors are is not known. */
		g_assert_cmpuint(t->first_part, ==, 0);
		g_assert_cmpuint(t->subtitles->len, ==, 0);
		t = g_ptr_array_index(disc->titles, 1);
		g_assert_cmpint(t->duration_ms, ==, 95 * 60 * 1000);
		g_assert_cmpuint(t->ranges->len, ==, 1);
		g_assert_cmpuint(t->chapters->len, ==, 1);
		t = g_ptr_array_index(disc->titles, 2);
		g_assert_nonnull(t->refusal);
		g_assert_nonnull(strstr(t->refusal, "angles"));
		t = g_ptr_array_index(disc->titles, 3);
		g_assert_nonnull(strstr(t->refusal, "program chains"));
		t = g_ptr_array_index(disc->titles, 4);
		g_assert_nonnull(strstr(t->refusal, "interleaved"));
	}
}

/* The picture's size is the attributes' picture_size bits (libdvdread's
 * read_video_attr(): ... bit_rate, picture_size (2), letterboxed,
 * film_mode), whatever the bits beside them say: 720, 704, 352 and 352 at
 * half the lines, for PAL and NTSC, 4:3 and 16:9, the bit-rate bit set or
 * not. */
static void
test_ifo_picture(void)
{
	static const guint widths[4] = { 720, 704, 352, 352 };
	AxisTestDvdSpec spec;
	guint pal;
	guint wide;
	guint size;
	guint rate;
	guint df;

	axis_test_dvd_spec_one(&spec);
	for (pal = 0; pal < 2; pal++) {
		for (wide = 0; wide < 2; wide++) {
			for (size = 0; size < 4; size++) {
				for (rate = 0; rate < 2; rate++) {
					for (df = 0; df < 4; df += 3) {
						g_autoptr(AxisDisc) disc = NULL;
						const AxisDiscTitle *t;
						guint lines = pal ? 576 : 480;

						spec.video_attr = axis_test_dvd_video_attr(pal, wide, size, df, rate);
						disc = read_back(&spec, NULL);
						g_assert_cmpuint(disc->titles->len, ==, 1);
						t = g_ptr_array_index(disc->titles, 0);
						g_assert_cmpuint(t->pal, ==, pal);
						g_assert_cmpuint(t->wide, ==, wide);
						g_assert_cmpuint(t->mpeg, ==, 2);
						g_assert_cmpuint(t->width, ==, widths[size]);
						g_assert_cmpuint(t->height, ==, size == 3 ? lines / 2 : lines);
					}
				}
			}
		}
	}
}

/* Title tables whose "last byte" is 0, as some releases leave it: read as
 * libdvdread reads them (the end worked out from the number of entries),
 * not refused as listing no title; the title's parts stop at the number of
 * chapters the disc's list of titles gives it. */
static void
test_ifo_last_byte_zero(void)
{
	AxisTestDvdSpec spec;
	guint n;
	guint which;

	axis_test_dvd_spec_one(&spec);
	n = axis_test_dvd_vobus(spec.seconds);
	spec.n_titles = 3;
	spec.titles[1].n_cells = 1;
	spec.titles[1].cells[0].first_vobu = 0;
	spec.titles[1].cells[0].last_vobu = n / 2 - 1;
	spec.titles[2] = spec.titles[0];
	for (which = 0; which < 3; which++) {
		g_autoptr(AxisDisc) disc = NULL;
		const AxisDiscTitle *t;

		spec.tt_last_byte_zero = which != 1;
		spec.ptt_last_byte_zero = which != 0;
		disc = read_back(&spec, NULL);
		g_assert_cmpuint(disc->titles->len, ==, 3);
		t = g_ptr_array_index(disc->titles, 0);
		g_assert_null(t->refusal);
		g_assert_cmpuint(t->chapters->len, ==, 2);
		t = g_ptr_array_index(disc->titles, 1);
		g_assert_cmpuint(t->chapters->len, ==, 1);
		/* The last title of the table, whose parts run to its end. */
		t = g_ptr_array_index(disc->titles, 2);
		g_assert_null(t->refusal);
		g_assert_cmpuint(t->chapters->len, ==, 2);
		g_assert_cmpint(t->duration_ms, ==, 6000);
	}
}

/* A part shorter than the disc says: the title cannot be assembled. */
static void
test_ifo_short_part(void)
{
	AxisTestDvdSpec spec;
	GPtrArray *sets = fake_sets(1, 70);
	g_autoptr(AxisDisc) disc = NULL;
	const AxisDiscTitle *t;

	axis_test_dvd_spec_one(&spec);
	disc = read_back(&spec, sets);
	t = g_ptr_array_index(disc->titles, 0);
	g_assert_cmpuint(t->first_part, ==, 0);
	g_assert_nonnull(t->refusal);
	g_assert_nonnull(strstr(t->refusal, "missing"));
	fake_sets_free(sets);
}

/* The first @length bytes of @data in a block of exactly that length, so that
 * the sanitizer sees any byte read past them (none is a block of one byte,
 * since a parser is not given NULL). */
static guint8 *
exactly(
	const guint8 *data,
	gsize         length
){
	guint8 *copy = g_malloc(MAX(length, 1));

	memcpy(copy, data, length);
	return copy;
}

/* Every prefix of both files, and the files with their bytes changed one at
 * a time and at random: read or refused, never read outside. */
static void
test_ifo_truncated_and_hostile(void)
{
	AxisTestDvdSpec spec;
	guint32 vobus[64];
	guint n;
	g_autoptr(GBytes) vmg_bytes = NULL;
	g_autoptr(GBytes) vts_bytes = NULL;
	const guint8 *vmg_data;
	const guint8 *vts_data;
	gsize vmg_length;
	gsize vts_length;
	GRand *rand = g_rand_new_with_seed(20261130);
	gsize cut;
	guint round;

	axis_test_dvd_spec_one(&spec);
	spec.n_titles = 3;
	spec.titles[1] = spec.titles[0];
	spec.titles[2] = spec.titles[0];
	n = axis_test_dvd_vobus(spec.seconds);
	fake_vobus(n, vobus);
	vmg_bytes = axis_test_dvd_vmg_bytes(&spec);
	vts_bytes = axis_test_dvd_vts_bytes(&spec, vobus, n, n * 10);
	vmg_data = g_bytes_get_data(vmg_bytes, &vmg_length);
	vts_data = g_bytes_get_data(vts_bytes, &vts_length);

	for (cut = 0; cut <= MAX(vmg_length, vts_length); cut += cut < 4096 ? 1 : 7) {
		g_autofree guint8 *a = exactly(vmg_data, MIN(cut, vmg_length));
		g_autofree guint8 *b = exactly(vts_data, MIN(cut, vts_length));
		g_autofree gchar *problem = NULL;
		g_autoptr(AxisDiscVts) vts = NULL;
		AxisDiscVmg vmg;

		if (cut <= vmg_length && axis_disc_vmg_parse(a, cut, &vmg, &problem))
			g_assert_cmpuint(vmg.n_titles, <=, 3);
		g_clear_pointer(&problem, g_free);
		if (cut <= vts_length)
			vts = axis_disc_vts_parse(b, cut, &problem);
		if (vts != NULL) {
			AxisDiscVts *list[1] = { vts };
			AxisDiscVmg whole;
			g_autofree gchar *why = NULL;
			g_autoptr(AxisDisc) disc = NULL;

			g_assert_true(axis_disc_vmg_parse(vmg_data, vmg_length, &whole, &why));
			disc = axis_disc_build(&whole, list, 1, NULL);
			g_assert_cmpuint(disc->titles->len, <=, 3);
		}
	}

	for (round = 0; round < 3000; round++) {
		g_autofree guint8 *a = g_memdup2(vmg_data, vmg_length);
		g_autofree guint8 *b = g_memdup2(vts_data, vts_length);
		g_autofree gchar *problem = NULL;
		g_autoptr(AxisDiscVts) vts = NULL;
		AxisDiscVmg vmg;
		gboolean vmg_ok;
		guint changes = (guint)g_rand_int_range(rand, 1, 12);
		guint k;

		for (k = 0; k < changes; k++) {
			/* Mostly the headers and tables, where the pointers are. */
			gsize at = (gsize)g_rand_int_range(rand, 0, k % 2 == 0 ? 0x400 : (gint)vts_length);
			guint8 value = (guint8)g_rand_int_range(rand, 0, 256);

			if (at < vmg_length && k % 3 == 0)
				a[at] = value;
			b[MIN(at, vts_length - 1)] = value;
		}
		vmg_ok = axis_disc_vmg_parse(a, vmg_length, &vmg, &problem);
		g_clear_pointer(&problem, g_free);
		vts = axis_disc_vts_parse(b, vts_length, &problem);
		if (vmg_ok && vts != NULL) {
			AxisDiscVts *list[1] = { vts };
			GPtrArray *sets = fake_sets(2, 70);
			AxisDisc *disc = axis_disc_build(&vmg, list, 1, sets);
			guint i;

			for (i = 0; i < disc->titles->len; i++) {
				const AxisDiscTitle *t = g_ptr_array_index(disc->titles, i);
				g_autofree gchar *text = axis_disc_title_text(t);

				g_assert_cmpuint(t->ranges->len, <=, AXIS_DISC_MAX_CELLS);
				g_assert_cmpuint(t->audio->len, <=, AXIS_DISC_MAX_AUDIO);
				g_assert_cmpuint(t->subtitles->len, <=, AXIS_DISC_MAX_SUBPICTURES);
				g_assert_true(g_utf8_validate(text, -1, NULL));
			}
			axis_disc_free(disc);
			fake_sets_free(sets);
		}
	}
	g_rand_free(rand);
}

/* Counts that claim far more than the file holds, and pointers past its
 * end. */
static void
test_ifo_lying_counts(void)
{
	AxisTestDvdSpec spec;
	guint32 vobus[64];
	guint n;
	g_autoptr(GBytes) vts_bytes = NULL;
	g_autofree guint8 *b = NULL;
	gsize length;
	g_autofree gchar *problem = NULL;
	g_autoptr(AxisDiscVts) vts = NULL;
	guint8 vmg[4096];
	AxisDiscVmg parsed;

	axis_test_dvd_spec_one(&spec);
	n = axis_test_dvd_vobus(spec.seconds);
	fake_vobus(n, vobus);
	vts_bytes = axis_test_dvd_vts_bytes(&spec, vobus, n, n * 10);
	b = g_memdup2(g_bytes_get_data(vts_bytes, &length), g_bytes_get_size(vts_bytes));
	/* 65535 chains, a last byte far away, 255 programs and cells. */
	b[2 * AXIS_DISC_SECTOR] = 0xFF;
	b[2 * AXIS_DISC_SECTOR + 1] = 0xFF;
	memset(b + 2 * AXIS_DISC_SECTOR + 4, 0xFF, 4);
	vts = axis_disc_vts_parse(b, length, &problem);
	if (vts != NULL)
		g_assert_cmpuint(vts->pgcs->len, <=, AXIS_DISC_MAX_PGCS);
	g_clear_pointer(&vts, axis_disc_vts_free);
	g_clear_pointer(&problem, g_free);
	/* Pointers to sectors past the end. */
	g_free(b);
	b = g_memdup2(g_bytes_get_data(vts_bytes, NULL), length);
	memset(b + 0xC8, 0xFF, 8);
	vts = axis_disc_vts_parse(b, length, &problem);
	g_assert_null(vts);
	g_assert_nonnull(problem);
	g_clear_pointer(&problem, g_free);

	/* A manager whose title list is past its end, and one that claims 65535
	 * titles in a sector. */
	memset(vmg, 0, sizeof(vmg));
	memcpy(vmg, "DVDVIDEO-VMG", 12);
	vmg[0xC4 + 3] = 9;
	g_assert_false(axis_disc_vmg_parse(vmg, sizeof(vmg), &parsed, &problem));
	g_clear_pointer(&problem, g_free);
	vmg[0xC4 + 3] = 1;
	vmg[2048] = 0xFF;
	vmg[2049] = 0xFF;
	memset(vmg + 2048 + 4, 0xFF, 4);
	memset(vmg + 2048 + 8, 0x01, 2048 - 8);
	g_assert_true(axis_disc_vmg_parse(vmg, sizeof(vmg), &parsed, &problem));
	g_assert_cmpuint(parsed.n_titles, ==, AXIS_DISC_MAX_TITLES);
	/* Not a manager at all. */
	g_assert_false(axis_disc_vmg_parse((const guint8 *)"DVDVIDEO-VTS", 12, &parsed, &problem));
	g_clear_pointer(&problem, g_free);
	g_assert_false(axis_disc_vmg_parse(NULL, 0, &parsed, &problem));
	g_clear_pointer(&problem, g_free);
	g_assert_null(axis_disc_vts_parse(NULL, 0, &problem));
}

/* ── Scrambling, on packs made here ─────────────────────────────── */

static void
make_pack(
	guint8 *pack,
	guint   id,
	gboolean scrambled
){
	static const guint8 header[14] = {
		0x00, 0x00, 0x01, 0xBA, 0x44, 0x00, 0x04, 0x00, 0x04, 0x01, 0x01, 0x89, 0xC3, 0xF8
	};

	memset(pack, 0, AXIS_DISC_SECTOR);
	memcpy(pack, header, sizeof(header));
	pack[14] = 0;
	pack[15] = 0;
	pack[16] = 1;
	pack[17] = (guint8)id;
	pack[18] = 0x07;
	pack[19] = 0xEC;
	pack[20] = scrambled ? 0x90 : 0x80;
}

static void
test_scrambled_packs(void)
{
	g_autofree guint8 *data = g_malloc0(10 * AXIS_DISC_SECTOR);
	guint scrambled = 0;
	guint packets = 0;
	guint i;

	for (i = 0; i < 10; i++)
		make_pack(data + i * AXIS_DISC_SECTOR, i == 0 ? 0xBF : i % 2 ? 0xE0 : 0xBD, i >= 5);
	/* A pack that is not one is passed over. */
	data[3 * AXIS_DISC_SECTOR + 3] = 0xB9;
	axis_disc_packs_scrambled(data, 10 * AXIS_DISC_SECTOR + 100, &scrambled, &packets);
	g_assert_cmpuint(packets, ==, 8);
	g_assert_cmpuint(scrambled, ==, 5);
}

/* ── A folder made with ffmpeg ──────────────────────────────────── */

static AxisDisc *
read_folder(const gchar *folder)
{
	gint fd = open(folder, O_RDONLY | O_DIRECTORY | O_CLOEXEC);
	AxisDisc *disc;

	g_assert_cmpint(fd, >=, 0);
	disc = axis_disc_read(fd);
	close(fd);
	return disc;
}

static void
test_folder(void)
{
	g_autofree gchar *scratch = NULL;
	g_autofree gchar *folder = NULL;
	g_autoptr(AxisDisc) disc = NULL;
	AxisTestDvdSpec spec;
	const AxisDiscTitle *t;
	const AxisDiscSet *set;

	if (!axis_test_dvd_available()) {
		g_test_skip("ffmpeg cannot make a DVD's VOBs here");
		return;
	}
	scratch = axis_test_storage_dir_new();
	axis_test_dvd_spec_one(&spec);
	folder = axis_test_dvd_write(scratch, &spec);
	disc = read_folder(folder);
	g_assert_null(disc->problem);
	g_assert_false(disc->scrambled);
	g_assert_cmpuint(disc->titles->len, ==, 1);
	g_assert_cmpuint(disc->sets->len, ==, 1);
	set = g_ptr_array_index(disc->sets, 0);
	g_assert_null(set->problem);
	g_assert_cmpuint(set->parts->len, ==, 2);
	t = g_ptr_array_index(disc->titles, 0);
	g_assert_null(t->refusal);
	g_assert_cmpint(t->duration_ms, ==, 6000);
	g_assert_cmpuint(t->first_part, ==, 1);
	g_assert_cmpuint(t->last_part, ==, 2);
	g_assert_cmpuint(t->audio->len, ==, 2);
	axis_test_storage_dir_free(scratch);
	g_steal_pointer(&scratch);
}

static void
test_folder_scrambled(void)
{
	g_autofree gchar *scratch = NULL;
	g_autofree gchar *folder = NULL;
	g_autoptr(AxisDisc) disc = NULL;
	AxisTestDvdSpec spec;

	if (!axis_test_dvd_available()) {
		g_test_skip("ffmpeg cannot make a DVD's VOBs here");
		return;
	}
	scratch = axis_test_storage_dir_new();
	axis_test_dvd_spec_one(&spec);
	spec.scrambled = TRUE;
	folder = axis_test_dvd_write(scratch, &spec);
	disc = read_folder(folder);
	g_assert_true(disc->scrambled);
	g_assert_cmpuint(disc->titles->len, ==, 1);
	axis_test_storage_dir_free(scratch);
	g_steal_pointer(&scratch);
}

/* A damaged information file is read from its backup; with both damaged,
 * the folder says why; a missing part refuses the title; a link refuses the
 * disc. */
static void
test_folder_damaged(void)
{
	g_autofree gchar *scratch = NULL;
	g_autofree gchar *folder = NULL;
	g_autofree gchar *ifo = NULL;
	g_autofree gchar *bup = NULL;
	g_autofree gchar *part = NULL;
	AxisTestDvdSpec spec;

	if (!axis_test_dvd_available()) {
		g_test_skip("ffmpeg cannot make a DVD's VOBs here");
		return;
	}
	scratch = axis_test_storage_dir_new();
	axis_test_dvd_spec_one(&spec);
	folder = axis_test_dvd_write(scratch, &spec);
	ifo = g_build_filename(folder, "VTS_01_0.IFO", NULL);
	bup = g_build_filename(folder, "VTS_01_0.BUP", NULL);
	part = g_build_filename(folder, "VTS_01_2.VOB", NULL);
	g_assert_true(g_file_set_contents(ifo, "DVDVIDEO-VTS truncated", -1, NULL));
	{
		g_autoptr(AxisDisc) disc = read_folder(folder);

		g_assert_cmpuint(disc->titles->len, ==, 1);
		g_assert_null(((AxisDiscTitle *)g_ptr_array_index(disc->titles, 0))->refusal);
	}
	g_assert_true(g_file_set_contents(bup, "DVDVIDEO-VTS damaged too", -1, NULL));
	{
		g_autoptr(AxisDisc) disc = read_folder(folder);
		const AxisDiscSet *set = g_ptr_array_index(disc->sets, 0);

		g_assert_cmpuint(disc->titles->len, ==, 0);
		g_assert_nonnull(disc->problem);
		g_assert_nonnull(set->problem);
	}
	/* The backup a link: the disc is not read at all. */
	g_assert_cmpint(g_unlink(bup), ==, 0);
	g_assert_cmpint(symlink("VTS_01_0.IFO", bup), ==, 0);
	{
		g_autoptr(AxisDisc) disc = read_folder(folder);

		g_assert_cmpuint(disc->titles->len, ==, 0);
		g_assert_cmpuint(disc->sets->len, ==, 0);
		g_assert_nonnull(strstr(disc->problem, "VTS_01_0.BUP is a symbolic link"));
	}
	axis_test_storage_dir_free(scratch);
	g_steal_pointer(&scratch);

	scratch = axis_test_storage_dir_new();
	g_free(folder);
	folder = axis_test_dvd_write(scratch, &spec);
	g_free(part);
	part = g_build_filename(folder, "VTS_01_2.VOB", NULL);
	g_assert_cmpint(g_unlink(part), ==, 0);
	{
		g_autoptr(AxisDisc) disc = read_folder(folder);
		const AxisDiscTitle *t = g_ptr_array_index(disc->titles, 0);

		g_assert_nonnull(t->refusal);
		g_assert_cmpuint(t->first_part, ==, 0);
	}
	axis_test_storage_dir_free(scratch);
	g_steal_pointer(&scratch);
}

/* A file of the disc that is a symbolic link (to a part kept elsewhere, or
 * to another of its files): the disc is refused whole, saying which, since
 * Axis follows no link and ffmpeg's DVD reader would. */
static void
test_folder_link(void)
{
	g_autofree gchar *scratch = NULL;
	g_autofree gchar *folder = NULL;
	g_autofree gchar *part = NULL;
	g_autofree gchar *elsewhere = NULL;
	AxisTestDvdSpec spec;

	if (!axis_test_dvd_available()) {
		g_test_skip("ffmpeg cannot make a DVD's VOBs here");
		return;
	}
	scratch = axis_test_storage_dir_new();
	axis_test_dvd_spec_one(&spec);
	folder = axis_test_dvd_write(scratch, &spec);
	part = g_build_filename(folder, "VTS_01_2.VOB", NULL);
	elsewhere = g_build_filename(scratch, "kept-elsewhere.vob", NULL);
	g_assert_cmpint(g_rename(part, elsewhere), ==, 0);
	g_assert_cmpint(symlink(elsewhere, part), ==, 0);
	{
		g_autoptr(AxisDisc) disc = read_folder(folder);

		g_assert_cmpuint(disc->titles->len, ==, 0);
		g_assert_nonnull(disc->problem);
		g_assert_nonnull(strstr(disc->problem, "VTS_01_2.VOB is a symbolic link"));
	}
	axis_test_storage_dir_free(scratch);
	g_steal_pointer(&scratch);
}

int
main(
	int    argc,
	char **argv
){
	g_test_init(&argc, &argv, NULL);
	g_test_add_func("/disc/names", test_names);
	g_test_add_func("/disc/time", test_time);
	g_test_add_func("/disc/languages", test_languages);
	g_test_add_func("/disc/ifo/one-title", test_ifo_one_title);
	g_test_add_func("/disc/ifo/variants", test_ifo_variants);
	g_test_add_func("/disc/ifo/short-part", test_ifo_short_part);
	g_test_add_func("/disc/ifo/picture", test_ifo_picture);
	g_test_add_func("/disc/ifo/last-byte-zero", test_ifo_last_byte_zero);
	g_test_add_func("/disc/ifo/truncated-and-hostile", test_ifo_truncated_and_hostile);
	g_test_add_func("/disc/ifo/lying-counts", test_ifo_lying_counts);
	g_test_add_func("/disc/scrambled-packs", test_scrambled_packs);
	g_test_add_func("/disc/folder", test_folder);
	g_test_add_func("/disc/folder/scrambled", test_folder_scrambled);
	g_test_add_func("/disc/folder/damaged", test_folder_damaged);
	g_test_add_func("/disc/folder/link", test_folder_link);
	return g_test_run();
}
