/*
 * axis-test-dvd.c - test support: tiny, made-up DVD disc folders
 * SPDX-License-Identifier: AGPL-3.0-or-later
 *
 * The information files follow libdvdread's layout and the checks its
 * reader makes (ifo_read.c: the zero fields, the sectors in order, the
 * mandatory VTS_ATRT, the title set's cell address table and VOBU map), so
 * that ffmpeg's DVD reader could read the folder too.
 */

#ifndef _GNU_SOURCE
#define _GNU_SOURCE
#endif

#include "axis-test-dvd.h"

#include <stdlib.h>
#include <string.h>

#include <glib/gstdio.h>

#include "axis-test-storage.h"

#define SECTOR 2048

/* ── Bytes ──────────────────────────────────────────────────────── */

static void
ensure(
	GByteArray *b,
	gsize       end
){
	if (b->len < end) {
		gsize old = b->len;

		g_byte_array_set_size(b, (guint)end);
		memset(b->data + old, 0, end - old);
	}
}

static void
put8(
	GByteArray *b,
	gsize       at,
	guint       v
){
	ensure(b, at + 1);
	b->data[at] = (guint8)v;
}

static void
put16(
	GByteArray *b,
	gsize       at,
	guint       v
){
	ensure(b, at + 2);
	b->data[at] = (guint8)(v >> 8);
	b->data[at + 1] = (guint8)v;
}

static void
put32(
	GByteArray *b,
	gsize       at,
	guint32     v
){
	ensure(b, at + 4);
	b->data[at] = (guint8)(v >> 24);
	b->data[at + 1] = (guint8)(v >> 16);
	b->data[at + 2] = (guint8)(v >> 8);
	b->data[at + 3] = (guint8)v;
}

static void
put_text(
	GByteArray  *b,
	gsize        at,
	const gchar *text
){
	ensure(b, at + strlen(text));
	memcpy(b->data + at, text, strlen(text));
}

static guint
bcd(guint v)
{
	return ((v / 10) << 4) | (v % 10);
}

/* A time at 25 frames a second. */
static void
put_time(
	GByteArray *b,
	gsize       at,
	gint64      ms
){
	gint64 frames = ms / 40;
	gint64 seconds = frames / 25;

	put8(b, at, bcd((guint)(seconds / 3600)));
	put8(b, at + 1, bcd((guint)(seconds / 60 % 60)));
	put8(b, at + 2, bcd((guint)(seconds % 60)));
	put8(b, at + 3, 0x40 | bcd((guint)(frames % 25)));
}

static gsize
next_sector(gsize at)
{
	return (at + SECTOR - 1) / SECTOR * SECTOR;
}

/* ── Times ──────────────────────────────────────────────────────── */

guint
axis_test_dvd_vobus(guint seconds)
{
	guint frames = seconds * AXIS_TEST_DVD_FPS;

	return (frames + AXIS_TEST_DVD_GOP_FRAMES - 1) / AXIS_TEST_DVD_GOP_FRAMES;
}

gint64
axis_test_dvd_vobus_ms(
	guint seconds,
	guint first,
	guint last
){
	guint frames = seconds * AXIS_TEST_DVD_FPS;
	guint start = first * AXIS_TEST_DVD_GOP_FRAMES;
	guint end = MIN((last + 1) * AXIS_TEST_DVD_GOP_FRAMES, frames);

	return end > start ? (gint64)(end - start) * 1000 / AXIS_TEST_DVD_FPS : 0;
}

static gint64
title_ms(
	const AxisTestDvdSpec  *spec,
	const AxisTestDvdTitle *t
){
	gint64 ms = 0;
	guint i;

	if (t->claimed_ms > 0)
		return t->claimed_ms;
	for (i = 0; i < t->n_cells; i++)
		ms += axis_test_dvd_vobus_ms(spec->seconds, t->cells[i].first_vobu, t->cells[i].last_vobu);
	return ms;
}

