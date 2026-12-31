/*
 * test-music-fix.c - Fix tags: the comparison of an album's tags with what
 * Axis would write, on files made here, with a real database
 * SPDX-License-Identifier: AGPL-3.0-or-later
 *
 * (add-music-module, stage 6, task 8.4: the comparison, and the job that walks
 * a plan's albums.)  The album is
 * "Copperfen Nights" by Bo Sample with two releases: its first, of three
 * tracks, to which the files are matched, and a later one with a fourth.  Its
 * rows are written by SQL, as an import and recognition would leave them, and
 * nothing is asked of MusicBrainz.  Every comparison of these tests, whatever
 * it is about, is held to one rule: the files, their folder and their times
 * are the same after it (compare()).  Each title, name and id is made up.
 */

#ifndef _GNU_SOURCE
#define _GNU_SOURCE
#endif

#include <errno.h>
#include <fcntl.h>
#include <glib.h>
#include <glib/gstdio.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/syscall.h>
#include <unistd.h>

#include "axis-test-books.h"
#include "axis-test-case.h"
#include "axis-test-jobs.h"
#include "axis-test-library.h"
#include "core/axis-data-dir.h"
#include "core/axis-module-state.h"
#include "download/axis-download.h"
#include "import/axis-import.h"
#include "indexer/axis-indexer.h"
#include "jobs/axis-job-error.h"
#include "jobs/axis-job-lifecycle.h"
#include "jobs/axis-job-private.h"
#include "jobs/axis-job-queue.h"
#include "meta/axis-meta.h"
#include "modules/music/axis-music.h"
#include "modules/music/axis-music-fix-private.h"
#include "modules/music/axis-music-tag.h"
#include "storage/axis-storage.h"

#define FOLDER "Bo Sample/Copperfen Nights (2019)"
#define SONGS 3

/* The ids of the album's first release, its second and one Axis does not
 * know. */
#define FIRST   "11111111-0000-4000-8000-000000000001"
#define SECOND  "11111111-0000-4000-8000-000000000002"
#define UNKNOWN "11111111-0000-4000-8000-000000000009"
#define GROUP   "22222222-0000-4000-8000-000000000001"

typedef struct
{
	AxisTestLibrary    *t;
	gchar              *disk;
	gchar              *folder;	/* the album's, on the disk */
	gint64              root_id;
	AxisDataDir        *data;
	AxisSettings       *settings;
	AxisMeta           *meta;
	AxisMusic          *music;
	AxisModuleRegistry *registry;
	AxisIndexers       *indexers;
	AxisDownloads      *downloads;
	AxisMusicFixHooks   hooks;
	gint64              compared;	/* the album's row in the last plan */
	gint                locked;	/* (atomic) */
	AxisJobContext     *context;	/* of the job that runs now */
	AxisJobQueue       *queue;
	gint64              job;
	const gchar        *end;	/* SQL that ends the others' work */
	gchar              *said;
	gint64              ended_at;
	gint64              looked_at;
	void              (*handled)(gpointer fixture);	/* after a job's handler, before its end is recorded */
} Fixture;

static AxisModuleInfo meta_stand_in;

/* (The tests do not wait for the disk's other readers.) */
static void
no_rest(gpointer data, gint64 us)
{
	(void)data;
	(void)us;
}

static void
fixture_setup(Fixture *fx, gconstpointer data)
{
	g_autoptr(GError) error = NULL;
	g_autofree gchar *path = NULL;
	gint64 volume;

	(void)data;
	memset(fx, 0, sizeof(*fx));
	axis_test_log_init();
	axis_test_log_reset();
	fx->t = axis_test_library_new(8);
	if (fx->t == NULL)
		return;
	fx->disk = axis_test_library_disk(fx->t, "disk1");
	volume = axis_test_library_add_volume(fx->t, fx->disk, "Disk one");
	fx->root_id = axis_test_library_add_root(fx->t, volume, fx->disk, "music", AXIS_MEDIA_MUSIC);
	fx->folder = g_build_filename(fx->disk, "music", FOLDER, NULL);
	path = g_build_filename(fx->t->dir, "data", NULL);
	fx->data = axis_data_dir_open(path, &error);
	g_assert_no_error(error);
	fx->settings = axis_settings_new();
	fx->meta = axis_meta_new(fx->t->pool, fx->settings, fx->data, &error);
	g_assert_no_error(error);
	fx->indexers = axis_indexers_new(fx->t->pool, fx->settings);
	fx->downloads = axis_downloads_new(fx->t->pool, fx->t->storage, fx->settings);
	fx->music = axis_music_new(fx->t->pool, fx->settings, fx->meta, fx->indexers, fx->downloads, fx->t->storage);
	fx->registry = axis_module_registry_new();
	meta_stand_in.id = AXIS_META_MODULE_ID;
	meta_stand_in.name = "Metadata";
	g_assert_true(axis_module_registry_register(fx->registry, &meta_stand_in, NULL, &error));
	axis_test_books_register_dependencies(fx->registry);
	g_assert_true(axis_module_registry_register(fx->registry, axis_music_get_module(), fx->music, &error));
	g_assert_true(axis_settings_add_table(fx->settings, AXIS_IMPORT_MODULE_ID, axis_import_get_setting_table(),
	        &error));
	g_assert_true(axis_settings_add_modules(fx->settings, fx->registry, &error));
	g_assert_true(axis_settings_load(fx->settings, fx->t->pool, &error));
	g_assert_true(axis_settings_set(fx->t->settings, AXIS_STORAGE_SETTING_READ_ONLY, "false", &error));
	g_assert_no_error(error);
	/* (The scratch directory may be on any filesystem.) */
	fx->hooks.fs_type = 0xef53;
	fx->hooks.rest = no_rest;
	axis_music_fix_set_hooks(fx->music, &fx->hooks);
}

static void
fixture_teardown(Fixture *fx, gconstpointer data)
{
	(void)data;
	if (fx->t == NULL) {
		axis_test_log_reset();
		return;
	}
	axis_music_stop(fx->music);
	axis_downloads_stop(fx->downloads);
	axis_indexers_stop(fx->indexers);
	axis_meta_stop(fx->meta);
	while (g_main_context_iteration(NULL, FALSE))
		;
	axis_module_registry_free(fx->registry);
	axis_music_unref(fx->music);
	axis_downloads_unref(fx->downloads);
	axis_indexers_unref(fx->indexers);
	axis_meta_unref(fx->meta);
	axis_settings_unref(fx->settings);
	axis_data_dir_unref(fx->data);
	g_free(fx->said);
	g_free(fx->folder);
	g_free(fx->disk);
	axis_test_library_free(fx->t);
	axis_test_log_reset();
}

AXIS_TEST_DB_CASES(Fixture, fx->t != NULL)

/* ── Making files (as tests/test-music-tag.c makes them) ────────── */

static void
put32(
	GByteArray *b,
	guint32     v
){
	guint8 p[4] = { (guint8)(v >> 24), (guint8)(v >> 16), (guint8)(v >> 8), (guint8)v };

	g_byte_array_append(b, p, 4);
}

static void
put32le(
	GByteArray *b,
	guint32     v
){
	guint8 p[4] = { (guint8)v, (guint8)(v >> 8), (guint8)(v >> 16), (guint8)(v >> 24) };

	g_byte_array_append(b, p, 4);
}

static void
put_safe(
	GByteArray *b,
	guint32     v
){
	guint8 p[4] = { (guint8)((v >> 21) & 0x7f), (guint8)((v >> 14) & 0x7f), (guint8)((v >> 7) & 0x7f),
		(guint8)(v & 0x7f) };

	g_byte_array_append(b, p, 4);
}

static void
put_str(
	GByteArray  *b,
	const gchar *s
){
	g_byte_array_append(b, (const guint8 *)s, (guint)strlen(s));
}

/* Made-up bytes, the same for the same @seed. */
static void
put_noise(
	GByteArray *b,
	gsize       n,
	guint32     seed
){
	gsize i;

	for (i = 0; i < n; i++) {
		guint8 c;

		seed = seed * 1103515245u + 12345u;
		c = (guint8)(seed >> 16);
		g_byte_array_append(b, &c, 1);
	}
}

/* An ID3v2 frame of @version (3 or 4): @id, @data of @n bytes, the flag
 * bytes @status and @format. */
static void
frame_flags(
	GByteArray   *b,
	guint         version,
	const gchar  *id,
	const void   *data,
	gsize         n,
	guint8        status,
	guint8        format
){
	guint8 f[2] = { status, format };

	g_byte_array_append(b, (const guint8 *)id, 4);
	if (version == 4)
		put_safe(b, (guint32)n);
	else
		put32(b, (guint32)n);
	g_byte_array_append(b, f, 2);
	g_byte_array_append(b, data, (guint)n);
}

static void
frame(
	GByteArray  *b,
	guint        version,
	const gchar *id,
	const void  *data,
	gsize        n
){
	frame_flags(b, version, id, data, n, 0, 0);
}

/* A text frame of @enc 0 (ISO-8859-1) or 3 (UTF-8). */
static void
text(
	GByteArray  *b,
	guint        version,
	const gchar *id,
	guint8       enc,
	const gchar *value
){
	g_autoptr(GByteArray) d = g_byte_array_new();

	g_byte_array_append(d, &enc, 1);
	put_str(d, value);
	frame(b, version, id, d->data, d->len);
}

static void
txxx(
	GByteArray  *b,
	guint        version,
	const gchar *desc,
	const gchar *value
){
	g_autoptr(GByteArray) d = g_byte_array_new();

	g_byte_array_append(d, (const guint8 *)"", 1);
	g_byte_array_append(d, (const guint8 *)desc, (guint)strlen(desc) + 1);
	put_str(d, value);
	frame(b, version, "TXXX", d->data, d->len);
}

/* A tag of @version and @flags around @frames, with 64 bytes of padding. */
static void
id3(
	GByteArray *b,
	guint       version,
	guint8      flags,
	GByteArray *frames
){
	guint8 h[6] = { 'I', 'D', '3', (guint8)version, 0, flags };

	g_byte_array_append(b, h, 6);
	put_safe(b, frames->len + 64);
	g_byte_array_append(b, frames->data, frames->len);
	g_byte_array_set_size(b, b->len + 64);
	memset(b->data + b->len - 64, 0, 64);
}

/* @n MPEG-1 Layer III frames of 417 bytes (128 kbit/s, 44.1 kHz), made-up
 * bytes after each header. */
static void
mpeg_frames(
	GByteArray *b,
	guint       n,
	guint32     seed
){
	static const guint8 h[4] = { 0xff, 0xfb, 0x90, 0x64 };
	guint i;

	for (i = 0; i < n; i++) {
		g_byte_array_append(b, h, 4);
		put_noise(b, 413, seed + i);
	}
}

/* An APEv2 tag of a title and MP3Gain's item: header, items, footer. */
static void
apev2(GByteArray *b)
{
	static const gchar *const items[][2] = { { "MP3GAIN_MINMAX", "112,201" },
		{ "Title", "Old Title" } };
	g_autoptr(GByteArray) body = g_byte_array_new();
	guint i;
	guint pass;

	for (i = 0; i < G_N_ELEMENTS(items); i++) {
		put32le(body, (guint32)strlen(items[i][1]));
		put32le(body, 0);
		g_byte_array_append(body, (const guint8 *)items[i][0], (guint)strlen(items[i][0]) + 1);
		put_str(body, items[i][1]);
	}
	for (pass = 0; pass < 2; pass++) {
		put_str(b, "APETAGEX");
		put32le(b, 2000);
		put32le(b, body->len + 32);
		put32le(b, G_N_ELEMENTS(items));
		put32le(b, pass == 0 ? 0xa0000000u : 0x80000000u);
		g_byte_array_set_size(b, b->len + 8);
		memset(b->data + b->len - 8, 0, 8);
		if (pass == 0)
			g_byte_array_append(b, body->data, body->len);
	}
}

static void
id3v1(GByteArray *b)
{
	guint8 v1[128];

	memset(v1, 0, sizeof(v1));
	memcpy(v1, "TAGOld Title From Version One", 29);
	v1[127] = 12;
	g_byte_array_append(b, v1, sizeof(v1));
}

/* FLAC's CRC-8 of a frame header (x^8 + x^2 + x + 1), written here from the
 * format's description. */
static guint8
header_crc(
	const guint8 *p,
	gsize         n
){
	guint crc = 0;
	gsize i;
	guint bit;

	for (i = 0; i < n; i++) {
		crc ^= p[i];
		for (bit = 0; bit < 8; bit++)
			crc = (crc & 0x80) != 0 ? ((crc << 1) ^ 0x07) & 0xff : (crc << 1) & 0xff;
	}
	return (guint8)crc;
}

/* A FLAC frame's header as STREAMINFO below says: a fixed block of 4,096
 * samples, 44.1 kHz, two channels apart, 16 bits, frame @number (< 128),
 * its CRC-8. */
static void
flac_header(
	GByteArray *b,
	guint8      number
){
	guint8 h[6] = { 0xff, 0xf8, 0xc9, 0x18, number, 0 };

	h[5] = header_crc(h, 5);
	g_byte_array_append(b, h, 6);
}

/* A FLAC file: "fLaC", a STREAMINFO block of made-up bytes, @blocks (each
 * its type, then its body), FLAC frames of made-up bytes after valid
 * headers. */
static GByteArray *
flac_of(GPtrArray *blocks)
{
	GByteArray *b = g_byte_array_new();
	guint8 info[34];
	guint i;

	memset(info, 0, sizeof(info));
	info[0] = 0x10;
	info[2] = 0x10;
	info[10] = 0x0a;
	info[11] = 0xc4;
	info[12] = 0x42;
	info[13] = 0xf0;
	for (i = 18; i < 34; i++)
		info[i] = (guint8)(i * 7);
	put_str(b, "fLaC");
	g_byte_array_append(b, (const guint8 *)(blocks->len == 0 ? "\x80\0\0\x22" : "\0\0\0\x22"), 4);
	g_byte_array_append(b, info, sizeof(info));
	for (i = 0; i < blocks->len; i++) {
		GByteArray *block = g_ptr_array_index(blocks, i);
		guint8 h[4];
		guint32 len = block->len - 1;

		h[0] = (guint8)(block->data[0] | (i + 1 == blocks->len ? 0x80 : 0));
		h[1] = (guint8)(len >> 16);
		h[2] = (guint8)(len >> 8);
		h[3] = (guint8)len;
		g_byte_array_append(b, h, 4);
		g_byte_array_append(b, block->data + 1, len);
	}
	for (i = 0; i < 20; i++) {
		flac_header(b, (guint8)i);
		put_noise(b, 598, 77 + i);
	}
	return b;
}

/* A comment block's body: @vendor and @entries ("NAME=value"), ended by
 * %NULL. */
static GByteArray *
comments_of(
	const gchar        *vendor,
	const gchar *const *entries
){
	GByteArray *b = g_byte_array_new();
	guint n = g_strv_length((gchar **)entries);
	guint8 type = 4;
	guint i;

	g_byte_array_append(b, &type, 1);
	put32le(b, (guint32)strlen(vendor));
	put_str(b, vendor);
	put32le(b, n);
	for (i = 0; i < n; i++) {
		put32le(b, (guint32)strlen(entries[i]));
		put_str(b, entries[i]);
	}
	return b;
}

/* ── The album ──────────────────────────────────────────────────── */

static void
sql(
	Fixture     *fx,
	const gchar *statement
){
	g_free(axis_test_db_query(fx->t->db, statement));
}

/* The first column of the first row is @expected. */
static void
assert_q(
	Fixture     *fx,
	const gchar *expected,
	const gchar *statement
){
	g_autofree gchar *got = axis_test_db_query(fx->t->db, statement);

	if (g_strcmp0(got, expected) != 0)
		g_test_message("of: %s", statement);
	g_assert_cmpstr(got, ==, expected);
}

/* An MP3 of ID3v2.3 as an old tagger left it, without audio: @release
 * (nullable) is the release it names, @title and @track are its own. */
static GByteArray *
old_frames(
	const gchar *title,
	const gchar *track,
	const gchar *release
){
	GByteArray *f = g_byte_array_new();

	text(f, 3, "TIT2", 0, title);
	text(f, 3, "TPE1", 0, "Bo Sample");
	text(f, 3, "TALB", 0, "Old Album");
	text(f, 3, "TRCK", 0, track);
	text(f, 3, "TCON", 0, "Folk");
	if (release != NULL)
		txxx(f, 3, "MusicBrainz Album Id", release);
	return f;
}

static GByteArray *
mp3_of(GByteArray *frames)
{
	GByteArray *b = g_byte_array_new();

	id3(b, 3, 0, frames);
	mpeg_frames(b, 12, 5);
	return b;
}

static GByteArray *
mp3_24_of(GByteArray *frames)
{
	GByteArray *b = g_byte_array_new();

	id3(b, 4, 0, frames);
	mpeg_frames(b, 12, 5);
	return b;
}

/* A FLAC file of @entries. */
static GByteArray *
flac_with(const gchar *const *entries)
{
	g_autoptr(GPtrArray) blocks = g_ptr_array_new_with_free_func((GDestroyNotify)g_byte_array_unref);

	g_ptr_array_add(blocks, comments_of("Example encoder 1.0", entries));
	return flac_of(blocks);
}

static void
put_file(
	Fixture    *fx,
	guint       n,
	const gchar *ext,
	GByteArray *bytes
){
	g_autofree gchar *name = g_strdup_printf("%s/0%u.%s", fx->folder, n, ext);
	g_autoptr(GError) error = NULL;

	g_assert_cmpint(g_mkdir_with_parents(fx->folder, 0755), ==, 0);
	g_assert_true(g_file_set_contents(name, (const gchar *)bytes->data, (gssize)bytes->len, &error));
	g_assert_no_error(error);
	g_assert_cmpint(g_chmod(name, 0644), ==, 0);
}

/* The song @n as put_songs() names it. */
static gchar *
path_of(
	Fixture *fx,
	guint    n
){
	return g_strdup_printf("%s/0%u.mp3", fx->folder, n);
}

/* The three songs, each naming its release of @releases (nullable). */
static void
put_songs(
	Fixture            *fx,
	const gchar *const  releases[SONGS]
){
	static const gchar *const titles[SONGS] = { "Lantern Song", "paper  harbour", "Quite Engine" };
	guint i;

	for (i = 0; i < SONGS; i++) {
		g_autofree gchar *track = g_strdup_printf("%u/9", i + 1);
		g_autoptr(GByteArray) frames = old_frames(titles[i], track, releases[i]);
		g_autoptr(GByteArray) bytes = mp3_of(frames);

		put_file(fx, i + 1, "mp3", bytes);
	}
}

/* The album in the store, its files scanned and matched to its first
 * release, and recognition's record of its folder: how the release was
 * chosen is @how, @apart and the releases @fits (SQL). */
static void
make_album(
	Fixture     *fx,
	const gchar *how,
	const gchar *apart,
	const gchar *fits
){
	g_autofree gchar *unit = NULL;
	g_autoptr(AxisScanResult) scan = NULL;

	sql(fx, "INSERT INTO meta_music_artist (mbid, name) VALUES ('33333333-0000-4000-8000-000000000001', 'Bo Sample');"
		"INSERT INTO meta_title (kind, provider, provider_id, title, year) VALUES ('album', 'musicbrainz', '" GROUP "',"
		" 'Copperfen Nights', 2019);"
		"INSERT INTO meta_music_group (title_id, primary_type, releases_fetched_at, releases_whole)"
		" SELECT id, 'album', now(), true FROM meta_title;"
		"INSERT INTO meta_music_credit (title_id, artist_id, position) SELECT t.id, a.id, 0 FROM meta_title t,"
		" meta_music_artist a;"
		"INSERT INTO meta_music_release (title_id, mbid, title, status, release_date, date_precision, country, barcode,"
		" label, catalogue, media_count, track_count) SELECT t.id, x.mbid, 'Copperfen Nights', 'official', x.day, 'day',"
		" 'GB', x.barcode, 'Example Records', x.cat, 1, x.n FROM meta_title t, (VALUES ('" FIRST "', date '2019-03-01',"
		" '0000000000017', 'EX 1', 3), ('" SECOND "', date '2020-05-02', '0000000000024', 'EX 2', 4))"
		" x(mbid, day, barcode, cat, n) ORDER BY x.n;"
		"INSERT INTO meta_music_medium (release_id, position, format, track_count) SELECT id, 1, 'CD', track_count"
		" FROM meta_music_release;"
		"INSERT INTO meta_music_recording (mbid, title, length_ms) SELECT '44444444-0000-4000-8000-00000000000' || n,"
		" (ARRAY['Lantern Song', 'Paper Harbour', 'Quiet Engine', 'Extra Verse'])[n], 100000 + 40000 * n"
		" FROM generate_series(1, 4) n;"
		"INSERT INTO meta_music_track (release_id, medium, position, mbid, title, length_ms, recording_id)"
		" SELECT r.id, 1, n, '55555555-0000-4000-800' || (r.track_count - 3) || '-00000000000' || n, c.title, c.length_ms,"
		" c.id FROM meta_music_release r, generate_series(1, 4) n JOIN meta_music_recording c"
		" ON right(c.mbid, 1) = n::text WHERE n <= r.track_count;"
		"INSERT INTO music_album (title_id, profile_id) SELECT t.id, (SELECT min(id) FROM music_profile)"
		" FROM meta_title t");
	scan = axis_test_library_scan(fx->t, fx->root_id);
	sql(fx, "INSERT INTO music_file (album_id, file_id, track_id, recording_id, format, codec, length_ms, came)"
		" SELECT a.id, f.id, t.id, t.recording_id, substring(f.rel_path FROM '[^.]*$'),"
		" substring(f.rel_path FROM '[^.]*$'), t.length_ms + 40, 'identify' FROM music_album a, library_file f"
		" JOIN meta_music_track t ON t.position::text = substring(f.rel_path FROM '0([1-9])[.][a-z0-9]+$')"
		" JOIN meta_music_release r ON r.id = t.release_id AND r.mbid = '" FIRST "';"
		/* (Titles as recognition read them, for what it finds again.) */
		"INSERT INTO music_disk_file (file_id, size, mtime_sec, mtime_nsec, inode, ok, codec, duration_ms, title,"
		" artist, album_artist, album, track, track_total) SELECT f.id, f.size, f.mtime_sec, f.mtime_nsec, f.inode, true, m.codec,"
		" m.length_ms, t.title, 'Bo Sample', 'Bo Sample', 'Copperfen Nights', t.position, 3 FROM music_file m"
		" JOIN library_file f ON f.id = m.file_id JOIN meta_music_track t ON t.id = m.track_id");
	unit = g_strdup_printf("INSERT INTO music_disk_unit (root_id, path, shown, stamp, kind, files, file_ids,"
		" files_read, state, album_id, title_id, release_id, release_how, release_apart, release_fits,"
		" release_fits_whole) SELECT f.root_id, '" FOLDER "', '" FOLDER "', repeat('0', 64), 'album', count(*),"
		" array_agg(f.id), true, 'sure', a.id, a.title_id, (SELECT id FROM meta_music_release WHERE mbid = '" FIRST "'),"
		" %s, %s, ARRAY(SELECT id FROM meta_music_release WHERE %s ORDER BY id), %s FROM library_file f, music_album a"
		" GROUP BY f.root_id, a.id, a.title_id", how, apart, fits, strcmp(how, "NULL") == 0 ? "false" : "true");
	sql(fx, unit);
}

/* A scan of the files as they are now, which recognition has read again. */
static void
scan_again(Fixture *fx)
{
	g_autoptr(AxisScanResult) scan = axis_test_library_scan(fx->t, fx->root_id);

	sql(fx, "UPDATE music_disk_file m SET size = f.size, inode = f.inode, mtime_sec = f.mtime_sec,"
		" mtime_nsec = f.mtime_nsec FROM library_file f WHERE f.id = m.file_id");
}

/* The FLAC file of @entries in the place of the song @n's MP3, before the
 * album is made. */
static void
put_flac(
	Fixture            *fx,
	guint               n,
	const gchar *const *entries
){
	g_autoptr(GByteArray) bytes = flac_with(entries);
	g_autofree gchar *mp3 = g_strdup_printf("%s/0%u.mp3", fx->folder, n);

	g_assert_cmpint(g_unlink(mp3), ==, 0);
	put_file(fx, n, "flac", bytes);
}

/* What recognition reads of the files' release ids, as they are in them. */
static void
record_releases(
	Fixture            *fx,
	const gchar *const  releases[SONGS]
){
	guint i;

	for (i = 0; i < SONGS; i++) {
		g_autofree gchar *statement = releases[i] == NULL ? NULL : g_strdup_printf("UPDATE music_disk_file m"
			" SET release_id = '%s' FROM library_file f WHERE f.id = m.file_id AND f.rel_path LIKE '%%/0%u.%%'",
			releases[i], i + 1);

		if (statement != NULL)
			sql(fx, statement);
	}
}

static const gchar *const no_release[SONGS] = { NULL, NULL, NULL };
static const gchar *const first_release[SONGS] = { FIRST, FIRST, FIRST };

/* An album whose release a person chose, so that every fact is written. */
static void
make_chosen(Fixture *fx)
{
	make_album(fx, "'best_fit'", "NULL", "true");
	sql(fx, "UPDATE music_album SET chosen_release_id = (SELECT id FROM meta_music_release WHERE mbid = '" FIRST "')");
}

/* ── Comparing ──────────────────────────────────────────────────── */

/* Everything of @dir and what is in it that a write would change. */
static gchar *
tree(const gchar *dir)
{
	g_autoptr(GDir) names = g_dir_open(dir, 0, NULL);
	g_autoptr(GPtrArray) list = g_ptr_array_new_with_free_func(g_free);
	GString *out = g_string_new(NULL);
	const gchar *name;
	guint i;

	g_ptr_array_add(list, g_strdup("."));
	while (names != NULL && (name = g_dir_read_name(names)) != NULL)
		g_ptr_array_add(list, g_strdup(name));
	g_ptr_array_sort_values(list, (GCompareFunc)g_strcmp0);
	for (i = 0; i < list->len; i++) {
		g_autofree gchar *path = g_build_filename(dir, g_ptr_array_index(list, i), NULL);
		g_autofree gchar *bytes = NULL;
		g_autofree gchar *sum = NULL;
		gsize length = 0;
		struct stat st;

		if (g_lstat(path, &st) != 0)
			continue;
		if (S_ISREG(st.st_mode) && g_file_get_contents(path, &bytes, &length, NULL))
			sum = g_compute_checksum_for_data(G_CHECKSUM_SHA256, (const guchar *)bytes, length);
		g_string_append_printf(out, "%s %" G_GUINT64_FORMAT " %o %u %u %ld %ld.%09ld %ld.%09ld %s\n",
			(const gchar *)g_ptr_array_index(list, i), (guint64)st.st_ino, st.st_mode, st.st_uid, st.st_gid,
			(long)st.st_nlink, (long)st.st_mtim.tv_sec, st.st_mtim.tv_nsec, (long)st.st_ctim.tv_sec, st.st_ctim.tv_nsec,
			sum != NULL ? sum : "-");
	}
	return g_string_free(out, FALSE);
}

/* The plan of the album @album alone, asked for by @by: its row there. */
static gboolean
plan_album(
	Fixture      *fx,
	gint64        album,
	const gchar  *by,
	GError      **error
){
	gint64 plan = 0;

	if (!axis_music_fix_plan(fx->music, AXIS_MUSIC_FIX_SCOPE_ALBUM, album, by, &plan, error))
		return FALSE;
	fx->compared = axis_test_library_n(fx->t, "SELECT id FROM music_tag_album WHERE plan_id = %" G_GINT64_FORMAT, plan);
	return TRUE;
}

/* The album compared, which changes nothing on the disk. */
static void
compare(Fixture *fx)
{
	const gint64 album = axis_test_library_n(fx->t, "SELECT id FROM music_album");
	g_autofree gchar *before = tree(fx->folder);
	g_autofree gchar *after = NULL;
	g_autoptr(GError) error = NULL;
	gboolean ok;

	g_assert_false(axis_music_fix_tags(fx->music));
	ok = plan_album(fx, album, "alice", &error);
	g_assert_no_error(error);
	g_assert_true(ok);
	ok = axis_music_fix_compare(fx->music, fx->compared, NULL, &error);
	g_assert_no_error(error);
	g_assert_true(ok);
	after = tree(fx->folder);
	g_assert_cmpstr(after, ==, before);
}

/* The album's state, its reason and the rule by which its release is
 * certain. */
static void
assert_album(
	Fixture     *fx,
	const gchar *expected
){
	g_autofree gchar *got = axis_test_library_q(fx->t, "SELECT concat_ws(' ', state, reason, certain_by)"
		" FROM music_tag_album WHERE id = %" G_GINT64_FORMAT, fx->compared);

	g_assert_cmpstr(got, ==, expected);
}

/* The verdict of the song @n, and its reason. */
static void
assert_file(
	Fixture     *fx,
	guint        n,
	const gchar *expected
){
	g_autofree gchar *got = axis_test_library_q(fx->t, "SELECT concat_ws(' ', verdict, reason) FROM music_tag_file"
		" WHERE tag_album_id = %" G_GINT64_FORMAT " AND rel_path LIKE '%%/0%u.%%'", fx->compared, n);

	g_assert_cmpstr(got, ==, expected);
}

/* The song @n's row of @key: "action why: before -> after", "-" for what it
 * has none of; %NULL without a row. */
static void
assert_change(
	Fixture     *fx,
	guint        n,
	const gchar *key,
	const gchar *expected
){
	g_autofree gchar *got = axis_test_library_q(fx->t, "SELECT string_agg(concat_ws(' ', c.action, c.why) || ': ' ||"
		" coalesce(c.before, '-') || ' -> ' || coalesce(c.after, '-'), ' | ' ORDER BY c.place) FROM music_tag_change c"
		" JOIN music_tag_file f ON f.id = c.tag_file_id WHERE f.tag_album_id = %" G_GINT64_FORMAT
		" AND f.rel_path LIKE '%%/0%u.%%' AND c.key = '%s'", fx->compared, n, key);

	if (g_strcmp0(got, expected) != 0)
		g_test_message("key %s of song %u", key, n);
	g_assert_cmpstr(got, ==, expected);
}

/* ── Which albums ───────────────────────────────────────────────── */

typedef struct
{
	const gchar *change;	/* SQL */
	const gchar *expected;
} Scope;

/* An album outside of what Fix tags writes is left with its reason, and has
 * no files in the plan; none is read. */
static void
test_scope(Fixture *fx, gconstpointer data)
{
	const Scope *scope = data;

	put_songs(fx, first_release);
	make_chosen(fx);
	sql(fx, scope->change);
	compare(fx);
	assert_album(fx, scope->expected);
	assert_q(fx, "0", "SELECT count(*) FROM music_tag_file");
	assert_q(fx, "ready", "SELECT state FROM music_tag_plan");
}

/* Of the states and kinds that the schema allows a folder of recognition's,
 * an album folder that is sure is in scope and no other (R8).  A state that
 * the design does not name fails here until it does. */
static void
test_scope_states(Fixture *fx, gconstpointer data)
{
	static const gchar *const outside[] = { "pending", "asked", "not_recognized" };
	guint i;

	(void)data;
	put_songs(fx, no_release);
	make_chosen(fx);
	assert_q(fx, "album,asked,not_recognized,pending,songs,sure", "SELECT string_agg(x.word, ',' ORDER BY x.word)"
		" FROM (SELECT (regexp_matches(pg_get_constraintdef(oid), '''([a-z_]+)''', 'g'))[1] AS word FROM pg_constraint"
		" WHERE conname IN ('music_disk_unit_state', 'music_disk_unit_kind')) x");
	compare(fx);
	assert_album(fx, "planned person");
	for (i = 0; i < G_N_ELEMENTS(outside); i++) {
		g_autofree gchar *set = g_strdup_printf("UPDATE music_disk_unit SET state = '%s'", outside[i]);

		sql(fx, set);
		compare(fx);
		assert_album(fx, "left folder_not_sure");
	}
}

/* Songs that Axis's import filed need no folder of recognition's. */
static void
test_scope_import(Fixture *fx, gconstpointer data)
{
	(void)data;
	put_songs(fx, no_release);
	make_chosen(fx);
	sql(fx, "UPDATE music_disk_unit SET state = 'pending'; UPDATE music_file SET came = 'import'");
	compare(fx);
	assert_album(fx, "planned person");
	assert_file(fx, 1, "changes");
}

/* ── Which files ────────────────────────────────────────────────── */

typedef struct
{
	const gchar *change;	/* SQL, or %NULL */
	void       (*prepare)(Fixture *fx);
	const gchar *reason;
} Left;

