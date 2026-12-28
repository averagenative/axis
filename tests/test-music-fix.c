/*
 * test-music-fix.c - Fix tags: the comparison of an album's tags with what
 * Axis would write, on files made here, with a real database
 * SPDX-License-Identifier: AGPL-3.0-or-later
 *
 * (add-music-module, stage 6, task 8.4, its first part.)  The album is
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
#include <unistd.h>

#include "axis-test-books.h"
#include "axis-test-case.h"
#include "axis-test-library.h"
#include "core/axis-data-dir.h"
#include "core/axis-module-state.h"
#include "download/axis-download.h"
#include "indexer/axis-indexer.h"
#include "meta/axis-meta.h"
#include "modules/music/axis-music.h"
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
} Fixture;

static AxisModuleInfo meta_stand_in;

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
	g_assert_true(axis_settings_add_modules(fx->settings, fx->registry, &error));
	g_assert_true(axis_settings_load(fx->settings, fx->t->pool, &error));
	g_assert_true(axis_settings_set(fx->t->settings, AXIS_STORAGE_SETTING_READ_ONLY, "false", &error));
	g_assert_no_error(error);
	/* (The scratch directory may be on any filesystem.) */
	fx->hooks.fs_type = 0xef53;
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
	ok = axis_music_fix_plan_album(fx->music, album, "alice", &fx->compared, &error);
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
	const gchar *change;	/* SQL, or %NULL */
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
	if (scope->change != NULL)
		sql(fx, scope->change);
	else
		g_assert_true(axis_settings_set(fx->t->settings, AXIS_STORAGE_SETTING_READ_ONLY, "true", NULL));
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
	g_assert_true(axis_music_fix_plan_album(fx->music, axis_test_library_n(fx->t, "SELECT id FROM music_album"), "alice",
		&fx->compared, &error));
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
	g_assert_true(axis_music_fix_plan_album(fx->music, axis_test_library_n(fx->t, "SELECT id FROM music_album"), "alice",
		&fx->compared, &error));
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
	assert_change(fx, 3, "TDRC", "kept more_precise: 2019-03-01T12:30:00 -> 2019-03-01");
	sql(fx, "UPDATE music_album SET chosen_release_id = NULL; UPDATE meta_title SET release_date = NULL,"
		" date_precision = NULL");
	compare(fx);
	assert_album(fx, "planned");
	assert_change(fx, 1, "ORIGINALDATE", "same: 2019-03-01 -> 2019-03-01");
	assert_change(fx, 3, "TDOR", "same: 2019-03-01 -> 2019-03-01");
	/* Other days. */
	sql(fx, "UPDATE music_album SET chosen_release_id = (SELECT id FROM meta_music_release WHERE mbid = '" FIRST "');"
		"UPDATE meta_music_release SET release_date = '2019-03-02';"
		"UPDATE meta_title SET release_date = '2018-11-02', date_precision = 'day'");
	compare(fx);
	assert_change(fx, 1, "DATE", "changed: 2019-03-01 -> 2019-03-02");
	assert_change(fx, 1, "ORIGINALDATE", "changed: 2019-03-01 -> 2018-11-02");
	assert_change(fx, 1, "ORIGINALYEAR", "changed: 2019 -> 2018");
	assert_change(fx, 2, "TYER", "same: 2019 -> 2019");
	assert_change(fx, 2, "TDAT", "changed: 0103 -> 0203");
	assert_change(fx, 3, "TDRC", "changed: 2019-03-01T12:30:00 -> 2019-03-02");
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
	/* A part of Axis's date gives way to the whole; ID3v2.3's original date
	 * is a year whatever Axis has. */
	sql(fx, "UPDATE meta_music_release SET release_date = '2019-03-01', date_precision = 'day';"
		"UPDATE meta_title SET release_date = '2019-03-01', date_precision = 'day'");
	compare(fx);
	assert_change(fx, 1, "ORIGINALDATE", "changed: 1 March 2019 -> 2019-03-01");
	assert_change(fx, 2, "TORY", "kept more_precise: 2019-03-01 -> 2019");
	assert_change(fx, 3, "TDRC", "removed written_once: 2019-03 -> -");
	assert_change(fx, 3, "TDAT", "added: - -> 0103");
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
	g_assert_false(axis_music_fix_plan_album(fx->music, G_GINT64_CONSTANT(987654321), "alice", &fx->compared, &error));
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
	g_assert_true(axis_music_fix_plan_album(fx->music, axis_test_library_n(fx->t, "SELECT id FROM music_album"), "bea",
		&meanwhile->newer, &error));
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
	g_assert_true(axis_music_fix_plan_album(fx->music, axis_test_library_n(fx->t, "SELECT id FROM music_album"), "alice",
		&fx->compared, &error));
	g_assert_false(axis_music_fix_compare(fx->music, fx->compared, NULL, &error));
	g_assert_error(error, AXIS_MUSIC_ERROR, AXIS_MUSIC_ERROR_FAILED);
	g_assert_cmpuint(meanwhile.times, ==, 97);
	assert_album(fx, "to_compare");
	/* The plan before it stays. */
	assert_q(fx, "3", "SELECT count(*) FROM music_tag_file");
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
#define UNIT(set) "UPDATE music_disk_unit SET " set
#define OF_FIRST "(SELECT id FROM meta_music_release WHERE mbid = '" FIRST "')"
#define OF_SECOND "(SELECT id FROM meta_music_release WHERE mbid = '" SECOND "')"
#define SONG(n) " WHERE file_id = (SELECT id FROM library_file WHERE rel_path LIKE '%/0" n ".%')"