void
axis_test_dvd_spec_one(AxisTestDvdSpec *spec)
{
	guint vobus;

	memset(spec, 0, sizeof(*spec));
	spec->seconds = 6;
	spec->parts = 2;
	spec->n_audio = 2;
	spec->languages[0] = "en";
	spec->languages[1] = "fr";
	vobus = axis_test_dvd_vobus(spec->seconds);
	spec->n_titles = 1;
	spec->titles[0].n_cells = 2;
	spec->titles[0].cells[0].first_vobu = 0;
	spec->titles[0].cells[0].last_vobu = vobus / 2 - 1;
	spec->titles[0].cells[1].first_vobu = vobus / 2;
	spec->titles[0].cells[1].last_vobu = vobus - 1;
}

/* ── Attributes ─────────────────────────────────────────────────── */

/* PAL, MPEG-2, 4:3, 720 wide. */
#define VIDEO_ATTR 0x5000

guint
axis_test_dvd_video_attr(
	gboolean pal,
	gboolean wide,
	guint    size,
	guint    df,
	gboolean bit_rate
){
	/* mpeg_version 1 (MPEG-2), video_format, display_aspect_ratio (0 4:3,
	 * 3 16:9), permitted_df; then cc1, cc2, unknown1, bit_rate,
	 * picture_size, letterboxed, film_mode. */
	return (1u << 14) | ((pal ? 1u : 0u) << 12) | ((wide ? 3u : 0u) << 10) | ((df & 3) << 8) |
		((bit_rate ? 1u : 0u) << 4) | ((size & 3) << 2);
}

static guint
video_attr(const AxisTestDvdSpec *spec)
{
	return spec->video_attr != 0 ? spec->video_attr : VIDEO_ATTR;
}

static void
put_audio_attr(
	GByteArray  *b,
	gsize        at,
	const gchar *language,
	gboolean     lpcm
){
	/* AC-3 (or LPCM, 16 bits), a language when there is one; 48 kHz, two
	 * channels. */
	put8(b, at, (lpcm ? 0x80 : 0x00) | (language != NULL ? 0x04 : 0x00));
	put8(b, at + 1, 0x01);
	if (language != NULL)
		put_text(b, at + 2, language);
	put8(b, at + 5, language != NULL ? 1 : 0);
}

static void
put_subp_attr(
	GByteArray *b,
	gsize       at,
	guint       i
){
	static const gchar *const languages[] = { "en", "de", "es", "it" };

	put8(b, at, 0x01);
	put_text(b, at + 2, languages[i % G_N_ELEMENTS(languages)]);
	put8(b, at + 5, 1);
}

/* A menu unit table at @at: one language unit ("en") with one root menu
 * chain that plays nothing (what libdvdnav's machine expects to find).
 * Returns where it ends. */
static gsize
put_menus(
	GByteArray *b,
	gsize       at
){
	gsize lu = at + 8;
	gsize pgcit = lu + 8;
	gsize pgc = pgcit + 8 + 8;

	put16(b, at, 1);
	put_text(b, lu, "en");
	put8(b, lu + 3, 0x80);
	put32(b, lu + 4, (guint32)(pgcit - at));
	put16(b, pgcit, 1);
	put32(b, pgcit + 8, 0x83000000u);
	put32(b, pgcit + 12, (guint32)(pgc - pgcit));
	ensure(b, pgc + 0xEC);
	put32(b, pgcit + 4, (guint32)(pgc + 0xEC - pgcit - 1));
	put32(b, at + 4, (guint32)(pgc + 0xEC - at - 1));
	return pgc + 0xEC;
}

/* How many programs (chapters) a title has, and the cell each starts at (from
 * 1). */
static guint
programs_of(const AxisTestDvdTitle *t)
{
	return t->programs > 0 && t->programs <= t->n_cells ? t->programs : t->n_cells;
}

static guint
program_entry(
	const AxisTestDvdTitle *t,
	guint                   k
){
	return k * t->n_cells / programs_of(t) + 1;
}

/* ── VIDEO_TS.IFO ───────────────────────────────────────────────── */