static void
second_link(Fixture *fx)
{
	g_autofree gchar *path = path_of(fx, 1);
	g_autofree gchar *other = g_build_filename(fx->disk, "copy.mp3", NULL);

	g_assert_cmpint(link(path, other), ==, 0);
}

static void
no_write_bit(Fixture *fx)
{
	g_autofree gchar *path = path_of(fx, 1);

	g_assert_cmpint(g_chmod(path, 0444), ==, 0);
}

static void
no_read_bit(Fixture *fx)
{
	g_autofree gchar *path = path_of(fx, 1);

	g_assert_cmpint(g_chmod(path, 0200), ==, 0);
}

static void
file_gone(Fixture *fx)
{
	g_autofree gchar *path = path_of(fx, 1);

	g_assert_cmpint(g_unlink(path), ==, 0);
}

static void
other_filesystem(Fixture *fx)
{
	fx->hooks.fs_type = 0x65735546;	/* FUSE */
}

static void
other_owner(Fixture *fx)
{
	fx->hooks.other_owner = TRUE;
}

static void
lease_refused(Fixture *fx)
{
	fx->hooks.other_owner = TRUE;
	fx->hooks.may_chown = TRUE;
	fx->hooks.no_lease = TRUE;
}

static gssize
signed_file(const gchar *name, gchar *value, gsize size)
{
	(void)value;
	(void)size;
	if (strcmp(name, "security.ima") == 0)
		return 1;
	errno = ENODATA;
	return -1;
}

static void
integrity(Fixture *fx)
{
	fx->hooks.attribute = signed_file;
}

/* The first song is written over between the two looks, and the second has
 * its times alone changed. */
static void
write_between(gpointer data, guint place, guint times)
{
	Fixture *fx = data;

	if (place == 1 && times == 1) {
		g_autofree gchar *path = path_of(fx, 2);

		axis_test_set_mtime(path, 1000000000, 0);
	}
	if (place == 0 && times == 1) {
		g_autofree gchar *path = path_of(fx, 1);
		g_autoptr(GByteArray) frames = old_frames("Another", "1/9", NULL);
		g_autoptr(GByteArray) bytes = mp3_of(frames);

		g_assert_true(g_file_set_contents(path, (const gchar *)bytes->data, (gssize)bytes->len, NULL));
	}
}

/* The first song's file, made of @bytes. */
static void
put_first(
	Fixture    *fx,
	GByteArray *bytes
){
	put_file(fx, 1, "mp3", bytes);
}

/* A tag of ID3v2.2, which the writer refuses. */
static void
old_version(Fixture *fx)
{
	g_autoptr(GByteArray) b = g_byte_array_new();

	g_byte_array_append(b, (const guint8 *)"ID3\002\000\000\000\000\000\012\000\000\000\000\000\000\000\000\000\000", 20);
	mpeg_frames(b, 12, 5);
	put_first(fx, b);
}

/* A first MPEG frame of the reserved emphasis: the two readings of where the
 * audio begins differ. */
static void
audio_elsewhere(Fixture *fx)
{
	g_autoptr(GByteArray) frames = old_frames("Old", "1/9", NULL);
	g_autoptr(GByteArray) b = g_byte_array_new();
	guint i;

	id3(b, 3, 0, frames);
	i = b->len;
	mpeg_frames(b, 12, 5);
	for (; i < b->len; i += 417)
		b->data[i + 3] = 0x66;
	put_first(fx, b);
}

/* A title of more bytes than an undo by values keeps. */
static void
large_title(Fixture *fx)
{
	g_autofree gchar *title = g_strnfill(20000, 'a');
	g_autoptr(GByteArray) frames = old_frames(title, "1/9", NULL);
	g_autoptr(GByteArray) b = mp3_of(frames);

	put_first(fx, b);
}

/* Titles that an undo keeps one by one, and not all of them. */
static void
many_titles(Fixture *fx)
{
	g_autofree gchar *title = g_strnfill(16000, 'a');
	g_autoptr(GByteArray) frames = g_byte_array_new();
	g_autoptr(GByteArray) b = NULL;
	guint i;

	for (i = 0; i < 17; i++)
		text(frames, 3, "TIT2", 0, title);
	b = mp3_of(frames);
	put_first(fx, b);
}

static gboolean
before_scan(const Left *left)
{
	return left->prepare == old_version || left->prepare == audio_elsewhere || left->prepare == large_title ||
		left->prepare == many_titles;
}

static void
folder_closed(Fixture *fx)
{
	g_assert_cmpint(g_chmod(fx->folder, 0555), ==, 0);
}

/* A file that Axis cannot write is left with its reason and has no changes
 * in the plan; the album's others are compared. */
static void
test_left(Fixture *fx, gconstpointer data)
{
	const Left *left = data;

	if ((left->prepare == folder_closed || left->prepare == no_read_bit) && geteuid() == 0) {
		g_test_skip("root may read every file and write into every folder");
		return;
	}
	put_songs(fx, no_release);
	/* (Its bytes come before the scan.) */
	if (before_scan(left))
		left->prepare(fx);
	make_chosen(fx);
	if (left->change != NULL)
		sql(fx, left->change);
	if (left->prepare != NULL && !before_scan(left))
		left->prepare(fx);
	compare(fx);
	assert_album(fx, "planned person");
	assert_file(fx, 1, left->reason);
	assert_q(fx, "0", "SELECT count(*) FROM music_tag_change c JOIN music_tag_file f ON f.id = c.tag_file_id"
		" WHERE f.verdict = 'left'");
	if (left->change != NULL)
		assert_file(fx, 2, strcmp(left->reason, "left library_mode") == 0 ? left->reason : "changes");
	if (left->prepare == folder_closed)
		g_assert_cmpint(g_chmod(fx->folder, 0755), ==, 0);
}

/* Between the two looks a file is written by another program: it is left,
 * with nothing planned from bytes that are not there any more. */
static void
test_left_changing(Fixture *fx, gconstpointer data)
{
	g_autoptr(GError) error = NULL;

	(void)data;
	put_songs(fx, no_release);
	make_chosen(fx);
	fx->hooks.read = write_between;
	fx->hooks.read_data = fx;
	g_assert_true(plan_album(fx, axis_test_library_n(fx->t, "SELECT id FROM music_album"), "alice", &error));
	g_assert_true(axis_music_fix_compare(fx->music, fx->compared, NULL, &error));
	g_assert_no_error(error);
	assert_file(fx, 1, "left changing");
	assert_file(fx, 2, "left changing");
	assert_file(fx, 3, "changes");
}

/* Another owner's file with CAP_CHOWN and a lease is one Axis may write. */
static void
test_owner_may(Fixture *fx, gconstpointer data)
{
	(void)data;
	put_songs(fx, no_release);
	make_chosen(fx);
	fx->hooks.other_owner = TRUE;
	fx->hooks.may_chown = TRUE;
	compare(fx);
	assert_file(fx, 1, "changes");
}

static gssize
unreadable_attribute(const gchar *name, gchar *value, gsize size)
{
	(void)name;
	(void)value;
	(void)size;
	errno = EIO;
	return -1;
}

/* A fault of the disk, or a stop, is no file's reason: nothing is stored,
 * the album is still to be compared, and the next try compares it. */
static void
test_system_error(Fixture *fx, gconstpointer data)
{
	const gboolean stop = data != NULL;
	g_autoptr(GCancellable) cancellable = g_cancellable_new();
	g_autoptr(GError) error = NULL;

	put_songs(fx, no_release);
	make_chosen(fx);
	g_assert_true(plan_album(fx, axis_test_library_n(fx->t, "SELECT id FROM music_album"), "alice", &error));
	if (stop)
		g_cancellable_cancel(cancellable);
	else
		fx->hooks.attribute = unreadable_attribute;
	g_assert_false(axis_music_fix_compare(fx->music, fx->compared, cancellable, &error));
	if (stop)
		g_assert_error(error, G_IO_ERROR, G_IO_ERROR_CANCELLED);
	else
		g_assert_nonnull(error);
	g_clear_error(&error);
	assert_album(fx, "to_compare");
	assert_q(fx, "comparing 0", "SELECT state || ' ' || (SELECT count(*) FROM music_tag_file) FROM music_tag_plan");
	fx->hooks.attribute = NULL;
	g_assert_true(axis_music_fix_compare(fx->music, fx->compared, NULL, &error));
	g_assert_no_error(error);
	assert_album(fx, "planned person");
	assert_file(fx, 1, "changes");
}

/* ── Which release ──────────────────────────────────────────────── */

typedef struct
{
	const gchar *releases[SONGS];	/* that the files name */
	const gchar *how;
	const gchar *apart;
	const gchar *change;	/* SQL, or %NULL */
	const gchar *certain;	/* the rule, or %NULL */
} Release;

/* Whether the album's release is certain, and that its facts are written then
 * and kept otherwise. */
static void
test_release(Fixture *fx, gconstpointer data)
{
	const Release *release = data;
	g_autofree gchar *expected = g_strjoin(" ", "planned", release->certain, NULL);

	put_songs(fx, release->releases);
	make_album(fx, release->how, release->apart, strcmp(release->how, "NULL") == 0 ? "false" : "track_count = 3");
	record_releases(fx, release->releases);
	if (release->change != NULL)
		sql(fx, release->change);
	compare(fx);
	assert_album(fx, expected);
	assert_q(fx, release->certain != NULL ? "added" : "kept not_sure", "SELECT concat_ws(' ', c.action, c.why)"
		" FROM music_tag_change c JOIN music_tag_file f ON f.id = c.tag_file_id WHERE f.rel_path LIKE '%/01.%'"
		" AND c.key = 'TXXX:BARCODE'");
	/* Whatever the release, the album's group is written. */
	assert_change(fx, 1, "TXXX:MusicBrainz Release Group Id", "added: - -> " GROUP);
}

/* Where the release is not certain, a field is written only when every
 * release that the files may be gives it the same value. */
static void
test_two_editions(Fixture *fx, gconstpointer data)
{
	(void)data;
	put_songs(fx, no_release);
	make_album(fx, "'best_fit'", "NULL", "true");
	sql(fx, "UPDATE meta_music_release SET title = 'Copperfen Nights (Deluxe)' WHERE mbid = '" SECOND "';"
		"UPDATE meta_music_track SET position = 5 WHERE position = 2 AND release_id = (SELECT id FROM meta_music_release"
		" WHERE mbid = '" SECOND "')");
	compare(fx);
	assert_album(fx, "planned");
	assert_q(fx, "2 true", "SELECT cardinality(candidates) || ' ' || candidates_whole FROM music_tag_album");
	assert_change(fx, 1, "TALB", "kept editions_differ: Old Album -> Copperfen Nights");
	assert_change(fx, 3, "TIT2", "changed: Quite Engine -> Quiet Engine");
	/* In an MP3 a number and its total are one frame: the number is written
	 * with the total the file has. */
	assert_change(fx, 1, "TRCK", "same: 1/9 -> 1/9");
	assert_change(fx, 2, "TRCK", "kept editions_differ: 2/9 -> 2/3");
	assert_change(fx, 1, "TYER", "kept not_sure: - -> 2019");
	assert_change(fx, 1, "TPUB", "kept not_sure: - -> Example Records");
	assert_q(fx, "t", "SELECT bool_and(kept @> ARRAY['release_id', 'date', 'barcode', 'album']) FROM music_tag_file");
}

/* What one edition gives another artist or another disc is kept in the songs
 * of which it does, and written in the others. */
static void
test_editions_differ(Fixture *fx, gconstpointer data)
{
	(void)data;
	put_songs(fx, no_release);
	make_album(fx, "'best_fit'", "NULL", "true");
	sql(fx, "INSERT INTO meta_music_artist (mbid, name) VALUES ('33333333-0000-4000-8000-000000000002', 'Cato Example');"
		"INSERT INTO meta_music_credit (track_id, artist_id, position) SELECT t.id, a.id, 0 FROM meta_music_track t,"
		" meta_music_artist a WHERE a.name = 'Cato Example' AND t.position = 1 AND t.release_id ="
		" (SELECT id FROM meta_music_release WHERE mbid = '" SECOND "');"
		"INSERT INTO meta_music_medium (release_id, position, format, track_count) SELECT id, 2, 'CD', 1"
		" FROM meta_music_release WHERE mbid = '" SECOND "';"
		"UPDATE meta_music_track SET medium = 2 WHERE position = 2 AND release_id ="
		" (SELECT id FROM meta_music_release WHERE mbid = '" SECOND "')");
	compare(fx);
	assert_album(fx, "planned");
	assert_change(fx, 1, "TXXX:MusicBrainz Artist Id", "kept editions_differ: - -> 33333333-0000-4000-8000-000000000001");
	assert_change(fx, 2, "TXXX:MusicBrainz Artist Id", "added: - -> 33333333-0000-4000-8000-000000000001");
	assert_q(fx, "t,f,f", "SELECT string_agg((kept @> '{artist,artist_id}')::text::char(1), ',' ORDER BY rel_path)"
		" FROM music_tag_file");
	assert_change(fx, 1, "TPOS", "added: - -> 1");
	assert_change(fx, 2, "TPOS", "kept editions_differ: - -> 1/1");
	assert_change(fx, 1, "TPE2", "added: - -> Bo Sample");
	/* And of the album: another artist of the same name, then the same one
	 * under another name. */
	sql(fx, "INSERT INTO meta_music_credit (release_id, artist_id, position, credited) SELECT r.id, a.id, 0, 'Bo Sample'"
		" FROM meta_music_release r, meta_music_artist a WHERE a.name = 'Cato Example' AND r.mbid = '" SECOND "'");
	compare(fx);
	assert_change(fx, 3, "TPE2", "kept editions_differ: - -> Bo Sample");
	sql(fx, "UPDATE meta_music_credit SET credited = 'Bo S.', artist_id = (SELECT id FROM meta_music_artist"
		" WHERE name = 'Bo Sample') WHERE release_id IS NOT NULL");
	compare(fx);
	assert_change(fx, 3, "TPE2", "kept editions_differ: - -> Bo Sample");
	assert_change(fx, 3, "TXXX:MusicBrainz Album Artist Id",
		"kept editions_differ: - -> 33333333-0000-4000-8000-000000000001");
}

/* A release of the album that the files name may be theirs, although nothing
 * else says so. */
static void
test_named_candidate(Fixture *fx, gconstpointer data)
{
	static const gchar *const second[SONGS] = { SECOND, NULL, NULL };

	(void)data;
	put_songs(fx, second);
	make_album(fx, "'best_fit'", "NULL", "track_count = 3");
	record_releases(fx, second);
	compare(fx);
	assert_album(fx, "planned");
	assert_q(fx, "2 true", "SELECT cardinality(candidates) || ' ' || candidates_whole FROM music_tag_album");
	assert_change(fx, 3, "TIT2", "changed: Quite Engine -> Quiet Engine");
}

/* A release that the files name and Axis does not have, or an id that cannot
 * be read, may be the files' own: nothing is written then but what every
 * release shares, also where the list of the album's releases is whole. */
static void
test_named_unknown(Fixture *fx, gconstpointer data)
{
	const gchar *named = data;
	const gchar *const releases[SONGS] = { named, NULL, NULL };

	put_songs(fx, named != NULL ? releases : no_release);
	make_album(fx, "'best_fit'", "NULL", "true");
	/* (The third is no song of the album, and still a file of its folder.) */
	if (named == NULL)
		sql(fx, "UPDATE music_disk_file SET release_id = '" UNKNOWN "' WHERE title = 'Quiet Engine';"
			"DELETE FROM music_file WHERE file_id = (SELECT id FROM library_file WHERE rel_path LIKE '%/03.%')");
	assert_q(fx, "t", "SELECT releases_whole FROM meta_music_group");
	compare(fx);
	assert_album(fx, "planned");
	assert_q(fx, "f", "SELECT candidates_whole FROM music_tag_album");
	assert_q(fx, "group_id,original_date", "SELECT string_agg(DISTINCT field, ',') FROM music_tag_change"
		" WHERE action NOT IN ('kept', 'same')");
	assert_change(fx, 2, "TIT2", "kept not_sure: paper  harbour -> Paper Harbour");
}

/* A number is corrected beside the file's own total. */
static void
test_total_kept(Fixture *fx, gconstpointer data)
{
	g_autoptr(GByteArray) frames = old_frames("Lantern Song", "2/9", NULL);
	g_autoptr(GByteArray) b = mp3_of(frames);

	(void)data;
	put_songs(fx, no_release);
	put_first(fx, b);
	make_album(fx, "'best_fit'", "NULL", "true");
	compare(fx);
	assert_change(fx, 1, "TRCK", "changed: 2/9 -> 1/9");
}

/* A total that cannot stand beside the number is not lost: the frame, or the
 * comment that holds both, stays whole. */
static void
test_total_stays(Fixture *fx, gconstpointer data)
{
	static const gchar *const entries[] = { "TITLE=Lantern Song", "TRACKNUMBER=2/12", NULL };
	g_autoptr(GByteArray) frames = old_frames("Quite Engine", "2/2", NULL);
	g_autoptr(GByteArray) b = mp3_of(frames);

	(void)data;
	put_songs(fx, no_release);
	put_file(fx, 3, "mp3", b);
	put_flac(fx, 1, entries);
	make_album(fx, "'best_fit'", "NULL", "true");
	compare(fx);
	assert_change(fx, 3, "TRCK", "kept not_sure: 2/2 -> 3/3");
	assert_change(fx, 1, "TRACKNUMBER", "kept not_sure: 2/12 -> 1");
	/* The release certain, and Axis without its total: the file's stays. */
	sql(fx, "UPDATE music_album SET chosen_release_id = (SELECT id FROM meta_music_release WHERE mbid = '" FIRST "');"
		"UPDATE meta_music_medium SET track_count = 0");
	compare(fx);
	assert_change(fx, 2, "TRCK", "same: 2/9 -> 2/9");
	assert_change(fx, 3, "TRCK", "kept no_total: 2/2 -> 3");
	assert_change(fx, 1, "TRACKNUMBER", "kept no_total: 2/12 -> 1");
}

/* With no whole list of what the files may be, or with one release alone that
 * is not certain, only what every release shares is written. */
static void
test_candidates_unknown(Fixture *fx, gconstpointer data)
{
	const gchar *change = data;

	put_songs(fx, no_release);
	make_album(fx, "'best_fit'", "NULL", change != NULL ? "true" : "track_count = 3");
	if (change != NULL)
		sql(fx, change);
	compare(fx);
	assert_album(fx, "planned");
	assert_q(fx, "group_id,original_date", "SELECT string_agg(DISTINCT field, ',') FROM music_tag_change"
		" WHERE action NOT IN ('kept', 'same')");
	assert_change(fx, 3, "TIT2", "kept not_sure: Quite Engine -> Quiet Engine");
}

/* A file whose length is not its track's keeps its own identity, and takes
 * the album's facts. */
static void
test_outlier(Fixture *fx, gconstpointer data)
{
	put_songs(fx, no_release);
	make_chosen(fx);
	sql(fx, data);
	sql(fx, "INSERT INTO meta_music_artist (mbid, name) VALUES ('33333333-0000-4000-8000-000000000002', 'Cato Example');"
		"INSERT INTO meta_music_credit (track_id, artist_id, position) SELECT t.id, a.id, 0 FROM meta_music_track t,"
		" meta_music_artist a WHERE a.name = 'Cato Example' AND t.position = 3");
	compare(fx);
	assert_q(fx, "f,f,t", "SELECT string_agg(outlier::text::char(1), ',' ORDER BY rel_path) FROM music_tag_file");
	assert_change(fx, 3, "TIT2", "kept outlier: Quite Engine -> Quiet Engine");
	assert_change(fx, 3, "TPE1", "kept outlier: Bo Sample -> Cato Example");
	assert_change(fx, 3, "TXXX:MusicBrainz Artist Id", "kept outlier: - -> 33333333-0000-4000-8000-000000000002");
	assert_change(fx, 3, "UFID:http://musicbrainz.org", "kept outlier: - -> 44444444-0000-4000-8000-000000000003");
	assert_change(fx, 3, "TXXX:MusicBrainz Track Id", "kept outlier: - -> 44444444-0000-4000-8000-000000000003");
	assert_change(fx, 3, "TXXX:MusicBrainz Release Track Id",
		"kept outlier: - -> 55555555-0000-4000-8000-000000000003");
	assert_change(fx, 3, "TALB", "changed: Old Album -> Copperfen Nights");
	assert_change(fx, 1, "TALB", "changed: Old Album -> Copperfen Nights");
	assert_change(fx, 1, "UFID:http://musicbrainz.org", "added: - -> 44444444-0000-4000-8000-000000000001");
}

/* Another recording in a song's place: until a scan has seen it, the album is
 * left; then the length is that of a probe of this file, never the one of the
 * file that Axis filed there. */
static void
test_replaced(Fixture *fx, gconstpointer data)
{
	static const gchar *const parts[] = { "size", "inode", "mtime_sec", "mtime_nsec" };
	const gboolean imported = data != NULL;
	g_autoptr(GByteArray) frames = old_frames("Another Song Altogether", "1/9", NULL);
	g_autoptr(GByteArray) b = mp3_of(frames);
	guint i;

	put_songs(fx, no_release);
	make_chosen(fx);
	if (imported)
		sql(fx, "UPDATE music_file SET came = 'import', tags = 'axis'");
	/* Each part of the identity counts. */
	for (i = 0; i < G_N_ELEMENTS(parts); i++) {
		g_autofree gchar *other = g_strdup_printf("UPDATE library_file SET %s = %s + CASE WHEN %s > 0 THEN -1 ELSE 1 END"
			" WHERE rel_path LIKE '%%/02.%%'", parts[i], parts[i], parts[i]);

		sql(fx, "CREATE TABLE test_was AS SELECT id, size, inode, mtime_sec, mtime_nsec FROM library_file");
		sql(fx, other);
		compare(fx);
		assert_album(fx, "left changed_since_scan");
		sql(fx, "UPDATE library_file f SET size = w.size, inode = w.inode, mtime_sec = w.mtime_sec,"
			" mtime_nsec = w.mtime_nsec FROM test_was w WHERE w.id = f.id; DROP TABLE test_was");
	}
	compare(fx);
	assert_album(fx, "planned person");
	assert_change(fx, 1, "TIT2", "same: Lantern Song -> Lantern Song");

	put_first(fx, b);
	compare(fx);
	assert_album(fx, "left changed_since_scan");
	assert_q(fx, "0", "SELECT count(*) FROM music_tag_file");
	/* Scanned, and read by nobody: its length is not known. */
	{
		g_autoptr(AxisScanResult) scan = axis_test_library_scan(fx->t, fx->root_id);
	}
	compare(fx);
	assert_album(fx, "planned person");
	assert_q(fx, "true true", "SELECT outlier || ' ' || (length_ms IS NULL) FROM music_tag_file WHERE rel_path LIKE '%/01.%'");
	assert_change(fx, 1, "TIT2", "kept outlier: Another Song Altogether -> Lantern Song");
	/* Read by the library's probe. */
	sql(fx, "INSERT INTO media_info (file_id, status, probe_version, file_size, mtime_sec, mtime_nsec, ctime_sec,"
		" ctime_nsec, inode, container, duration_ms) SELECT id, 'ok', 1, size, mtime_sec, mtime_nsec, ctime_sec,"
		" ctime_nsec, inode, 'mp3', 200000 FROM library_file WHERE rel_path LIKE '%/01.%'");
	compare(fx);
	assert_q(fx, "true 200000", "SELECT outlier || ' ' || length_ms FROM music_tag_file WHERE rel_path LIKE '%/01.%'");
	/* A probe of the file before it says nothing either. */
	sql(fx, "UPDATE media_info SET duration_ms = 140000, inode = inode + 1");
	compare(fx);
	assert_q(fx, "true true", "SELECT outlier || ' ' || (length_ms IS NULL) FROM music_tag_file WHERE rel_path LIKE '%/01.%'");
	sql(fx, "UPDATE media_info SET inode = inode - 1");
	compare(fx);
	assert_q(fx, "false 140000", "SELECT outlier || ' ' || length_ms FROM music_tag_file WHERE rel_path LIKE '%/01.%'");
}

/* A file that says that it is another track of the release is left as it is;
 * one whose title is no track's is corrected. */
static void
test_another_track(Fixture *fx, gconstpointer data)
{
	static const gchar *const flac_id[] = { "TITLE=Extra Verse", "TRACKNUMBER=2",
		"MUSICBRAINZ_TRACKID=44444444-0000-4000-8000-000000000001", NULL };
	g_autoptr(GByteArray) title = old_frames("quiet engine", "3/3", NULL);
	g_autoptr(GByteArray) id = old_frames("Lantern Sonq", "1/3", NULL);
	g_autoptr(GByteArray) b = NULL;

	put_songs(fx, no_release);
	txxx(id, 3, "MusicBrainz Track Id", "44444444-0000-4000-8000-000000000003");
	b = mp3_of(data == NULL ? title : id);
	put_first(fx, b);
	put_flac(fx, 2, flac_id);
	make_chosen(fx);
	compare(fx);
	assert_album(fx, "planned person");
	assert_file(fx, 1, "left another_track");
	assert_file(fx, 2, "left another_track");
	assert_file(fx, 3, "changes");
	assert_change(fx, 3, "TIT2", "changed: Quite Engine -> Quiet Engine");
	if (data != NULL)
		return;
	/* Two tracks of one title: the title is its own track's too. */
	sql(fx, "UPDATE meta_music_track SET title = 'Quiet Engine' WHERE position = 1");
	compare(fx);
	assert_file(fx, 1, "changes");
	assert_change(fx, 1, "TIT2", "style: quiet engine -> Quiet Engine");
}

/* ── What a write would change ──────────────────────────────────── */

/* Each kind of change, with the bytes of what goes, and the old tags noted. */
static void
test_changes(Fixture *fx, gconstpointer data)
{
	g_autoptr(GByteArray) frames = old_frames("Lantern Song", "1/3", SECOND);
	g_autoptr(GByteArray) b = NULL;

	(void)data;
	text(frames, 3, "TPE2", 0, "Bo Sample");
	txxx(frames, 3, "ASIN", "B000EXAMPLE");
	b = mp3_of(frames);
	apev2(b);
	id3v1(b);
	put_songs(fx, no_release);
	put_first(fx, b);
	make_chosen(fx);
	sql(fx, "UPDATE music_album SET tags_keep = '{album}'");
	compare(fx);
	assert_file(fx, 1, "changes");
	/* The same already. */
	assert_change(fx, 1, "TIT2", "same: Lantern Song -> Lantern Song");
	assert_change(fx, 1, "TRCK", "same: 1/3 -> 1/3");
	/* In style only: the second song's capitals and spaces. */
	assert_change(fx, 2, "TIT2", "style: paper  harbour -> Paper Harbour");
	assert_change(fx, 3, "TIT2", "changed: Quite Engine -> Quiet Engine");
	/* The number was right, and gets its total. */
	assert_change(fx, 2, "TRCK", "changed: 2/9 -> 2/3");
	/* Kept by a person. */
	assert_change(fx, 1, "TALB", "kept person: Old Album -> Copperfen Nights");
	/* Another release's fact goes; its id is replaced. */
	assert_change(fx, 1, "TXXX:MusicBrainz Album Id", "changed: " SECOND " -> " FIRST);
	assert_change(fx, 1, "TXXX:ASIN", "removed other_release: B000EXAMPLE -> -");
	assert_change(fx, 1, "TCON", NULL);
	assert_q(fx, "0", "SELECT count(*) FROM music_tag_change WHERE action IN ('changed', 'style', 'removed')"
		" AND before_bytes IS NULL");
	assert_q(fx, "mp3 2.3 t t {Title},mp3 2.3 f f {}", "SELECT string_agg(concat_ws(' ', audio, id3_version, id3v1, apev2,"
		" apev2_keys), ',' ORDER BY rel_path) FROM music_tag_file WHERE rel_path NOT LIKE '%/03.mp3'");
}

/* A date of the file that says more than Axis's and agrees with it is never
 * shortened; one that contradicts it is changed, and Axis's full date takes
 * the place of a part of it. */
static void
test_dates(Fixture *fx, gconstpointer data)
{
	static const gchar *const entries[] = { "TITLE=Lantern Song", "DATE=2019-03-01", "ORIGINALDATE=2019-03-01",
		"ORIGINALYEAR=2019", NULL };
	g_autoptr(GByteArray) old = old_frames("Paper Harbour", "2/3", NULL);
	g_autoptr(GByteArray) new = g_byte_array_new();
	g_autoptr(GByteArray) b2 = NULL;
	g_autoptr(GByteArray) b3 = NULL;

	(void)data;
	put_songs(fx, no_release);
	put_flac(fx, 1, entries);
	text(old, 3, "TYER", 0, "2019");
	text(old, 3, "TDAT", 0, "0103");
	text(old, 3, "TORY", 0, "2019");
	b2 = mp3_of(old);
	put_file(fx, 2, "mp3", b2);
	text(new, 4, "TIT2", 3, "Quiet Engine");
	text(new, 4, "TDRC", 3, "2019-03-01T12:30:00");
	text(new, 4, "TDOR", 3, "2019-03-01");
	b3 = mp3_24_of(new);
	put_file(fx, 3, "mp3", b3);
	make_chosen(fx);

	/* Axis has the years alone. */
	sql(fx, "UPDATE meta_music_release SET release_date = '2019-01-01', date_precision = 'year'");
	compare(fx);
	assert_album(fx, "planned person");
	assert_change(fx, 1, "DATE", "same: 2019-03-01 -> 2019-03-01");
	assert_change(fx, 1, "ORIGINALDATE", "same: 2019-03-01 -> 2019-03-01");
	assert_change(fx, 1, "ORIGINALYEAR", "same: 2019 -> 2019");
	assert_change(fx, 2, "TYER", "same: 2019 -> 2019");
	assert_change(fx, 2, "TDAT", "same: 0103 -> 0103");
	assert_change(fx, 2, "TORY", "same: 2019 -> 2019");
	assert_change(fx, 3, "TDRC", "kept more_precise: 2019-03-01T12:30:00 -> 2019");
	assert_change(fx, 3, "TDOR", "same: 2019-03-01 -> 2019-03-01");
	/* The months. */
	sql(fx, "UPDATE meta_music_release SET release_date = '2019-03-01', date_precision = 'month';"
		"UPDATE meta_title SET release_date = '2019-03-01', date_precision = 'month'");
	compare(fx);
	assert_change(fx, 1, "DATE", "same: 2019-03-01 -> 2019-03-01");
	assert_change(fx, 1, "ORIGINALDATE", "same: 2019-03-01 -> 2019-03-01");
	assert_change(fx, 2, "TDAT", "same: 0103 -> 0103");
	/* The same days, and with a release that is not certain. */
	sql(fx, "UPDATE meta_music_release SET date_precision = 'day'; UPDATE meta_title SET date_precision = 'day'");
	compare(fx);
	assert_change(fx, 1, "DATE", "same: 2019-03-01 -> 2019-03-01");
	assert_change(fx, 3, "TDRC", "kept more_precise: 2019-03-01T12:30:00 -> 2019");
	/* The edition's own date is no reason for a change. */
	sql(fx, "UPDATE meta_music_release SET release_date = '2020-05-05'");
	compare(fx);
	assert_album(fx, "planned person");
	assert_change(fx, 1, "DATE", "same: 2019-03-01 -> 2019-03-01");
	assert_change(fx, 2, "TDAT", "same: 0103 -> 0103");
	assert_change(fx, 3, "TDRC", "kept more_precise: 2019-03-01T12:30:00 -> 2019");
	sql(fx, "UPDATE music_album SET chosen_release_id = NULL; UPDATE meta_title SET release_date = NULL,"
		" date_precision = NULL");
	compare(fx);
	assert_album(fx, "planned");
	assert_change(fx, 1, "ORIGINALDATE", "same: 2019-03-01 -> 2019-03-01");
	assert_change(fx, 3, "TDOR", "same: 2019-03-01 -> 2019-03-01");
	/* Another day of the album's first release, in another year. */
	sql(fx, "UPDATE music_album SET chosen_release_id = (SELECT id FROM meta_music_release WHERE mbid = '" FIRST "');"
		"UPDATE meta_music_release SET release_date = '2019-03-02';"
		"UPDATE meta_title SET release_date = '2018-11-02', date_precision = 'day'");
	compare(fx);
	assert_change(fx, 1, "DATE", "changed: 2019-03-01 -> 2018");
	assert_change(fx, 1, "ORIGINALDATE", "changed: 2019-03-01 -> 2018-11-02");
	assert_change(fx, 1, "ORIGINALYEAR", "changed: 2019 -> 2018");
	assert_change(fx, 2, "TYER", "changed: 2019 -> 2018");
	assert_change(fx, 2, "TDAT", "removed written_once: 0103 -> -");
	assert_change(fx, 3, "TDRC", "changed: 2019-03-01T12:30:00 -> 2018");
	assert_change(fx, 3, "TDOR", "changed: 2019-03-01 -> 2018-11-02");
}