int
main(int argc, char *argv[])
{
	g_test_init(&argc, &argv, NULL);
	ALBUM("scope-skipped", "UPDATE music_album SET tags_skipped = true", "skipped");
	ALBUM("scope-no-songs", "DELETE FROM music_file", "left no_songs");
	ALBUM("import-running-left", "INSERT INTO import (module, owner_id, title_label, source_path, state)"
		" SELECT 'music', id, 'Copperfen Nights', 'downloads/new', 'running' FROM music_album", "left import_running");
	ALBUM("scope-storage-read-only", NULL, "left storage_read_only");
	ALBUM("scope-asked", UNIT("state = 'asked'"), "left folder_not_sure");
	AXIS_TEST_ADD_DB_CASE("/music/fix/scope-states", Fixture, NULL, test_scope_states);
	ALBUM("scope-songs", UNIT("kind = 'songs'"), "left folder_not_sure");
	ALBUM("scope-folder-gone", UNIT("gone_at = now()"), "left folder_not_sure");
	ALBUM("scope-several-releases", "UPDATE music_file f SET track_id = t.id FROM meta_music_track t WHERE t.position = 2"
		" AND t.release_id = " OF_SECOND " AND t.recording_id = f.recording_id", "left several_releases");
	ALBUM("scope-no-track", "UPDATE music_file SET track_id = NULL", "left no_track");
	ALBUM("chosen-release-not-matched", "UPDATE music_album SET chosen_release_id = " OF_SECOND,
		"left chosen_not_matched");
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
	AXIS_TEST_ADD_DB_CASE("/music/fix/too-long", Fixture, NULL, test_too_long);
	AXIS_TEST_ADD_DB_CASE("/music/fix/two-values", Fixture, NULL, test_two_values);
	AXIS_TEST_ADD_DB_CASE("/music/fix/several-artists", Fixture, NULL, test_several_artists);
	AXIS_TEST_ADD_DB_CASE("/music/fix/kept-everywhere", Fixture, NULL, test_kept_everywhere);
	AXIS_TEST_ADD_DB_CASE("/music/fix/round-trip", Fixture, "certain", test_round_trip);
	AXIS_TEST_ADD_DB_CASE("/music/fix/round-trip-not-sure", Fixture, NULL, test_round_trip);
	AXIS_TEST_ADD_DB_CASE("/music/fix/superseded-plans", Fixture, NULL, test_superseded);
	AXIS_TEST_ADD_DB_CASE("/music/fix/newer-plan-stays", Fixture, NULL, test_newer_stays);
	AXIS_TEST_ADD_DB_CASE("/music/fix/changed-meanwhile", Fixture, NULL, test_changed_meanwhile);
	return g_test_run();
}