GBytes *
axis_test_dvd_vmg_bytes(const AxisTestDvdSpec *spec)
{
	GByteArray *b = g_byte_array_new();
	gsize tt = SECTOR;
	gsize atrt = 2 * SECTOR;
	gsize attributes = atrt + 12;
	guint i;

	put_text(b, 0, "DVDVIDEO-VMG");
	put32(b, 12, 8);		/* the set: IFO 0-3, VOB 4, BUP 5-8 */
	put32(b, 28, 3);
	put8(b, 33, 0x11);
	put16(b, 38, 1);
	put16(b, 40, 1);
	put8(b, 42, 1);
	put16(b, 62, 1);
	put_text(b, 64, "AXIS-TEST");
	put32(b, 128, 2047);
	/* A first-play chain that plays nothing, at 0x400. */
	put32(b, 132, 0x400);
	ensure(b, 0x400 + 0xEC);
	put32(b, 0xC0, 4);
	put32(b, 0xC4, 1);
	put32(b, 0xC8, 3);
	put32(b, 0xD0, 2);
	put16(b, 0x100, video_attr(spec));

	/* The titles. */
	put16(b, tt, spec->n_titles);
	put32(b, tt + 4, spec->tt_last_byte_zero ? 0 : 8 + 12 * spec->n_titles - 1);
	for (i = 0; i < spec->n_titles; i++) {
		const AxisTestDvdTitle *t = &spec->titles[i];
		gsize at = tt + 8 + (gsize)i * 12;

		put8(b, at, t->several_pgcs ? 0x40 : 0x00);
		put8(b, at + 1, MAX(t->angles, 1u));
		put16(b, at + 2, programs_of(t));
		put8(b, at + 6, 1);
		put8(b, at + 7, i + 1);
		put32(b, at + 8, 7);
	}

	/* The title sets' attributes (mandatory for libdvdread). */
	put16(b, atrt, 1);
	put32(b, atrt + 4, 12 + 542 - 1);
	put32(b, atrt + 8, 12);
	put32(b, attributes, 541);
	put16(b, attributes + 264, video_attr(spec));
	put8(b, attributes + 267, spec->n_audio);
	for (i = 0; i < spec->n_audio; i++)
		put_audio_attr(b, attributes + 268 + (gsize)i * 8, spec->languages[i], spec->lpcm);
	put8(b, attributes + 349, spec->n_subp_declared);
	for (i = 0; i < spec->n_subp_declared; i++)
		put_subp_attr(b, attributes + 350 + (gsize)i * 6, i);
	put_menus(b, 3 * SECTOR);
	ensure(b, 4 * SECTOR);
	return g_byte_array_free_to_bytes(b);
}

/* ── VTS_01_0.IFO ───────────────────────────────────────────────── */

static guint32
vobu_end(
	const guint32 *vobus,
	guint          n,
	guint          vobu,
	guint32        title_sectors
){
	return (vobu + 1 < n ? vobus[vobu + 1] : title_sectors) - 1;
}