/* Dates in other keys and other forms, against a year of Axis's. */
static void
test_date_forms(Fixture *fx, gconstpointer data)
{
	static const gchar *const entries[] = { "TITLE=Lantern Song", "YEAR=2019/3/1", "ORIGINALDATE=1 March 2019", NULL };
	g_autoptr(GByteArray) f2 = old_frames("Paper Harbour", "2/3", NULL);
	g_autoptr(GByteArray) f3 = old_frames("Quiet Engine", "3/3", NULL);
	g_autoptr(GByteArray) b2 = NULL;
	g_autoptr(GByteArray) b3 = NULL;

	(void)data;
	put_songs(fx, no_release);
	put_flac(fx, 1, entries);
	text(f2, 3, "TYER", 0, "2019");
	text(f2, 3, "TDAT", 0, "0103");
	text(f2, 3, "TIME", 0, "1230");
	text(f2, 3, "TORY", 0, "2019-03-01");
	b2 = mp3_of(f2);
	put_file(fx, 2, "mp3", b2);
	text(f3, 3, "TDRC", 0, "2019-03");
	text(f3, 3, "TORY", 0, "2019-00-00");
	b3 = mp3_of(f3);
	put_file(fx, 3, "mp3", b3);
	make_chosen(fx);
	sql(fx, "UPDATE meta_music_release SET release_date = '2019-01-01', date_precision = 'year'");
	compare(fx);
	/* A day under another name moves to Axis's with all it says. */
	assert_change(fx, 1, "DATE", "added: - -> 2019-03-01");
	assert_change(fx, 1, "ORIGINALDATE", "kept more_precise: 1 March 2019 -> 2019");
	/* ID3v2.3 has no form for these, so they stay. */
	assert_change(fx, 2, "TDAT", "kept more_precise: 0103 -> -");
	assert_change(fx, 2, "TIME", "kept more_precise: 1230 -> -");
	assert_change(fx, 2, "TORY", "kept more_precise: 2019-03-01 -> 2019");
	assert_change(fx, 3, "TDRC", "kept more_precise: 2019-03 -> -");
	assert_change(fx, 3, "TORY", "changed: 2019-00-00 -> 2019");
	/* A part of Axis's original date gives way to the whole; ID3v2.3's is a
	 * year whatever Axis has, and the date is one in every file. */
	sql(fx, "UPDATE meta_music_release SET release_date = '2019-03-01', date_precision = 'day';"
		"UPDATE meta_title SET release_date = '2019-03-01', date_precision = 'day'");
	compare(fx);
	assert_change(fx, 1, "ORIGINALDATE", "changed: 1 March 2019 -> 2019-03-01");
	assert_change(fx, 2, "TORY", "kept more_precise: 2019-03-01 -> 2019");
	assert_change(fx, 3, "TDRC", "kept more_precise: 2019-03 -> -");
}

/* An album that first came out on 2002-10-08, whose files name an edition of
 * 2003-04-06, compared: a FLAC file of @entries, and MP3s of ID3v2.3 and 2.4
 * with the dates @old (TYER, TDAT) and @new (TDRC), each nullable. */
static void
compare_reissue(
	Fixture            *fx,
	const gchar *const *entries,
	const gchar *const  old[2],
	const gchar        *new
){
	g_autoptr(GByteArray) f2 = old_frames("Paper Harbour", "2/3", FIRST);
	g_autoptr(GByteArray) f3 = g_byte_array_new();
	g_autoptr(GByteArray) b2 = NULL;
	g_autoptr(GByteArray) b3 = NULL;

	put_songs(fx, first_release);
	put_flac(fx, 1, entries);
	if (old[0] != NULL)
		text(f2, 3, "TYER", 0, old[0]);
	if (old[1] != NULL)
		text(f2, 3, "TDAT", 0, old[1]);
	b2 = mp3_of(f2);
	put_file(fx, 2, "mp3", b2);
	text(f3, 4, "TIT2", 3, "Quiet Engine");
	if (new != NULL)
		text(f3, 4, "TDRC", 3, new);
	b3 = mp3_24_of(f3);
	put_file(fx, 3, "mp3", b3);
	make_chosen(fx);
	sql(fx, "UPDATE meta_music_release SET release_date = '2003-04-06', date_precision = 'day';"
		"UPDATE meta_title SET year = 2002, release_date = '2002-10-08', date_precision = 'day'");
	compare(fx);
	assert_album(fx, "planned person");
}

/* How many rows of the date the last comparison would write. */
static void
assert_dates_written(
	Fixture     *fx,
	const gchar *expected
){
	assert_q(fx, expected, "SELECT count(*) FROM music_tag_change WHERE field = 'date'"
		" AND action NOT IN ('same', 'kept')");
}

/* Spec (music): The date is the album's first year.  Files that say so are
 * left, whichever edition they name, and get the original date. */
static void
test_first_year(Fixture *fx, gconstpointer data)
{
	static const gchar *const entries[] = { "TITLE=Lantern Song", "DATE=2002", "MUSICBRAINZ_ALBUMID=" FIRST, NULL };
	static const gchar *const old[2] = { "2002", NULL };

	(void)data;
	compare_reissue(fx, entries, old, "2002");
	assert_dates_written(fx, "0");
	assert_change(fx, 1, "DATE", "same: 2002 -> 2002");
	assert_change(fx, 2, "TYER", "same: 2002 -> 2002");
	assert_change(fx, 3, "TDRC", "same: 2002 -> 2002");
	assert_change(fx, 1, "ORIGINALDATE", "added: - -> 2002-10-08");
	assert_change(fx, 2, "TORY", "added: - -> 2002");
	assert_change(fx, 3, "TDOR", "added: - -> 2002-10-08");
	/* The edition's date is planned nowhere. */
	assert_q(fx, "0", "SELECT count(*) FROM music_tag_change WHERE after LIKE '%2003%'");
}

/* A date of another year, the edition's here, gives way to the first year
 * with its day; a file without one gets the year. */
static void
test_first_year_wrong(Fixture *fx, gconstpointer data)
{
	static const gchar *const entries[] = { "TITLE=Lantern Song", "DATE=2003-04-06", "YEAR=2002", NULL };
	static const gchar *const old[2] = { "2003", "0604" };

	(void)data;
	compare_reissue(fx, entries, old, NULL);
	assert_change(fx, 1, "DATE", "changed: 2003-04-06 -> 2002");
	assert_change(fx, 1, "YEAR", "removed written_once: 2002 -> -");
	assert_change(fx, 2, "TYER", "changed: 2003 -> 2002");
	assert_change(fx, 2, "TDAT", "removed written_once: 0604 -> -");
	assert_change(fx, 3, "TDRC", "added: - -> 2002");
	assert_dates_written(fx, "5");
}

/* A fuller date of the first year is left, whichever day it says and however
 * it is written, with what else the file has of it. */
static void
test_first_year_fuller(Fixture *fx, gconstpointer data)
{
	static const gchar *const entries[] = { "TITLE=Lantern Song", "DATE=2002/10/8", "YEAR=2002", NULL };
	static const gchar *const old[2] = { "2002", "0810" };

	(void)data;
	compare_reissue(fx, entries, old, "2002-12-24");
	assert_dates_written(fx, "0");
	assert_change(fx, 1, "DATE", "kept more_precise: 2002/10/8 -> 2002-10-08");
	assert_change(fx, 1, "YEAR", "kept more_precise: 2002 -> -");
	assert_change(fx, 2, "TYER", "same: 2002 -> 2002");
	assert_change(fx, 2, "TDAT", "same: 0810 -> 0810");
	assert_change(fx, 3, "TDRC", "same: 2002-12-24 -> 2002-12-24");
}

/* Where Axis does not know when the album first came out, no date is planned,
 * whatever it knows of the edition. */
static void
test_first_year_unknown(Fixture *fx, gconstpointer data)
{
	static const gchar *const entries[] = { "TITLE=Lantern Song", "DATE=2001", NULL };
	static const gchar *const old[2] = { "2003", "0604" };

	(void)data;
	compare_reissue(fx, entries, old, NULL);
	sql(fx, "UPDATE meta_title SET year = NULL, release_date = NULL, date_precision = NULL");
	compare(fx);
	assert_album(fx, "planned person");
	assert_dates_written(fx, "0");
	assert_q(fx, "0", "SELECT count(*) FROM music_tag_change WHERE field = 'original_date'");
	assert_q(fx, "t", "SELECT count(*) > 0 FROM music_tag_change WHERE action = 'changed'");
}

/* A value that Axis has cut, or that the catalogue may have, is not planned:
 * the file's stays, and Axis's is neither shown nor stored. */
static void
test_too_long(Fixture *fx, gconstpointer data)
{
	g_autoptr(GString) wide = g_string_new(NULL);
	g_autoptr(GString) limit = g_string_new(NULL);
	g_autoptr(GByteArray) frames = g_byte_array_new();
	g_autoptr(GByteArray) b = NULL;
	g_autofree gchar *titles = NULL;
	g_autofree gchar *expected = NULL;
	guint i;

	(void)data;
	for (i = 0; i < 400; i++)
		g_string_append(wide, "\xe9\x9f\xb3");
	for (i = 0; i < 499; i++)
		g_string_append_c(limit, 'b');
	text(frames, 4, "TIT2", 3, wide->str);
	text(frames, 4, "TALB", 3, "Old Album");
	b = mp3_24_of(frames);
	put_songs(fx, no_release);
	put_first(fx, b);
	make_chosen(fx);
	titles = g_strdup_printf("UPDATE meta_music_track SET title = CASE position WHEN 1 THEN '%s' WHEN 2 THEN '%s'"
		" ELSE title END; UPDATE meta_music_release SET catalogue = repeat('c', 64), barcode = repeat('1', 62);"
		"UPDATE meta_music_group SET secondary_types = '{compilation,soundtrack,spokenword,interview,audiobook,live,"
		"remix,demo}'", wide->str, limit->str);
	sql(fx, titles);
	compare(fx);
	expected = g_strdup_printf("kept too_long: %s -> -", wide->str);
	assert_change(fx, 1, "TIT2", expected);
	assert_change(fx, 2, "TIT2", "kept too_long: paper  harbour -> -");
	assert_change(fx, 3, "TIT2", "changed: Quite Engine -> Quiet Engine");
	assert_change(fx, 3, "TXXX:CATALOGNUMBER", "kept too_long: - -> -");
	assert_q(fx, "f,f,t", "SELECT string_agg((fields ? 'title')::text::char(1), ',' ORDER BY rel_path) FROM music_tag_file");
	assert_q(fx, "true true", "SELECT bool_and(kept @> '{catalogue,release_type}') || ' ' || bool_and(NOT kept @> '{barcode}')"
		" FROM music_tag_file");
	assert_change(fx, 1, "TALB", "changed: Old Album -> Copperfen Nights");
}

/* Two values that read as one text are not that text. */
static void
test_two_values(Fixture *fx, gconstpointer data)
{
	g_autoptr(GByteArray) frames = g_byte_array_new();
	g_autoptr(GByteArray) b = NULL;

	(void)data;
	frame(frames, 4, "TALB", "\003Copperfen\0Nights", 17);
	frame(frames, 4, "TIT2", "\003lantern\0song", 13);
	b = mp3_24_of(frames);
	put_songs(fx, no_release);
	put_first(fx, b);
	make_chosen(fx);
	sql(fx, "UPDATE meta_music_release SET title = 'Copperfen; Nights';"
		"UPDATE meta_music_track SET title = 'Lantern; Song' WHERE position = 1");
	compare(fx);
	assert_change(fx, 1, "TALB", "changed: Copperfen; Nights -> Copperfen; Nights");
	assert_change(fx, 1, "TIT2", "changed: lantern; song -> Lantern; Song");
}

/* Several artists in a file are not made one text, in either format. */
static void
test_several_artists(Fixture *fx, gconstpointer data)
{
	static const gchar *const entries[] = { "TITLE=Paper Harbour", "ARTIST=Bo Sample", "ARTIST=Cato Example",
		"ALBUMARTIST=Bo Sample", "ALBUMARTIST=Cato Example", NULL };
	g_autoptr(GByteArray) frames = g_byte_array_new();
	g_autoptr(GByteArray) b = NULL;

	(void)data;
	text(frames, 4, "TIT2", 3, "Lantern Song");
	frame(frames, 4, "TPE1", "\003Bo Sample\0Cato Example", 23);
	frame(frames, 4, "TPE2", "\003Bo Sample\0Cato Example", 23);
	b = mp3_24_of(frames);
	put_songs(fx, no_release);
	put_first(fx, b);
	put_flac(fx, 2, entries);
	make_chosen(fx);
	compare(fx);
	assert_change(fx, 1, "TPE1", "kept several_values: Bo Sample; Cato Example -> Bo Sample");
	assert_change(fx, 1, "TPE2", "kept several_values: Bo Sample; Cato Example -> Bo Sample");
	assert_change(fx, 2, "ARTIST", "kept several_values: Bo Sample -> Bo Sample"
		" | kept several_values: Cato Example -> -");
	assert_change(fx, 2, "ALBUMARTIST", "kept several_values: Bo Sample -> Bo Sample"
		" | kept several_values: Cato Example -> -");
	assert_change(fx, 3, "TPE2", "added: - -> Bo Sample");
	assert_change(fx, 1, "TXXX:MusicBrainz Artist Id", "added: - -> 33333333-0000-4000-8000-000000000001");
}

/* A group kept for every album is kept in this one, beside its own. */
static void
test_kept_everywhere(Fixture *fx, gconstpointer data)
{
	g_autoptr(GError) error = NULL;

	(void)data;
	put_songs(fx, no_release);
	make_chosen(fx);
	sql(fx, "UPDATE music_album SET tags_keep = '{title}'");
	g_assert_true(axis_settings_set(fx->settings, "music.fix_tags_keep", "album", &error));
	g_assert_no_error(error);
	compare(fx);
	assert_change(fx, 3, "TALB", "kept person: Old Album -> Copperfen Nights");
	assert_change(fx, 3, "TIT2", "kept person: Quite Engine -> Quiet Engine");
	assert_change(fx, 3, "TPE2", "added: - -> Bo Sample");
	assert_q(fx, "{title,album}", "SELECT keep FROM music_tag_album");
}

/* A field by the name it is stored with. */
static guint32
field_bit(const gchar *name)
{
	static const gchar *const field_names[AXIS_MUSIC_TAG_N_FIELDS] = { "title", "artist", "album_artist", "album",
		"track", "track_total", "disc", "disc_total", "date", "original_date", "release_id", "group_id", "recording_id",
		"release_track_id", "artist_id", "album_artist_id", "release_type", "release_status", "media", "barcode",
		"catalogue", "label", "compilation", "release_country", "asin", "script", "disc_id" };
	guint i;

	for (i = 0; i < AXIS_MUSIC_TAG_N_FIELDS; i++) {
		if (strcmp(field_names[i], name) == 0)
			return AXIS_MUSIC_TAG_BIT(i);
	}
	g_assert_not_reached();
	return 0;
}

/* The run that a plan is made for writes what the plan shows: each file is
 * written, into a copy, by the stored values and fields kept alone, and
 * compared with the same it has nothing left to change. */
static void
test_round_trip(Fixture *fx, gconstpointer data)
{
	static const gchar *const entries[] = { "TITLE=Quite Engine", "TRACKNUMBER=3/9", "GENRE=Folk", "GENRE=80s",
		"ARTIST=Bo Sample", "ARTIST=Cato Example", "ORIGINALDATE=2019-03-01", NULL };
	const gboolean certain = data != NULL;
	g_autoptr(GByteArray) frames = g_byte_array_new();
	g_autoptr(GByteArray) b = NULL;
	guint n;

	put_songs(fx, no_release);
	put_flac(fx, 3, entries);
	/* The first is of ID3v2.4, with another release's facts, a frame of 2.3,
	 * and old tags after its audio. */
	text(frames, 4, "TIT2", 3, "Lantern Sonq");
	frame(frames, 4, "TPE1", "\003Bo Sample\0Cato Example", 23);
	text(frames, 4, "TALB", 3, "Old Album");
	text(frames, 4, "TRCK", 3, "2/9");
	text(frames, 4, "TYER", 0, "1999");
	txxx(frames, 4, "ASIN", "B000EXAMPLE");
	txxx(frames, 4, "MusicBrainz Album Id", SECOND);
	b = mp3_24_of(frames);
	apev2(b);
	id3v1(b);
	put_first(fx, b);
	make_album(fx, "'best_fit'", "NULL", "true");
	/* The second is an outlier. */
	sql(fx, "UPDATE music_disk_file SET duration_ms = duration_ms + 30000 WHERE title = 'Paper Harbour'");
	if (certain)
		sql(fx, "UPDATE music_album SET chosen_release_id = (SELECT min(id) FROM meta_music_release)");
	compare(fx);
	for (n = 1; n <= SONGS; n++) {
		g_autofree gchar *source_path = g_strdup_printf("%s/0%u.%s", fx->folder, n, n == 3 ? "flac" : "mp3");
		g_autofree gchar *out_path = g_strdup_printf("%s/out-%u", fx->t->dir, n);
		g_autofree gchar *values = NULL;
		g_autofree gchar *kept = NULL;
		g_autofree gchar *sum = NULL;
		g_autofree gchar *why = NULL;
		g_auto(GStrv) names = NULL;
		AxisMusicTagFields fields;
		AxisMusicTagOptions options;
		struct stat proven;
		gint source;
		gint out;
		guint i;

		assert_file(fx, n, "changes");
		values = axis_test_library_q(fx->t, "SELECT fields FROM music_tag_file WHERE rel_path LIKE '%%/0%u.%%'", n);
		kept = axis_test_library_q(fx->t, "SELECT array_to_string(kept, ',') FROM music_tag_file"
			" WHERE rel_path LIKE '%%/0%u.%%'", n);
		g_assert_true(axis_music_fix_fields_from_json(values, &fields));
		memset(&options, 0, sizeof(options));
		options.expected = n == 3 ? AXIS_MUSIC_TAG_FLAC : AXIS_MUSIC_TAG_MP3;
		options.keep.unless_named = TRUE;
		names = g_strsplit(kept, ",", -1);
		for (i = 0; names[i] != NULL; i++)
			options.keep.fields |= field_bit(names[i]);
		source = open(source_path, O_RDONLY | O_CLOEXEC);
		out = open(out_path, O_RDWR | O_CREAT | O_EXCL | O_CLOEXEC, 0644);
		g_assert_true(axis_music_tag_write(&options, &fields, source, out, &proven, &sum, &why));
		axis_music_tag_fields_clear(&fields);
		close(source);
		close(out);
		/* The written file in the first one's place, as after a run. */
		g_assert_cmpint(g_rename(out_path, source_path), ==, 0);
	}
	scan_again(fx);
	sql(fx, "CREATE TABLE test_shown AS SELECT f.rel_path, c.key, c.place, c.after FROM music_tag_change c"
		" JOIN music_tag_file f ON f.id = c.tag_file_id WHERE c.action IN ('added', 'changed', 'style')");
	compare(fx);
	for (n = 1; n <= SONGS; n++)
		assert_file(fx, n, "matches");
	/* Each value shown is in its file now, and none that was kept is. */
	assert_q(fx, "t 0", "SELECT concat_ws(' ', count(*) > 20, count(*) FILTER (WHERE NOT EXISTS (SELECT 1"
		" FROM music_tag_change c JOIN music_tag_file f ON f.id = c.tag_file_id WHERE f.rel_path = s.rel_path"
		" AND c.key = s.key AND c.place = s.place AND c.before = s.after))) FROM test_shown s");
	assert_change(fx, 1, "TXXX:BARCODE", certain ? "same: 0000000000017 -> 0000000000017" :
		"kept not_sure: - -> 0000000000017");
	assert_change(fx, 3, "BARCODE", certain ? "same: 0000000000017 -> 0000000000017" :
		"kept not_sure: - -> 0000000000017");
	assert_change(fx, 3, "ORIGINALDATE", "same: 2019-03-01 -> 2019-03-01");
	assert_change(fx, 2, "TIT2", "kept outlier: paper  harbour -> Paper Harbour");
	assert_q(fx, "0", "SELECT count(*) FROM music_tag_change WHERE action NOT IN ('kept', 'same')");
}

static void
never_read(gpointer data, guint place, guint times)
{
	(void)data;
	(void)place;
	(void)times;
	g_assert_not_reached();
}

/* What was compared of the album before goes with its plan; a plan that is
 * compared already is left alone, and its files are not read. */
static void
test_superseded(Fixture *fx, gconstpointer data)
{
	g_autoptr(GError) error = NULL;

	(void)data;
	put_songs(fx, no_release);
	make_chosen(fx);
	compare(fx);
	compare(fx);
	assert_q(fx, "superseded,ready", "SELECT string_agg(state, ',' ORDER BY id) FROM music_tag_plan");
	assert_q(fx, "1 3", "SELECT count(*) || ' ' || (SELECT count(*) FROM music_tag_file) FROM music_tag_album");
	fx->hooks.read = never_read;
	g_assert_true(axis_music_fix_compare(fx->music, fx->compared, NULL, &error));
	g_assert_no_error(error);
	assert_q(fx, "1 3", "SELECT count(*) || ' ' || (SELECT count(*) FROM music_tag_file) FROM music_tag_album");
	/* No plan without an album. */
	g_assert_false(plan_album(fx, G_GINT64_CONSTANT(987654321), "alice", &error));
	g_assert_error(error, AXIS_MUSIC_ERROR, AXIS_MUSIC_ERROR_NOT_FOUND);
}

/* While the album is compared, a person keeps its titles; and with @again,
 * has it compared as well, which is done first. */
typedef struct
{
	Fixture  *fx;
	gboolean  again;
	guint     times;	/* how often it is still to happen */
	gint64    newer;
} Meanwhile;

static void
keep_meanwhile(gpointer data, guint place, guint times)
{
	Meanwhile *meanwhile = data;
	Fixture *fx = meanwhile->fx;
	g_autoptr(GError) error = NULL;

	if (place != 0 || times != 1 || meanwhile->times == 0)
		return;
	meanwhile->times--;
	sql(fx, "UPDATE music_album SET tags_keep = CASE WHEN tags_keep = '{title}' THEN '{album}'::text[]"
		" ELSE '{title}'::text[] END");
	if (!meanwhile->again)
		return;
	/* (A plan of every album, which leaves the album's own plan its album.) */
	g_assert_true(axis_music_fix_plan(fx->music, AXIS_MUSIC_FIX_SCOPE_ALL, 0, "bea", NULL, &error));
	meanwhile->newer = axis_test_library_n(fx->t, "SELECT max(id) FROM music_tag_album");
	g_assert_true(axis_music_fix_compare(fx->music, meanwhile->newer, NULL, &error));
	g_assert_no_error(error);
}

/* An older comparison that ends last stores nothing: the newer plan stays,
 * with what the person keeps. */
static void
test_newer_stays(Fixture *fx, gconstpointer data)
{
	Meanwhile meanwhile = { fx, TRUE, 1, 0 };
	g_autoptr(GError) error = NULL;

	(void)data;
	put_songs(fx, no_release);
	make_chosen(fx);
	fx->hooks.read = keep_meanwhile;
	fx->hooks.read_data = &meanwhile;
	compare(fx);
	assert_q(fx, "alice superseded 0,bea ready 1", "SELECT string_agg(concat_ws(' ', made_by, state, (SELECT count(*)"
		" FROM music_tag_album a WHERE a.plan_id = p.id)), ',' ORDER BY id) FROM music_tag_plan p");
	fx->compared = meanwhile.newer;
	assert_album(fx, "planned person");
	assert_change(fx, 3, "TIT2", "kept person: Quite Engine -> Quiet Engine");
	assert_q(fx, "3", "SELECT count(*) FROM music_tag_file");
}

/* A newer comparison that could not read the album is none: the older one is
 * stored. */
static void
test_newer_failed(Fixture *fx, gconstpointer data)
{
	g_autoptr(GError) error = NULL;

	(void)data;
	put_songs(fx, no_release);
	make_chosen(fx);
	g_assert_true(plan_album(fx, axis_test_library_n(fx->t, "SELECT id FROM music_album"), "alice", &error));
	g_assert_true(axis_music_fix_plan(fx->music, AXIS_MUSIC_FIX_SCOPE_ALL, 0, "bea", NULL, &error));
	sql(fx, "UPDATE music_tag_album SET state = 'failed', tries = 5, error = 'It does not read.' WHERE plan_id = 2");
	g_assert_true(axis_music_fix_compare(fx->music, fx->compared, NULL, &error));
	g_assert_no_error(error);
	assert_album(fx, "planned person");
	assert_q(fx, "3", "SELECT count(*) FROM music_tag_file");
}

/* What a person keeps, or a song matched to another track, while the album is
 * compared, is in its plan: it is read again.  One that changes each time is
 * given up, still to be compared. */
static void
test_changed_meanwhile(Fixture *fx, gconstpointer data)
{
	Meanwhile meanwhile = { fx, FALSE, 1, 0 };
	g_autoptr(GError) error = NULL;

	(void)data;
	put_songs(fx, no_release);
	make_chosen(fx);
	fx->hooks.read = keep_meanwhile;
	fx->hooks.read_data = &meanwhile;
	compare(fx);
	assert_album(fx, "planned person");
	assert_change(fx, 3, "TIT2", "kept person: Quite Engine -> Quiet Engine");
	meanwhile.times = 100;
	g_assert_true(plan_album(fx, axis_test_library_n(fx->t, "SELECT id FROM music_album"), "alice", &error));
	g_assert_false(axis_music_fix_compare(fx->music, fx->compared, NULL, &error));
	g_assert_error(error, AXIS_MUSIC_ERROR, AXIS_MUSIC_ERROR_FAILED);
	g_assert_cmpuint(meanwhile.times, ==, 97);
	assert_album(fx, "to_compare");
	/* The plan before it stays. */
	assert_q(fx, "3", "SELECT count(*) FROM music_tag_file");
}

/* ── A plan's albums, walked by the job ─────────────────────────── */

/* The music of the album and of @more others, "Paper Album 1" and on, each of
 * one song that Axis's import filed; in the order of their folders.  */
static void
more_albums(
	Fixture *fx,
	guint    more
){
	g_autoptr(AxisScanResult) scan = NULL;
	guint i;

	for (i = 1; i <= more; i++) {
		g_autofree gchar *folder = g_strdup_printf("%s/music/Bo Sample/Paper Album %u (2018)", fx->disk, i);
		g_autofree gchar *path = g_build_filename(folder, "01.mp3", NULL);
		g_autoptr(GByteArray) frames = old_frames("Lantern Song", "1/9", NULL);
		g_autoptr(GByteArray) bytes = mp3_of(frames);
		g_autofree gchar *statement = g_strdup_printf("WITH t AS (INSERT INTO meta_title (kind, provider, provider_id,"
			" title, year) VALUES ('album', 'musicbrainz', '66666666-0000-4000-8000-%012u', 'Paper Album %u', 2018)"
			" RETURNING id), g AS (INSERT INTO meta_music_group (title_id, primary_type) SELECT id, 'album' FROM t)"
			" INSERT INTO music_album (title_id, profile_id) SELECT id, (SELECT min(id) FROM music_profile) FROM t", i, i);

		g_assert_cmpint(g_mkdir_with_parents(folder, 0755), ==, 0);
		g_assert_true(g_file_set_contents(path, (const gchar *)bytes->data, (gssize)bytes->len, NULL));
		sql(fx, statement);
	}
	scan = axis_test_library_scan(fx->t, fx->root_id);
	sql(fx, "INSERT INTO music_file (album_id, file_id, track_id, recording_id, format, codec, length_ms, came)"
		" SELECT a.id, f.id, t.id, t.recording_id, 'mp3', 'mp3', t.length_ms, 'import' FROM music_album a"
		" JOIN meta_title m ON m.id = a.title_id JOIN library_file f ON f.rel_path LIKE '%/' || m.title || ' (2018)/%'"
		" JOIN meta_music_track t ON t.position = 1 JOIN meta_music_release r ON r.id = t.release_id AND r.mbid = '" FIRST
		"'");
}

static void
make_albums(
	Fixture *fx,
	guint    more
){
	put_songs(fx, no_release);
	make_chosen(fx);
	more_albums(fx, more);
}

/* A plan of @scope of @id, made as a person's request makes one. */
static gint64
make_plan(
	Fixture           *fx,
	AxisMusicFixScope  scope,
	gint64             id
){
	g_autoptr(GError) error = NULL;
	gint64 plan = 0;
	gboolean ok = axis_music_fix_plan(fx->music, scope, id, "alice", &plan, &error);

	g_assert_no_error(error);
	g_assert_true(ok);
	return plan;
}

static const AxisJobHandlerInfo *
compare_job(void)
{
	const AxisJobHandlerInfo *handler = axis_music_get_module()->job_handlers;

	while (g_strcmp0(handler->kind, AXIS_MUSIC_FIX_COMPARE_KIND) != 0)
		handler++;
	return handler;
}

/* The next job of the comparisons that can be claimed now, run as the queue
 * runs it: claimed, its handler called, and its end recorded.  Its last
 * words, or %NULL when there is none to claim. */
static gchar *
run_job_stopped(
	Fixture           *fx,
	AxisJobStopReason  stop,
	GError           **error
){
	static const gchar *const kinds[] = { AXIS_MUSIC_FIX_COMPARE_KIND, NULL };
	const AxisJobHandlerInfo *handler = compare_job();
	AxisDbConn *conn = axis_db_pool_acquire(fx->t->pool, NULL);
	g_autoptr(AxisJobClaim) claim = NULL;
	g_autoptr(JsonNode) payload = NULL;
	g_autoptr(GError) local = NULL;
	AxisJobContext *context;
	gchar *said;
	gboolean ok;

	g_assert_true(axis_job_claim(conn, handler->queue, kinds, "test", 600000, &claim, &local));
	axis_db_pool_release(fx->t->pool, conn);
	if (claim == NULL)
		return NULL;
	payload = json_from_string(claim->payload, NULL);
	context = axis_job_context_new(claim, json_node_get_object(payload), fx->t->pool, NULL, NULL, NULL);
	if (stop != AXIS_JOB_STOP_NONE)
		axis_job_context_stop(context, stop);
	fx->context = context;
	ok = handler->handler(context, fx->music, &local);
	fx->context = NULL;
	if (fx->handled != NULL)
		fx->handled(fx);
	said = g_strdup(context->progress_message != NULL ? context->progress_message : "");
	conn = axis_db_pool_acquire(fx->t->pool, NULL);
	if (ok)
		g_assert_true(axis_job_succeed(conn, claim->id, claim->lease_token, NULL));
	else if (axis_job_context_is_cancelled(context))
		g_assert_true(axis_job_hand_back(conn, claim->id, claim->lease_token, NULL, NULL));
	else
		g_assert_true(axis_job_fail(conn, claim->id, claim->lease_token, local->message, FALSE, 1, 1, NULL, NULL));
	axis_db_pool_release(fx->t->pool, conn);
	axis_job_context_unref(context);
	g_assert_true(ok == (local == NULL));
	if (error != NULL)
		*error = g_steal_pointer(&local);
	else
		g_assert_no_error(local);
	return said;
}

static gchar *
run_job(Fixture *fx)
{
	return run_job_stopped(fx, AXIS_JOB_STOP_NONE, NULL);
}

/* The states of the plan's albums, in their order. */
#define STATES "SELECT string_agg(state, ' ' ORDER BY place) FROM music_tag_album WHERE plan_id =" \
	" (SELECT max(id) FROM music_tag_plan)"
#define JOBS "SELECT count(*) FROM job WHERE kind = 'music.tags_compare'"
#define NOTHING_LEFT "Nothing is left to compare: a newer comparison took the albums, or they were removed from Axis"
/* The time of each waiting job, and of each waiting album, is now. */
#define DUE "UPDATE job SET run_at = now() WHERE state = 'queued'; UPDATE music_tag_album SET try_at = now()" \
	" WHERE try_at IS NOT NULL"

/* How the plan @plan stands is @now, and what is said of it @why. */
static void
assert_now(
	Fixture              *fx,
	gint64                plan,
	AxisMusicFixPlanNow   now,
	const gchar          *why
){
	g_autoptr(GError) error = NULL;
	g_autofree gchar *said = NULL;
	AxisMusicFixPlanNow is;

	g_assert_true(axis_music_fix_plan_look(fx->music, plan, &is, &said, &error));
	g_assert_no_error(error);
	g_assert_cmpint(is, ==, now);
	g_assert_cmpstr(said, ==, why);
}

/* What a plan of each scope lists, and its job; and one that would list
 * nothing is none. */