GBytes *
axis_test_dvd_vts_bytes(
	const AxisTestDvdSpec *spec,
	const guint32         *vobus,
	guint                  n_vobus,
	guint32                title_sectors
){
	GByteArray *b = g_byte_array_new();
	gsize ptt;
	gsize pgcit;
	gsize cadt;
	gsize admap;
	gsize menus;
	gsize at;
	guint cells = 0;
	guint sectors;
	guint i;
	guint k;

	put_text(b, 0, "DVDVIDEO-VTS");
	put8(b, 33, 0x11);
	put32(b, 128, 1023);
	put16(b, 0x200, video_attr(spec));
	put8(b, 0x203, spec->n_audio);
	for (i = 0; i < spec->n_audio; i++)
		put_audio_attr(b, 0x204 + (gsize)i * 8, spec->languages[i], spec->lpcm);
	put8(b, 0x255, spec->n_subp_declared);
	for (i = 0; i < spec->n_subp_declared; i++)
		put_subp_attr(b, 0x256 + (gsize)i * 6, i);
	ensure(b, SECTOR);

	/* The parts of titles: one per cell, the second in another chain for
	 * a title of several. */
	ptt = SECTOR;
	put16(b, ptt, spec->n_titles);
	at = ptt + 8 + 4 * (gsize)spec->n_titles;
	for (i = 0; i < spec->n_titles; i++) {
		const AxisTestDvdTitle *t = &spec->titles[i];

		put32(b, ptt + 8 + (gsize)i * 4, (guint32)(at - ptt));
		for (k = 0; k < programs_of(t); k++) {
			guint pgc = i + 1;

			if (t->several_pgcs && k == 1)
				pgc = (i + 1) % spec->n_titles + 1;
			put16(b, at, pgc);
			put16(b, at + 2, k + 1);
			at += 4;
		}
	}
	put32(b, ptt + 4, spec->ptt_last_byte_zero ? 0 : (guint32)(at - ptt - 1));

	/* The program chains, one per title. */
	pgcit = next_sector(at);
	put16(b, pgcit, spec->n_titles);
	at = pgcit + 8 + 8 * (gsize)spec->n_titles;
	for (i = 0; i < spec->n_titles; i++) {
		const AxisTestDvdTitle *t = &spec->titles[i];
		gsize pgc = at;
		gsize map = 0xEC;
		gsize playback = map + ((t->n_cells + 1) & ~1u);
		gsize position = playback + 24 * (gsize)t->n_cells;

		put32(b, pgcit + 8 + (gsize)i * 8, (0x80u | (i + 1)) << 24);
		put32(b, pgcit + 8 + (gsize)i * 8 + 4, (guint32)(pgc - pgcit));
		put8(b, pgc + 2, programs_of(t));
		put8(b, pgc + 3, t->n_cells);
		put_time(b, pgc + 4, title_ms(spec, t));
		for (k = 0; k < spec->n_audio; k++)
			put16(b, pgc + 0x0C + (gsize)k * 2, 0x8000 | (k << 8));
		for (k = 0; k < G_N_ELEMENTS(spec->subp_control) && k < spec->n_subp_declared; k++)
			put32(b, pgc + 0x1C + (gsize)k * 4, spec->subp_control[k]);
		for (k = 0; k < 16; k++)
			put32(b, pgc + 0xA4 + (gsize)k * 4, 0x00108080 + k * 0x00100000);
		put16(b, pgc + 0xE6, (guint)map);
		put16(b, pgc + 0xE8, (guint)playback);
		put16(b, pgc + 0xEA, (guint)position);
		for (k = 0; k < t->n_cells; k++) {
			const AxisTestDvdCell *c = &t->cells[k];
			gsize cp = pgc + playback + (gsize)k * 24;

			if (k < programs_of(t))
				put8(b, pgc + map + k, program_entry(t, k));
			put8(b, cp, t->interleaved ? 0x04 : 0x00);
			put_time(b, cp + 4, axis_test_dvd_vobus_ms(spec->seconds, c->first_vobu, c->last_vobu));
			put32(b, cp + 8, vobus[c->first_vobu]);
			put32(b, cp + 16, vobus[c->last_vobu]);
			put32(b, cp + 20, vobu_end(vobus, n_vobus, c->last_vobu, title_sectors));
			put16(b, pgc + position + (gsize)k * 4, 1);
			put8(b, pgc + position + (gsize)k * 4 + 3, k + 1);
			cells++;
		}
		at = pgc + position + 4 * (gsize)t->n_cells;
	}
	put32(b, pgcit + 4, (guint32)(at - pgcit - 1));

	/* The cell address table and the VOBU map of the title VOBs. */
	cadt = next_sector(at);
	put16(b, cadt, 1);
	at = cadt + 8;
	for (i = 0; i < spec->n_titles; i++) {
		const AxisTestDvdTitle *t = &spec->titles[i];

		for (k = 0; k < t->n_cells; k++) {
			put16(b, at, 1);
			put8(b, at + 2, k + 1);
			put32(b, at + 4, vobus[t->cells[k].first_vobu]);
			put32(b, at + 8, vobu_end(vobus, n_vobus, t->cells[k].last_vobu, title_sectors));
			at += 12;
		}
	}
	put32(b, cadt + 4, (guint32)(at - cadt - 1));
	admap = next_sector(at);
	put32(b, admap, 4 + 4 * n_vobus - 1);
	for (i = 0; i < n_vobus; i++)
		put32(b, admap + 4 + (gsize)i * 4, vobus[i]);
	menus = next_sector(admap + 4 + 4 * (gsize)n_vobus);
	at = next_sector(put_menus(b, menus));
	ensure(b, at);
	sectors = (guint)(at / SECTOR);

	/* The set: IFO, a one-pack menu VOB, the title VOBs, the backup. */
	put32(b, 12, sectors + 1 + title_sectors + sectors - 1);
	put32(b, 28, sectors - 1);
	put32(b, 0xC0, sectors);
	put32(b, 0xC4, sectors + 1);
	put32(b, 0xC8, (guint32)(ptt / SECTOR));
	put32(b, 0xCC, (guint32)(pgcit / SECTOR));
	put32(b, 0xD0, (guint32)(menus / SECTOR));
	put32(b, 0xE0, (guint32)(cadt / SECTOR));
	put32(b, 0xE4, (guint32)(admap / SECTOR));
	(void)cells;
	return g_byte_array_free_to_bytes(b);
}

/* ── The VOBs ───────────────────────────────────────────────────── */

static gint available_state;	/* 0 not tried, 1 yes, -1 no */
static gchar *cache_dir;
static GHashTable *contents;	/* "<seconds>-<audio>" -> path */

static void
cleanup(void)
{
	g_clear_pointer(&contents, g_hash_table_unref);
	if (cache_dir != NULL)
		axis_test_storage_dir_free(cache_dir);
	cache_dir = NULL;
}

static gboolean
run_ffmpeg(
	const gchar *const *argv,
	gchar             **why
){
	g_autofree gchar *standard_error = NULL;
	g_autoptr(GError) error = NULL;
	gint status = 0;

	if (!g_spawn_sync(NULL, (gchar **)argv, NULL, G_SPAWN_SEARCH_PATH | G_SPAWN_STDOUT_TO_DEV_NULL, NULL, NULL, NULL,
	        &standard_error, &status, &error)) {
		*why = g_strdup(error->message);
		return FALSE;
	}
	if (!g_spawn_check_wait_status(status, NULL)) {
		*why = g_strdup(standard_error != NULL ? standard_error : "?");
		return FALSE;
	}
	return TRUE;
}

/* Muxes @length (seconds, as ffmpeg reads a time) of the content, its
 * sources @sources seconds long, into @path: MPEG-2, @audio AC-3 (or LPCM)
 * streams, the DVD muxer, its clock from its own start. */