static void
test_plan_scopes(Fixture *fx, gconstpointer data)
{
	static const struct
	{
		AxisMusicFixScope scope;
		gint64            id;
	} none[] = { { AXIS_MUSIC_FIX_SCOPE_ALBUM, 987654321 }, { AXIS_MUSIC_FIX_SCOPE_ARTIST, 987654321 },
		{ AXIS_MUSIC_FIX_SCOPE_FOLDER, 987654321 } };
	gint64 folder;
	guint i;

	(void)data;
	make_albums(fx, 2);
	/* (One without a song on disk.) */
	sql(fx, "WITH t AS (INSERT INTO meta_title (kind, provider, provider_id, title) VALUES ('album', 'musicbrainz',"
		" '66666666-0000-4000-8000-000000000099', 'No Songs') RETURNING id) INSERT INTO music_album (title_id, profile_id)"
		" SELECT id, (SELECT min(id) FROM music_profile) FROM t");
	fx->hooks.read = never_read;
	make_plan(fx, AXIS_MUSIC_FIX_SCOPE_ALBUM, axis_test_library_n(fx->t, "SELECT min(id) FROM music_album"));
	make_plan(fx, AXIS_MUSIC_FIX_SCOPE_ARTIST, axis_test_library_n(fx->t, "SELECT id FROM meta_music_artist"));
	make_plan(fx, AXIS_MUSIC_FIX_SCOPE_FOLDER, fx->root_id);
#define LISTED "(SELECT string_agg(t.title, ', ' ORDER BY ta.place) FROM music_tag_album ta JOIN music_album a" \
	" ON a.id = ta.album_id JOIN meta_title t ON t.id = a.title_id WHERE ta.plan_id = p.id)"
	assert_q(fx, "album: Copperfen Nights: Copperfen Nights | artist: Bo Sample: Copperfen Nights | folder: music:"
		" Copperfen Nights, Paper Album 1, Paper Album 2", "SELECT string_agg(p.scope || ': ' || p.label || ': ' || " LISTED
		", ' | ' ORDER BY p.id) FROM music_tag_plan p");
	make_plan(fx, AXIS_MUSIC_FIX_SCOPE_ALL, 0);
	assert_q(fx, "all: Every album: Copperfen Nights, Paper Album 1, Paper Album 2", "SELECT p.scope || ': ' || p.label"
		" || ': ' || " LISTED " FROM music_tag_plan p ORDER BY id DESC LIMIT 1");
	/* The shorter ones first. */
	assert_q(fx, "album artist folder all", "SELECT string_agg(p.scope, ' ' ORDER BY j.priority DESC, j.run_at, j.id)"
		" FROM job j JOIN music_tag_plan p ON p.id = (j.payload->>'plan')::bigint WHERE j.state = 'queued'");
	/* An artist's also when it was asked for last. */
	make_plan(fx, AXIS_MUSIC_FIX_SCOPE_ARTIST, axis_test_library_n(fx->t, "SELECT id FROM meta_music_artist"));
	assert_q(fx, "album artist artist folder all", "SELECT string_agg(p.scope, ' ' ORDER BY j.priority DESC, j.run_at,"
		" j.id) FROM job j JOIN music_tag_plan p ON p.id = (j.payload->>'plan')::bigint WHERE j.state = 'queued'");
	/* (Of a folder that is no music.) */
	folder = axis_test_library_n(fx->t, "INSERT INTO library_root (volume_id, name, rel_path, media_type) SELECT volume_id,"
		" 'Films', 'films', 'movies' FROM library_root RETURNING id");
	for (i = 0; i <= G_N_ELEMENTS(none); i++) {
		g_autoptr(GError) error = NULL;

		g_assert_false(axis_music_fix_plan(fx->music, i < G_N_ELEMENTS(none) ? none[i].scope : AXIS_MUSIC_FIX_SCOPE_FOLDER,
			i < G_N_ELEMENTS(none) ? none[i].id : folder, "alice", NULL, &error));
		g_assert_error(error, AXIS_MUSIC_ERROR, AXIS_MUSIC_ERROR_NOT_FOUND);
		if (i >= 2)
			g_assert_cmpstr(error->message, ==, "There is no such library folder.");
	}
	sql(fx, "DELETE FROM music_file");
	{
		g_autoptr(GError) error = NULL;

		g_assert_false(axis_music_fix_plan(fx->music, AXIS_MUSIC_FIX_SCOPE_ALL, 0, "alice", NULL, &error));
		g_assert_error(error, AXIS_MUSIC_ERROR, AXIS_MUSIC_ERROR_NOT_FOUND);
	}
	assert_q(fx, "5 5", "SELECT count(*) || ' ' || (" JOBS ") FROM music_tag_plan");
}

/* A newer plan takes the albums that an older one has still to compare,
 * unless the older one goes first; what is compared stays until then. */
static void
test_plan_takes_over(Fixture *fx, gconstpointer data)
{
	const gint64 album = (make_albums(fx, 2), axis_test_library_n(fx->t, "SELECT min(id) FROM music_album"));
	g_autofree gchar *said = NULL;
	g_autofree gchar *ended = NULL;

	(void)data;
#define PLANS "SELECT string_agg(concat_ws(' ', p.scope, p.state, (SELECT count(*) FROM music_tag_album a" \
	" WHERE a.plan_id = p.id)), ', ' ORDER BY p.id) FROM music_tag_plan p"
	make_plan(fx, AXIS_MUSIC_FIX_SCOPE_ALBUM, album);
	make_plan(fx, AXIS_MUSIC_FIX_SCOPE_ALL, 0);
	assert_q(fx, "album comparing 1, all comparing 3", PLANS);
	make_plan(fx, AXIS_MUSIC_FIX_SCOPE_ALBUM, album);
	assert_q(fx, "album superseded 0, all comparing 2, album comparing 1", PLANS);
	/* The job of a plan that has nothing left ends at once. */
	fx->hooks.read = never_read;
	said = run_job(fx);
	g_assert_cmpstr(said, ==, NOTHING_LEFT);
	fx->hooks.read = NULL;
	ended = run_job(fx);
	g_assert_cmpstr(ended, ==, "Compared the tags of 1 of 1 album");
	/* (One compared, one still to be.) */
	sql(fx, "UPDATE music_tag_album SET state = 'planned', compared_at = now() WHERE plan_id = 2 AND place = 1");
	make_plan(fx, AXIS_MUSIC_FIX_SCOPE_FOLDER, fx->root_id);
	assert_q(fx, "album superseded 0, all ready 1, album ready 1, folder comparing 3", PLANS);
}

/* The number of looks at files, and what is to happen at one. */
typedef struct
{
	Fixture  *fx;
	gint      albums;	/* begun: each first look at a first file (atomic) */
	gint      act_at;	/* the album at which @act is called */
	void    (*act)(Fixture *fx);
} Watched;

static void
watch_read(gpointer data, guint place, guint times)
{
	Watched *watched = data;

	if (place == 0 && times == 0 && g_atomic_int_add(&watched->albums, 1) + 1 == watched->act_at && watched->act != NULL)
		watched->act(watched->fx);
}

/* Every album of the plan is compared once, and the job says how far it is. */
static void
test_walk(Fixture *fx, gconstpointer data)
{
	Watched watched = { fx, 0, 0, NULL };
	g_autofree gchar *before = NULL;
	g_autofree gchar *after = NULL;
	g_autofree gchar *said = NULL;
	g_autofree gchar *none = NULL;

	(void)data;
	make_albums(fx, 2);
	before = tree(fx->folder);
	fx->hooks.read = watch_read;
	fx->hooks.read_data = &watched;
	make_plan(fx, AXIS_MUSIC_FIX_SCOPE_ALL, 0);
	assert_q(fx, "comparing", "SELECT state FROM music_tag_plan");
	said = run_job(fx);
	g_assert_cmpstr(said, ==, "Compared the tags of 3 of 3 albums");
	assert_q(fx, "planned planned planned", STATES);
	assert_q(fx, "ready 5", "SELECT state || ' ' || (SELECT count(*) FROM music_tag_file) FROM music_tag_plan");
	g_assert_cmpint(watched.albums, ==, 3);
	/* In the plan's order. */
	assert_q(fx, "0 1 2", "SELECT string_agg(place::text, ' ' ORDER BY compared_at) FROM music_tag_album");
	/* And no other job is left. */
	none = run_job(fx);
	g_assert_null(none);
	assert_q(fx, "1", JOBS);
	after = tree(fx->folder);
	g_assert_cmpstr(after, ==, before);
}

/* An album that is not as it was indexed is said to need a scan. */
static void
test_walk_to_scan(Fixture *fx, gconstpointer data)
{
	g_autofree gchar *path = path_of(fx, 1);
	g_autofree gchar *said = NULL;

	(void)data;
	make_albums(fx, 1);
	axis_test_set_mtime(path, 1000000000, 0);
	make_plan(fx, AXIS_MUSIC_FIX_SCOPE_ALL, 0);
	said = run_job(fx);
	g_assert_cmpstr(said, ==, "Compared the tags of 1 of 2 albums; 1 left out (1 changed since the last scan: scan, then"
		" compare again)");
	assert_q(fx, "left planned", STATES);
}

static void
stop_job(Fixture *fx)
{
	axis_job_context_stop(fx->context, AXIS_JOB_STOP_SHUTDOWN);
}

/* A stop in the middle of an album leaves it still to be compared, with
 * nothing of it stored; the job goes back to the queue with its attempt, and
 * its next run compares the rest and no album again. */
static void
test_walk_stopped(Fixture *fx, gconstpointer data)
{
	Watched watched = { fx, 0, 2, stop_job };
	g_autoptr(GError) error = NULL;
	g_autofree gchar *said = NULL;
	g_autofree gchar *rest = NULL;

	(void)data;
	make_albums(fx, 2);
	fx->hooks.read = watch_read;
	fx->hooks.read_data = &watched;
	make_plan(fx, AXIS_MUSIC_FIX_SCOPE_ALL, 0);
	said = run_job_stopped(fx, AXIS_JOB_STOP_NONE, &error);
	g_assert_error(error, AXIS_JOB_ERROR, AXIS_JOB_ERROR_CANCELLED);
	g_assert_cmpstr(said, ==, "Comparing tags: 1 of 3 albums");
	assert_q(fx, "planned to_compare to_compare", STATES);
	assert_q(fx, "3 0", "SELECT count(*) || ' ' || (SELECT sum(tries) FROM music_tag_album) FROM music_tag_file");
	assert_q(fx, "queued 0 1", "SELECT state || ' ' || attempts || ' ' || (" JOBS ") FROM job");
	g_assert_cmpint(watched.albums, ==, 2);
	rest = run_job(fx);
	g_assert_cmpstr(rest, ==, "Compared the tags of 3 of 3 albums");
	g_assert_cmpint(watched.albums, ==, 4);
	assert_q(fx, "planned planned planned", STATES);
}

/* The second album of the plan does not read. */
static void
second_unreadable(gpointer data, guint place, guint times)
{
	Fixture *fx = data;
	g_autofree gchar *at = NULL;

	if (place != 0 || times != 0)
		return;
	at = axis_test_db_query(fx->t->db, "SELECT place FROM music_tag_album WHERE state = 'to_compare'"
		" AND (try_at IS NULL OR try_at <= now()) ORDER BY place LIMIT 1");
	fx->hooks.attribute = g_strcmp0(at, "1") == 0 ? unreadable_attribute : NULL;
}

/* An album whose disk gives an error each time holds none of the others up:
 * it is tried so often, after waits that grow, and then left with what was
 * wrong; and the plan is ready. */
static void
test_walk_disk_error(Fixture *fx, gconstpointer data)
{
	guint i;

	(void)data;
	make_albums(fx, 2);
	fx->hooks.read = second_unreadable;
	fx->hooks.read_data = fx;
	make_plan(fx, AXIS_MUSIC_FIX_SCOPE_ALL, 0);
	for (i = 1; i < AXIS_MUSIC_FIX_COMPARE_TRIES; i++) {
		g_autofree gchar *said = run_job(fx);
		g_autofree gchar *none = NULL;
		g_autofree gchar *wait = axis_test_db_query(fx->t->db, "SELECT round(extract(epoch FROM try_at - now()) / 60)"
			" || ' ' || tries FROM music_tag_album WHERE place = 1");
		g_autofree gchar *expected = g_strdup_printf("%.0f %u", i == 1 ? 1.0 : i == 2 ? 5.0 : i == 3 ? 25.0 : 125.0, i);

		g_assert_cmpstr(said, ==, "Compared the tags of 2 of 3 albums; 1 could not be read now and will be tried again");
		assert_q(fx, "planned to_compare planned", STATES);
		g_assert_cmpstr(wait, ==, expected);
		assert_q(fx, "t", "SELECT error LIKE 'Bo Sample/Paper Album 1 (2018)/01.mp3: Cannot look at a song''s file: %'"
			" FROM music_tag_album WHERE place = 1");
		/* One job waits as long, and none runs before. */
		assert_q(fx, "1 true", "SELECT count(*) || ' ' || bool_and(abs(extract(epoch FROM j.run_at - a.try_at)) < 5)"
			" FROM job j, music_tag_album a WHERE j.state = 'queued' AND a.place = 1");
		none = run_job(fx);
		g_assert_null(none);
		sql(fx, "UPDATE job SET run_at = now() WHERE state = 'queued'; UPDATE music_tag_album SET try_at = now()"
			" WHERE try_at IS NOT NULL");
	}
	{
		g_autofree gchar *said = run_job(fx);
		g_autofree gchar *none = NULL;

		g_assert_cmpstr(said, ==, "Compared the tags of 2 of 3 albums; 1 could not be read");
		none = run_job(fx);
		g_assert_null(none);
	}
	assert_q(fx, "planned failed planned", STATES);
	assert_q(fx, "ready", "SELECT state FROM music_tag_plan");
	assert_q(fx, "5 0", "SELECT tries || ' ' || (SELECT count(*) FROM job WHERE state = 'queued') FROM music_tag_album"
		" WHERE place = 1");
	/* A new comparison starts afresh, and what failed goes once it is done. */
	fx->hooks.read = NULL;
	fx->hooks.attribute = NULL;
	make_plan(fx, AXIS_MUSIC_FIX_SCOPE_ALL, 0);
	g_free(run_job(fx));
	assert_q(fx, "planned planned planned", STATES);
	assert_q(fx, "3 0", "SELECT count(*) || ' ' || count(error) FROM music_tag_album");
}

/* Another disk is away as a whole: its albums wait, and the first disk's are
 * compared. */
static void
test_walk_disk_away(Fixture *fx, gconstpointer data)
{
	g_autofree gchar *said = NULL;

	(void)data;
	make_albums(fx, 1);
	axis_test_library_unplug(fx->t, fx->disk, "disk1");
	make_plan(fx, AXIS_MUSIC_FIX_SCOPE_ALL, 0);
	said = run_job(fx);
	g_assert_cmpstr(said, ==, "Compared the tags of 0 of 2 albums; 2 could not be read now and will be tried again");
	assert_q(fx, "0 2", "SELECT (SELECT count(*) FROM music_tag_file) || ' ' || count(error) FROM music_tag_album");
	axis_test_library_plug(fx->t, fx->disk, "disk1");
	sql(fx, "UPDATE job SET run_at = now() WHERE state = 'queued'; UPDATE music_tag_album SET try_at = now()");
	g_free(run_job(fx));
	assert_q(fx, "planned planned", STATES);
	assert_q(fx, "0", "SELECT count(error) FROM music_tag_album");
}

/* The database goes away while an album is stored: the job fails, to be
 * tried again by the queue, and the album has no try the less. */
static void
test_walk_database_away(Fixture *fx, gconstpointer data)
{
	g_autoptr(GError) error = NULL;

	(void)data;
	make_albums(fx, 1);
	sql(fx, "CREATE SEQUENCE cuts; CREATE FUNCTION cut() RETURNS trigger LANGUAGE plpgsql AS $$ BEGIN"
		" IF NEW.place = 1 AND NEW.state = 'planned' AND nextval('cuts') = 1 THEN PERFORM pg_terminate_backend(pg_backend_pid()); END IF; RETURN NEW; END $$;"
		"CREATE TRIGGER cut BEFORE UPDATE ON music_tag_album FOR EACH ROW EXECUTE FUNCTION cut()");
	make_plan(fx, AXIS_MUSIC_FIX_SCOPE_ALL, 0);
	g_free(run_job_stopped(fx, AXIS_JOB_STOP_NONE, &error));
	g_assert_error(error, AXIS_DB_ERROR, AXIS_DB_ERROR_CONNECTION_LOST);
	assert_q(fx, "planned to_compare", STATES);
	assert_q(fx, "0 queued 1", "SELECT sum(tries) || ' ' || (SELECT state || ' ' || attempts FROM job)"
		" FROM music_tag_album");
	assert_q(fx, "0", "SELECT count(begun_at) FROM music_tag_album");
}

/* The database takes no connection any more, from an album's first look at a
 * file until the job's handler has returned. */
static void
refuse_connections(gpointer data, guint place, guint times)
{
	Fixture *fx = data;
	g_autofree gchar *statement = g_strdup_printf("ALTER DATABASE \"%s\" ALLOW_CONNECTIONS false",
		axis_test_db_get_name(fx->t->db));

	if (place != 0 || times != 0)
		return;
	g_free(axis_test_db_admin_query(fx->t->db, statement));
	/* (Each is waited for: a connection whose end is still under way takes one
	 * statement more, and the job would find it lost, not refused.) */
	sql(fx, "SELECT pg_terminate_backend(pid, 5000) FROM pg_stat_activity WHERE datname = current_database()"
		" AND pid <> pg_backend_pid()");
}

static void
allow_connections(gpointer data)
{
	Fixture *fx = data;
	g_autofree gchar *statement = g_strdup_printf("ALTER DATABASE \"%s\" ALLOW_CONNECTIONS true",
		axis_test_db_get_name(fx->t->db));

	g_free(axis_test_db_admin_query(fx->t->db, statement));
}

static void
retry_job(Fixture *fx)
{
	static const gchar *const kinds[] = { AXIS_MUSIC_FIX_COMPARE_KIND, NULL };
	static const gchar *const queues[] = { AXIS_MUSIC_FIX_COMPARE_QUEUE, NULL };
	AxisDbConn *conn = axis_db_pool_acquire(fx->t->pool, NULL);
	AxisJobRetryOutcome outcome;

	g_assert_true(axis_job_retry(conn, axis_test_library_n(fx->t, "SELECT max(id) FROM job"), kinds, queues, "alice",
		&outcome, NULL, NULL));
	axis_db_pool_release(fx->t->pool, conn);
	g_assert_cmpint(outcome, ==, AXIS_JOB_RETRY_DONE);
}

/* The database refuses its connections each time the job is at an album: the
 * album has no try the less, also where that could not be written then.  The
 * job fails for good after its last attempt; the plan then says that it
 * stopped and why, nothing goes on by itself, and Retry does. */
static void
test_walk_database_refused(Fixture *fx, gconstpointer data)
{
	const gint64 plan = (make_albums(fx, 1), make_plan(fx, AXIS_MUSIC_FIX_SCOPE_ALL, 0));
	g_autoptr(GError) error = NULL;
	g_autofree gchar *why = NULL;
	g_autofree gchar *said = NULL;
	AxisMusicFixPlanNow now;
	guint i;

	(void)data;
	axis_test_log_allow(G_LOG_LEVEL_WARNING, "*database connection*");
	fx->hooks.read = refuse_connections;
	fx->hooks.read_data = fx;
	fx->handled = allow_connections;
	for (i = 1; i <= AXIS_MUSIC_FIX_COMPARE_ATTEMPTS; i++) {
		assert_now(fx, plan, AXIS_MUSIC_FIX_PLAN_COMPARING, NULL);
		g_clear_error(&error);
		g_free(run_job_stopped(fx, AXIS_JOB_STOP_NONE, &error));
		g_assert_error(error, AXIS_DB_ERROR, AXIS_DB_ERROR_CONNECT);
		assert_q(fx, "0 0", "SELECT sum(tries) || ' ' || count(error) FROM music_tag_album");
		sql(fx, DUE);
	}
	assert_q(fx, "failed 8", "SELECT string_agg(state || ' ' || attempts, ', ') FROM job");
	g_assert_true(axis_music_fix_plan_look(fx->music, plan, &now, &why, NULL));
	g_assert_cmpint(now, ==, AXIS_MUSIC_FIX_PLAN_STOPPED);
	g_assert_true(g_str_has_prefix(why, "The comparison stopped: "));
	g_assert_nonnull(strstr(why, error->message));
	fx->hooks.read = NULL;
	fx->handled = NULL;
	g_assert_null(run_job(fx));
	retry_job(fx);
	said = run_job(fx);
	g_assert_cmpstr(said, ==, "Compared the tags of 2 of 2 albums");
	assert_q(fx, "0", "SELECT sum(tries) FROM music_tag_album");
	assert_now(fx, plan, AXIS_MUSIC_FIX_PLAN_READY, NULL);
}

/* What happens to an album that waits for its next try, the last of its plan,
 * and how the plan ends. */
typedef struct
{
	const gchar *act;	/* SQL; %NULL: a person's plan of the album itself */
	const gchar *states;	/* of the first plan's albums, then its own */
} Gone;

static const Gone waiting_gone[] = {
	{ "DELETE FROM music_album WHERE id = (SELECT max(id) FROM music_album)", "planned ready" },
	{ "DELETE FROM music_album", "superseded" },
	{ "UPDATE music_album SET tags_skipped = true WHERE id = (SELECT max(id) FROM music_album)", "planned skipped ready" },
	{ "DELETE FROM music_file WHERE album_id = (SELECT max(id) FROM music_album)", "planned left ready" },
	{ NULL, "planned ready" },
};

/* A plan ends, and queues no job any more, when its last album is removed,
 * skipped, emptied or taken over while it waits for its next try. */
static void
test_walk_waiting_gone(Fixture *fx, gconstpointer data)
{
	const Gone *gone = data;
	const gint64 plan = (make_albums(fx, 1), make_plan(fx, AXIS_MUSIC_FIX_SCOPE_ALL, 0));
	guint i;

	fx->hooks.read = second_unreadable;
	fx->hooks.read_data = fx;
	g_free(run_job(fx));
	assert_q(fx, "planned to_compare", STATES);
	assert_q(fx, "1", JOBS " AND state = 'queued'");
	fx->hooks.read = NULL;
	fx->hooks.attribute = NULL;
	if (gone->act != NULL)
		sql(fx, gone->act);
	else
		make_plan(fx, AXIS_MUSIC_FIX_SCOPE_ALBUM, axis_test_library_n(fx->t, "SELECT max(id) FROM music_album"));
	for (i = 0; i < 4; i++) {
		sql(fx, DUE);
		g_free(run_job(fx));
	}
	assert_q(fx, "0", JOBS " AND state <> 'succeeded'");
	assert_q(fx, gone->act != NULL ? "2" : "3", JOBS);
	assert_q(fx, gone->states, "SELECT concat_ws(' ', (SELECT string_agg(a.state, ' ' ORDER BY a.place)"
		" FROM music_tag_album a WHERE a.plan_id = p.id), p.state) FROM music_tag_plan p ORDER BY id LIMIT 1");
	assert_now(fx, plan, g_str_has_suffix(gone->states, "ready") ? AXIS_MUSIC_FIX_PLAN_READY :
		AXIS_MUSIC_FIX_PLAN_SUPERSEDED, NULL);
}

/* An album's own plan that waits, and whose album a longer comparison compares
 * meanwhile, keeps that one going, and then ends without reading it again. */
static void
test_person_waits_later(Fixture *fx, gconstpointer data)
{
	g_autofree gchar *all = NULL;
	g_autofree gchar *own = NULL;

	(void)data;
	make_albums(fx, 2);
	fx->hooks.attribute = unreadable_attribute;
	make_plan(fx, AXIS_MUSIC_FIX_SCOPE_ALBUM, axis_test_library_n(fx->t, "SELECT max(id) FROM music_album"));
	g_free(run_job(fx));
	fx->hooks.attribute = NULL;
	assert_q(fx, "t", "SELECT run_at > now() + interval '30 seconds' FROM job WHERE state = 'queued'");
	make_plan(fx, AXIS_MUSIC_FIX_SCOPE_ALL, 0);
	/* (It goes first in the queue, but it is not due.) */
	all = run_job(fx);
	g_assert_cmpstr(all, ==, "Compared the tags of 3 of 3 albums");
	sql(fx, DUE);
	own = run_job(fx);
	g_assert_cmpstr(own, ==, NOTHING_LEFT);
	assert_q(fx, "superseded ready", "SELECT string_agg(state, ' ' ORDER BY id) FROM music_tag_plan");
	assert_q(fx, "0", JOBS " AND state <> 'succeeded'");
}

/* ── Axis ends in an album ──────────────────────────────────────── */

/* A run of the job that can end as in a crash: its thread stays for ever, as
 * far as the test and the database see, in the album whose file ends Axis. */
typedef struct
{
	Fixture  *fx;
	GMutex    lock;
	GCond     cond;
	guint     crashed;	/* (lock) */
	guint     ended;	/* (lock) */
	gboolean  release;	/* (lock) */
} Crash;

typedef struct
{
	Crash          *crash;
	AxisJobClaim   *claim;
	JsonNode       *payload;
	AxisJobContext *context;
	GThread        *thread;
	gboolean        ok;
} CrashRun;

/* The second album of the plan ends Axis. */
static void
crash_read(gpointer data, guint place, guint times)
{
	Crash *crash = data;
	g_autofree gchar *at = NULL;

	if (place != 0 || times != 0)
		return;
	g_mutex_lock(&crash->lock);
	at = crash->release ? NULL : axis_test_db_query(crash->fx->t->db, "SELECT place FROM music_tag_album"
		" WHERE state = 'to_compare' AND (try_at IS NULL OR try_at <= now()) ORDER BY place LIMIT 1");
	if (g_strcmp0(at, "1") == 0) {
		crash->crashed++;
		g_cond_broadcast(&crash->cond);
		while (!crash->release)
			g_cond_wait(&crash->cond, &crash->lock);
	}
	g_mutex_unlock(&crash->lock);
}

static gpointer
crash_thread(gpointer data)
{
	CrashRun *run = data;

	run->ok = compare_job()->handler(run->context, run->crash->fx->music, NULL);
	g_mutex_lock(&run->crash->lock);
	run->crash->ended++;
	g_cond_broadcast(&run->crash->cond);
	g_mutex_unlock(&run->crash->lock);
	return NULL;
}

static void
crash_run_free(gpointer data)
{
	CrashRun *run = data;

	axis_job_context_stop(run->context, AXIS_JOB_STOP_SHUTDOWN);
	g_thread_join(run->thread);
	axis_job_context_unref(run->context);
	axis_job_claim_free(run->claim);
	json_node_unref(run->payload);
	g_free(run);
}

/* The next job of the comparisons, until it ends (%FALSE, as succeeded) or
 * Axis does (%TRUE), whose next start then takes it back. */
static gboolean
run_to_crash(
	Crash     *crash,
	GPtrArray *runs
){
	static const gchar *const kinds[] = { AXIS_MUSIC_FIX_COMPARE_KIND, NULL };
	CrashRun *run = g_new0(CrashRun, 1);
	AxisDbPool *pool = crash->fx->t->pool;
	AxisDbConn *conn = axis_db_pool_acquire(pool, NULL);
	guint crashed;
	guint ended;
	gboolean ends;

	run->crash = crash;
	g_assert_true(axis_job_claim(conn, AXIS_MUSIC_FIX_COMPARE_QUEUE, kinds, "test", 1, &run->claim, NULL));
	axis_db_pool_release(pool, conn);
	g_assert_nonnull(run->claim);
	run->payload = json_from_string(run->claim->payload, NULL);
	run->context = axis_job_context_new(run->claim, json_node_get_object(run->payload), pool, NULL, NULL, NULL);
	g_mutex_lock(&crash->lock);
	crashed = crash->crashed;
	ended = crash->ended;
	run->thread = g_thread_new("crash", crash_thread, run);
	g_ptr_array_add(runs, run);
	while (crash->crashed == crashed && crash->ended == ended)
		g_cond_wait(&crash->cond, &crash->lock);
	ends = crash->crashed > crashed;
	g_mutex_unlock(&crash->lock);
	conn = axis_db_pool_acquire(pool, NULL);
	if (ends) {
		g_usleep(5000);
		g_assert_true(axis_job_sweep_expired_leases(conn, kinds, NULL, NULL, NULL));
	} else {
		g_assert_true(run->ok);
		g_assert_true(axis_job_succeed(conn, run->claim->id, run->claim->lease_token, NULL));
	}
	axis_db_pool_release(pool, conn);
	return ends;
}

/* An album in which Axis ends each time has its tries like one that does not
 * read: the next start goes on with the others, no job fails for it, and after
 * its last try it is left with what was wrong. */
static void
test_walk_crash(Fixture *fx, gconstpointer data)
{
	g_autoptr(GPtrArray) runs = g_ptr_array_new_with_free_func(crash_run_free);
	Crash crash = { 0 };
	guint i;

	(void)data;
	axis_test_log_allow(G_LOG_LEVEL_WARNING, "*the lease of worker*");
	crash.fx = fx;
	g_mutex_init(&crash.lock);
	g_cond_init(&crash.cond);
	make_albums(fx, 2);
	fx->hooks.read = crash_read;
	fx->hooks.read_data = &crash;
	make_plan(fx, AXIS_MUSIC_FIX_SCOPE_ALL, 0);
	for (i = 1; i <= AXIS_MUSIC_FIX_COMPARE_TRIES; i++) {
		g_autofree gchar *expected = g_strdup_printf("%u %s", i, i < AXIS_MUSIC_FIX_COMPARE_TRIES ? "to_compare" : "failed");

		g_assert_true(run_to_crash(&crash, runs));
		assert_q(fx, "1", "SELECT string_agg(place::text, ' ') FROM music_tag_album WHERE begun_at IS NOT NULL");
		/* The next start. */
		g_assert_false(run_to_crash(&crash, runs));
		assert_q(fx, expected, "SELECT tries || ' ' || state FROM music_tag_album WHERE place = 1 AND begun_at IS NULL"
			" AND error LIKE 'Axis or its database stopped while %'");
		assert_q(fx, "planned planned", "SELECT string_agg(state, ' ') FROM music_tag_album WHERE place <> 1");
		sql(fx, DUE);
	}
	assert_q(fx, "ready", "SELECT state FROM music_tag_plan");
	assert_q(fx, "0", JOBS " AND state <> 'succeeded'");
	g_mutex_lock(&crash.lock);
	crash.release = TRUE;
	g_cond_broadcast(&crash.cond);
	g_mutex_unlock(&crash.lock);
	g_ptr_array_set_size(runs, 0);
	assert_q(fx, "planned failed planned", STATES);
	g_cond_clear(&crash.cond);
	g_mutex_clear(&crash.lock);
}

/* ── A late cancel, how a plan stands, and the locks ────────────── */

/* Cancels the job as it says its last words. */
static gpointer
cancel_at_end(gpointer data)
{
	Fixture *fx = data;
	AxisJobContext *context = fx->context;
	AxisDbConn *conn;
	gboolean last = FALSE;

	while (!last) {
		g_mutex_lock(&context->lock);
		last = context->progress_message != NULL && g_str_has_prefix(context->progress_message, "Compared ");
		g_mutex_unlock(&context->lock);
		g_usleep(5000);
	}
	conn = axis_db_pool_acquire(fx->t->pool, NULL);
	g_assert_true(axis_job_cancel(conn, axis_job_context_get_id(context), NULL, NULL));
	axis_db_pool_release(fx->t->pool, conn);
	axis_job_context_stop(context, AXIS_JOB_STOP_CANCELLED);
	return NULL;
}

static GThread *cancelling;

static void
second_unreadable_cancelled(gpointer data, guint place, guint times)
{
	second_unreadable(data, place, times);
	if (cancelling == NULL)
		cancelling = g_thread_new("cancel", cancel_at_end, data);
}

/* A cancel in the job's last words leaves no next job; and one that comes when
 * the next job is queued already ends that one before it reads anything, until
 * a person retries it. */
static void
test_cancel_late(Fixture *fx, gconstpointer data)
{
	const gboolean queued = data != NULL;
	const gint64 plan = (make_albums(fx, 1), make_plan(fx, AXIS_MUSIC_FIX_SCOPE_ALL, 0));
	g_autoptr(GError) error = NULL;
	g_autofree gchar *said = NULL;

	fx->hooks.read = queued ? second_unreadable : second_unreadable_cancelled;
	fx->hooks.read_data = fx;
	cancelling = NULL;
	g_free(run_job_stopped(fx, AXIS_JOB_STOP_NONE, &error));
	if (queued) {
		g_assert_no_error(error);
		sql(fx, "UPDATE job SET cancel_requested = true WHERE state = 'succeeded';" DUE);
		fx->hooks.read = never_read;
		g_free(run_job_stopped(fx, AXIS_JOB_STOP_NONE, &error));
		g_assert_nonnull(error);
		assert_q(fx, "succeeded cancelled", "SELECT string_agg(state::text, ' ' ORDER BY id) FROM job");
	} else {
		g_thread_join(cancelling);
		g_assert_error(error, AXIS_JOB_ERROR, AXIS_JOB_ERROR_CANCELLED);
		assert_q(fx, "cancelled", "SELECT string_agg(state::text, ' ' ORDER BY id) FROM job");
	}
	assert_q(fx, "planned to_compare", STATES);
	assert_now(fx, plan, AXIS_MUSIC_FIX_PLAN_CANCELLED, "The comparison was cancelled.");
	fx->hooks.read = NULL;
	fx->hooks.attribute = NULL;
	retry_job(fx);
	sql(fx, DUE);
	said = run_job(fx);
	g_assert_cmpstr(said, ==, "Compared the tags of 2 of 2 albums");
	assert_now(fx, plan, AXIS_MUSIC_FIX_PLAN_READY, NULL);
}

/* How a plan stands is read from its job too. */
static void
test_plan_look(Fixture *fx, gconstpointer data)
{
	const gint64 plan = (make_albums(fx, 1), make_plan(fx, AXIS_MUSIC_FIX_SCOPE_ALL, 0));
	const gint64 newer = make_plan(fx, AXIS_MUSIC_FIX_SCOPE_ALL, 0);

	(void)data;
	fx->hooks.read = never_read;
	assert_now(fx, 987654321, AXIS_MUSIC_FIX_PLAN_GONE, NULL);
	assert_now(fx, plan, AXIS_MUSIC_FIX_PLAN_SUPERSEDED, NULL);
	assert_now(fx, newer, AXIS_MUSIC_FIX_PLAN_COMPARING, NULL);
	sql(fx, "UPDATE job SET state = 'failed', finished_at = now(), last_error = 'the disk is away'");
	assert_now(fx, newer, AXIS_MUSIC_FIX_PLAN_STOPPED, "The comparison stopped: the disk is away");
	/* (A job that waits counts before one that has ended since.) */
	sql(fx, "INSERT INTO job (kind, queue, payload, max_attempts) SELECT kind, queue, payload, 8 FROM job"
		" ORDER BY id DESC LIMIT 1");
	assert_now(fx, newer, AXIS_MUSIC_FIX_PLAN_COMPARING, NULL);
	sql(fx, "UPDATE job SET state = 'cancelled', cancel_requested = true, finished_at = now() + interval '1 second'"
		" WHERE state = 'queued'");
	assert_now(fx, newer, AXIS_MUSIC_FIX_PLAN_CANCELLED, "The comparison was cancelled.");
	sql(fx, "DELETE FROM job");
	assert_now(fx, newer, AXIS_MUSIC_FIX_PLAN_STOPPED, "The comparison stopped, and its job is no longer kept.");
}

/* Has the album and the plan locked, as a newer plan that is being made has,
 * and takes the album's row once somebody waits for it. */
static gpointer
take_album(gpointer data)
{
	Fixture *fx = data;
	AxisDbConn *conn = axis_db_pool_acquire(fx->t->pool, NULL);
	g_autoptr(GError) error = NULL;
	guint i;

	g_assert_true(axis_db_conn_begin(conn, NULL));
	g_assert_true(axis_db_conn_exec(conn, "SELECT 1 FROM music_album ORDER BY id FOR KEY SHARE", 0, NULL, NULL, NULL));
	g_assert_true(axis_db_conn_exec(conn, "SELECT 1 FROM music_tag_plan ORDER BY id FOR UPDATE", 0, NULL, NULL, NULL));
	g_atomic_int_set(&fx->locked, 1);
	for (i = 0; i < 2000; i++) {
		g_autoptr(AxisDbResult) row = NULL;

		g_assert_true(axis_db_conn_exec(conn, "SELECT 1 FROM pg_stat_activity WHERE datname = current_database()"
			" AND wait_event_type = 'Lock'", 0, NULL, &row, NULL));
		if (axis_db_result_get_n_rows(row) > 0)
			break;
		g_usleep(5000);
	}
	g_assert_true(axis_db_conn_exec(conn, "DELETE FROM music_tag_album WHERE state = 'to_compare'", 0, NULL, NULL,
		&error));
	g_assert_no_error(error);
	g_assert_true(axis_db_conn_commit(conn, NULL));
	axis_db_pool_release(fx->t->pool, conn);
	return NULL;
}

/* An album's last failed try, and a newer plan that takes the album at that
 * moment, lock in the same order: neither is ended by the database. */
static void
test_lock_order(Fixture *fx, gconstpointer data)
{
	GThread *thread;

	(void)data;
	make_albums(fx, 1);
	make_plan(fx, AXIS_MUSIC_FIX_SCOPE_ALL, 0);
	g_free(run_job(fx));
	make_plan(fx, AXIS_MUSIC_FIX_SCOPE_ALL, 0);
	/* (The first is compared: the plan's end hangs on the second.) */
	sql(fx, "UPDATE music_tag_album SET state = 'planned', compared_at = now() WHERE plan_id = 2 AND place = 0;"
		"UPDATE music_tag_album SET tries = 4, error = 'It does not read.' WHERE plan_id = 2 AND place = 1");
	fx->hooks.attribute = unreadable_attribute;
	thread = g_thread_new("take", take_album, fx);
	while (g_atomic_int_get(&fx->locked) == 0)
		g_usleep(1000);
	g_free(run_job(fx));
	g_thread_join(thread);
	assert_q(fx, "ready", "SELECT state FROM music_tag_plan WHERE id = 2");
	assert_q(fx, "0", JOBS " AND state <> 'succeeded'");
}

/* Work of others on the disks, as SQL that begins and ends it. */
typedef struct
{
	const gchar *begin;
	const gchar *end;
	const gchar *words;
} Busy;

/* What the job said while it waited, noted at the first look at a file. */
static void
note_said(gpointer data, guint place, guint times)
{
	Fixture *fx = data;

	if (place == 0 && times == 0 && fx->said == NULL) {
		fx->looked_at = g_get_monotonic_time();
		fx->said = g_strdup(fx->context->progress_message);
	}
}

static gpointer
end_busy(gpointer data)
{
	Fixture *fx = data;
	g_usleep(300000);
	fx->ended_at = g_get_monotonic_time();
	g_assert_true(axis_db_pool_exec(fx->t->pool, fx->end, 0, NULL, NULL, NULL));
	return NULL;
}

static gpointer
stop_soon(gpointer data)
{
	Fixture *fx = data;

	g_usleep(300000);
	axis_job_context_stop(fx->context, AXIS_JOB_STOP_SHUTDOWN);
	return NULL;
}

/* The walk waits for the others, says so, and goes on once they are done;
 * where they never are, it goes on after its longest wait for each album.  An
 * album asked for by itself waits for none. */
static void
test_gives_way(Fixture *fx, gconstpointer data)
{
	const Busy *busy = data;
	g_autofree gchar *said = NULL;
	g_autofree gchar *waited = NULL;
	GThread *thread;
	gint64 started;

	make_albums(fx, 1);
	fx->hooks.read = note_said;
	fx->hooks.read_data = fx;
	sql(fx, busy->begin);
	fx->end = busy->end;
	make_plan(fx, AXIS_MUSIC_FIX_SCOPE_ALBUM, axis_test_library_n(fx->t, "SELECT max(id) FROM music_album"));
	started = g_get_monotonic_time();
	g_free(run_job(fx));
	g_assert_cmpstr(fx->said, ==, "Comparing tags: 0 of 1 album");
	g_assert_cmpint(g_get_monotonic_time() - started, <, 10 * G_USEC_PER_SEC);

	g_clear_pointer(&fx->said, g_free);
	make_plan(fx, AXIS_MUSIC_FIX_SCOPE_ALL, 0);
	thread = g_thread_new("end-busy", end_busy, fx);
	said = run_job(fx);
	g_thread_join(thread);
	g_assert_cmpint(fx->looked_at, >=, fx->ended_at);
	g_assert_cmpstr(said, ==, "Compared the tags of 2 of 2 albums");

	sql(fx, busy->begin);
	fx->hooks.give_way_ms = 200;
	fx->hooks.read = NULL;
	make_plan(fx, AXIS_MUSIC_FIX_SCOPE_ALL, 0);
	/* (Its words while it waits, from a handler that is told to stop then.) */
	{
		g_autoptr(GError) error = NULL;

		fx->hooks.give_way_ms = 60000;
		thread = g_thread_new("stop", stop_soon, fx);
		waited = run_job_stopped(fx, AXIS_JOB_STOP_NONE, &error);
		g_thread_join(thread);
		g_assert_error(error, AXIS_JOB_ERROR, AXIS_JOB_ERROR_CANCELLED);
		g_assert_cmpstr(waited, ==, busy->words);
		assert_q(fx, "to_compare to_compare", STATES);
		fx->hooks.give_way_ms = 200;
	}
	started = g_get_monotonic_time();
	g_free(run_job(fx));
	g_assert_cmpint(g_get_monotonic_time() - started, >=, 400000);
	assert_q(fx, "planned planned", STATES);
}

static void
ask_for_album(Fixture *fx)
{
	make_plan(fx, AXIS_MUSIC_FIX_SCOPE_ALBUM, axis_test_library_n(fx->t, "SELECT max(id) FROM music_album"));
}

/* A person's album, asked for while a collection is compared, is next after
 * the album in hand; then the collection goes on where it was. */
static void
test_person_first(Fixture *fx, gconstpointer data)
{
	Watched watched = { fx, 0, 1, ask_for_album };
	g_autofree gchar *first = NULL;
	g_autofree gchar *second = NULL;
	g_autofree gchar *third = NULL;

	(void)data;
	make_albums(fx, 2);
	fx->hooks.read = watch_read;
	fx->hooks.read_data = &watched;
	make_plan(fx, AXIS_MUSIC_FIX_SCOPE_ALL, 0);
	first = run_job(fx);
	g_assert_cmpstr(first, ==, "Comparing tags: 1 of 2 albums; a shorter comparison goes first");
	assert_q(fx, "all album", "SELECT string_agg(p.scope, ' ' ORDER BY j.priority, j.id) FROM job j JOIN music_tag_plan p"
		" ON p.id = (j.payload->>'plan')::bigint WHERE j.state = 'queued'");
	second = run_job(fx);
	g_assert_cmpstr(second, ==, "Compared the tags of 1 of 1 album");
	third = run_job(fx);
	g_assert_cmpstr(third, ==, "Compared the tags of 2 of 2 albums");
	g_assert_cmpint(watched.albums, ==, 3);
	assert_q(fx, "ready ready", "SELECT string_agg(state, ' ') FROM music_tag_plan");
	assert_q(fx, "0", JOBS " AND state <> 'succeeded'");
}

static gssize
slow_attribute(const gchar *name, gchar *value, gsize size)
{
	(void)value;
	(void)size;
	if (strcmp(name, "security.ima") == 0)
		g_usleep(120000);
	errno = ENODATA;
	return -1;
}

static void
note_rest(gpointer data, gint64 us)
{
	g_array_append_val((GArray *)data, us);
}

/* After each look at a file there is a rest: as long as the look took, at
 * least the shortest one the first time, and longer for a file with much to
 * read, so that no more than the rate is read. */
static void
test_pace(Fixture *fx, gconstpointer data)
{
	g_autoptr(GArray) rests = g_array_new(FALSE, FALSE, sizeof(gint64));
	g_autoptr(GByteArray) frames = old_frames("Paper Harbour", "2/9", NULL);
	g_autoptr(GByteArray) picture = g_byte_array_new();
	g_autoptr(GByteArray) bytes = NULL;
	guint i;

	(void)data;
	put_songs(fx, no_release);
	/* (A cover of 8 MB is 200 ms at the rate.) */
	put_noise(picture, 8000000, 3);
	frame(frames, 3, "APIC", picture->data, picture->len);
	bytes = mp3_of(frames);
	put_file(fx, 2, "mp3", bytes);
	make_chosen(fx);
	fx->hooks.rest = note_rest;
	fx->hooks.read_data = rests;
	compare(fx);
	g_assert_cmpuint(rests->len, ==, 6);
	for (i = 0; i < 3; i++)
		g_assert_cmpint(g_array_index(rests, gint64, i), >=, AXIS_MUSIC_FIX_COMPARE_REST_MS * 1000);
	/* (What the look took is taken off, and what is more than half of the time
	 * is rested.) */
	g_assert_cmpint(g_array_index(rests, gint64, 1), >=, 100000);
	g_array_set_size(rests, 0);
	fx->hooks.attribute = slow_attribute;
	compare(fx);
	for (i = 0; i < 3; i++)
		g_assert_cmpint(g_array_index(rests, gint64, i), >=, i == 1 ? 100000 : 120000);
	for (i = 0; i < rests->len; i++)
		g_assert_cmpint(g_array_index(rests, gint64, i), <=, AXIS_MUSIC_FIX_COMPARE_REST_MAX_S * G_USEC_PER_SEC);
}

static gint slow_ms;	/* the first look only (atomic) */

static gssize
slow_once(const gchar *name, gchar *value, gsize size)
{
	const gint ms = g_atomic_int_get(&slow_ms);

	(void)name;
	(void)value;
	(void)size;
	if (ms > 0) {
		g_atomic_int_set(&slow_ms, 0);
		g_usleep((gulong)ms * 1000);
	}
	errno = ENODATA;
	return -1;
}

static gssize
slow_unreadable(const gchar *name, gchar *value, gsize size)
{
	(void)slow_once(name, value, size);
	errno = EIO;
	return -1;
}

/* After a look that fails there is the same rest, before the next album's
 * file is looked at: one for each album here, whose first file fails. */
static void
test_rest_after_failure(Fixture *fx, gconstpointer data)
{
	g_autoptr(GArray) rests = g_array_new(FALSE, FALSE, sizeof(gint64));
	guint i;

	(void)data;
	make_albums(fx, 2);
	fx->hooks.attribute = slow_unreadable;
	g_atomic_int_set(&slow_ms, 200);
	fx->hooks.rest = note_rest;
	fx->hooks.read_data = rests;
	make_plan(fx, AXIS_MUSIC_FIX_SCOPE_ALL, 0);
	g_free(run_job(fx));
	assert_q(fx, "to_compare to_compare to_compare", STATES);
	g_assert_cmpuint(rests->len, ==, 3);
	g_assert_cmpint(g_array_index(rests, gint64, 0), >=, 200000);
	for (i = 1; i < 3; i++)
		g_assert_cmpint(g_array_index(rests, gint64, i), >=, AXIS_MUSIC_FIX_COMPARE_REST_MS * 1000);
}

/* A look that took longer than the longest rest is followed by that one. */
static void
test_rest_longest(Fixture *fx, gconstpointer data)
{
	g_autoptr(GArray) rests = g_array_new(FALSE, FALSE, sizeof(gint64));

	(void)data;
	put_songs(fx, no_release);
	make_chosen(fx);
	fx->hooks.attribute = slow_once;
	g_atomic_int_set(&slow_ms, AXIS_MUSIC_FIX_COMPARE_REST_MAX_S * 1000 + 300);
	fx->hooks.rest = note_rest;
	fx->hooks.read_data = rests;
	compare(fx);
	g_assert_cmpint(g_array_index(rests, gint64, 0), ==, AXIS_MUSIC_FIX_COMPARE_REST_MAX_S * G_USEC_PER_SEC);
}

typedef struct
{
	GCancellable *cancellable;
	gint64        stopped_at;
} StopLater;

/* A second after the slow look ended, thus in the rest after it. */
static gpointer
stop_in_rest(gpointer data)
{
	StopLater *stop = data;

	while (g_atomic_int_get(&slow_ms) > 0)
		g_usleep(1000);
	g_usleep(4000 * 1000);
	stop->stopped_at = g_get_monotonic_time();
	g_cancellable_cancel(stop->cancellable);
	return NULL;
}

/* A stop ends a rest: this one would go on for two seconds. */
static void
test_rest_stopped(Fixture *fx, gconstpointer data)
{
	g_autoptr(GCancellable) cancellable = g_cancellable_new();
	g_autoptr(GError) error = NULL;
	StopLater stop = { cancellable, 0 };
	GThread *thread;

	(void)data;
	put_songs(fx, no_release);
	make_chosen(fx);
	g_assert_true(plan_album(fx, axis_test_library_n(fx->t, "SELECT id FROM music_album"), "alice", &error));
	fx->hooks.attribute = slow_once;
	fx->hooks.rest = NULL;
	g_atomic_int_set(&slow_ms, 3000);
	thread = g_thread_new("stop", stop_in_rest, &stop);
	g_assert_false(axis_music_fix_compare(fx->music, fx->compared, cancellable, &error));
	{
		const gint64 ended = g_get_monotonic_time();

		g_thread_join(thread);
		g_assert_error(error, G_IO_ERROR, G_IO_ERROR_CANCELLED);
		g_assert_cmpint(ended - stop.stopped_at, <, G_USEC_PER_SEC);
	}
}

#define IO_CLASS() ((gint)(syscall(SYS_ioprio_get, 1, 0) >> 13))
#define IO_CLASS_IDLE 3

static void
note_class(gpointer data, guint place, guint times)
{
	const gint class = IO_CLASS();

	(void)place;
	(void)times;
	g_array_append_val((GArray *)data, class);
}

/* The job's thread reads in the idle class, and has its own back after. */
static void
test_idle_class(Fixture *fx, gconstpointer data)
{
	g_autoptr(GArray) classes = g_array_new(FALSE, FALSE, sizeof(gint));
	guint i;

	(void)data;
	if (syscall(SYS_ioprio_set, 1, 0, IO_CLASS_IDLE << 13) != 0 || IO_CLASS() != IO_CLASS_IDLE) {
		g_test_skip("this system lets no thread set its I/O class");
		return;
	}
	g_assert_cmpint(syscall(SYS_ioprio_set, 1, 0, 0), ==, 0);
	g_assert_cmpint(IO_CLASS(), !=, IO_CLASS_IDLE);
	make_albums(fx, 1);
	fx->hooks.read = note_class;
	fx->hooks.read_data = classes;
	make_plan(fx, AXIS_MUSIC_FIX_SCOPE_ALL, 0);
	g_free(run_job(fx));
	g_assert_cmpuint(classes->len, ==, 8);
	for (i = 0; i < classes->len; i++)
		g_assert_cmpint(g_array_index(classes, gint, i), ==, IO_CLASS_IDLE);
	g_assert_cmpint(IO_CLASS(), !=, IO_CLASS_IDLE);
}

/* And the rest is one: the comparison takes that long. */
static void
test_rests(Fixture *fx, gconstpointer data)
{
	const gint64 started = (put_songs(fx, no_release), make_chosen(fx), g_get_monotonic_time());

	(void)data;
	fx->hooks.rest = NULL;
	compare(fx);
	g_assert_cmpint(g_get_monotonic_time() - started, >=, 3 * AXIS_MUSIC_FIX_COMPARE_REST_MS * 1000);
}

/* ── On the real queue ──────────────────────────────────────────── */

/* The Music module's jobs and its schedules, as a start of Axis has them. */
static void
start_queue(Fixture *fx)
{
	const AxisModuleInfo *module = axis_music_get_module();
	g_autoptr(AxisJobRegistry) registry = axis_job_registry_new();
	g_autoptr(GError) error = NULL;
	guint i;

	for (i = 0; module->job_handlers[i].kind != NULL; i++)
		g_assert_true(axis_job_registry_add(registry, &module->job_handlers[i], fx->music, &error));
	for (i = 0; module->job_schedules[i].name != NULL; i++)
		g_assert_true(axis_job_registry_add_schedule(registry, &module->job_schedules[i], &error));
	fx->queue = axis_job_queue_new(fx->t->pool, registry);
	axis_job_queue_set_poll_interval(fx->queue, 20);
	axis_job_queue_set_schedule_interval(fx->queue, 20);
	g_assert_true(axis_job_queue_start(fx->queue, &error));
	g_assert_no_error(error);
}

static void
stop_queue(Fixture *fx)
{
	g_assert_true(axis_job_queue_stop(fx->queue, 10000));
	g_clear_object(&fx->queue);
}

/* Nothing compares tags by itself: with the module's jobs and schedules
 * running, each at least once, no job of the comparison and no plan is made,
 * and one that a person cancelled does not start again with Axis. */
static void
test_nothing_starts(Fixture *fx, gconstpointer data)
{
	const AxisModuleInfo *module = axis_music_get_module();
	guint schedules = 0;
	guint i;

	(void)data;
	make_albums(fx, 1);
	fx->hooks.read = never_read;
	for (i = 0; module->job_schedules[i].name != NULL; i++) {
		g_assert_cmpstr(module->job_schedules[i].kind, !=, AXIS_MUSIC_FIX_COMPARE_KIND);
		schedules++;
	}
	/* (And its name on the Jobs page says what it does, which asks nobody.) */
	g_assert_cmpstr(compare_job()->label, ==, "Comparing albums' tags");
	start_queue(fx);
	{
		g_autofree gchar *expected = g_strdup_printf("%u", schedules);

		g_assert_true(axis_test_wait_query(fx->t->db, "SELECT count(DISTINCT kind) FROM job WHERE state IN ('succeeded',"
			" 'failed')", expected, AXIS_TEST_WAIT_MS));
	}
	assert_q(fx, "0 0", "SELECT count(*) || ' ' || (" JOBS ") FROM music_tag_plan");
	stop_queue(fx);
	make_plan(fx, AXIS_MUSIC_FIX_SCOPE_ALL, 0);
	sql(fx, "UPDATE job SET state = 'cancelled', finished_at = now() WHERE kind = 'music.tags_compare';"
		"UPDATE job_schedule SET next_run_at = now(); DELETE FROM job WHERE kind <> 'music.tags_compare'");
	start_queue(fx);
	{
		g_autofree gchar *expected = g_strdup_printf("%u", schedules);

		g_assert_true(axis_test_wait_query(fx->t->db, "SELECT count(DISTINCT kind) FROM job WHERE state IN ('succeeded',"
			" 'failed')", expected, AXIS_TEST_WAIT_MS));
	}
	stop_queue(fx);
	assert_q(fx, "cancelled", "SELECT string_agg(state::text, ' ') FROM job WHERE kind = 'music.tags_compare'");
	assert_q(fx, "to_compare to_compare", STATES);
}

/* (On the queue's thread: no query of the test's own connection.) */
static void
stop_axis(Fixture *fx)
{
	axis_job_queue_stop_begin(fx->queue, 10000);
}

static void
cancel_job(Fixture *fx)
{
	g_assert_true(axis_job_queue_cancel(fx->queue, fx->job, NULL, NULL));
}

static gboolean
second_begun(gpointer data)
{
	return g_atomic_int_get(&((Watched *)data)->albums) >= 2;
}

/* Axis stops, or a person cancels the job, in the middle of the second
 * album: the first is whole, and nothing of the second is stored.  After a
 * start of Axis, or a person's Retry, the walk goes on there. */
static void
test_queue(Fixture *fx, gconstpointer data)
{
	const gboolean cancel = data != NULL;
	Watched watched = { fx, 0, 2, cancel ? cancel_job : stop_axis };

	make_albums(fx, 2);
	fx->hooks.read = watch_read;
	fx->hooks.read_data = &watched;
	make_plan(fx, AXIS_MUSIC_FIX_SCOPE_ALL, 0);
	fx->job = axis_test_library_n(fx->t, "SELECT id FROM job");
	start_queue(fx);
#define JOB "SELECT state || ' ' || attempts FROM job WHERE kind = 'music.tags_compare'"
	g_assert_true(axis_test_pump_until(second_begun, &watched, AXIS_TEST_WAIT_MS));
	if (cancel)
		g_assert_true(axis_test_wait_query(fx->t->db, JOB, "cancelled 1", AXIS_TEST_WAIT_MS));
	else
		g_assert_true(axis_test_wait_query(fx->t->db, JOB, "queued 0", AXIS_TEST_WAIT_MS));
	stop_queue(fx);
	g_assert_cmpint(g_atomic_int_get(&watched.albums), ==, 2);
	assert_q(fx, "planned to_compare to_compare", STATES);
	assert_q(fx, "3", "SELECT count(*) FROM music_tag_file");
	start_queue(fx);
	if (cancel) {
		AxisJobRetryOutcome outcome;

		g_assert_true(axis_job_queue_retry(fx->queue, fx->job, "alice", &outcome, NULL, NULL));
	}
	g_assert_true(axis_test_wait_query(fx->t->db, "SELECT state FROM job WHERE kind = 'music.tags_compare'", "succeeded",
		AXIS_TEST_WAIT_MS));
	stop_queue(fx);
	assert_q(fx, "Compared the tags of 3 of 3 albums", "SELECT progress_message FROM job"
		" WHERE kind = 'music.tags_compare'");
	/* (The first once, the second twice, the third once.) */
	g_assert_cmpint(g_atomic_int_get(&watched.albums), ==, 4);
	assert_q(fx, "planned planned planned", STATES);
	assert_q(fx, "ready", "SELECT state FROM music_tag_plan");
}

/* ── The access time, and another owner's file ──────────────────── */

static struct stat
stat_of(const gchar *path)
{
	struct stat st;

	g_assert_cmpint(g_lstat(path, &st), ==, 0);
	return st;
}

/* The file at @path last read long ago, so that the next reader's time is
 * written where the disk writes them. */
static void
read_long_ago(const gchar *path)
{
	const struct timespec times[2] = { { 978307200, 0 }, { 0, UTIME_OMIT } };

	g_assert_cmpint(utimensat(AT_FDCWD, path, times, 0), ==, 0);
}

/* A comparison leaves the time of the last reading as it was. */
static void
test_access_time(Fixture *fx, gconstpointer data)
{
	g_autofree gchar *path = path_of(fx, 1);
	g_autofree gchar *bytes = NULL;
	struct stat st;

	(void)data;
	put_songs(fx, no_release);
	make_chosen(fx);
	read_long_ago(path);
	g_assert_true(g_file_get_contents(path, &bytes, NULL, NULL));
	st = stat_of(path);
	if (st.st_atim.tv_sec == 978307200) {
		g_test_skip("this disk writes no access times");
		return;
	}
	read_long_ago(path);
	/* (Not compare(), which reads the files itself.) */
	make_plan(fx, AXIS_MUSIC_FIX_SCOPE_ALL, 0);
	g_free(run_job(fx));
	assert_q(fx, "planned", STATES);
	st = stat_of(path);
	g_assert_cmpint(st.st_atim.tv_sec, ==, 978307200);
}

/* The file given to a second user, by root or by a user namespace of this
 * user's subordinate ids. */
static gboolean
give_away(const gchar *path)
{
	const gchar *argv[] = { "unshare", "--user", "--map-auto", "--map-root-user", "chown", "1:1", path, NULL };
	struct stat st;

	if (geteuid() == 0)
		(void)!chown(path, 12345, 12345);
	else if (!g_spawn_sync(NULL, (gchar **)argv, NULL, G_SPAWN_SEARCH_PATH | G_SPAWN_STDOUT_TO_DEV_NULL |
	             G_SPAWN_STDERR_TO_DEV_NULL, NULL, NULL, NULL, NULL, NULL, NULL))
		return FALSE;
	st = stat_of(path);
	return st.st_uid != geteuid();
}

/* A file of another user is read all the same, without O_NOATIME where the
 * system refuses that: only the time of its last reading may change.  Axis,
 * without CAP_CHOWN, leaves it. */
static void
test_other_owner(Fixture *fx, gconstpointer data)
{
	g_autofree gchar *path = path_of(fx, 1);
	g_autofree gchar *before = NULL;
	g_autofree gchar *after = NULL;

	(void)data;
	put_songs(fx, no_release);
	if (!give_away(path)) {
		g_test_skip("a file cannot be given to another user here");
		return;
	}
	make_chosen(fx);
	before = tree(fx->folder);
	compare(fx);
	after = tree(fx->folder);
	g_assert_cmpstr(after, ==, before);
	assert_album(fx, "planned person");
	assert_file(fx, 1, geteuid() == 0 ? "changes" : "left owner");
	assert_file(fx, 2, "changes");
	/* (It was read: what is in it is known.) */
	assert_q(fx, "true 2.3", "SELECT (region_sum IS NOT NULL) || ' ' || id3_version FROM music_tag_file"
		" WHERE rel_path LIKE '%/01.%'");
}

#define ALBUM(name, sql_text, state) \
	do { \
		static const Scope scope = { sql_text, state }; \
	\
		AXIS_TEST_ADD_DB_CASE("/music/fix/" name, Fixture, &scope, test_scope); \
	} while (0)
#define LEFT(name, sql_text, prepare_func, why) \
	do { \
		static const Left left = { sql_text, prepare_func, "left " why }; \
	\
		AXIS_TEST_ADD_DB_CASE("/music/fix/" name, Fixture, &left, test_left); \
	} while (0)
#define RELEASE(name, a, b, c, how_sql, apart_sql, sql_text, rule) \
	do { \
		static const Release release = { { a, b, c }, how_sql, apart_sql, sql_text, rule }; \
	\
		AXIS_TEST_ADD_DB_CASE("/music/fix/" name, Fixture, &release, test_release); \
	} while (0)
#define BUSY(name, begin_sql, end_sql, what) \
	do { \
		static const Busy busy = { begin_sql, end_sql, "Comparing tags: 0 of 2 albums; waiting for " what }; \
	\
		AXIS_TEST_ADD_DB_CASE("/music/fix/gives-way-to-" name, Fixture, &busy, test_gives_way); \
	} while (0)
#define CONVERTING(name, state) \
	BUSY(name, "INSERT INTO conversion (file_id, volume_id, root_id, root_path, rel_path, new_rel_path," \
		" container, revision_id, outcome, state, requested_by, verdict, src_size, src_mtime_sec, src_mtime_nsec," \
		" src_ctime_sec, src_ctime_nsec, src_inode, src_nlink) SELECT NULL, f.volume_id, f.root_id, 'music', f.rel_path," \
		" f.rel_path, 'mkv', (SELECT min(id) FROM conversion_profile_revision), 'replace', '" state "', 'alice', 'safe'," \
		" f.size, f.mtime_sec, f.mtime_nsec, f.ctime_sec, f.ctime_nsec, f.inode, 1 FROM library_file f" \
		" WHERE f.rel_path LIKE '%/02.%'", "DELETE FROM conversion", "a conversion")
#define OTHER_JOB(kind) "INSERT INTO job (kind, queue, state, max_attempts, attempts, lease_token, lease_expires_at)" \
	" VALUES ('" kind "', 'other', 'running', 1, 1, gen_random_uuid(), now() + interval '1 hour')"
#define UNIT(set) "UPDATE music_disk_unit SET " set
#define OF_FIRST "(SELECT id FROM meta_music_release WHERE mbid = '" FIRST "')"
#define OF_SECOND "(SELECT id FROM meta_music_release WHERE mbid = '" SECOND "')"
#define SONG(n) " WHERE file_id = (SELECT id FROM library_file WHERE rel_path LIKE '%/0" n ".%')"

/* A person's press for @scope of @id: the plan, which is @asked. */
static gint64
ask_plan(
	Fixture           *fx,
	AxisMusicFixScope  scope,
	gint64             id,
	AxisMusicFixAsked  asked
){
	g_autoptr(GError) error = NULL;
	gint64 plan = 0;
	AxisMusicFixAsked is = AXIS_MUSIC_FIX_ASKED_STARTED;
	gboolean ok = axis_music_fix_plan_ask(fx->music, scope, id, "alice", &plan, &is, &error);

	g_assert_no_error(error);
	g_assert_true(ok);
	g_assert_cmpint(is, ==, asked);
	return plan;
}

#define STARTED AXIS_MUSIC_FIX_ASKED_STARTED
#define RUNS    AXIS_MUSIC_FIX_ASKED_RUNS
#define HELD    AXIS_MUSIC_FIX_ASKED_HELD
#define STOPPING "UPDATE job SET state = 'running', attempts = 1, cancel_requested = true, lease_token = gen_random_uuid()," \
	" lease_expires_at = now() + interval '1 hour', started_at = now() WHERE state = 'queued'"

static gboolean
stop_plan(
	Fixture *fx,
	gint64   plan
){
	g_autoptr(GError) error = NULL;
	gboolean stopping = FALSE;

	g_assert_true(axis_music_fix_plan_stop(fx->music, plan, &stopping, &error));
	g_assert_no_error(error);
	return stopping;
}

static gboolean
go_on_with(
	Fixture *fx,
	gint64   plan
){
	g_autoptr(GError) error = NULL;
	gboolean queued = FALSE;
	gboolean held = FALSE;

	g_assert_true(axis_music_fix_plan_go_on(fx->music, plan, &queued, &held, &error));
	g_assert_no_error(error);
	g_assert_false(held);
	return queued;
}