static gboolean
mux(
	const gchar  *path,
	const gchar  *length,
	guint         sources,
	guint         audio,
	gboolean      lpcm,
	guint         width,
	guint         height,
	gchar       **why
){
	g_autofree gchar *video = g_strdup_printf("testsrc2=size=%ux%u:rate=25:duration=%u", width, height, sources);
	g_autofree gchar *tone1 = g_strdup_printf("sine=frequency=440:duration=%u", sources);
	g_autofree gchar *tone2 = g_strdup_printf("sine=frequency=660:duration=%u", sources);
	GPtrArray *argv = g_ptr_array_new();
	gboolean ok;

	g_ptr_array_add(argv, "ffmpeg");
	g_ptr_array_add(argv, "-v");
	g_ptr_array_add(argv, "error");
	g_ptr_array_add(argv, "-y");
	g_ptr_array_add(argv, "-f");
	g_ptr_array_add(argv, "lavfi");
	g_ptr_array_add(argv, "-i");
	g_ptr_array_add(argv, video);
	g_ptr_array_add(argv, "-f");
	g_ptr_array_add(argv, "lavfi");
	g_ptr_array_add(argv, "-i");
	g_ptr_array_add(argv, tone1);
	if (audio > 1) {
		g_ptr_array_add(argv, "-f");
		g_ptr_array_add(argv, "lavfi");
		g_ptr_array_add(argv, "-i");
		g_ptr_array_add(argv, tone2);
	}
	g_ptr_array_add(argv, "-map");
	g_ptr_array_add(argv, "0:v");
	g_ptr_array_add(argv, "-map");
	g_ptr_array_add(argv, "1:a");
	if (audio > 1) {
		g_ptr_array_add(argv, "-map");
		g_ptr_array_add(argv, "2:a");
	}
	g_ptr_array_add(argv, "-t");
	g_ptr_array_add(argv, (gpointer)length);
	g_ptr_array_add(argv, "-c:v");
	g_ptr_array_add(argv, "mpeg2video");
	/* (LPCM takes 1.5 Mb/s a stream of the 10 Mb/s a DVD carries.) */
	g_ptr_array_add(argv, "-b:v");
	g_ptr_array_add(argv, lpcm ? "3M" : "4M");
	g_ptr_array_add(argv, "-maxrate");
	g_ptr_array_add(argv, lpcm ? "5M" : "8M");
	g_ptr_array_add(argv, "-bufsize");
	g_ptr_array_add(argv, "1835k");
	g_ptr_array_add(argv, "-g");
	g_ptr_array_add(argv, "12");
	g_ptr_array_add(argv, "-c:a");
	if (lpcm) {
		g_ptr_array_add(argv, "pcm_s16be");
	} else {
		g_ptr_array_add(argv, "ac3");
		g_ptr_array_add(argv, "-b:a");
		g_ptr_array_add(argv, "192k");
	}
	g_ptr_array_add(argv, "-ar");
	g_ptr_array_add(argv, "48000");
	g_ptr_array_add(argv, "-ac");
	g_ptr_array_add(argv, "2");
	g_ptr_array_add(argv, "-f");
	g_ptr_array_add(argv, "dvd");
	g_ptr_array_add(argv, "-muxrate");
	g_ptr_array_add(argv, "10080k");
	g_ptr_array_add(argv, "-packetsize");
	g_ptr_array_add(argv, "2048");
	g_ptr_array_add(argv, (gpointer)path);
	g_ptr_array_add(argv, NULL);
	ok = run_ffmpeg((const gchar *const *)argv->pdata, why);
	g_ptr_array_free(argv, TRUE);
	return ok;
}

/* The MPEG program stream of @seconds with @audio AC-3 (or LPCM) streams,
 * its picture @width x @height.  @restart: its clock starts again at the
 * group of pictures nearest its middle (the frames before and after muxed
 * apart, the sound of each as long as its picture), so that its groups,
 * and the VOBUs, are where they are without it. */