/* A second press for the same albums gives the running comparison, and so
 * does one for any of its albums by another way: no plan is made beside it,
 * and it keeps its albums.  One that ended, was cancelled, or is being stopped
 * is not given again. */
static void
test_plan_ask(Fixture *fx, gconstpointer data)
{
	const gint64 artist = (make_albums(fx, 1), axis_test_library_n(fx->t, "SELECT min(artist_id) FROM meta_music_credit"
		" c JOIN music_album a ON a.title_id = c.title_id"));
	const gint64 first = axis_test_library_n(fx->t, "SELECT min(id) FROM music_album");
	const gint64 last = axis_test_library_n(fx->t, "SELECT max(id) FROM music_album");
	gint64 all;
	gint64 plan;

	(void)data;
	fx->hooks.read = never_read;
	all = ask_plan(fx, AXIS_MUSIC_FIX_SCOPE_ALL, 0, STARTED);
	g_assert_cmpint(ask_plan(fx, AXIS_MUSIC_FIX_SCOPE_ALL, 0, RUNS), ==, all);
	/* Also of an album that is compared there already. */
	sql(fx, "UPDATE music_tag_album SET state = 'planned', compared_at = now() WHERE place = 0");
	g_assert_cmpint(ask_plan(fx, AXIS_MUSIC_FIX_SCOPE_ALBUM, first, HELD), ==, all);
	g_assert_cmpint(ask_plan(fx, AXIS_MUSIC_FIX_SCOPE_ALBUM, last, HELD), ==, all);
	g_assert_cmpint(ask_plan(fx, AXIS_MUSIC_FIX_SCOPE_ARTIST, artist, HELD), ==, all);
	g_assert_cmpint(ask_plan(fx, AXIS_MUSIC_FIX_SCOPE_FOLDER, fx->root_id, HELD), ==, all);
	assert_q(fx, "all comparing 2", PLANS);
	assert_q(fx, "1", JOBS);
	/* It runs, and is told to stop: the next press is a new one, and the one
	 * that stops keeps its albums. */
	sql(fx, STOPPING);
	plan = ask_plan(fx, AXIS_MUSIC_FIX_SCOPE_ALBUM, first, STARTED);
	g_assert_cmpint(ask_plan(fx, AXIS_MUSIC_FIX_SCOPE_ALBUM, first, RUNS), ==, plan);
	assert_q(fx, "all comparing 2, album comparing 1", PLANS);
	/* Two albums by themselves, and the many beside one of them. */
	g_assert_cmpint(ask_plan(fx, AXIS_MUSIC_FIX_SCOPE_ALBUM, last, STARTED), !=, plan);
	g_assert_cmpint(ask_plan(fx, AXIS_MUSIC_FIX_SCOPE_ALL, 0, HELD), ==, plan);
	assert_q(fx, "3", JOBS);
	/* Cancelled, and ready. */
	sql(fx, "UPDATE job SET state = 'cancelled', cancel_requested = true, finished_at = now(), lease_token = NULL,"
		" lease_expires_at = NULL");
	plan = ask_plan(fx, AXIS_MUSIC_FIX_SCOPE_ALBUM, first, STARTED);
	sql(fx, "UPDATE music_tag_plan SET state = 'ready', compared_at = now() WHERE state = 'comparing'");
	g_assert_cmpint(ask_plan(fx, AXIS_MUSIC_FIX_SCOPE_ALBUM, first, STARTED), !=, plan);
}

/* A comparison that was cancelled stays cancelled, with its albums, when a
 * new one has some of them; it goes on only beside none that has any; and what
 * the new one compared is not left in it. */
static void
test_plan_keeps(Fixture *fx, gconstpointer data)
{
	const gint64 all = (make_albums(fx, 2), make_plan(fx, AXIS_MUSIC_FIX_SCOPE_ALL, 0));
	g_autoptr(GError) error = NULL;
	gint64 second;
	gint64 third;
	gboolean queued = TRUE;
	gboolean held = FALSE;

	(void)data;
	second = axis_test_library_n(fx->t, "SELECT album_id FROM music_tag_album WHERE place = 1");
	third = axis_test_library_n(fx->t, "SELECT album_id FROM music_tag_album WHERE place = 2");
	sql(fx, "UPDATE music_tag_album SET state = 'planned', compared_at = now() WHERE place = 0");
	g_assert_true(stop_plan(fx, all));
	ask_plan(fx, AXIS_MUSIC_FIX_SCOPE_ALBUM, second, STARTED);
	assert_q(fx, "all comparing 3, album comparing 1", PLANS);
	assert_now(fx, all, AXIS_MUSIC_FIX_PLAN_CANCELLED, "The comparison was cancelled.");
	g_assert_true(axis_music_fix_plan_go_on(fx->music, all, &queued, &held, &error));
	g_assert_no_error(error);
	g_assert_false(queued);
	g_assert_true(held);
	assert_q(fx, "1", JOBS " AND state = 'queued'");
	g_free(run_job(fx));
	assert_q(fx, "all comparing 2, album ready 1", PLANS);
	assert_now(fx, all, AXIS_MUSIC_FIX_PLAN_CANCELLED, "The comparison was cancelled.");
	ask_plan(fx, AXIS_MUSIC_FIX_SCOPE_ALBUM, third, STARTED);
	g_free(run_job(fx));
	assert_q(fx, "all ready 1, album ready 1, album ready 1", PLANS);
	g_assert_false(go_on_with(fx, all));
}

/* With read-only storage on, a press starts a comparison and goes on with one,
 * since it only reads (question 41). */
static void
test_plan_read_only(Fixture *fx, gconstpointer data)
{
	const gint64 plan = (make_albums(fx, 1), make_plan(fx, AXIS_MUSIC_FIX_SCOPE_ALL, 0));
	g_autoptr(GError) error = NULL;

	(void)data;
	g_assert_true(stop_plan(fx, plan));
	g_assert_true(axis_settings_set(fx->t->settings, AXIS_STORAGE_SETTING_READ_ONLY, "true", &error));
	g_assert_no_error(error);
	g_assert_true(go_on_with(fx, plan));
	g_free(run_job(fx));
	assert_q(fx, "all ready 2", PLANS);
	assert_q(fx, "0", "SELECT count(*) FROM music_tag_album WHERE reason = 'storage_read_only'");
	g_assert_cmpint(ask_plan(fx, AXIS_MUSIC_FIX_SCOPE_ALL, 0, STARTED), !=, plan);
}

static gpointer
press_at_once(gpointer data)
{
	return GSIZE_TO_POINTER((gsize)ask_plan(data, AXIS_MUSIC_FIX_SCOPE_ALL, 0, RUNS));
}

/* Of two presses at once, the second waits for the first and then finds its
 * comparison. */
static void
test_plan_ask_at_once(Fixture *fx, gconstpointer data)
{
	AxisDbConn *conn;
	GThread *thread;
	gint64 plan;

	(void)data;
	make_albums(fx, 0);
	/* The first press, before its plan is there. */
	conn = axis_db_pool_acquire(fx->t->pool, NULL);
	g_assert_true(axis_db_conn_begin(conn, NULL));
	g_assert_true(axis_db_conn_exec(conn, "SELECT pg_advisory_xact_lock(hashtext('axis.music.tags_plan'), 0)", 0, NULL,
		NULL, NULL));
	thread = g_thread_new("press", press_at_once, fx);
	g_assert_true(axis_test_wait_query(fx->t->db, "SELECT count(*) FROM pg_stat_activity WHERE datname ="
		" current_database() AND wait_event = 'advisory'", "1", AXIS_TEST_WAIT_MS));
	plan = make_plan(fx, AXIS_MUSIC_FIX_SCOPE_ALL, 0);
	g_assert_true(axis_db_conn_commit(conn, NULL));
	axis_db_pool_release(fx->t->pool, conn);
	g_assert_cmpint((gint64)GPOINTER_TO_SIZE(g_thread_join(thread)), ==, plan);
	assert_q(fx, "1", JOBS);
}

/* A comparison is stopped between two albums and gone on with: what was
 * compared is not read again, and nothing goes on before the press. */
static void
test_stop_go_on(Fixture *fx, gconstpointer data)
{
	const gint64 plan = (make_albums(fx, 2), make_plan(fx, AXIS_MUSIC_FIX_SCOPE_ALL, 0));
	g_autofree gchar *compared = NULL;
	g_autofree gchar *said = NULL;

	(void)data;
	/* The first album is compared; the job is then stopped while it waits. */
	sql(fx, "UPDATE music_tag_album SET state = 'planned', compared_at = '2018-01-01' WHERE place = 0");
	g_assert_false(go_on_with(fx, plan));
	assert_q(fx, "1", JOBS);
	g_assert_true(stop_plan(fx, plan));
	g_assert_false(stop_plan(fx, plan));
	assert_now(fx, plan, AXIS_MUSIC_FIX_PLAN_CANCELLED, "The comparison was cancelled.");
	said = run_job(fx);
	g_assert_null(said);
	assert_q(fx, "planned to_compare to_compare", STATES);

	g_assert_true(go_on_with(fx, plan));
	g_assert_false(go_on_with(fx, plan));
	assert_q(fx, "2", JOBS);
	assert_now(fx, plan, AXIS_MUSIC_FIX_PLAN_COMPARING, NULL);
	said = run_job(fx);
	g_assert_nonnull(said);
	assert_now(fx, plan, AXIS_MUSIC_FIX_PLAN_READY, NULL);
	compared = axis_test_db_query(fx->t->db, "SELECT count(*) FROM music_tag_album WHERE compared_at < '2019-01-01'");
	g_assert_cmpstr(compared, ==, "1");
	/* Done, gone, or never there: nothing to stop or go on with. */
	g_assert_false(go_on_with(fx, plan));
	g_assert_false(stop_plan(fx, plan));
	g_assert_false(go_on_with(fx, 987654321));
	g_assert_false(stop_plan(fx, 987654321));
	assert_q(fx, "2", JOBS);
}

/* A stop is of the one comparison: its next job too, and no other's. */
static void
test_stop_one(Fixture *fx, gconstpointer data)
{
	const gint64 plan = (make_albums(fx, 1), make_plan(fx, AXIS_MUSIC_FIX_SCOPE_ALL, 0));
	const gint64 other = make_plan(fx, AXIS_MUSIC_FIX_SCOPE_ALBUM, axis_test_library_n(fx->t,
		"SELECT max(id) FROM music_album"));

	(void)data;
	sql(fx, "UPDATE job SET state = 'running', attempts = 1, lease_token = gen_random_uuid(), lease_expires_at = now()"
		" + interval '1 hour', started_at = now() WHERE id = (SELECT min(id) FROM job)");
	sql(fx, "INSERT INTO job (kind, queue, payload, max_attempts) SELECT kind, queue, payload, 8 FROM job ORDER BY id"
		" LIMIT 1");
	g_assert_true(stop_plan(fx, plan));
	assert_q(fx, "running true, queued false, cancelled true", "SELECT string_agg(state || ' ' || cancel_requested, ', '"
		" ORDER BY id) FROM job WHERE kind = 'music.tags_compare'");
	assert_now(fx, other, AXIS_MUSIC_FIX_PLAN_COMPARING, NULL);
	/* While it stops, it is not gone on with; once its job is gone, it is. */
	g_assert_false(go_on_with(fx, plan));
	sql(fx, "DELETE FROM job WHERE payload->>'plan' = (SELECT min(id)::text FROM music_tag_plan)");
	assert_now(fx, plan, AXIS_MUSIC_FIX_PLAN_STOPPED, "The comparison stopped, and its job is no longer kept.");
	g_assert_true(go_on_with(fx, plan));
	assert_now(fx, plan, AXIS_MUSIC_FIX_PLAN_COMPARING, NULL);
}

/* A press that waits for another one, by the lock that they share. */
#define PRESS_LOCK "SELECT pg_advisory_xact_lock(hashtext('axis.music.tags_plan'), 0)"
#define PRESSES_WAIT "SELECT count(*) FROM pg_stat_activity WHERE datname = current_database() AND wait_event = 'advisory'"

typedef struct
{
	Fixture  *fx;
	gint64    plan;
	gboolean  did;
	gboolean  held;
} Press;

static gpointer
go_on_press(gpointer data)
{
	Press *press = data;
	g_autoptr(GError) error = NULL;

	g_assert_true(axis_music_fix_plan_go_on(press->fx->music, press->plan, &press->did, &press->held, &error));
	g_assert_no_error(error);
	return NULL;
}

static gpointer
stop_press(gpointer data)
{
	Press *press = data;

	press->did = stop_plan(press->fx, press->plan);
	return NULL;
}

/* Go on comparing, pressed while another press starts a comparison of the same
 * albums, finds that one; and Stop comparing, pressed while another press goes
 * on with the comparison, stops it. */
static void
test_presses_wait(Fixture *fx, gconstpointer data)
{
	const gboolean stop = data != NULL;
	Press press = { fx, (make_albums(fx, 1), make_plan(fx, AXIS_MUSIC_FIX_SCOPE_ALL, 0)), FALSE, FALSE };
	AxisDbConn *conn = axis_db_pool_acquire(fx->t->pool, NULL);
	GThread *thread;

	g_assert_true(stop_plan(fx, press.plan));
	g_assert_true(axis_db_conn_begin(conn, NULL));
	g_assert_true(axis_db_conn_exec(conn, PRESS_LOCK, 0, NULL, NULL, NULL));
	thread = g_thread_new("press", stop ? stop_press : go_on_press, &press);
	g_assert_true(axis_test_wait_query(fx->t->db, PRESSES_WAIT, "1", AXIS_TEST_WAIT_MS));
	if (stop)
		sql(fx, "INSERT INTO job (kind, queue, payload, max_attempts) SELECT kind, queue, payload, 8 FROM job");
	else
		make_plan(fx, AXIS_MUSIC_FIX_SCOPE_FOLDER, fx->root_id);
	g_assert_true(axis_db_conn_commit(conn, NULL));
	axis_db_pool_release(fx->t->pool, conn);
	g_thread_join(thread);
	g_assert_cmpint(press.did, ==, stop);
	g_assert_cmpint(press.held, ==, !stop);
	assert_q(fx, stop ? "0" : "1", JOBS " AND state = 'queued'");
}

/* Stop comparing, pressed at the moment when the running job queues the next
 * one: the press has found the running job and waits to cancel it, which this
 * holds up until the job either waits for the press or has queued the next. */
typedef struct
{
	Press    press;
	GThread *holder;
	gint     pressed;	/* (atomic) the press waits */
} StopAtNext;

static gpointer
hold_up_stop(gpointer data)
{
	StopAtNext *at = data;
	Fixture *fx = at->press.fx;
	AxisDbConn *conn = axis_db_pool_acquire(fx->t->pool, NULL);
	GThread *stopping;

	g_assert_true(axis_db_conn_begin(conn, NULL));
	g_assert_true(axis_db_conn_exec(conn, "SELECT 1 FROM job WHERE state = 'running' FOR UPDATE", 0, NULL, NULL, NULL));
	stopping = g_thread_new("stop", stop_press, &at->press);
	g_assert_true(axis_test_wait_query(fx->t->db, "SELECT count(*) FROM pg_stat_activity WHERE datname ="
		" current_database() AND wait_event = 'transactionid'", "1", AXIS_TEST_WAIT_MS));
	g_atomic_int_set(&at->pressed, 1);
	g_assert_true(axis_test_wait_query(fx->t->db, "SELECT (" PRESSES_WAIT ") + (SELECT count(*) FROM job WHERE state"
		" = 'queued')", "1", AXIS_TEST_WAIT_MS));
	g_assert_true(axis_db_conn_commit(conn, NULL));
	axis_db_pool_release(fx->t->pool, conn);
	g_thread_join(stopping);
	return NULL;
}

static void
stop_at_next(gpointer data, guint place, guint times)
{
	StopAtNext *at = data;
	Fixture *fx = at->press.fx;

	second_unreadable(fx, place, times);
	if (at->holder != NULL || fx->hooks.attribute == NULL)
		return;
	at->holder = g_thread_new("holder", hold_up_stop, at);
	while (g_atomic_int_get(&at->pressed) == 0)
		g_usleep(1000);
}

static void
test_stop_at_next(Fixture *fx, gconstpointer data)
{
	StopAtNext at = { { fx, (make_albums(fx, 1), make_plan(fx, AXIS_MUSIC_FIX_SCOPE_ALL, 0)), FALSE, FALSE }, NULL, 0 };
	g_autoptr(GError) error = NULL;

	(void)data;
	fx->hooks.read = stop_at_next;
	fx->hooks.read_data = &at;
	g_free(run_job_stopped(fx, AXIS_JOB_STOP_NONE, &error));
	g_assert_nonnull(at.holder);
	g_thread_join(at.holder);
	g_assert_true(at.press.did);
	assert_q(fx, "cancelled", "SELECT string_agg(state::text, ' ' ORDER BY id) FROM job");
	assert_q(fx, "planned to_compare", STATES);
	assert_now(fx, at.press.plan, AXIS_MUSIC_FIX_PLAN_CANCELLED, "The comparison was cancelled.");
	fx->hooks.read = NULL;
	fx->hooks.attribute = NULL;
}

/* Read-only storage: the files are read and compared as ever. */
static void
test_compare_read_only(Fixture *fx, gconstpointer data)
{
	(void)data;
	put_songs(fx, no_release);
	make_chosen(fx);
	g_assert_true(axis_settings_set(fx->t->settings, AXIS_STORAGE_SETTING_READ_ONLY, "true", NULL));
	compare(fx);
	assert_album(fx, "planned person");
	assert_file(fx, 1, "changes");
}

static gboolean
keep_group(
	Fixture           *fx,
	AxisMusicFixGroup  group,
	gboolean           keep
){
	g_autoptr(GError) error = NULL;
	gboolean changed = FALSE;

	g_assert_true(axis_music_fix_keep(fx->music, axis_test_library_n(fx->t, "SELECT id FROM music_album"), group, keep,
		"alice", &changed, &error));
	g_assert_no_error(error);
	return changed;
}

/* Keep as it is: the next comparison keeps the field's whole group, and
 * writes the others; taken back, it changes again.  Each choice is in the
 * history once, with its person. */
static void
test_keep_field(Fixture *fx, gconstpointer data)
{
	(void)data;
	put_songs(fx, no_release);
	make_chosen(fx);
	compare(fx);
	assert_change(fx, 3, "TIT2", "changed: Quite Engine -> Quiet Engine");
	g_assert_true(keep_group(fx, AXIS_MUSIC_FIX_GROUP_TITLE, TRUE));
	g_assert_false(keep_group(fx, AXIS_MUSIC_FIX_GROUP_TITLE, TRUE));
	compare(fx);
	assert_change(fx, 3, "TIT2", "kept person: Quite Engine -> Quiet Engine");
	assert_change(fx, 3, "TALB", "changed: Old Album -> Copperfen Nights");
	g_assert_true(keep_group(fx, AXIS_MUSIC_FIX_GROUP_TITLE, FALSE));
	g_assert_false(keep_group(fx, AXIS_MUSIC_FIX_GROUP_TITLE, FALSE));
	compare(fx);
	assert_change(fx, 3, "TIT2", "changed: Quite Engine -> Quiet Engine");
	assert_q(fx, "2 alice", "SELECT count(*) || ' ' || min(by_user) FROM music_event WHERE kind = 'changed'");
}

/* The release's fields are kept together: none of its ids is written. */
static void
test_keep_release(Fixture *fx, gconstpointer data)
{
	(void)data;
	put_songs(fx, no_release);
	make_chosen(fx);
	compare(fx);
	assert_q(fx, "t", "SELECT count(*) > 3 FROM music_tag_change WHERE field_group = 'release' AND action = 'added'");
	g_assert_true(keep_group(fx, AXIS_MUSIC_FIX_GROUP_RELEASE, TRUE));
	compare(fx);
	assert_q(fx, "0", "SELECT count(*) FROM music_tag_change WHERE field_group = 'release' AND action NOT IN ('kept',"
		" 'same')");
	assert_change(fx, 3, "TIT2", "changed: Quite Engine -> Quiet Engine");
}

/* Skip this album: who and when are stored, the plan it has stays, and a
 * comparison of it leaves it out until it is taken back. */
static void
test_skip_album(Fixture *fx, gconstpointer data)
{
	const gint64 album = (put_songs(fx, no_release), make_chosen(fx), axis_test_library_n(fx->t, "SELECT id FROM"
		" music_album"));
	static const gchar kept[] = "SELECT tags_skipped::text || ' ' || coalesce(tags_skipped_by, '-') || ' ' ||"
		" (tags_skipped_at IS NOT NULL)::text FROM music_album";
	g_autoptr(GError) error = NULL;
	gboolean changed = FALSE;

	(void)data;
	compare(fx);
	g_assert_true(axis_music_fix_skip(fx->music, album, TRUE, "alice", &changed, &error));
	g_assert_no_error(error);
	g_assert_true(changed);
	assert_q(fx, "true alice true", kept);
	assert_album(fx, "planned person");
	g_assert_true(axis_music_fix_skip(fx->music, album, TRUE, "bob", &changed, &error));
	g_assert_false(changed);
	assert_q(fx, "true alice true", kept);
	compare(fx);
	assert_album(fx, "skipped");
	assert_q(fx, "0", "SELECT count(*) FROM music_tag_file");
	g_assert_true(axis_music_fix_skip(fx->music, album, FALSE, "bob", &changed, &error));
	g_assert_true(changed);
	assert_q(fx, "false - false", kept);
	compare(fx);
	assert_album(fx, "planned person");
	assert_q(fx, "alice bob", "SELECT string_agg(by_user, ' ' ORDER BY id) FROM music_event WHERE kind = 'changed'");
	/* No such album. */
	g_assert_false(axis_music_fix_skip(fx->music, 987654, TRUE, "alice", &changed, &error));
	g_assert_error(error, AXIS_MUSIC_ERROR, AXIS_MUSIC_ERROR_NOT_FOUND);
	g_assert_false(changed);
}

/* A person lets Axis write one value of a song of another length: that value
 * alone, in the album's own plan alone, and only while the length is the one
 * that the person was shown. */
static void
test_outlier_let(Fixture *fx, gconstpointer data)
{
	const gint64 album = (put_songs(fx, no_release), make_chosen(fx), axis_test_library_n(fx->t, "SELECT id FROM"
		" music_album"));
	g_autoptr(GError) error = NULL;
	gboolean changed = FALSE;
	gint64 plan = 0;
	gint64 file;

	(void)data;
	sql(fx, "UPDATE music_disk_file SET duration_ms = duration_ms + 30000" SONG("3"));
	compare(fx);
	assert_change(fx, 3, "TIT2", "kept outlier: Quite Engine -> Quiet Engine");
	/* A song whose length is its track's has no such choice. */
	file = axis_test_library_n(fx->t, "SELECT id FROM music_tag_file WHERE rel_path LIKE '%%/01.%%'");
	g_assert_false(axis_music_fix_let(fx->music, album, file, "title", TRUE, "alice", &changed, &error));
	g_assert_error(error, AXIS_MUSIC_ERROR, AXIS_MUSIC_ERROR_NOT_FOUND);
	g_clear_error(&error);
	file = axis_test_library_n(fx->t, "SELECT id FROM music_tag_file WHERE rel_path LIKE '%%/03.%%'");
	g_assert_true(axis_music_fix_let(fx->music, album, file, "title", TRUE, "alice", &changed, &error));
	g_assert_no_error(error);
	g_assert_true(changed);
	compare(fx);
	assert_change(fx, 3, "TIT2", "changed: Quite Engine -> Quiet Engine");
	assert_change(fx, 3, "UFID:http://musicbrainz.org", "kept outlier: - -> 44444444-0000-4000-8000-000000000003");
	/* In a plan of many albums it stays kept. */
	g_assert_true(axis_music_fix_plan(fx->music, AXIS_MUSIC_FIX_SCOPE_ALL, 0, "alice", &plan, &error));
	fx->compared = axis_test_library_n(fx->t, "SELECT id FROM music_tag_album WHERE plan_id = %" G_GINT64_FORMAT, plan);
	g_assert_true(axis_music_fix_compare(fx->music, fx->compared, NULL, &error));
	g_assert_no_error(error);
	assert_change(fx, 3, "TIT2", "kept outlier: Quite Engine -> Quiet Engine");
	/* Another recording in its place needs a new yes. */
	sql(fx, "UPDATE music_disk_file SET duration_ms = duration_ms + 5000" SONG("3"));
	compare(fx);
	assert_change(fx, 3, "TIT2", "kept outlier: Quite Engine -> Quiet Engine");
	sql(fx, "UPDATE music_disk_file SET duration_ms = duration_ms - 5000" SONG("3"));
	compare(fx);
	assert_change(fx, 3, "TIT2", "changed: Quite Engine -> Quiet Engine");
	/* Taken back. */
	file = axis_test_library_n(fx->t, "SELECT id FROM music_tag_file WHERE rel_path LIKE '%%/03.%%'");
	g_assert_true(axis_music_fix_let(fx->music, album, file, "title", FALSE, "alice", &changed, &error));
	g_assert_true(changed);
	compare(fx);
	assert_change(fx, 3, "TIT2", "kept outlier: Quite Engine -> Quiet Engine");
}

/* The yes or the no of a person for one value of song @n in the last plan. */
static gboolean
let_value(
	Fixture      *fx,
	guint         n,
	const gchar  *field,
	gboolean      let,
	GError      **error
){
	const gint64 file = axis_test_library_n(fx->t, "SELECT id FROM music_tag_file WHERE rel_path LIKE '%%/0%u.%%'", n);
	gboolean changed = FALSE;

	return axis_music_fix_let(fx->music, axis_test_library_n(fx->t, "SELECT id FROM music_album"), file, field, let,
		"alice", &changed, error) && changed;
}

/* A value that is kept for its song's length and for another reason too shows
 * the other one, since a yes to the length alone would not write it. */
static void
test_outlier_let_other_reason(Fixture *fx, gconstpointer data)
{
	g_autoptr(GByteArray) frames = g_byte_array_new();
	g_autoptr(GByteArray) b = NULL;

	(void)data;
	text(frames, 4, "TIT2", 3, "Lantern Sung");
	frame(frames, 4, "TPE1", "\003Bo Sample\0Cato Example", 23);
	b = mp3_24_of(frames);
	put_songs(fx, no_release);
	put_first(fx, b);
	make_chosen(fx);
	sql(fx, "UPDATE music_disk_file SET duration_ms = duration_ms + 30000" SONG("1"));
	compare(fx);
	assert_change(fx, 1, "TPE1", "kept several_values: Bo Sample; Cato Example -> Bo Sample");
	assert_change(fx, 1, "TIT2", "kept outlier: Lantern Sung -> Lantern Song");
}

/* A yes is for the track and the length that the person was shown: another
 * track needs a new one, and so does another length, whose yes takes the old
 * one's place. */
static void
test_outlier_let_again(Fixture *fx, gconstpointer data)
{
	g_autoptr(GError) error = NULL;

	(void)data;
	put_songs(fx, no_release);
	make_chosen(fx);
	sql(fx, "UPDATE music_disk_file SET duration_ms = duration_ms + 30000" SONG("3"));
	compare(fx);
	g_assert_true(let_value(fx, 3, "title", TRUE, &error));
	sql(fx, "UPDATE music_disk_file SET duration_ms = duration_ms + 5000" SONG("3"));
	compare(fx);
	assert_change(fx, 3, "TIT2", "kept outlier: Quite Engine -> Quiet Engine");
	g_assert_true(let_value(fx, 3, "title", TRUE, &error));
	assert_q(fx, "1", "SELECT count(*) FROM music_tag_let");
	compare(fx);
	assert_change(fx, 3, "TIT2", "changed: Quite Engine -> Quiet Engine");
	/* The same song of the other release: another track. */
	sql(fx, "UPDATE music_file f SET track_id = n.id, recording_id = n.recording_id FROM meta_music_track o,"
		" meta_music_track n WHERE o.id = f.track_id AND n.position = o.position AND n.release_id = " OF_SECOND);
	sql(fx, "UPDATE music_album SET chosen_release_id = " OF_SECOND);
	compare(fx);
	assert_change(fx, 3, "TIT2", "kept outlier: Quite Engine -> Quiet Engine");
}

/* A file whose length Axis does not know could not be told from another in
 * its place: there is no such choice about it. */
static void
test_outlier_let_unknown(Fixture *fx, gconstpointer data)
{
	g_autoptr(GError) error = NULL;

	(void)data;
	put_songs(fx, no_release);
	make_chosen(fx);
	sql(fx, "UPDATE music_disk_file SET duration_ms = NULL" SONG("3"));
	compare(fx);
	assert_change(fx, 3, "TIT2", "kept outlier: Quite Engine -> Quiet Engine");
	g_assert_false(let_value(fx, 3, "title", TRUE, &error));
	g_assert_error(error, AXIS_MUSIC_ERROR, AXIS_MUSIC_ERROR_NOT_FOUND);
	assert_q(fx, "0", "SELECT count(*) FROM music_tag_let");
}

static void
let_meanwhile(gpointer data, guint place, guint times)
{
	if (place == 0 && times == 1)
		sql(data, "INSERT INTO music_tag_let (music_file_id, field, track_id, length_ms, by_user) SELECT f.id, 'title',"
			" f.track_id, d.duration_ms, 'alice' FROM music_file f JOIN music_disk_file d ON d.file_id = f.file_id"
			" JOIN library_file l ON l.id = f.file_id WHERE l.rel_path LIKE '%/03.%' ON CONFLICT DO NOTHING");
}

/* A yes while the album is compared is in its plan: it is read again. */
static void
test_outlier_let_meanwhile(Fixture *fx, gconstpointer data)
{
	(void)data;
	put_songs(fx, no_release);
	make_chosen(fx);
	sql(fx, "UPDATE music_disk_file SET duration_ms = duration_ms + 30000" SONG("3"));
	fx->hooks.read = let_meanwhile;
	fx->hooks.read_data = fx;
	compare(fx);
	assert_change(fx, 3, "TIT2", "changed: Quite Engine -> Quiet Engine");
}

/* A run begins the album while its files are read the second time. */
static void
write_meanwhile(gpointer data, guint place, guint times)
{
	if (place == 0 && times == 1)
		sql(data, "UPDATE music_tag_album SET state = 'writing' WHERE plan_id = 1");
}

/* ── What a run records and what it may write (task 8.7) ───────── */

/* A run of the plan, as a person's yes made it. */
#define RUN_OF(plan) "INSERT INTO music_tag_run (plan_id, field_groups, room_share, confirmed_by) VALUES (" plan \
	", '{title}', 50, 'alice');"

/* A comparison of an album that a run writes is neither begun nor stored, and
 * what a run wrote from stays. */
static void
test_compare_during_run(Fixture *fx, gconstpointer data)
{
	g_autoptr(GError) error = NULL;
	gint64 id;
	guint i;
	static const gchar *const states[] = { "writing", "putting_back" };

	(void)data;
	put_songs(fx, no_release);
	make_chosen(fx);
	id = axis_test_library_n(fx->t, "SELECT id FROM music_album");
	compare(fx);
	sql(fx, RUN_OF("1") "UPDATE music_tag_album SET run_id = 1");
	for (i = 0; i < G_N_ELEMENTS(states); i++) {
		g_autofree gchar *set = g_strdup_printf("UPDATE music_tag_album SET state = '%s' WHERE plan_id = 1", states[i]);

		/* Not begun: no file of it is read. */
		sql(fx, set);
		g_assert_true(plan_album(fx, id, "alice", &error));
		fx->hooks.read = never_read;
		g_assert_false(axis_music_fix_compare(fx->music, fx->compared, NULL, &error));
		g_assert_error(error, AXIS_MUSIC_ERROR, AXIS_MUSIC_ERROR_FAILED);
		g_clear_error(&error);
		assert_album(fx, "to_compare");

		/* Not stored: the run began it while its files were read. */
		sql(fx, "UPDATE music_tag_album SET state = 'planned' WHERE plan_id = 1");
		fx->hooks.read = write_meanwhile;
		fx->hooks.read_data = fx;
		g_assert_false(axis_music_fix_compare(fx->music, fx->compared, NULL, &error));
		g_assert_error(error, AXIS_MUSIC_ERROR, AXIS_MUSIC_ERROR_FAILED);
		g_clear_error(&error);
		assert_album(fx, "to_compare");
		assert_q(fx, "writing 3", "SELECT state || ' ' || (SELECT count(*) FROM music_tag_file f WHERE f.tag_album_id = a.id)"
			" FROM music_tag_album a WHERE plan_id = 1");
	}

	/* Once it is written, the album is compared again, and the row that names
	 * its originals stays. */
	fx->hooks.read = NULL;
	sql(fx, "UPDATE music_tag_album SET state = 'written' WHERE plan_id = 1");
	g_assert_true(axis_music_fix_compare(fx->music, fx->compared, NULL, &error));
	g_assert_no_error(error);
	assert_album(fx, "planned person");
	assert_q(fx, "written 3", "SELECT state || ' ' || (SELECT count(*) FROM music_tag_file f WHERE f.tag_album_id = a.id)"
		" FROM music_tag_album a WHERE plan_id = 1");

	/* One that its run was still to write is not written from the old plan. */
	sql(fx, "UPDATE music_tag_run SET state = 'done', ended_at = now();");
	sql(fx, "INSERT INTO music_tag_run (plan_id, field_groups, room_share, confirmed_by) SELECT max(id), '{title}', 50, 'alice'"
		" FROM music_tag_plan");
	sql(fx, "UPDATE music_tag_album SET run_id = 2 WHERE state = 'planned'");
	compare(fx);
	assert_q(fx, "written -,not_written compared_again,planned -", "SELECT string_agg(state || ' ' || coalesce(reason,"
		" '-'), ',' ORDER BY id) FROM music_tag_album");
}

/* The album's files stay where they are, and the album itself, while a run
 * writes them: its rows are all that knows what is in hand. */
static void
test_remove_during_run(Fixture *fx, gconstpointer data)
{
	g_autoptr(GError) error = NULL;
	AxisDbConn *conn = NULL;
	gint64 id;

	(void)data;
	put_songs(fx, no_release);
	make_chosen(fx);
	id = axis_test_library_n(fx->t, "SELECT id FROM music_album");
	compare(fx);
	sql(fx, "UPDATE music_tag_album SET state = 'writing'");
	g_assert_false(axis_music_remove(fx->music, id, "alice", &error));
	g_assert_error(error, AXIS_MUSIC_ERROR, AXIS_MUSIC_ERROR_IN_FLIGHT);
	g_clear_error(&error);
	g_assert_false(axis_music_moving_begin(fx->music, id, &conn, &error));
	g_assert_error(error, AXIS_MUSIC_ERROR, AXIS_MUSIC_ERROR_REFUSED);
	g_clear_error(&error);
	g_assert_null(conn);
	assert_q(fx, "1", "SELECT count(*) FROM music_tag_album");
	/* (The claim went with the refusal.) */
	sql(fx, "UPDATE music_tag_album SET state = 'written'");
	g_assert_true(axis_music_moving_begin(fx->music, id, &conn, &error));
	g_assert_no_error(error);
	axis_music_moving_end(fx->music, id, conn);
	g_assert_true(axis_music_remove(fx->music, id, "alice", &error));
	g_assert_no_error(error);
}

/* What the plan has of the songs' evidence, "title writes,- writes". */
#define SAID "SELECT string_agg(coalesce(track_by, '-') || CASE WHEN track_writes THEN ' writes' ELSE '' END, ',' ORDER BY" \
	" rel_path) FROM music_tag_file WHERE tag_album_id = (SELECT max(id) FROM music_tag_album)"

/* A song is on its track by its file when that has the track's recording id,
 * or its exact title that no other track of the release may be; and the tags
 * that Axis wrote prove nothing. */
static void
test_track_by(Fixture *fx, gconstpointer data)
{
	g_autoptr(GByteArray) frames = NULL;
	g_autoptr(GByteArray) bytes = NULL;

	(void)data;
	put_songs(fx, no_release);
	/* (The third song, whose title is not its track's, names its recording.) */
	frames = old_frames("Quite Engine", "3/9", NULL);
	txxx(frames, 3, "MusicBrainz Track Id", "44444444-0000-4000-8000-000000000003");
	bytes = mp3_of(frames);
	make_chosen(fx);
	compare(fx);
	assert_q(fx, "title writes,title writes,- writes", SAID);
	put_file(fx, 3, "mp3", bytes);
	scan_again(fx);
	compare(fx);
	assert_q(fx, "title writes,title writes,recording_id writes", SAID);

	/* A file that names another recording is not its track by its title. */
	g_byte_array_set_size(bytes, 0);
	g_clear_pointer(&frames, g_byte_array_unref);
	frames = old_frames("Quiet Engine", "3/9", NULL);
	txxx(frames, 3, "MusicBrainz Track Id", "44444444-0000-4000-8000-0000000000aa");
	id3(bytes, 3, 0, frames);
	mpeg_frames(bytes, 12, 5);
	put_file(fx, 3, "mp3", bytes);
	scan_again(fx);
	compare(fx);
	assert_q(fx, "title writes,title writes,- writes", SAID);
	g_byte_array_set_size(bytes, 0);
	g_clear_pointer(&frames, g_byte_array_unref);
	frames = old_frames("Quite Engine", "3/9", NULL);
	txxx(frames, 3, "MusicBrainz Track Id", "44444444-0000-4000-8000-000000000003");
	id3(bytes, 3, 0, frames);
	mpeg_frames(bytes, 12, 5);
	put_file(fx, 3, "mp3", bytes);
	scan_again(fx);

	/* Another track may be the song by the same title: with a note, or with
	 * less of one. */
	sql(fx, "UPDATE meta_music_track SET title = 'Lantern Song (Live)' WHERE position = 2");
	compare(fx);
	assert_q(fx, "- writes,- writes,recording_id writes", SAID);
	sql(fx, "UPDATE meta_music_track SET title = 'Paper Harbour' WHERE position = 2");
	/* And another track may be the same recording. */
	sql(fx, "UPDATE meta_music_track t SET recording_id = (SELECT id FROM meta_music_recording WHERE mbid LIKE '%3')"
		" WHERE position = 2");
	compare(fx);
	assert_q(fx, "title writes,title writes,- writes", SAID);
	sql(fx, "UPDATE meta_music_track t SET recording_id = (SELECT id FROM meta_music_recording WHERE mbid LIKE '%2')"
		" WHERE position = 2");
	/* A title says it with the track's length only. */
	sql(fx, "UPDATE music_disk_file SET duration_ms = duration_ms + 30000" SONG("1"));
	compare(fx);
	assert_q(fx, "- writes,title writes,recording_id writes", SAID);
	sql(fx, "UPDATE music_disk_file SET duration_ms = duration_ms - 30000" SONG("1"));

	/* What Axis wrote is no evidence, but for what was there before it. */
	sql(fx, "UPDATE music_file SET tags = 'axis', track_by = 'title_length'");
	compare(fx);
	assert_q(fx, "- writes,- writes,- writes", SAID);
	sql(fx, "UPDATE music_file SET track_by = 'title'");
	compare(fx);
	assert_q(fx, "title writes,title writes,title writes", SAID);

	/* A write of nothing that is the track's needs none. */
	sql(fx, "UPDATE music_album SET tags_keep = '{title,artist,track,disc,release}'");
	compare(fx);
	assert_q(fx, "title,title,title", SAID);
}

/* The rule that puts a song on its track is written with it; of a file whose
 * tags Axis wrote, what was known holds for its own track alone. */
static void
test_track_by_placed(Fixture *fx, gconstpointer data)
{
	g_autoptr(GError) error = NULL;
	gint64 album;
	gint64 second;

	(void)data;
	put_songs(fx, no_release);
	make_album(fx, "'best_fit'", "NULL", "true");
	album = axis_test_library_n(fx->t, "SELECT id FROM music_album");
	second = axis_test_library_n(fx->t, "SELECT id FROM meta_music_release WHERE mbid = '" SECOND "'");
	sql(fx, "UPDATE music_disk_file SET recording_id = '44444444-0000-4000-8000-000000000002'" SONG("2"));
	sql(fx, "UPDATE music_file SET tags = 'axis', track_by = 'title'" SONG("3"));
	g_assert_true(axis_music_choose_release(fx->music, album, second, "alice", &error));
	g_assert_no_error(error);
	assert_q(fx, "title_length,recording_id,-", "SELECT string_agg(coalesce(m.track_by, '-'), ',' ORDER BY f.rel_path)"
		" FROM music_file m JOIN library_file f ON f.id = m.file_id");
	/* On the same track again, matched anew. */
	sql(fx, "UPDATE music_file SET track_by = 'title', length_off_ms = 7" SONG("3"));
	g_assert_true(axis_music_choose_release(fx->music, album, second, "alice", &error));
	g_assert_no_error(error);
	assert_q(fx, "- title", "SELECT coalesce(length_off_ms::text, '-') || ' ' || track_by FROM music_file" SONG("3"));
	/* Off its track: nothing is known of it. */
	sql(fx, "UPDATE music_disk_file SET title = 'Another Song'" SONG("1"));
	g_assert_true(axis_music_choose_release(fx->music, album, second, "alice", &error));
	g_assert_no_error(error);
	assert_q(fx, "- -", "SELECT coalesce(track_id::text, '-') || ' ' || coalesce(track_by, '-') FROM music_file" SONG("1"));
}

/* Whether a yes to all fields of the plan @plan is taken; @code: how it is
 * refused, or -1. */
static void
assert_confirmed(
	Fixture     *fx,
	gint64       plan,
	const gchar *digest,
	gint         code
){
	static const AxisMusicFixAsk ask = { (1u << AXIS_MUSIC_FIX_N_GROUPS) - 1, FALSE, FALSE, -1, -1 };
	g_auto(AxisMusicFixBatch) batch = { 0 };
	g_autoptr(GError) error = NULL;
	const gint64 before = axis_test_library_n(fx->t, "SELECT count(*) FROM music_tag_run");
	gint64 run = 0;
	gboolean ok;

	g_assert_true(axis_music_fix_batch(fx->music, plan, &ask, &batch, &error));
	ok = axis_music_fix_run_confirm(fx->music, plan, &ask, digest != NULL ? digest : batch.digest, "alice", &run, &error);
	if (code < 0) {
		g_assert_no_error(error);
		g_assert_true(ok);
		g_assert_cmpint(run, >, 0);
	} else {
		g_assert_error(error, AXIS_MUSIC_ERROR, code);
		g_assert_false(ok);
		g_assert_cmpint(run, ==, 0);
	}
	g_assert_cmpint(axis_test_library_n(fx->t, "SELECT count(*) FROM music_tag_run"), ==, before + (code < 0 ? 1 : 0));
}

/* A run is made by a person's yes alone, to the numbers that the page showed,
 * with Fix tags on, storage not read-only and originals kept for a day. */
static void
test_run_confirm(Fixture *fx, gconstpointer data)
{
	static const AxisMusicFixAsk none = { 0, FALSE, FALSE, -1, -1 };
	static const AxisMusicFixAsk title = { 1u << AXIS_MUSIC_FIX_GROUP_TITLE, FALSE, FALSE, -1, -1 };
	static const AxisMusicFixAsk hours = { 1, FALSE, FALSE, 60, 60 };
	g_auto(AxisMusicFixBatch) batch = { 0 };
	g_autoptr(GError) error = NULL;
	g_autofree gchar *before = NULL;
	g_autofree gchar *after = NULL;
	gint64 plan;
	gint64 all;
	gint64 run;

	(void)data;
	put_songs(fx, no_release);
	make_chosen(fx);
	before = tree(fx->folder);
	compare(fx);
	plan = axis_test_library_n(fx->t, "SELECT max(id) FROM music_tag_plan");

	/* Off, as it is until an administrator switches it on. */
	assert_confirmed(fx, plan, NULL, AXIS_MUSIC_ERROR_REFUSED);
	g_assert_true(axis_settings_set(fx->settings, "music.fix_tags", "true", &error));
	g_assert_true(axis_settings_set(fx->t->settings, AXIS_STORAGE_SETTING_READ_ONLY, "true", &error));
	assert_confirmed(fx, plan, NULL, AXIS_MUSIC_ERROR_REFUSED);
	g_assert_true(axis_settings_set(fx->t->settings, AXIS_STORAGE_SETTING_READ_ONLY, "false", &error));
	g_assert_true(axis_settings_set(fx->settings, AXIS_IMPORT_SETTING_RETENTION, "23h", &error));
	g_assert_no_error(error);
	assert_confirmed(fx, plan, NULL, AXIS_MUSIC_ERROR_REFUSED);
	g_assert_true(axis_settings_set(fx->settings, AXIS_IMPORT_SETTING_RETENTION, "24h", &error));
	g_assert_no_error(error);

	/* What is asked. */
	g_assert_false(axis_music_fix_run_confirm(fx->music, plan, &none, "", "alice", &run, &error));
	g_assert_error(error, AXIS_MUSIC_ERROR, AXIS_MUSIC_ERROR_INVALID);
	g_clear_error(&error);
	g_assert_false(axis_music_fix_run_confirm(fx->music, plan, &hours, "", "alice", &run, &error));
	g_assert_error(error, AXIS_MUSIC_ERROR, AXIS_MUSIC_ERROR_INVALID);
	g_clear_error(&error);
	/* (Nothing in these files says which track each is, and the write would
	 * give each its track's title: there is no album to confirm.) */
	g_assert_true(axis_music_fix_batch(fx->music, plan, &title, &batch, &error));
	g_assert_cmpuint(batch.albums, ==, 0);
	assert_confirmed(fx, plan, NULL, AXIS_MUSIC_ERROR_EXPIRED);
	axis_test_db_exec(fx->t->db, "UPDATE music_tag_file SET track_by = 'title'");
	axis_music_fix_batch_clear(&batch);
	g_assert_true(axis_music_fix_batch(fx->music, plan, &title, &batch, &error));
	g_assert_cmpuint(batch.albums, ==, 1);
	g_assert_cmpuint(batch.files, ==, 2);
	assert_confirmed(fx, 987654321, NULL, AXIS_MUSIC_ERROR_NOT_FOUND);
	/* (The page showed the title alone.) */
	assert_confirmed(fx, plan, batch.digest, AXIS_MUSIC_ERROR_EXPIRED);
	/* A person keeps a field, or skips the album, since the comparison. */
	sql(fx, "UPDATE music_album SET tags_keep = '{date}'");
	assert_confirmed(fx, plan, NULL, AXIS_MUSIC_ERROR_EXPIRED);
	sql(fx, "UPDATE music_album SET tags_keep = '{}', tags_skipped = true, tags_skipped_by = 'alice', tags_skipped_at = now()");
	assert_confirmed(fx, plan, NULL, AXIS_MUSIC_ERROR_EXPIRED);
	sql(fx, "UPDATE music_album SET tags_skipped = false, tags_skipped_by = NULL, tags_skipped_at = NULL");
	/* An album with a file left as it is, unless a person asks for the rest. */
	sql(fx, "UPDATE music_tag_file SET verdict = 'left', reason = 'read_only' WHERE rel_path LIKE '%/01.%'");
	assert_confirmed(fx, plan, NULL, AXIS_MUSIC_ERROR_EXPIRED);
	sql(fx, "UPDATE music_tag_file SET verdict = 'changes', reason = NULL WHERE rel_path LIKE '%/01.%'");

	/* A plan of many, before a person looked at a first album. */
	all = make_plan(fx, AXIS_MUSIC_FIX_SCOPE_ALL, 0);
	assert_confirmed(fx, all, NULL, AXIS_MUSIC_ERROR_EXPIRED);
	sql(fx, "UPDATE music_tag_plan SET state = 'ready', compared_at = now() WHERE state = 'comparing'");
	assert_confirmed(fx, all, NULL, AXIS_MUSIC_ERROR_REFUSED);

	assert_confirmed(fx, plan, NULL, -1);
	assert_q(fx, "waiting alice {title,artist,album_artist,album,track,disc,date,original_date,release,compilation} 50 1",
		"SELECT concat_ws(' ', state, confirmed_by, field_groups, room_share, (SELECT count(*) FROM music_tag_album a"
		" WHERE a.run_id = r.id)) FROM music_tag_run r");
	/* One at a time. */
	assert_confirmed(fx, plan, NULL, AXIS_MUSIC_ERROR_IN_FLIGHT);
	sql(fx, "UPDATE music_tag_run SET state = 'done', ended_at = now()");
	sql(fx, "UPDATE music_tag_album SET state = 'written' WHERE run_id IS NOT NULL");
	g_assert_true(axis_settings_set(fx->settings, "music.fix_tags", "false", &error));
	compare(fx);
	g_assert_true(axis_settings_set(fx->settings, "music.fix_tags", "true", &error));
	plan = axis_test_library_n(fx->t, "SELECT max(id) FROM music_tag_plan");
	sql(fx, "UPDATE music_tag_file SET track_by = 'title'");
	/* The first album is written, and nobody has said that it looks right. */
	assert_confirmed(fx, plan, NULL, AXIS_MUSIC_ERROR_REFUSED);
	g_assert_true(axis_settings_set(fx->settings, "music.fix_tags_tried", "1 1766000000 alice", &error));
	g_assert_no_error(error);
	assert_confirmed(fx, plan, NULL, -1);
	g_assert_true(axis_music_fix_run_stop(fx->music, axis_test_library_n(fx->t, "SELECT max(id) FROM music_tag_run"), &error));
	g_assert_no_error(error);
	assert_q(fx, "f,t", "SELECT string_agg(left(stop_asked::text, 1), ',' ORDER BY id) FROM music_tag_run");
	g_assert_false(axis_music_fix_run_stop(fx->music, 1, &error));
	g_assert_error(error, AXIS_MUSIC_ERROR, AXIS_MUSIC_ERROR_NOT_FOUND);
	after = tree(fx->folder);
	g_assert_cmpstr(after, ==, before);
}

/* The hours, the time an album takes and the room on its disk. */
static void
test_run_limits(void)
{
	/* 100 MB, five times, at 40 MB a second, and a second a file. */
	g_assert_cmpint(axis_music_fix_run_seconds(100 * 1000 * 1000, 12, 40), ==, 13 + 12);
	g_assert_cmpint(axis_music_fix_run_seconds(1, 1, 40), ==, 2);
	g_assert_cmpint(axis_music_fix_run_seconds(G_MAXINT64, 0, 1), >, 0);

	/* At any time. */
	g_assert_cmpint(axis_music_fix_run_wait_s(-1, -1, 0, 1000000), ==, 0);
	/* From 23:00 to 01:00, over midnight. */
	g_assert_cmpint(axis_music_fix_run_wait_s(1380, 60, 23 * 3600, 7200), ==, 0);
	g_assert_cmpint(axis_music_fix_run_wait_s(1380, 60, 0, 3600), ==, 0);
	g_assert_cmpint(axis_music_fix_run_wait_s(1380, 60, 1, 3600), ==, 23 * 3600 - 1);
	g_assert_cmpint(axis_music_fix_run_wait_s(1380, 60, 3600, 1), ==, 22 * 3600);
	/* Longer than they are: with them, or not. */
	g_assert_cmpint(axis_music_fix_run_wait_s(1380, 60, 23 * 3600 + 5, 9999), ==, 0);
	g_assert_cmpint(axis_music_fix_run_wait_s(1380, 60, 23 * 3600 + 60, 9999), ==, 86400 - 60);

	/* 300 free, 20 of them for imports: at most 140. */
	g_assert_cmpint(axis_music_fix_run_room(300, 20, 0, 100, 50), ==, AXIS_MUSIC_FIX_ROOM_FITS);
	g_assert_cmpint(axis_music_fix_run_room(3000, 200, 0, 1400, 50), ==, AXIS_MUSIC_FIX_ROOM_FITS);
	g_assert_cmpint(axis_music_fix_run_room(3000, 200, 0, 1401, 50), ==, AXIS_MUSIC_FIX_ROOM_NEVER);
	/* With 1000 held, the room is the same, and 400 are left. */
	g_assert_cmpint(axis_music_fix_run_room(2000, 200, 1000, 400, 50), ==, AXIS_MUSIC_FIX_ROOM_FITS);
	g_assert_cmpint(axis_music_fix_run_room(2000, 200, 1000, 401, 50), ==, AXIS_MUSIC_FIX_ROOM_SHARE);
	/* Others took it. */
	g_assert_cmpint(axis_music_fix_run_room(500, 200, 1000, 301, 90), ==, AXIS_MUSIC_FIX_ROOM_SHARE);
	g_assert_cmpint(axis_music_fix_run_room(1300, 1000, 200, 200, 90), ==, AXIS_MUSIC_FIX_ROOM_FITS);
	g_assert_cmpint(axis_music_fix_run_room(1100, 1000, 2000, 101, 90), ==, AXIS_MUSIC_FIX_ROOM_SHARE);
	g_assert_cmpint(axis_music_fix_run_room(0, 0, 0, 1, 90), ==, AXIS_MUSIC_FIX_ROOM_NEVER);

	/* A run that found 1000: its share is 500, and the other 500 stay free
	 * for others, over the floor of 200. */
	g_assert_cmpuint(axis_music_fix_all_room(1100, 200, 100), ==, 1000);
	g_assert_cmpuint(axis_music_fix_all_room(100, 200, 50), ==, 0);
	g_assert_cmpint(axis_music_fix_run_room_of(1000, 800, 200, 400, 100, 50), ==, AXIS_MUSIC_FIX_ROOM_FITS);
	g_assert_cmpint(axis_music_fix_run_room_of(1000, 799, 200, 400, 100, 50), ==, AXIS_MUSIC_FIX_ROOM_SHARE);
	g_assert_cmpint(axis_music_fix_run_room_of(1000, 5000, 200, 401, 100, 50), ==, AXIS_MUSIC_FIX_ROOM_SHARE);
	/* Not even with the 400 gone. */
	g_assert_cmpint(axis_music_fix_run_room_of(1000, 400, 200, 400, 100, 50), ==, AXIS_MUSIC_FIX_ROOM_SHARE);
	g_assert_cmpint(axis_music_fix_run_room_of(1000, 399, 200, 400, 100, 50), ==, AXIS_MUSIC_FIX_ROOM_DISK);
	g_assert_cmpint(axis_music_fix_run_room_of(1000, 9000, 200, 0, 501, 50), ==, AXIS_MUSIC_FIX_ROOM_NEVER);
}

/* Every code that a comparison can store has words, the tag writer's too. */
static void
test_words(void)
{
	static const gchar *const albums[] = { "no_songs", "import_running", "storage_read_only", "folder_not_sure",
		"several_releases", "no_track", "chosen_not_matched", "changed_since_scan", "skipped", "was_skipped", "file_left",
		"keep_changed", "compared_again", "compared_before", "track_not_sure", "renamed_in_part", "being_replaced", "undo_not_written",
		"undo_running", "undo_later_run", "undo_held", "undo_nothing_left", "undo_skipped" };
	static const gchar *const files[] = { "no_track", "not_there", "library_mode", "downloads", "converting",
		"another_track", "undo_too_large", "hard_link", "disk_read_only", "filesystem", "folder_not_writable", "read_only",
		"owner", "no_lease", "integrity", "changing", "unreadable", "format",
		"renamed_in_part", "being_replaced", "another_file", "another_album", "tag_version_changed", "old_values_unusable" };
	static const gchar *const whys[] = { "person", "outlier", "several_values", "more_precise", "too_long", "no_total",
		"editions_differ", "not_sure", "written_once", "other_release", "changed_since", "later_run", "not_stored", "now_too_large", "not_before" };
	static const gchar *const fields[] = { "title", "artist", "album_artist", "album", "track", "track_total", "disc",
		"disc_total", "date", "original_date", "release_id", "group_id", "recording_id", "release_track_id", "artist_id",
		"album_artist_id", "release_type", "release_status", "media", "barcode", "catalogue", "label", "compilation",
		"release_country", "asin", "script", "disc_id" };
	guint i;

	for (i = 0; i < G_N_ELEMENTS(albums); i++)
		g_assert_nonnull(axis_music_fix_album_reason_words(albums[i]));
	for (i = 0; i < G_N_ELEMENTS(files); i++)
		g_assert_nonnull(axis_music_fix_file_reason_words(files[i]));
	for (i = 1; i < AXIS_MUSIC_TAG_N_REFUSALS; i++) {
		if (axis_music_fix_file_reason_words(axis_music_tag_refusal_name(i)) == NULL)
			g_error("no words for %s", axis_music_tag_refusal_name(i));
	}
	for (i = 0; i < G_N_ELEMENTS(whys); i++)
		g_assert_nonnull(axis_music_fix_why_words(whys[i]));
	for (i = 0; i < G_N_ELEMENTS(fields); i++)
		g_assert_nonnull(axis_music_fix_field_words(fields[i]));
	g_assert_null(axis_music_fix_file_reason_words("no_such_reason"));
	g_assert_null(axis_music_fix_file_reason_words(NULL));
}

/*
 * (R10.)  An album whose release was chosen before its songs were matched by
 * the choice is left; once a person chooses it again, its songs are on that
 * release, which is certain, and its facts are in the plan.  A choice that is
 * dropped leaves the release that recognition took, which is not.  An album
 * with a song that the chosen release lacks is left, as one of two releases.
 */
static void
test_chosen_matched(Fixture *fx, gconstpointer data)
{
	g_autoptr(GError) error = NULL;
	gint64 album;
	gint64 first;
	gint64 second;

	(void)data;
	put_songs(fx, no_release);
	make_album(fx, "'best_fit'", "NULL", "true");
	album = axis_test_library_n(fx->t, "SELECT id FROM music_album");
	first = axis_test_library_n(fx->t, "SELECT id FROM meta_music_release WHERE mbid = '" FIRST "'");
	second = axis_test_library_n(fx->t, "SELECT id FROM meta_music_release WHERE mbid = '" SECOND "'");
	sql(fx, "UPDATE music_album SET matched_release_id = " OF_FIRST ", chosen_release_id = " OF_SECOND);
	compare(fx);
	assert_album(fx, "left chosen_not_matched");

	g_assert_true(axis_music_choose_release(fx->music, album, second, "alice", &error));
	g_assert_no_error(error);
	compare(fx);
	assert_album(fx, "planned person");
	assert_change(fx, 1, "TXXX:MusicBrainz Album Id", "added: - -> " SECOND);

	g_assert_true(axis_music_choose_release(fx->music, album, 0, "alice", &error));
	g_assert_no_error(error);
	compare(fx);
	assert_album(fx, "planned");
	assert_change(fx, 1, "TXXX:MusicBrainz Album Id", "kept not_sure: - -> " FIRST);

	/* (The third song is the second release's Extra Verse.) */
	sql(fx, "UPDATE music_disk_file SET title = 'Extra Verse', track = 4, duration_ms = 260000" SONG("3"));
	g_assert_true(axis_music_choose_release(fx->music, album, second, "alice", &error));
	g_assert_no_error(error);
	compare(fx);
	assert_album(fx, "planned person");
	g_assert_true(axis_music_choose_release(fx->music, album, first, "alice", &error));
	g_assert_no_error(error);
	compare(fx);
	assert_album(fx, "left several_releases");
}

/*
 * (R10.)  The live take of the second release, which is the song that the
 * first one has as its track 3 but for its title and a second, is not put on
 * that track by a choice of the first: the comparison plans no title for it.
 */
static void
test_chosen_live(Fixture *fx, gconstpointer data)
{
	g_autoptr(GError) error = NULL;
	gint64 album;
	gint64 first;

	(void)data;
	put_songs(fx, no_release);
	make_album(fx, "'best_fit'", "NULL", "true");
	album = axis_test_library_n(fx->t, "SELECT id FROM music_album");
	first = axis_test_library_n(fx->t, "SELECT id FROM meta_music_release WHERE mbid = '" FIRST "'");
	sql(fx, "UPDATE meta_music_track SET title = 'Quiet Engine (Live)', length_ms = 221000 WHERE position = 4");
	sql(fx, "UPDATE music_album SET matched_release_id = " OF_SECOND);
	sql(fx, "UPDATE music_file f SET track_id = t.id, recording_id = t.recording_id FROM music_disk_file m,"
		" meta_music_track t WHERE m.file_id = f.file_id AND t.release_id = " OF_SECOND
		" AND t.position = CASE WHEN m.track = 3 THEN 4 ELSE m.track END");
	sql(fx, "UPDATE music_disk_file SET title = 'Quiet Engine (Live)', track = 3, duration_ms = 221000" SONG("3"));
	g_assert_true(axis_music_choose_release(fx->music, album, first, "alice", &error));
	g_assert_no_error(error);
	assert_q(fx, "4", "SELECT t.position FROM music_file f JOIN meta_music_track t ON t.id = f.track_id"
		" JOIN library_file lf ON lf.id = f.file_id WHERE lf.rel_path LIKE '%/03.%'");
	compare(fx);
	assert_album(fx, "left several_releases");
	/* (Nor one that credits a guest before it says so.) */
	sql(fx, "UPDATE meta_music_track SET title = 'Quiet Engine feat. Ann Example (Live)' WHERE position = 4");
	sql(fx, "UPDATE music_disk_file SET title = 'Quiet Engine feat. Ann Example (Live)'" SONG("3"));
	g_assert_true(axis_music_choose_release(fx->music, album, first, "alice", &error));
	g_assert_no_error(error);
	assert_q(fx, "4", "SELECT t.position FROM music_file f JOIN meta_music_track t ON t.id = f.track_id"
		" JOIN library_file lf ON lf.id = f.file_id WHERE lf.rel_path LIKE '%/03.%'");
	compare(fx);
	assert_album(fx, "left several_releases");
}

/* The third song says @title and is @ms long, on the track @on of the first
 * release (1 to 3) or the second's (4), and the release @chosen is chosen: it
 * is on the track @want of that ("none"), and the history has @said. */
static void
assert_third(
	Fixture     *fx,
	const gchar *title,
	const gchar *ms,
	const gchar *on,
	const gchar *chosen,
	const gchar *want,
	const gchar *said
){
	g_autoptr(GError) error = NULL;
	g_autofree gchar *put = g_strconcat("UPDATE music_disk_file SET title = '", title, "', duration_ms = ", ms, SONG("3"),
		NULL);
	g_autofree gchar *track = g_strdup_printf("UPDATE music_file SET track_id = t.id, recording_id = t.recording_id"
		" FROM meta_music_track t JOIN meta_music_release r ON r.id = t.release_id AND r.track_count = CASE WHEN %s = 4 THEN 4"
		" ELSE 3 END WHERE t.position = %s AND file_id = (SELECT id FROM library_file WHERE rel_path LIKE '%%/03.%%')", on, on);
	g_autofree gchar *release = g_strdup_printf("SELECT id FROM meta_music_release WHERE mbid = '%s'", chosen);
	g_autofree gchar *is = NULL;
	g_autofree gchar *text = NULL;

	sql(fx, put);
	sql(fx, track);
	g_assert_true(axis_music_choose_release(fx->music, axis_test_library_n(fx->t, "SELECT id FROM music_album"),
		axis_test_library_n(fx->t, "%s", release), "alice", &error));
	g_assert_no_error(error);
	is = axis_test_db_query(fx->t->db, "SELECT coalesce(t.position::text, 'none') FROM library_file lf JOIN music_file f"
		" ON f.file_id = lf.id LEFT JOIN music_album a ON a.id = f.album_id LEFT JOIN meta_music_track t ON t.id = f.track_id"
		" AND t.release_id = a.chosen_release_id WHERE lf.rel_path LIKE '%/03.%'");
	g_assert_cmpstr(is, ==, want);
	text = axis_test_db_query(fx->t->db, "SELECT text FROM music_event WHERE kind = 'release_chosen' ORDER BY id DESC LIMIT 1");
	if (strstr(text, said) == NULL)
		g_error("the history says \"%s\"", text);
	/* (Whatever track it is on, no other title is planned for it.) */
	compare(fx);
	text = (g_free(text), axis_test_library_q(fx->t, "SELECT count(*) FROM music_tag_change c JOIN music_tag_file f"
		" ON f.id = c.tag_file_id WHERE f.tag_album_id = %" G_GINT64_FORMAT " AND f.rel_path LIKE '%%/03.%%'"
		" AND c.key = 'TIT2' AND c.after = 'Quiet Engine'", fx->compared));
	g_assert_cmpstr(text, ==, "0");
}

/*
 * (R10.)  A release that has the song plain and with a guest: the file that has
 * the guest's title is on the guest's track, whichever of the two it is on
 * before and whatever its number says.  One whose title has more than a guest,
 * and one whose title is another, are on none by their earlier match, and the
 * history has both titles.
 */