static gchar *
content(
	guint     seconds,
	guint     audio,
	gboolean  lpcm,
	guint     width,
	guint     height,
	gboolean  restart,
	gchar   **why
){
	g_autofree gchar *key = g_strdup_printf("%u-%u-%s-%ux%u%s", seconds, audio, lpcm ? "lpcm" : "ac3", width, height,
		restart ? "-restart" : "");
	g_autofree gchar *path = NULL;
	const gchar *have;

	if (cache_dir == NULL) {
		cache_dir = axis_test_storage_dir_new();
		contents = g_hash_table_new_full(g_str_hash, g_str_equal, g_free, g_free);
		atexit(cleanup);
	}
	have = g_hash_table_lookup(contents, key);
	if (have != NULL)
		return g_strdup(have);
	path = g_strdup_printf("%s/content-%s.vob", cache_dir, key);
	if (!restart) {
		g_autofree gchar *length = g_strdup_printf("%u", seconds);

		if (!mux(path, length, seconds, audio, lpcm, width, height, why))
			return NULL;
	} else {
		guint frames = seconds * AXIS_TEST_DVD_FPS;
		guint first = frames / 2 / AXIS_TEST_DVD_GOP_FRAMES * AXIS_TEST_DVD_GOP_FRAMES;
		g_autofree gchar *one = g_strdup_printf("%s/content-%s-1.vob", cache_dir, key);
		g_autofree gchar *two = g_strdup_printf("%s/content-%s-2.vob", cache_dir, key);
		g_autofree gchar *length_one = g_strdup_printf("%u.%02u", first / AXIS_TEST_DVD_FPS,
			first % AXIS_TEST_DVD_FPS * 100 / AXIS_TEST_DVD_FPS);
		g_autofree gchar *length_two = g_strdup_printf("%u.%02u", (frames - first) / AXIS_TEST_DVD_FPS,
			(frames - first) % AXIS_TEST_DVD_FPS * 100 / AXIS_TEST_DVD_FPS);
		g_autofree gchar *a = NULL;
		g_autofree gchar *b = NULL;
		g_autoptr(GError) error = NULL;
		gsize a_length = 0;
		gsize b_length = 0;
		GString *both;
		gboolean written;

		g_assert_cmpuint(first, >, 0);
		if (!mux(one, length_one, seconds, audio, lpcm, width, height, why) ||
		    !mux(two, length_two, seconds, audio, lpcm, width, height, why))
			return NULL;
		g_assert_true(g_file_get_contents(one, &a, &a_length, NULL));
		g_assert_true(g_file_get_contents(two, &b, &b_length, NULL));
		both = g_string_new_len(a, (gssize)a_length);
		g_string_append_len(both, b, (gssize)b_length);
		written = g_file_set_contents(path, both->str, (gssize)both->len, &error);
		g_string_free(both, TRUE);
		(void)g_unlink(one);
		(void)g_unlink(two);
		if (!written) {
			*why = g_strdup(error->message);
			return NULL;
		}
	}
	g_hash_table_insert(contents, g_strdup(key), g_strdup(path));
	return g_steal_pointer(&path);
}

gboolean
axis_test_dvd_available(void)
{
	g_autofree gchar *ffmpeg = NULL;
	g_autofree gchar *ffprobe = NULL;
	g_autofree gchar *made = NULL;
	g_autofree gchar *why = NULL;

	if (available_state != 0)
		return available_state > 0;
	ffmpeg = g_find_program_in_path("ffmpeg");
	ffprobe = g_find_program_in_path("ffprobe");
	if (ffmpeg == NULL || ffprobe == NULL) {
		available_state = -1;
		return FALSE;
	}
	made = content(6, 2, FALSE, 720, 576, FALSE, &why);
	if (made == NULL)
		g_message("ffmpeg cannot make a DVD's VOB here: %s", why);
	available_state = made != NULL ? 1 : -1;
	return available_state > 0;
}

/* Where each pack's first PES packet starts (after the pack header and a
 * system header), and its stream id. */
static gboolean
pack_pes(
	const guint8 *pack,
	gsize        *pes,
	guint        *id
){
	gsize at;

	if (pack[0] != 0 || pack[1] != 0 || pack[2] != 1 || pack[3] != 0xBA)
		return FALSE;
	at = 14 + (pack[13] & 7);
	if (pack[at] == 0 && pack[at + 1] == 0 && pack[at + 2] == 1 && pack[at + 3] == 0xBB)
		at += 6 + (((gsize)pack[at + 4] << 8) | pack[at + 5]);
	if (at + 7 > SECTOR || pack[at] != 0 || pack[at + 1] != 0 || pack[at + 2] != 1)
		return FALSE;
	*pes = at;
	*id = pack[at + 3];
	return TRUE;
}

/* One pack of padding, as a menu VOB of nothing. */
static void
padding_pack(guint8 pack[SECTOR])
{
	static const guint8 header[14] = {
		0x00, 0x00, 0x01, 0xBA, 0x44, 0x00, 0x04, 0x00, 0x04, 0x01, 0x01, 0x89, 0xC3, 0xF8
	};

	memset(pack, 0xFF, SECTOR);
	memcpy(pack, header, sizeof(header));
	pack[14] = 0x00;
	pack[15] = 0x00;
	pack[16] = 0x01;
	pack[17] = 0xBE;
	pack[18] = (SECTOR - 20) >> 8;
	pack[19] = (SECTOR - 20) & 0xFF;
}