static void
test_chosen_titles(Fixture *fx, gconstpointer data)
{
	static const gchar all[] = " 3 of its 3 songs in the library are matched to that release's tracks.";
	static const gchar guest[] = "Quiet Engine (feat. Ann Example)";
	static const gchar *const others[] = {
		"Quiet Engine feat. Ann Example Rework", "Quiet Engine feat. Ann Example / Extra Verse", "Paper Moths",
		"Quite Another Thing (Live)", NULL
	};
	guint i;

	(void)data;
	put_songs(fx, no_release);
	make_album(fx, "'best_fit'", "NULL", "true");
	sql(fx, "UPDATE meta_music_track SET title = 'Quiet Engine (feat. Ann Example)', length_ms = 221000 WHERE position = 4");
	assert_third(fx, guest, "221000", "3", SECOND, "4", all);
	assert_third(fx, guest, "221000", "4", SECOND, "4", all);
	sql(fx, "INSERT INTO meta_music_credit (release_id, artist_id, position) SELECT r.id, a.id, 0 FROM meta_music_release r,"
		" meta_music_artist a");
	for (i = 0; others[i] != NULL; i++) {
		g_autofree gchar *said = g_strdup_printf(" 2 of its 3 songs in the library are matched to that release's tracks."
			" Nothing says which track this one is: 03.mp3 (its title is \"%s\", and its earlier match is \"Quiet Engine\").",
			others[i]);

		assert_third(fx, others[i], "220040", "3", FIRST, "none", said);
	}
	/* (A note, as a guest: the track that has it, whatever the number says.) */
	sql(fx, "UPDATE meta_music_track SET title = 'Quiet Engine (Explicit)' WHERE position = 4");
	assert_third(fx, "Quiet Engine (Explicit)", "221000", "3", SECOND, "4", all);
	/* The file names the recording of the plain song: it is on that, and named
	 * with both titles. */
	{
		g_autoptr(GError) error = NULL;
		g_autofree gchar *text = NULL;

		sql(fx, "UPDATE music_disk_file SET title = 'Paper Moths', recording_id = (SELECT c.mbid FROM meta_music_recording c"
			" JOIN meta_music_track t ON t.recording_id = c.id WHERE t.position = 3 AND t.release_id = " OF_SECOND ")"
			SONG("3"));
		g_assert_true(axis_music_choose_release(fx->music, axis_test_library_n(fx->t, "SELECT id FROM music_album"),
			axis_test_library_n(fx->t, "SELECT id FROM meta_music_release WHERE mbid = '" SECOND "'"), "alice", &error));
		g_assert_no_error(error);
		assert_q(fx, "3", "SELECT t.position FROM music_file f JOIN meta_music_track t ON t.id = f.track_id"
			" JOIN library_file lf ON lf.id = f.file_id WHERE lf.rel_path LIKE '%/03.%'");
		text = axis_test_db_query(fx->t->db, "SELECT text FROM music_event WHERE kind = 'release_chosen'"
			" ORDER BY id DESC LIMIT 1");
		if (!g_str_has_suffix(text, " 3 of its 3 songs in the library are matched to that release's tracks. Only the recording"
			" id in the file says the track of this one, against the title: 03.mp3 (its title is \"Paper Moths\", and the"
			" track's is \"Quiet Engine\")."))
			g_error("the history says \"%s\"", text);
		sql(fx, "UPDATE music_disk_file SET recording_id = NULL" SONG("3"));
	}
	/* (The guest that the track's own artists have, or the release's where the
	 * track has none of its own.) */
	sql(fx, "INSERT INTO meta_music_artist (mbid, name) VALUES ('33333333-0000-4000-8000-000000000002', 'Ann Example')");
	assert_third(fx, "Quiet Engine feat. Ann Example", "220040", "3", FIRST, "none", " 2 of its 3 songs");
	sql(fx, "INSERT INTO meta_music_credit (release_id, artist_id, position) SELECT r.id, a.id, 1 FROM meta_music_release r,"
		" meta_music_artist a WHERE a.name = 'Ann Example'");
	{
		g_autoptr(GError) error = NULL;

		g_assert_true(axis_music_choose_release(fx->music, axis_test_library_n(fx->t, "SELECT id FROM music_album"),
			axis_test_library_n(fx->t, "SELECT id FROM meta_music_release WHERE mbid = '" FIRST "'"), "alice", &error));
		g_assert_no_error(error);
		assert_q(fx, "3", "SELECT t.position FROM music_file f JOIN meta_music_track t ON t.id = f.track_id"
			" JOIN library_file lf ON lf.id = f.file_id WHERE lf.rel_path LIKE '%/03.%'");
	}
	sql(fx, "DELETE FROM meta_music_credit WHERE position = 1");
	sql(fx, "INSERT INTO meta_music_credit (track_id, artist_id, position, join_phrase) SELECT t.id, a.id,"
		" CASE WHEN a.name = 'Bo Sample' THEN 0 ELSE 1 END, CASE WHEN a.name = 'Bo Sample' THEN ' feat. ' END"
		" FROM meta_music_track t, meta_music_artist a WHERE t.position = 3");
	sql(fx, "UPDATE meta_music_track SET title = 'Quiet Engine' WHERE position = 3");
	{
		g_autoptr(GError) error = NULL;

		sql(fx, "UPDATE music_disk_file SET title = 'Quiet Engine feat. Ann Example', duration_ms = 220040" SONG("3"));
		g_assert_true(axis_music_choose_release(fx->music, axis_test_library_n(fx->t, "SELECT id FROM music_album"),
			axis_test_library_n(fx->t, "SELECT id FROM meta_music_release WHERE mbid = '" FIRST "'"), "alice", &error));
		g_assert_no_error(error);
		assert_q(fx, "3", "SELECT t.position FROM music_file f JOIN meta_music_track t ON t.id = f.track_id"
			" JOIN library_file lf ON lf.id = f.file_id WHERE lf.rel_path LIKE '%/03.%'");
	}
}

/*
 * (R10.)  The third song is the second release's track 4, another version of its
 * track 3, and its title lacks the note, or has a harmless one instead.  Choosing
 * the release takes it off both, also where its number is no track's, and the
 * comparison plans no title, number, disc or recording id for it.
 */
static void
test_chosen_contradicted(Fixture *fx, gconstpointer data)
{
	static const struct { const gchar *theirs; const gchar *title; const gchar *number; const gchar *said; } rows[] = {
		{ "Quiet Engine (Explicit)", "Quiet Engine", "13", "03.mp3 (its title is that of track 3, \"Quiet Engine\", and its"
			" earlier match that of track 4, \"Quiet Engine (Explicit)\")" },
		{ "Quiet Engine (Live)", "Quiet Engine (2011 Remaster)", "4", "03.mp3 (its title is that of track 3, \"Quiet"
			" Engine\", and its number that of track 4, \"Quiet Engine (Live)\")" },
	};
	guint i;

	(void)data;
	put_songs(fx, no_release);
	make_album(fx, "'best_fit'", "NULL", "true");
	for (i = 0; i < G_N_ELEMENTS(rows); i++) {
		g_autofree gchar *theirs = g_strdup_printf("UPDATE meta_music_track SET title = '%s', length_ms = 221000"
			" WHERE position = 4", rows[i].theirs);
		g_autofree gchar *number = g_strdup_printf("UPDATE music_disk_file SET disc = 1, track = %s%s", rows[i].number,
			SONG("3"));
		g_autofree gchar *planned = NULL;

		sql(fx, theirs);
		sql(fx, number);
		assert_third(fx, rows[i].title, "221000", "4", SECOND, "none", rows[i].said);
		planned = axis_test_library_q(fx->t, "SELECT count(*) FROM music_tag_change c JOIN music_tag_file f"
			" ON f.id = c.tag_file_id WHERE f.tag_album_id = %" G_GINT64_FORMAT " AND f.rel_path LIKE '%%/03.%%'"
			" AND (c.key IN ('TIT2', 'TRCK', 'TPOS') OR c.key LIKE '%%Track Id%%' OR c.key LIKE 'UFID%%')", fx->compared);
		g_assert_cmpstr(planned, ==, "0");
	}
}

/*
 * (R10.)  A song whose file is not there keeps its track of the release from
 * before the choice, and is left by itself: the others are planned by the
 * chosen release, as they were without a choice.
 */
static void
test_chosen_away(Fixture *fx, gconstpointer data)
{
	g_autoptr(GError) error = NULL;
	gint64 album;
	gint64 second;

	(void)data;
	put_songs(fx, no_release);
	make_album(fx, "'best_fit'", "NULL", "true");
	album = axis_test_library_n(fx->t, "SELECT id FROM music_album");
	second = axis_test_library_n(fx->t, "SELECT id FROM meta_music_release WHERE mbid = '" SECOND "'");
	sql(fx, "UPDATE library_file SET state = 'missing', missing_at = now(), suspected_at = now(), suspected_scan_id = 1,"
		" suspected_boot_id = 'x', suspected_boottime_us = 1 WHERE rel_path LIKE '%/01.%'");
	compare(fx);
	assert_album(fx, "planned");
	assert_file(fx, 1, "left not_there");
	g_assert_true(axis_music_choose_release(fx->music, album, second, "alice", &error));
	g_assert_no_error(error);
	compare(fx);
	assert_album(fx, "planned person");
	assert_file(fx, 1, "left not_there");
	assert_change(fx, 2, "TXXX:MusicBrainz Album Id", "added: - -> " SECOND);
}

int
main(int argc, char *argv[])
{
	g_test_init(&argc, &argv, NULL);
	ALBUM("scope-skipped", "UPDATE music_album SET tags_skipped = true", "skipped");
	ALBUM("scope-no-songs", "DELETE FROM music_file", "left no_songs");
	ALBUM("import-running-left", "INSERT INTO import (module, owner_id, title_label, source_path, state)"
		" SELECT 'music', id, 'Copperfen Nights', 'downloads/new', 'running' FROM music_album", "left import_running");
	ALBUM("scope-asked", UNIT("state = 'asked'"), "left folder_not_sure");
	AXIS_TEST_ADD_DB_CASE("/music/fix/scope-states", Fixture, NULL, test_scope_states);
	ALBUM("scope-songs", UNIT("kind = 'songs'"), "left folder_not_sure");
	ALBUM("scope-folder-gone", UNIT("gone_at = now()"), "left folder_not_sure");
	ALBUM("scope-several-releases", "UPDATE music_file f SET track_id = t.id FROM meta_music_track t WHERE t.position = 2"
		" AND t.release_id = " OF_SECOND " AND t.recording_id = f.recording_id", "left several_releases");
	ALBUM("scope-no-track", "UPDATE music_file SET track_id = NULL", "left no_track");
	ALBUM("chosen-release-not-matched", "UPDATE music_album SET chosen_release_id = " OF_SECOND,
		"left chosen_not_matched");
	/* (All of its files away: said of the release still.) */
	ALBUM("chosen-release-all-away", "UPDATE music_album SET chosen_release_id = " OF_SECOND ";"
		"UPDATE library_file SET state = 'missing', missing_at = now(), suspected_at = now(), suspected_scan_id = 1,"
		" suspected_boot_id = 'x', suspected_boottime_us = 1", "left chosen_not_matched");
	AXIS_TEST_ADD_DB_CASE("/music/fix/chosen-release-matched", Fixture, NULL, test_chosen_matched);
	AXIS_TEST_ADD_DB_CASE("/music/fix/chosen-release-live", Fixture, NULL, test_chosen_live);
	AXIS_TEST_ADD_DB_CASE("/music/fix/chosen-release-titles", Fixture, NULL, test_chosen_titles);
	AXIS_TEST_ADD_DB_CASE("/music/fix/chosen-release-contradicted", Fixture, NULL, test_chosen_contradicted);
	AXIS_TEST_ADD_DB_CASE("/music/fix/chosen-release-file-away", Fixture, NULL, test_chosen_away);
	AXIS_TEST_ADD_DB_CASE("/music/fix/scope-import", Fixture, NULL, test_scope_import);

	LEFT("no-track-left", "UPDATE music_file SET track_id = NULL" SONG("1"), NULL, "no_track");
	LEFT("missing-left", "UPDATE library_file SET state = 'missing', missing_at = now(), suspected_at = now(),"
		" suspected_scan_id = 1, suspected_boot_id = 'x', suspected_boottime_us = 1"
		" WHERE rel_path LIKE '%/01.%'",
		NULL, "not_there");
	LEFT("downloads-left", "UPDATE library_file SET pinned_downloads = true, pinned = true WHERE rel_path LIKE '%/01.%'", NULL,
		"downloads");
	LEFT("converting-left", "INSERT INTO conversion (file_id, volume_id, root_id, root_path, rel_path, new_rel_path,"
		" container, revision_id, outcome, state, requested_by, verdict, src_size, src_mtime_sec, src_mtime_nsec,"
		" src_ctime_sec, src_ctime_nsec, src_inode, src_nlink) SELECT f.id, f.volume_id, f.root_id, 'music', f.rel_path,"
		" f.rel_path, 'mkv', (SELECT min(id) FROM conversion_profile_revision), 'replace', 'queued', 'alice', 'safe',"
		" f.size, f.mtime_sec, f.mtime_nsec, f.ctime_sec, f.ctime_nsec, f.inode, 1 FROM library_file f"
		" WHERE f.rel_path LIKE '%/01.%'", NULL, "converting");
	LEFT("formats-left", "UPDATE music_file SET codec = 'vorbis'" SONG("1"), NULL, "format");
	LEFT("codec-not-the-bytes", "UPDATE music_file SET codec = 'flac'" SONG("1"), NULL, "not_mp3_or_flac");
	LEFT("library-mode-left", "UPDATE library_root SET mode = 'import'", NULL, "library_mode");
	LEFT("unreadable-left", NULL, no_read_bit, "unreadable");
	LEFT("not-there-left", NULL, file_gone, "not_there");
	LEFT("hard-link-left", NULL, second_link, "hard_link");
	LEFT("read-only-left", NULL, no_write_bit, "read_only");
	LEFT("folder-left", NULL, folder_closed, "folder_not_writable");
	LEFT("filesystem-left", NULL, other_filesystem, "filesystem");
	LEFT("owner-left", NULL, other_owner, "owner");
	LEFT("lease-left", NULL, lease_refused, "no_lease");
	LEFT("integrity-left", NULL, integrity, "integrity");
	LEFT("refused-left", NULL, old_version, "id3v22");
	LEFT("audio-start-left", NULL, audio_elsewhere, "proof_audio_start");
	LEFT("undo-too-large-left", NULL, large_title, "undo_too_large");
	LEFT("undo-of-file-too-large-left", NULL, many_titles, "undo_too_large");
	AXIS_TEST_ADD_DB_CASE("/music/fix/changing-left", Fixture, NULL, test_left_changing);
	AXIS_TEST_ADD_DB_CASE("/music/fix/owner-may", Fixture, NULL, test_owner_may);
	AXIS_TEST_ADD_DB_CASE("/music/fix/system-error", Fixture, NULL, test_system_error);
	AXIS_TEST_ADD_DB_CASE("/music/fix/stopped", Fixture, "stop", test_system_error);

	RELEASE("release-by-person", NULL, NULL, NULL, "'best_fit'", "NULL",
		"UPDATE music_album SET chosen_release_id = " OF_FIRST, "person");
	RELEASE("release-by-id", FIRST, FIRST, NULL, "'release_id'", "NULL", NULL, "files");
	RELEASE("release-by-one-id", FIRST, NULL, NULL, "'release_id'", "NULL", NULL, NULL);
	RELEASE("release-by-id-and-another", FIRST, FIRST, UNKNOWN, "'release_id'", "NULL",
		"UPDATE music_disk_file SET release_id = NULL" SONG("3"), NULL);
	/* (The third is no song of the album, and still a file of its folder.) */
	RELEASE("release-by-id-unread", FIRST, FIRST, FIRST, "'release_id'", "NULL",
		"UPDATE music_disk_file SET ok = false, release_id = NULL" SONG("3") "; DELETE FROM music_file" SONG("3"), NULL);
	RELEASE("release-by-own-id", FIRST, FIRST, FIRST, "'release_id'", "NULL",
		"INSERT INTO music_event (album_id, title_label, kind, text) SELECT id, 'Copperfen Nights', 'tags_written',"
		" 'Written.' FROM music_album", NULL);
	/* (Recognition has not read the third since it changed.) */
	RELEASE("release-by-id-changed", FIRST, FIRST, FIRST, "'release_id'", "NULL",
		"UPDATE music_disk_file SET size = size + 1" SONG("3"), NULL);
	RELEASE("release-by-id-folder-names-another", FIRST, FIRST, FIRST, "'release_id'", "NULL",
		"UPDATE music_disk_file SET release_id = '" SECOND "'" SONG("3") "; DELETE FROM music_file" SONG("3"), NULL);
	RELEASE("release-by-id-of-import", FIRST, FIRST, FIRST, "'best_fit'", "NULL",
		"UPDATE music_file SET came = 'import'", "files");
	/* The ids that Axis's own import wrote say what Axis chose. */
	RELEASE("release-by-id-axis-wrote", FIRST, FIRST, FIRST, "'best_fit'", "NULL",
		"UPDATE music_file SET came = 'import', tags = 'axis'", NULL);
	RELEASE("release-only-fit-axis-wrote", NULL, NULL, NULL, "'only_fit'", "'tracks'",
		"UPDATE music_file SET came = 'import', tags = 'axis'", NULL);
	RELEASE("release-record-no-release", FIRST, FIRST, FIRST, "'release_id'", "NULL", UNIT("release_id = NULL"), NULL);
	RELEASE("release-only-fit", NULL, NULL, NULL, "'only_fit'", "'tracks'", NULL, "only_fit");
	RELEASE("release-only-fit-own-tags", NULL, NULL, NULL, "'only_fit'", "'tracks'",
		"INSERT INTO music_event (album_id, title_label, kind, text) SELECT id, 'Copperfen Nights', 'tags_written',"
		" 'Written.' FROM music_album", NULL);
	RELEASE("release-only-fit-of-another", NULL, NULL, NULL, "'only_fit'", "'tracks'", UNIT("release_id = " OF_SECOND),
		NULL);
	RELEASE("release-only-fit-changed", NULL, NULL, NULL, "'only_fit'", "'tracks'",
		"UPDATE music_disk_file SET size = size + 1" SONG("3"), NULL);
	/* (The folder fits the first alone, and the album is matched to the
	 * second.) */
	RELEASE("release-only-fit-album-of-another", NULL, NULL, NULL, "'only_fit'", "'tracks'",
		"UPDATE music_file f SET track_id = n.id FROM meta_music_track o,"
		" meta_music_track n WHERE o.id = f.track_id AND n.position = o.position AND n.release_id = " OF_SECOND, NULL);
	RELEASE("release-only-fit-by-year", NULL, NULL, NULL, "'only_fit'", "'year'", NULL, NULL);
	RELEASE("release-only-fit-by-length", NULL, NULL, NULL, "'only_fit'", "'length'", NULL, NULL);
	RELEASE("release-fits-not-whole", NULL, NULL, NULL, "'only_fit'", "'tracks'", UNIT("release_fits_whole = false"),
		NULL);
	RELEASE("release-only-fit-two-songs", NULL, NULL, NULL, "'only_fit'", "'tracks'",
		"DELETE FROM music_file" SONG("3") "; DELETE FROM meta_music_track WHERE position = 3 AND release_id = " OF_FIRST
		"; UPDATE meta_music_medium SET track_count = 2 WHERE release_id = " OF_FIRST
		"; UPDATE meta_music_release SET track_count = 2 WHERE mbid = '" FIRST "'"
		"; UPDATE music_disk_unit SET file_ids = file_ids[1:2], files = 2; UPDATE music_disk_file SET track_total = 2",
		NULL);
	RELEASE("release-only-fit-listed-since", NULL, NULL, NULL, "'only_fit'", "'tracks'",
		"DELETE FROM meta_music_track WHERE position = 4; UPDATE meta_music_medium SET track_count = 3;"
		"UPDATE meta_music_release SET track_count = 3", NULL);
	RELEASE("release-edition-other", SECOND, SECOND, SECOND, "'best_fit'", "NULL", UNIT("code = 'edition_other'"),
		"edition_other");
	RELEASE("release-edition-other-of-another", SECOND, SECOND, SECOND, "'best_fit'", "NULL",
		UNIT("code = 'edition_other', release_id = " OF_SECOND), NULL);
	RELEASE("release-edition-other-unread", SECOND, SECOND, SECOND, "'best_fit'", "NULL",
		UNIT("code = 'edition_other'") "; UPDATE music_disk_file SET ok = false, release_id = NULL" SONG("3")
		"; DELETE FROM music_file" SONG("3"), NULL);
	RELEASE("release-best-fit", NULL, NULL, NULL, "'best_fit'", "NULL", NULL, NULL);
	RELEASE("release-not-recorded", NULL, NULL, NULL, "NULL", "NULL", NULL, NULL);
	AXIS_TEST_ADD_DB_CASE("/music/fix/release-two-editions", Fixture, NULL, test_two_editions);
	AXIS_TEST_ADD_DB_CASE("/music/fix/editions-differ", Fixture, NULL, test_editions_differ);
	AXIS_TEST_ADD_DB_CASE("/music/fix/candidate-named", Fixture, NULL, test_named_candidate);
	AXIS_TEST_ADD_DB_CASE("/music/fix/candidate-unknown", Fixture, UNKNOWN, test_named_unknown);
	AXIS_TEST_ADD_DB_CASE("/music/fix/candidate-unreadable", Fixture, "no id", test_named_unknown);
	AXIS_TEST_ADD_DB_CASE("/music/fix/candidate-unknown-in-folder", Fixture, NULL, test_named_unknown);
	AXIS_TEST_ADD_DB_CASE("/music/fix/total-kept", Fixture, NULL, test_total_kept);
	AXIS_TEST_ADD_DB_CASE("/music/fix/total-stays", Fixture, NULL, test_total_stays);
	AXIS_TEST_ADD_DB_CASE("/music/fix/release-one-candidate", Fixture, NULL, test_candidates_unknown);
	AXIS_TEST_ADD_DB_CASE("/music/fix/candidates-not-whole", Fixture, UNIT("release_fits_whole = false"),
		test_candidates_unknown);
	AXIS_TEST_ADD_DB_CASE("/music/fix/candidates-of-changed-files", Fixture,
		"UPDATE music_disk_file SET size = size + 1" SONG("1"), test_candidates_unknown);
	/* (The length that the file had when it was filed is its track's.) */
	AXIS_TEST_ADD_DB_CASE("/music/fix/outlier-kept", Fixture, "UPDATE music_disk_file SET duration_ms = duration_ms + 30000"
		SONG("3"), test_outlier);
	AXIS_TEST_ADD_DB_CASE("/music/fix/outlier-length-unknown", Fixture, "UPDATE music_disk_file SET duration_ms = NULL"
		SONG("3") "; UPDATE meta_music_track SET length_ms = NULL WHERE position = 3", test_outlier);

	AXIS_TEST_ADD_DB_CASE("/music/fix/replaced", Fixture, NULL, test_replaced);
	AXIS_TEST_ADD_DB_CASE("/music/fix/replaced-import", Fixture, "import", test_replaced);
	AXIS_TEST_ADD_DB_CASE("/music/fix/another-track-title", Fixture, NULL, test_another_track);
	AXIS_TEST_ADD_DB_CASE("/music/fix/another-track-id", Fixture, "id", test_another_track);

	AXIS_TEST_ADD_DB_CASE("/music/fix/changes", Fixture, NULL, test_changes);
	AXIS_TEST_ADD_DB_CASE("/music/fix/dates", Fixture, NULL, test_dates);
	AXIS_TEST_ADD_DB_CASE("/music/fix/date-forms", Fixture, NULL, test_date_forms);
	AXIS_TEST_ADD_DB_CASE("/music/fix/first-year", Fixture, NULL, test_first_year);
	AXIS_TEST_ADD_DB_CASE("/music/fix/first-year-wrong", Fixture, NULL, test_first_year_wrong);
	AXIS_TEST_ADD_DB_CASE("/music/fix/first-year-fuller", Fixture, NULL, test_first_year_fuller);
	AXIS_TEST_ADD_DB_CASE("/music/fix/first-year-unknown", Fixture, NULL, test_first_year_unknown);
	AXIS_TEST_ADD_DB_CASE("/music/fix/too-long", Fixture, NULL, test_too_long);
	AXIS_TEST_ADD_DB_CASE("/music/fix/two-values", Fixture, NULL, test_two_values);
	AXIS_TEST_ADD_DB_CASE("/music/fix/several-artists", Fixture, NULL, test_several_artists);
	AXIS_TEST_ADD_DB_CASE("/music/fix/kept-everywhere", Fixture, NULL, test_kept_everywhere);
	AXIS_TEST_ADD_DB_CASE("/music/fix/round-trip", Fixture, "certain", test_round_trip);
	AXIS_TEST_ADD_DB_CASE("/music/fix/round-trip-not-sure", Fixture, NULL, test_round_trip);
	AXIS_TEST_ADD_DB_CASE("/music/fix/superseded-plans", Fixture, NULL, test_superseded);
	AXIS_TEST_ADD_DB_CASE("/music/fix/newer-plan-stays", Fixture, NULL, test_newer_stays);
	AXIS_TEST_ADD_DB_CASE("/music/fix/newer-plan-failed", Fixture, NULL, test_newer_failed);
	AXIS_TEST_ADD_DB_CASE("/music/fix/changed-meanwhile", Fixture, NULL, test_changed_meanwhile);

	AXIS_TEST_ADD_DB_CASE("/music/fix/plan-scopes", Fixture, NULL, test_plan_scopes);
	AXIS_TEST_ADD_DB_CASE("/music/fix/plan-takes-over", Fixture, NULL, test_plan_takes_over);
	AXIS_TEST_ADD_DB_CASE("/music/fix/walk", Fixture, NULL, test_walk);
	AXIS_TEST_ADD_DB_CASE("/music/fix/walk-to-scan", Fixture, NULL, test_walk_to_scan);
	AXIS_TEST_ADD_DB_CASE("/music/fix/walk-stopped", Fixture, NULL, test_walk_stopped);
	AXIS_TEST_ADD_DB_CASE("/music/fix/walk-disk-error", Fixture, NULL, test_walk_disk_error);
	AXIS_TEST_ADD_DB_CASE("/music/fix/walk-disk-away", Fixture, NULL, test_walk_disk_away);
	AXIS_TEST_ADD_DB_CASE("/music/fix/walk-database-away", Fixture, NULL, test_walk_database_away);
	BUSY("import", "INSERT INTO import (module, title_label, source_path, state) VALUES ('movies', 'Some Film',"
		" 'downloads/new', 'running')", "DELETE FROM import", "an import");
	AXIS_TEST_ADD_DB_CASE("/music/fix/walk-waiting-removed", Fixture, &waiting_gone[0], test_walk_waiting_gone);
	AXIS_TEST_ADD_DB_CASE("/music/fix/walk-waiting-all-removed", Fixture, &waiting_gone[1], test_walk_waiting_gone);
	AXIS_TEST_ADD_DB_CASE("/music/fix/walk-waiting-skipped", Fixture, &waiting_gone[2], test_walk_waiting_gone);
	AXIS_TEST_ADD_DB_CASE("/music/fix/walk-waiting-emptied", Fixture, &waiting_gone[3], test_walk_waiting_gone);
	AXIS_TEST_ADD_DB_CASE("/music/fix/walk-waiting-taken", Fixture, &waiting_gone[4], test_walk_waiting_gone);
	AXIS_TEST_ADD_DB_CASE("/music/fix/walk-database-refused", Fixture, NULL, test_walk_database_refused);
	AXIS_TEST_ADD_DB_CASE("/music/fix/walk-crash", Fixture, NULL, test_walk_crash);
	AXIS_TEST_ADD_DB_CASE("/music/fix/walk-lock-order", Fixture, NULL, test_lock_order);
	AXIS_TEST_ADD_DB_CASE("/music/fix/cancel-last-words", Fixture, NULL, test_cancel_late);
	AXIS_TEST_ADD_DB_CASE("/music/fix/cancel-next-queued", Fixture, "queued", test_cancel_late);
	AXIS_TEST_ADD_DB_CASE("/music/fix/plan-look", Fixture, NULL, test_plan_look);
	AXIS_TEST_ADD_DB_CASE("/music/fix/plan-ask", Fixture, NULL, test_plan_ask);
	AXIS_TEST_ADD_DB_CASE("/music/fix/plan-keeps-albums", Fixture, NULL, test_plan_keeps);
	AXIS_TEST_ADD_DB_CASE("/music/fix/plan-read-only", Fixture, NULL, test_plan_read_only);
	AXIS_TEST_ADD_DB_CASE("/music/fix/plan-go-on-waits", Fixture, NULL, test_presses_wait);
	AXIS_TEST_ADD_DB_CASE("/music/fix/plan-stop-waits", Fixture, "stop", test_presses_wait);
	AXIS_TEST_ADD_DB_CASE("/music/fix/plan-stop-at-next", Fixture, NULL, test_stop_at_next);
	AXIS_TEST_ADD_DB_CASE("/music/fix/plan-ask-at-once", Fixture, NULL, test_plan_ask_at_once);
	AXIS_TEST_ADD_DB_CASE("/music/fix/plan-stop-go-on", Fixture, NULL, test_stop_go_on);
	AXIS_TEST_ADD_DB_CASE("/music/fix/plan-stop-one", Fixture, NULL, test_stop_one);
	AXIS_TEST_ADD_DB_CASE("/music/fix/compare-read-only", Fixture, NULL, test_compare_read_only);
	AXIS_TEST_ADD_DB_CASE("/music/fix/keep-field", Fixture, NULL, test_keep_field);
	AXIS_TEST_ADD_DB_CASE("/music/fix/keep-release", Fixture, NULL, test_keep_release);
	AXIS_TEST_ADD_DB_CASE("/music/fix/skip-album", Fixture, NULL, test_skip_album);
	AXIS_TEST_ADD_DB_CASE("/music/fix/outlier-let", Fixture, NULL, test_outlier_let);
	AXIS_TEST_ADD_DB_CASE("/music/fix/outlier-let-other-reason", Fixture, NULL, test_outlier_let_other_reason);
	AXIS_TEST_ADD_DB_CASE("/music/fix/outlier-let-again", Fixture, NULL, test_outlier_let_again);
	AXIS_TEST_ADD_DB_CASE("/music/fix/outlier-let-length-unknown", Fixture, NULL, test_outlier_let_unknown);
	AXIS_TEST_ADD_DB_CASE("/music/fix/outlier-let-meanwhile", Fixture, NULL, test_outlier_let_meanwhile);
	g_test_add_func("/music/fix/words", test_words);
	AXIS_TEST_ADD_DB_CASE("/music/fix/person-waits-later", Fixture, NULL, test_person_waits_later);
	AXIS_TEST_ADD_DB_CASE("/music/fix/rest-after-failure", Fixture, NULL, test_rest_after_failure);
	AXIS_TEST_ADD_DB_CASE("/music/fix/rest-longest", Fixture, NULL, test_rest_longest);
	AXIS_TEST_ADD_DB_CASE("/music/fix/rest-stopped", Fixture, NULL, test_rest_stopped);
	AXIS_TEST_ADD_DB_CASE("/music/fix/idle-class", Fixture, NULL, test_idle_class);
	CONVERTING("conversion", "encoding");
	CONVERTING("conversion-checked", "verifying");
	CONVERTING("conversion-placed", "placing");
	BUSY("scan", OTHER_JOB("library.scan"), "DELETE FROM job WHERE kind = 'library.scan'", "a scan of a library folder");
	BUSY("recognition", OTHER_JOB("music.identify"), "DELETE FROM job WHERE kind = 'music.identify'",
		"the recognition of music on disk");
	AXIS_TEST_ADD_DB_CASE("/music/fix/person-first", Fixture, NULL, test_person_first);
	AXIS_TEST_ADD_DB_CASE("/music/fix/pace", Fixture, NULL, test_pace);
	AXIS_TEST_ADD_DB_CASE("/music/fix/rests", Fixture, NULL, test_rests);
	AXIS_TEST_ADD_DB_CASE("/music/fix/compare-during-run", Fixture, NULL, test_compare_during_run);
	AXIS_TEST_ADD_DB_CASE("/music/fix/remove-during-run", Fixture, NULL, test_remove_during_run);
	AXIS_TEST_ADD_DB_CASE("/music/fix/track-by", Fixture, NULL, test_track_by);
	AXIS_TEST_ADD_DB_CASE("/music/fix/track-by-placed", Fixture, NULL, test_track_by_placed);
	AXIS_TEST_ADD_DB_CASE("/music/fix/run-confirm", Fixture, NULL, test_run_confirm);
	g_test_add_func("/music/fix/run-limits", test_run_limits);
	AXIS_TEST_ADD_DB_CASE("/music/fix/nothing-starts", Fixture, NULL, test_nothing_starts);
	AXIS_TEST_ADD_DB_CASE("/music/fix/queue-stop", Fixture, NULL, test_queue);
	AXIS_TEST_ADD_DB_CASE("/music/fix/queue-cancel", Fixture, "cancel", test_queue);
	AXIS_TEST_ADD_DB_CASE("/music/fix/compare-access-time", Fixture, NULL, test_access_time);
	AXIS_TEST_ADD_DB_CASE("/music/fix/compare-other-owner", Fixture, NULL, test_other_owner);
	return g_test_run();
}