static void
write_bytes(
	const gchar *dir,
	const gchar *name,
	const void  *data,
	gsize        length
){
	g_autofree gchar *path = g_build_filename(dir, name, NULL);
	g_autoptr(GError) error = NULL;

	if (!g_file_set_contents(path, data, (gssize)length, &error))
		g_error("cannot write %s: %s", path, error->message);
}

gchar *
axis_test_dvd_write(
	const gchar           *dir,
	const AxisTestDvdSpec *spec
){
	g_autofree gchar *source = NULL;
	g_autofree gchar *why = NULL;
	g_autofree gchar *data = NULL;
	g_autofree gchar *folder = g_build_filename(dir, "VIDEO_TS", NULL);
	g_autoptr(GArray) vobus = g_array_new(FALSE, FALSE, sizeof(guint32));
	g_autoptr(GBytes) vmg = NULL;
	g_autoptr(GBytes) vts = NULL;
	guint8 padding[SECTOR];
	gsize length = 0;
	guint32 sectors;
	guint parts = CLAMP(spec->parts, 1u, 3u);
	guint i;

	g_assert_true(axis_test_dvd_available());
	source = content(spec->seconds, CLAMP(spec->n_audio, 1u, 2u), spec->lpcm, spec->width != 0 ? spec->width : 720,
		spec->height != 0 ? spec->height : 576, spec->restart, &why);
	if (source == NULL)
		g_error("ffmpeg could not make the VOBs: %s", why);
	g_assert_true(g_file_get_contents(source, &data, &length, NULL));
	g_assert_cmpuint(length % SECTOR, ==, 0);
	sectors = (guint32)(length / SECTOR);
	for (i = 0; i < sectors; i++) {
		guint8 *pack = (guint8 *)data + (gsize)i * SECTOR;
		gsize pes = 0;
		guint id = 0;

		if (!pack_pes(pack, &pes, &id))
			continue;
		if (id == 0xBF)
			g_array_append_val(vobus, i);
		else if (spec->scrambled && (id == 0xBD || (id >= 0xC0 && id <= 0xEF)) && (pack[pes + 6] & 0xC0) == 0x80)
			pack[pes + 6] |= 0x10;
	}
	g_assert_cmpuint(vobus->len, ==, axis_test_dvd_vobus(spec->seconds));
	g_assert_cmpuint(g_array_index(vobus, guint32, 0), ==, 0);

	g_assert_cmpint(g_mkdir_with_parents(folder, 0755), ==, 0);
	vmg = axis_test_dvd_vmg_bytes(spec);
	vts = axis_test_dvd_vts_bytes(spec, (const guint32 *)vobus->data, vobus->len, sectors);
	padding_pack(padding);
	write_bytes(folder, "VIDEO_TS.IFO", g_bytes_get_data(vmg, NULL), g_bytes_get_size(vmg));
	write_bytes(folder, "VIDEO_TS.BUP", g_bytes_get_data(vmg, NULL), g_bytes_get_size(vmg));
	write_bytes(folder, "VIDEO_TS.VOB", padding, SECTOR);
	write_bytes(folder, "VTS_01_0.IFO", g_bytes_get_data(vts, NULL), g_bytes_get_size(vts));
	write_bytes(folder, "VTS_01_0.BUP", g_bytes_get_data(vts, NULL), g_bytes_get_size(vts));
	write_bytes(folder, "VTS_01_0.VOB", padding, SECTOR);
	for (i = 0; i < parts; i++) {
		guint32 from = (guint32)((guint64)sectors * i / parts);
		guint32 to = (guint32)((guint64)sectors * (i + 1) / parts);
		g_autofree gchar *name = g_strdup_printf("VTS_01_%u.VOB", i + 1);

		write_bytes(folder, name, data + (gsize)from * SECTOR, (gsize)(to - from) * SECTOR);
	}
	return g_steal_pointer(&folder);
}
