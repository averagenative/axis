/*
 * axis-test-fix-tags.h - what the tests of Fix tags share: the album, what its
 * songs' names hold, and what other programs and disks do to them
 * SPDX-License-Identifier: AGPL-3.0-or-later
 *
 * (Included once by each of these programs, whose functions these are:
 * test-music-fix-write.c, test-music-fix-release.c, test-music-fix-undo.c,
 * test-music-fix-go-on.c.)  The album is "Copperfen
 * Nights" by Bo Sample, three songs of one release; its rows are written by
 * SQL, as an import and recognition would leave them.  Each title, name and id
 * is made up.
 *
 * What the three names of a song hold is told as in the design's tables: S the
 * song's name, T the temporary one, R the one in the recycle folder; O the
 * original, W Axis's file, X another, - none.  A "+" says that its bytes are
 * not those that the person's file had, or that Axis wrote.
 */

#ifndef AXIS_TEST_FIX_TAGS_H
#define AXIS_TEST_FIX_TAGS_H

#ifndef _GNU_SOURCE
#define _GNU_SOURCE
#endif

#include <errno.h>
#include <fcntl.h>
#include <glib.h>
#include <glib/gstdio.h>
#include <htmx-glib.h>
#include <libsoup/soup.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <sys/xattr.h>
#include <unistd.h>

#include "axis-test-books.h"
#include "axis-test-case.h"
#include "axis-test-jobs.h"
#include "axis-test-library.h"
#include "axis-test-web.h"
#include "check/axis-database-check.h"
#include "compat/axis-compat.h"
#include "core/axis-data-dir.h"
#include "download/axis-download.h"
#include "import/axis-import.h"
#include "indexer/axis-indexer.h"
#include "jobs/axis-job-queue.h"
#include "jobs/axis-job-registry.h"
#include "library/axis-library-name.h"
#include "meta/axis-meta.h"
#include "modules/music/axis-music.h"
#include "modules/music/axis-music-fix-write.h"
#include "modules/music/axis-music-tag.h"
#include "probe/axis-probe.h"
#include "storage/axis-library-renames.h"
#include "storage/axis-storage.h"
#include "storage/axis-volume-write.h"
#include "web/axis-web.h"
#include "web/axis-web-auth.h"

#define ARTIST_FOLDER "Bo Sample"
#define FOLDER ARTIST_FOLDER "/Copperfen Nights (2019)"
#define SONGS 3
#define FIRST   "11111111-0000-4000-8000-000000000001"
#define GROUP   "22222222-0000-4000-8000-000000000001"
#define BY_A_WRITER "by another program"
/* The most cases of tables that a program has. */
#define CASES_MAX 160
#define ALL_GROUPS ((1u << AXIS_MUSIC_FIX_N_GROUPS) - 1)

/* (Not each program uses each.) */
#pragma GCC diagnostic ignored "-Wunused-function"

typedef struct _Fixture Fixture;

/* What happens at a point of the run. */
typedef struct
{
	const gchar *point;
	const gchar *acts;	/* act(), one letter each */
	void       (*call)(Fixture *fx);
	guint        skip;	/* so often it passes first */
	gboolean     ends;	/* Axis ends there */
} Event;

struct _Fixture
{
	AxisTestLibrary    *t;
	gchar              *disk;
	gchar              *folder;	/* the album's, on the disk */
	gchar              *recycled;	/* its folder in the recycle folder */
	gint64              root_id;
	AxisDataDir        *data;
	AxisSettings       *settings;
	AxisMeta           *meta;
	AxisProbe          *probe;
	AxisMusic          *music;
	AxisModuleRegistry *registry;
	AxisIndexers       *indexers;
	AxisDownloads      *downloads;
	AxisMusicFixHooks   hooks;
	Event               events[4];
	GString            *points;	/* the points passed */
	const gchar        *unreadable;	/* the file that cannot be read whole */
	gint                unreadable_after;	/* so many reads go well first */
	gint64              plan;
	gint64              row;	/* the album in it */
	ino_t               inode[SONGS + 1];
	GBytes             *bytes[SONGS + 1];
	struct stat         st[SONGS + 1];
	gint                held;	/* a program's descriptor, or -1 */
	GPid                writers[2];	/* programs that wait to write */
	gboolean            flac;	/* song 3 is a FLAC file */
	guint               target;	/* the song that act() acts on */
	AxisMusicTagTamper  tamper;	/* of the next song's write */
	guint               copies;	/* pieces of audio copied */
	gboolean            outlast;	/* the system's limit for a lease */
	gint                flushes;	/* of the whole disk, at an album's end */
	gint                flush_error;	/* what the next one fails with */
	GThread            *thread;
	gint                locked;	/* (atomic) */
};

static AxisModuleInfo meta_stand_in;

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

/* ── The names of a song ────────────────────────────────────────── */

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

/* The rows of the song @n in the plan. */
#define ROW "rel_path LIKE '%%/0%u.%%'"

static gint64
file_n(
	Fixture     *fx,
	guint        n,
	const gchar *column
){
	return axis_test_library_n(fx->t, "SELECT coalesce(%s, 0) FROM music_tag_file WHERE tag_album_id = %" G_GINT64_FORMAT
		" AND " ROW, column, fx->row, n);
}

static const gchar *
ending(
	Fixture *fx,
	guint    n
){
	return fx->flac && n == 3 ? "flac" : "mp3";
}

static gchar *
song_path(
	Fixture *fx,
	guint    n
){
	return g_strdup_printf("%s/0%u.%s", fx->folder, n, ending(fx, n));
}

static gchar *
temp_path(
	Fixture *fx,
	guint    n
){
	return g_strdup_printf("%s/.axis-partial-%" G_GINT64_FORMAT, fx->folder, AXIS_MUSIC_FIX_TEMP_BASE + file_n(fx, n, "id"));
}

static gchar *
recycle_path(
	Fixture *fx,
	guint    n
){
	return g_strdup_printf("%s/0%u.%s", fx->recycled, n, ending(fx, n));
}

static GBytes *
bytes_of(const gchar *path)
{
	gchar *data = NULL;
	gsize length = 0;

	if (!g_file_get_contents(path, &data, &length, NULL))
		return NULL;
	return g_bytes_new_take(data, length);
}

/* What @path holds of the song @n. */
static void
hold(
	Fixture     *fx,
	guint        n,
	const gchar *path,
	GString     *out
){
	g_autoptr(GBytes) bytes = NULL;
	struct stat st;

	if (g_lstat(path, &st) != 0) {
		g_assert_cmpint(errno, ==, ENOENT);
		g_string_append_c(out, '-');
		return;
	}
	bytes = bytes_of(path);
	g_assert_nonnull(bytes);
	if (st.st_ino == fx->inode[n]) {
		g_string_append_c(out, 'O');
		if (!g_bytes_equal(bytes, fx->bytes[n]))
			g_string_append_c(out, '+');
	} else if ((gint64)st.st_ino == file_n(fx, n, "temp_inode")) {
		g_autofree gchar *sum = g_compute_checksum_for_bytes(G_CHECKSUM_SHA256, bytes);
		g_autofree gchar *known = axis_test_library_q(fx->t, "SELECT coalesce(written_sum, '-') FROM music_tag_file"
			" WHERE tag_album_id = %" G_GINT64_FORMAT " AND " ROW, fx->row, n);

		g_string_append_c(out, 'W');
		if (strcmp(sum, known) != 0)
			g_string_append_c(out, '+');
	} else {
		g_string_append_c(out, 'X');
	}
}

/* The song @n's three names: "S T R". */
static gchar *
names_of(
	Fixture *fx,
	guint    n
){
	g_autofree gchar *song = song_path(fx, n);
	g_autofree gchar *temp = temp_path(fx, n);
	g_autofree gchar *recycled = recycle_path(fx, n);
	GString *out = g_string_new(NULL);

	hold(fx, n, song, out);
	g_string_append_c(out, ' ');
	hold(fx, n, temp, out);
	g_string_append_c(out, ' ');
	hold(fx, n, recycled, out);
	return g_string_free(out, FALSE);
}

static void
assert_names(
	Fixture     *fx,
	guint        n,
	const gchar *expected
){
	g_autofree gchar *got = names_of(fx, n);

	if (strcmp(got, expected) != 0)
		g_test_message("the names of song %u; the points passed: %s", n, fx->points->str);
	g_assert_cmpstr(got, ==, expected);
}

/* The album's state and reason, and each song's step and outcome. */
static void
assert_album(
	Fixture     *fx,
	const gchar *expected
){
	g_autofree gchar *got = axis_test_library_q(fx->t, "SELECT concat_ws(' ', state, reason) FROM music_tag_album WHERE id = %"
		G_GINT64_FORMAT, fx->row);

	if (g_strcmp0(got, expected) != 0) {
		g_autofree gchar *said = axis_test_library_q(fx->t, "SELECT string_agg(concat_ws(' ', rel_path, step, direction,"
			" outcome, said), ' | ' ORDER BY rel_path) FROM music_tag_file WHERE tag_album_id = %" G_GINT64_FORMAT, fx->row);

		g_test_message("the files: %s; the points passed: %s", said, fx->points->str);
	}
	g_assert_cmpstr(got, ==, expected);
}

static void
assert_outcome(
	Fixture     *fx,
	guint        n,
	const gchar *expected
){
	g_autofree gchar *got = axis_test_library_q(fx->t, "SELECT concat_ws(' ', coalesce(step, '-'), outcome) FROM music_tag_file"
		" WHERE tag_album_id = %" G_GINT64_FORMAT " AND " ROW, fx->row, n);

	g_assert_cmpstr(got, ==, expected);
}

/* The run did not come to @point of song 1. */
static void
assert_not_passed(
	Fixture     *fx,
	const gchar *point
){
	g_auto(GStrv) passed = g_strsplit(fx->points->str, " ", -1);

	if (point != NULL && g_strv_contains((const gchar *const *)passed, point))
		g_error("the run passed %s: %s", point, fx->points->str);
}

/* ── What other programs and disks do ───────────────────────────── */

/* The one of the song @n's names that holds the original, or (@written) Axis's
 * file. */
static gchar *
path_of(
	Fixture  *fx,
	guint     n,
	gboolean  written
){
	g_autofree gchar *names = names_of(fx, n);
	g_auto(GStrv) held = g_strsplit(names, " ", 3);
	gchar *(*const paths[3])(Fixture *, guint) = { song_path, temp_path, recycle_path };
	guint i;

	for (i = 0; i < 3; i++) {
		if (held[i][0] == (written ? 'W' : 'O'))
			return paths[i](fx, n);
	}
	g_error("no name of the song holds the file: %s", names);
	return NULL;
}

static void
append_to(const gchar *path)
{
	const gint fd = open(path, O_WRONLY | O_APPEND | O_CLOEXEC);

	g_assert_cmpint(fd, >=, 0);
	g_assert_cmpint(write(fd, BY_A_WRITER, strlen(BY_A_WRITER)), ==, (gssize)strlen(BY_A_WRITER));
	close(fd);
}

static void
put_other(const gchar *path)
{
	g_assert_true(g_file_set_contents(path, "another file", -1, NULL));
}

/* One act on the song fx->target, by its letter. */
static void
act(
	Fixture *fx,
	gchar    what
){
	g_autofree gchar *song = song_path(fx, fx->target);
	g_autofree gchar *temp = temp_path(fx, fx->target);
	g_autofree gchar *recycled = recycle_path(fx, fx->target);
	g_autofree gchar *path = NULL;
	g_autofree gchar *statement = NULL;
	struct stat st;
	gint fd;

	switch (what) {
	case 'x':	/* the exchange undone, or done */
		g_assert_cmpint(renameat2(AT_FDCWD, song, AT_FDCWD, temp, RENAME_EXCHANGE), ==, 0);
		break;
	case 't':
		g_assert_cmpint(g_unlink(temp), ==, 0);
		break;
	case 'r':
		g_assert_cmpint(g_unlink(recycled), ==, 0);
		break;
	case 's':
		g_assert_cmpint(g_unlink(song), ==, 0);
		break;
	case 'T':	/* the removal of T, lost */
		g_assert_cmpint(link(recycled, temp), ==, 0);
		break;
	case 'O':	/* a program writes into the original */
		path = path_of(fx, fx->target, FALSE);
		append_to(path);
		break;
	case 'o':	/* the same, over bytes that are there */
		path = path_of(fx, fx->target, FALSE);
		fd = open(path, O_WRONLY | O_CLOEXEC);
		g_assert_cmpint(fd, >=, 0);
		g_assert_cmpint(pwrite(fd, "Another", 7, 21), ==, 7);
		close(fd);
		break;
	case 'W':	/* and into Axis's file */
		path = path_of(fx, fx->target, TRUE);
		append_to(path);
		break;
	case 'e':	/* the same, by a program that keeps the file's date */
		path = path_of(fx, fx->target, TRUE);
		g_assert_cmpint(g_stat(path, &st), ==, 0);
		append_to(path);
		g_assert_cmpint(utimensat(AT_FDCWD, path, (const struct timespec[2]){ st.st_atim, st.st_mtim }, 0), ==, 0);
		break;
	case 'c':	/* another chmod of the original */
		path = path_of(fx, fx->target, FALSE);
		g_assert_cmpint(g_chmod(path, 0600), ==, 0);
		break;
	case 'a':	/* an attribute of it */
		path = path_of(fx, fx->target, FALSE);
		g_assert_cmpint(setxattr(path, "user.baloo.rating", "8", 1, 0), ==, 0);
		break;
	case 'h': {	/* a further name of it */
		g_autofree gchar *further = g_build_filename(fx->folder, "further.mp3", NULL);

		path = path_of(fx, fx->target, FALSE);
		g_assert_cmpint(link(path, further), ==, 0);
		break;
	}
	case 'd':	/* the disk lost the new file's data, not its times */
		path = path_of(fx, fx->target, TRUE);
		fd = open(path, O_WRONLY | O_CLOEXEC);
		g_assert_cmpint(fd, >=, 0);
		g_assert_cmpint(fstat(fd, &st), ==, 0);
		g_assert_cmpint(pwrite(fd, "\0\0\0\0\0\0\0\0", 8, 300), ==, 8);
		g_assert_cmpint(futimens(fd, (const struct timespec[2]){ st.st_atim, st.st_mtim }), ==, 0);
		g_assert_cmpint(fstat(fd, &st), ==, 0);
		close(fd);
		statement = g_strdup_printf("UPDATE music_tag_file SET placed_ctime_ns = %" G_GINT64_FORMAT " WHERE tag_album_id = %"
			G_GINT64_FORMAT " AND " ROW, (gint64)st.st_ctim.tv_sec * 1000000000 + st.st_ctim.tv_nsec, fx->row, fx->target);
		sql(fx, statement);
		break;
	case 'D': {	/* the same, its record as it is: the times are the exchange's */
		g_autofree gchar *original = path_of(fx, fx->target, FALSE);

		path = path_of(fx, fx->target, TRUE);
		fd = open(path, O_WRONLY | O_CLOEXEC);
		g_assert_cmpint(fd, >=, 0);
		g_assert_cmpint(fstat(fd, &st), ==, 0);
		g_assert_cmpint(pwrite(fd, "\0\0\0\0\0\0\0\0", 8, 300), ==, 8);
		g_assert_cmpint(futimens(fd, (const struct timespec[2]){ st.st_atim, st.st_mtim }), ==, 0);
		close(fd);
		/* (A change time cannot be set back; the other file's is set on.) */
		g_assert_cmpint(g_stat(original, &st), ==, 0);
		g_assert_cmpint(g_chmod(original, st.st_mode & 07777), ==, 0);
		break;
	}
	case 'l':	/* the clock was an hour later when Axis wrote the song */
		statement = g_strdup_printf("UPDATE music_tag_file SET placed_ctime_ns = placed_ctime_ns + 3600000000000 WHERE"
			" tag_album_id = %" G_GINT64_FORMAT " AND " ROW, fx->row, fx->target);
		sql(fx, statement);
		break;
	case 'X': {	/* a program saves the song by a rename over it */
		g_autofree gchar *other = g_build_filename(fx->folder, "saved.new", NULL);

		put_other(other);
		g_assert_cmpint(g_rename(other, song), ==, 0);
		break;
	}
	case 'f':	/* another's file at the temporary name */
		put_other(temp);
		break;
	case 'b':
		statement = g_strdup_printf("UPDATE music_tag_file SET direction = 'back', outcome = 'changed_during' WHERE"
			" tag_album_id = %" G_GINT64_FORMAT " AND " ROW, fx->row, fx->target);
		sql(fx, statement);
		break;
	case 'w':	/* the record is of before the proof */
		statement = g_strdup_printf("UPDATE music_tag_file SET step = 'writing', written_sum = NULL, written_size = NULL,"
			" source_sum = NULL, source_size = NULL WHERE tag_album_id = %" G_GINT64_FORMAT " AND " ROW, fx->row, fx->target);
		sql(fx, statement);
		break;
	case 'i':	/* or of before the new file's inode was known */
		statement = g_strdup_printf("UPDATE music_tag_file SET temp_inode = NULL WHERE tag_album_id = %" G_GINT64_FORMAT
			" AND " ROW, fx->row, fx->target);
		sql(fx, statement);
		break;
	case 'p':	/* a tagger writes into the song, before the run */
		fd = open(song, O_WRONLY | O_CLOEXEC);
		g_assert_cmpint(fd, >=, 0);
		g_assert_cmpint(pwrite(fd, "Another", 7, 21), ==, 7);
		close(fd);
		break;
	case 'R': {	/* a tagger saves the song anew: other tags at its start and
			 * its end, and the same audio */
		g_autofree gchar *other = g_build_filename(fx->folder, "saved.new", NULL);
		g_autoptr(GBytes) bytes = bytes_of(song);
		g_autoptr(GByteArray) b = g_byte_array_new();
		guint8 end[128] = "TAGPaper Harbour, by another";

		g_byte_array_append(b, g_bytes_get_data(bytes, NULL), (guint)g_bytes_get_size(bytes));
		/* (A title's letters; in a FLAC file the comments' vendor, past the
		 * block that says how to play it.) */
		memcpy(b->data + (fx->flac && fx->target == 3 ? 50 : 21), "Another", 7);
		g_byte_array_append(b, end, sizeof(end));
		g_assert_true(g_file_set_contents(other, (const gchar *)b->data, (gssize)b->len, NULL));
		g_assert_cmpint(g_rename(other, song), ==, 0);
		break;
	}
	case 'C':	/* a chmod of Axis's file */
		g_assert_cmpint(g_chmod(temp, 0666), ==, 0);
		break;
	case 'B':
		fx->hooks.boot = "another-boot";
		break;
	default:
		g_error("no act %c", what);
	}
}

/* The program that opens the song to write, and waits for the lease: it
 * writes once it is let in.  Returns when it waits. */
static void
start_writer(
	Fixture     *fx,
	const gchar *path
){
	GPid *writer = fx->writers[0] == 0 ? &fx->writers[0] : &fx->writers[1];
	const gchar *argv[] = { "/bin/sh", "-c", "printf '%s' '" BY_A_WRITER "' >> \"$1\"", "writer", path, NULL };
	g_autoptr(GError) error = NULL;
	guint i;

	g_assert_true(g_spawn_async(NULL, (gchar **)argv, NULL, G_SPAWN_DO_NOT_REAP_CHILD, NULL, NULL, writer, &error));
	g_assert_no_error(error);
	/* (Asleep in open(), as the lease holds it off.) */
	for (i = 0; i < 1000; i++) {
		g_autofree gchar *proc = g_strdup_printf("/proc/%d/wchan", (gint)*writer);
		g_autofree gchar *where = NULL;

		if (g_file_get_contents(proc, &where, NULL, NULL) && strstr(where, "lease") != NULL)
			return;
		g_usleep(10000);
	}
	g_error("the writer does not wait for the lease");
}

/* They were let in, wrote and ended. */
static void
end_writers(Fixture *fx)
{
	guint i;

	for (i = 0; i < G_N_ELEMENTS(fx->writers); i++) {
		gint status = -1;

		if (fx->writers[i] == 0)
			continue;
		g_assert_cmpint(waitpid(fx->writers[i], &status, 0), ==, fx->writers[i]);
		g_assert_true(g_spawn_check_wait_status(status, NULL));
		fx->writers[i] = 0;
	}
}

/* ── The hooks ──────────────────────────────────────────────────── */

static gboolean
at_point(
	gpointer     data,
	const gchar *point
){
	Fixture *fx = data;
	guint i;

	g_string_append_printf(fx->points, "%s ", point);
	for (i = 0; i < G_N_ELEMENTS(fx->events); i++) {
		Event *e = &fx->events[i];
		const gchar *a;

		if (e->point == NULL || strcmp(e->point, point) != 0)
			continue;
		if (e->skip > 0) {
			e->skip--;
			continue;
		}
		e->point = NULL;
		for (a = e->acts; a != NULL && *a != '\0'; a++)
			act(fx, *a);
		if (e->call != NULL)
			e->call(fx);
		return !e->ends;
	}
	return TRUE;
}

static gint
unreadable(
	gpointer     data,
	const gchar *file
){
	Fixture *fx = data;

	if (fx->unreadable == NULL || strcmp(fx->unreadable, file) != 0 || fx->unreadable_after-- > 0)
		return 0;
	return EIO;
}

static gint
flush_disk(gpointer data)
{
	Fixture *fx = data;
	const gint err = fx->flush_error;

	fx->flushes++;
	fx->flush_error = 0;
	return err;
}

/* ── The fixture ────────────────────────────────────────────────── */

static void
fixture_setup(Fixture *fx, gconstpointer data)
{
	g_autoptr(GError) error = NULL;
	g_autofree gchar *path = NULL;
	gint64 volume;

	(void)data;
	memset(fx, 0, sizeof(*fx));
	fx->held = -1;
	fx->target = 1;
	axis_test_log_init();
	axis_test_log_reset();
	axis_test_log_allow(G_LOG_LEVEL_WARNING, "music: Fix tags left a song's files as they are*");
	fx->t = axis_test_library_new(8);
	if (fx->t == NULL)
		return;
	fx->points = g_string_new(NULL);
	fx->disk = axis_test_library_disk(fx->t, "disk1");
	volume = axis_test_library_add_volume(fx->t, fx->disk, "Disk one");
	fx->root_id = axis_test_library_add_root(fx->t, volume, fx->disk, "music", AXIS_MEDIA_MUSIC);
	fx->folder = g_build_filename(fx->disk, "music", FOLDER, NULL);
	fx->recycled = g_build_filename(fx->disk, ".axis-recycle", "music", FOLDER, NULL);
	path = g_build_filename(fx->t->dir, "data", NULL);
	fx->data = axis_data_dir_open(path, &error);
	g_assert_no_error(error);
	fx->settings = axis_settings_new();
	fx->meta = axis_meta_new(fx->t->pool, fx->settings, fx->data, &error);
	g_assert_no_error(error);
	fx->indexers = axis_indexers_new(fx->t->pool, fx->settings);
	fx->downloads = axis_downloads_new(fx->t->pool, fx->t->storage, fx->settings);
	fx->music = axis_music_new(fx->t->pool, fx->settings, fx->meta, fx->indexers, fx->downloads, fx->t->storage);
	fx->probe = axis_probe_new(fx->t->pool, fx->t->storage, NULL);
	axis_music_set_probe(fx->music, fx->probe);
	fx->registry = axis_module_registry_new();
	meta_stand_in.id = AXIS_META_MODULE_ID;
	meta_stand_in.name = "Metadata";
	g_assert_true(axis_module_registry_register(fx->registry, &meta_stand_in, NULL, &error));
	axis_test_books_register_dependencies(fx->registry);
	g_assert_true(axis_module_registry_register(fx->registry, axis_music_get_module(), fx->music, &error));
	g_assert_true(axis_settings_add_table(fx->settings, AXIS_IMPORT_MODULE_ID, axis_import_get_setting_table(),
	        &error));
	g_assert_true(axis_settings_add_table(fx->settings, AXIS_COMPAT_MODULE_ID, axis_compat_get_setting_table(),
	        &error));
	g_assert_true(axis_settings_add_modules(fx->settings, fx->registry, &error));
	g_assert_true(axis_settings_load(fx->settings, fx->t->pool, &error));
	/* (How full the scratch disk is must not decide a test.) */
	g_assert_true(axis_settings_set(fx->settings, AXIS_IMPORT_SETTING_FREE_FLOOR, "0", &error));
	g_assert_true(axis_settings_set(fx->t->settings, AXIS_STORAGE_SETTING_READ_ONLY, "false", &error));
	g_assert_no_error(error);
	/* On a disk that a person chose, the filesystem is what it is. */
	if (g_getenv("AXIS_TEST_ON_DISK") == NULL)
		fx->hooks.fs_type = 0xef53;
	fx->hooks.read_data = fx;
	fx->hooks.point = at_point;
	fx->hooks.unreadable = unreadable;
	fx->hooks.flush_disk = flush_disk;
	fx->hooks.boot = "this-boot";
	axis_music_fix_set_hooks(fx->music, &fx->hooks);
}

static void
fixture_teardown(Fixture *fx, gconstpointer data)
{
	guint i;

	(void)data;
	if (fx->t == NULL) {
		axis_test_log_reset();
		return;
	}
	if (fx->held >= 0)
		close(fx->held);
	axis_music_stop(fx->music);
	axis_downloads_stop(fx->downloads);
	axis_indexers_stop(fx->indexers);
	axis_meta_stop(fx->meta);
	while (g_main_context_iteration(NULL, FALSE))
		;
	axis_module_registry_free(fx->registry);
	axis_music_unref(fx->music);
	axis_probe_unref(fx->probe);
	axis_downloads_unref(fx->downloads);
	axis_indexers_unref(fx->indexers);
	axis_meta_unref(fx->meta);
	axis_settings_unref(fx->settings);
	axis_data_dir_unref(fx->data);
	for (i = 1; i <= SONGS; i++)
		g_clear_pointer(&fx->bytes[i], g_bytes_unref);
	g_string_free(fx->points, TRUE);
	g_free(fx->recycled);
	g_free(fx->folder);
	g_free(fx->disk);
	axis_test_library_free(fx->t);
	axis_test_log_reset();
}

AXIS_TEST_DB_CASES(Fixture, fx->t != NULL)

/* ── The album ──────────────────────────────────────────────────── */

/* The three songs with an old tagger's tags and @noise bytes of audio each. */
static void
put_songs(
	Fixture *fx,
	guint    frames
){
	static const gchar *const titles[SONGS] = { "Lantern Song", "Paper Harbour", "Quiet Engine" };
	guint i;

	g_assert_cmpint(g_mkdir_with_parents(fx->folder, 0755), ==, 0);
	for (i = 0; i < SONGS; i++) {
		g_autofree gchar *path = song_path(fx, i + 1);
		g_autofree gchar *track = g_strdup_printf("%u/9", i + 1);
		g_autoptr(GByteArray) f = g_byte_array_new();
		g_autoptr(GByteArray) b = g_byte_array_new();

		text(f, 3, "TIT2", 0, titles[i]);
		text(f, 3, "TPE1", 0, "Bo Sample");
		text(f, 3, "TALB", 0, "Old Album");
		text(f, 3, "TRCK", 0, track);
		text(f, 3, "TCON", 0, "Folk");
		txxx(f, 3, "Mood", "Quiet evening");
		id3(b, 3, 0, f);
		mpeg_frames(b, frames, 5 + i);
		if (fx->flac && i == 2) {
			static const gchar *const entries[] = { "TITLE=Quiet Engine", "ARTIST=Bo Sample", "ALBUM=Old Album",
				"TRACKNUMBER=3", "GENRE=Folk", "MOOD=Quiet evening", NULL };
			g_autoptr(GPtrArray) blocks = g_ptr_array_new_with_free_func((GDestroyNotify)g_byte_array_unref);

			g_ptr_array_add(blocks, comments_of("Example encoder 1.0", entries));
			g_byte_array_unref(b);
			b = flac_of(blocks);
		}
		g_assert_true(g_file_set_contents(path, (const gchar *)b->data, (gssize)b->len, NULL));
		g_assert_cmpint(g_chmod(path, 0644), ==, 0);
	}
}

/* Another group than the one that this process makes files with, which it may
 * give a file: one it is in, or any for the system's administrator.  -1: there
 * is none here. */
static gid_t
another_group(void)
{
	gid_t groups[64];
	const gint n = geteuid() == 0 ? 0 : getgroups(G_N_ELEMENTS(groups), groups);
	gint i;

	if (geteuid() == 0)
		return 12345;
	for (i = 0; i < n; i++) {
		if (groups[i] != getegid())
			return groups[i];
	}
	return (gid_t)-1;
}

/* An access list as the system stores it: the owner may read and write, the
 * user 12345 and the group may read, others nothing. */
static const guint8 an_access_list[] = { 2, 0, 0, 0, 1, 0, 6, 0, 0xff, 0xff, 0xff, 0xff, 2, 0, 4, 0, 0x39, 0x30, 0, 0,
	4, 0, 4, 0, 0xff, 0xff, 0xff, 0xff, 0x10, 0, 4, 0, 0xff, 0xff, 0xff, 0xff, 0x20, 0, 0, 0, 0xff, 0xff, 0xff, 0xff };

/* Gives each song a mode, a group, an access list, an attribute and a time that
 * a new file does not get by itself. */
static void
give_attributes(Fixture *fx)
{
	const struct timespec old[2] = { { 1500000000, 0 }, { 1500000000, 123456789 } };
	const gid_t group = another_group();
	guint i;

	for (i = 1; i <= SONGS; i++) {
		g_autofree gchar *path = song_path(fx, i);

		if (group == (gid_t)-1)
			g_test_message("this user is in one group only: the group is not tested");
		else
			g_assert_cmpint(chown(path, (uid_t)-1, group), ==, 0);
		g_assert_cmpint(g_chmod(path, 0640), ==, 0);
		g_assert_cmpint(setxattr(path, "user.baloo.rating", "8", 1, 0), ==, 0);
		if (setxattr(path, "system.posix_acl_access", an_access_list, sizeof(an_access_list), 0) != 0) {
			g_assert_cmpint(errno, ==, ENOTSUP);
			g_test_message("this disk keeps no access lists: they are not tested");
		}
		g_assert_cmpint(utimensat(AT_FDCWD, path, old, 0), ==, 0);
	}
}

/* The song @n has what its original had when it was compared, and with @date
 * its time too. */
static void
assert_attributes(
	Fixture  *fx,
	guint     n,
	gboolean  date
){
	g_autofree gchar *path = song_path(fx, n);
	const gid_t group = another_group();
	guint8 list[128];
	gchar rating = 0;
	gssize length;
	struct stat st;

	g_assert_cmpint(g_stat(path, &st), ==, 0);
	g_assert_cmpuint(st.st_mode & 07777, ==, 0640);
	g_assert_cmpuint(st.st_uid, ==, fx->st[n].st_uid);
	g_assert_cmpuint(st.st_gid, ==, fx->st[n].st_gid);
	if (group != (gid_t)-1)
		g_assert_cmpuint(st.st_gid, ==, group);
	g_assert_cmpint(getxattr(path, "user.baloo.rating", &rating, 1), ==, 1);
	g_assert_cmpint(rating, ==, '8');
	length = getxattr(path, "system.posix_acl_access", list, sizeof(list));
	if (length >= 0)
		g_assert_cmpmem(list, length, an_access_list, sizeof(an_access_list));
	else
		g_assert_cmpint(errno, ==, ENOTSUP);
	g_assert_cmpint(st.st_mtim.tv_sec == 1500000000 && st.st_mtim.tv_nsec == 123456789, ==, date);
}

/* The album in the store, its files scanned, matched and recognized. */
static void
make_album(Fixture *fx)
{
	g_autoptr(AxisScanResult) scan = NULL;

	sql(fx, "INSERT INTO meta_music_artist (mbid, name) VALUES ('33333333-0000-4000-8000-000000000001', 'Bo Sample');"
		"INSERT INTO meta_title (kind, provider, provider_id, title, year) VALUES ('album', 'musicbrainz', '" GROUP "',"
		" 'Copperfen Nights', 2019);"
		"INSERT INTO meta_music_group (title_id, primary_type, releases_fetched_at, releases_whole)"
		" SELECT id, 'album', now(), true FROM meta_title;"
		"INSERT INTO meta_music_credit (title_id, artist_id, position) SELECT t.id, a.id, 0 FROM meta_title t,"
		" meta_music_artist a;"
		"INSERT INTO meta_music_release (title_id, mbid, title, status, release_date, date_precision, country, barcode,"
		" label, catalogue, media_count, track_count) SELECT t.id, '" FIRST "', 'Copperfen Nights', 'official',"
		" date '2019-03-01', 'day', 'GB', '0000000000017', 'Example Records', 'EX 1', 1, 3 FROM meta_title t;"
		"INSERT INTO meta_music_medium (release_id, position, format, track_count) SELECT id, 1, 'CD', track_count"
		" FROM meta_music_release;"
		"INSERT INTO meta_music_recording (mbid, title, length_ms) SELECT '44444444-0000-4000-8000-00000000000' || n,"
		" (ARRAY['Lantern Song', 'Paper Harbour', 'Quiet Engine'])[n], 100000 + 40000 * n FROM generate_series(1, 3) n;"
		"INSERT INTO meta_music_track (release_id, medium, position, mbid, title, length_ms, recording_id)"
		" SELECT r.id, 1, n, '55555555-0000-4000-8000-00000000000' || n, c.title, c.length_ms, c.id"
		" FROM meta_music_release r, generate_series(1, 3) n JOIN meta_music_recording c ON right(c.mbid, 1) = n::text;"
		"INSERT INTO music_album (title_id, profile_id, chosen_release_id) SELECT t.id, (SELECT min(id) FROM music_profile),"
		" (SELECT id FROM meta_music_release) FROM meta_title t");
	scan = axis_test_library_scan(fx->t, fx->root_id);
	sql(fx, "INSERT INTO music_file (album_id, file_id, track_id, recording_id, format, codec, length_ms, came, sha256)"
		" SELECT a.id, f.id, t.id, t.recording_id, substring(f.rel_path FROM '[^.]*$'), substring(f.rel_path FROM '[^.]*$'), t.length_ms + 40, 'identify', repeat('a', 64)"
		" FROM music_album a, library_file f JOIN meta_music_track t"
		" ON t.position::text = substring(f.rel_path FROM '0([1-9])[.][a-z0-9]+$');"
		"INSERT INTO music_disk_file (file_id, size, mtime_sec, mtime_nsec, inode, ok, codec, duration_ms, title,"
		" artist, album_artist, album, track, track_total) SELECT f.id, f.size, f.mtime_sec, f.mtime_nsec, f.inode, true,"
		" m.codec, m.length_ms, t.title, 'Bo Sample', 'Bo Sample', 'Old Album', t.position, 9 FROM music_file m"
		" JOIN library_file f ON f.id = m.file_id JOIN meta_music_track t ON t.id = m.track_id;"
		"INSERT INTO music_disk_unit (root_id, path, shown, stamp, kind, files, file_ids, files_read, state, album_id,"
		" title_id, release_id, release_how, release_fits, release_fits_whole) SELECT f.root_id, '" FOLDER "', '" FOLDER
		"', repeat('0', 64), 'album', count(*), array_agg(f.id), true, 'sure', a.id, a.title_id,"
		" (SELECT id FROM meta_music_release), 'best_fit', ARRAY(SELECT id FROM meta_music_release), true"
		" FROM library_file f, music_album a GROUP BY f.root_id, a.id, a.title_id");
}

static void
set_on(
	Fixture     *fx,
	const gchar *value
){
	g_autoptr(GError) error = NULL;

	g_assert_true(axis_settings_set(fx->settings, "music.fix_tags", value, &error));
	g_assert_no_error(error);
}

/* The album compared: a plan. */
static void
plan(Fixture *fx)
{
	g_autoptr(GError) error = NULL;
	const gint64 album = axis_test_library_n(fx->t, "SELECT id FROM music_album");
	guint i;

	g_assert_true(axis_music_fix_plan(fx->music, AXIS_MUSIC_FIX_SCOPE_ALBUM, album, "alice", &fx->plan, &error));
	g_assert_no_error(error);
	fx->row = axis_test_library_n(fx->t, "SELECT id FROM music_tag_album WHERE plan_id = %" G_GINT64_FORMAT, fx->plan);
	g_assert_true(axis_music_fix_compare(fx->music, fx->row, NULL, &error));
	g_assert_no_error(error);
	for (i = 1; i <= SONGS; i++) {
		g_autofree gchar *path = song_path(fx, i);

		g_assert_cmpint(g_stat(path, &fx->st[i]), ==, 0);
		fx->inode[i] = fx->st[i].st_ino;
		g_clear_pointer(&fx->bytes[i], g_bytes_unref);
		fx->bytes[i] = bytes_of(path);
	}
}

/* A person's yes to @ask of the plan. */
static void
confirm(
	Fixture               *fx,
	const AxisMusicFixAsk *ask
){
	static const AxisMusicFixAsk all = { ALL_GROUPS, FALSE, FALSE, -1, -1 };
	g_auto(AxisMusicFixBatch) batch = { 0 };
	g_autoptr(GError) error = NULL;
	gint64 run = 0;

	set_on(fx, "true");
	g_assert_true(axis_music_fix_batch(fx->music, fx->plan, ask != NULL ? ask : &all, &batch, &error));
	g_assert_cmpuint(batch.albums, ==, 1);
	g_assert_true(axis_music_fix_run_confirm(fx->music, fx->plan, ask != NULL ? ask : &all, batch.digest, "alice", &run,
	        &error));
	g_assert_no_error(error);
}

/* The album, planned and confirmed. */
static void
ready(Fixture *fx)
{
	put_songs(fx, 12);
	make_album(fx);
	plan(fx);
	confirm(fx, NULL);
}

static void
at(
	Fixture     *fx,
	const gchar *point,
	const gchar *acts,
	void       (*call)(Fixture *fx),
	guint        skip,
	gboolean     ends
){
	guint i;

	for (i = 0; i < G_N_ELEMENTS(fx->events); i++) {
		if (fx->events[i].point == NULL) {
			fx->events[i] = (Event){ point, acts, call, skip, ends };
			return;
		}
	}
	g_assert_not_reached();
}

/* One job of the run that ends well. */
static void
run_once(Fixture *fx)
{
	g_autoptr(GError) error = NULL;
	gboolean ok;

	g_string_truncate(fx->points, 0);
	ok = axis_music_fix_tags_run(fx->music, NULL, 0, &error);
	g_assert_no_error(error);
	g_assert_true(ok);
}

/* One in which Axis ends at a point (at()). */
static void
run_until_crash(Fixture *fx)
{
	g_autoptr(GError) error = NULL;

	g_string_truncate(fx->points, 0);
	if (axis_music_fix_tags_run(fx->music, NULL, 0, &error))
		g_test_message("the points passed: %s", fx->points->str);
	g_assert_error(error, AXIS_MUSIC_ERROR, AXIS_MUSIC_ERROR_FAILED);
	g_assert_true(g_str_has_prefix(error->message, "A test ends Axis"));
}

/* The time that the run waits for has come. */
static void
later(Fixture *fx)
{
	sql(fx, "UPDATE music_tag_album SET run_try_at = NULL");
}

static void
crash_at(
	Fixture     *fx,
	const gchar *point
){
	at(fx, point, NULL, NULL, 0, TRUE);
	run_until_crash(fx);
}

/* The album is written, whole. */
static void
assert_written(Fixture *fx)
{
	guint i;

	assert_album(fx, "written");
	for (i = 1; i <= SONGS; i++) {
		assert_names(fx, i, "W - O");
		assert_outcome(fx, i, "settled");
	}
	assert_q(fx, "done", "SELECT state FROM music_tag_run");
	assert_q(fx, "3", "SELECT count(*) FROM music_file m JOIN library_file f ON f.id = m.file_id JOIN music_tag_file t"
		" ON t.music_file_id = m.id WHERE m.tags = 'axis' AND m.sha256 = t.written_sum AND m.track_by IS NOT NULL"
		" AND f.inode = t.temp_inode AND f.size = t.written_size AND f.nlink = 1 AND f.changed");
	assert_q(fx, "3", "SELECT count(*) FROM import_recycle c JOIN music_tag_file t ON t.recycle_id = c.id"
		" WHERE c.state = 'kept' AND c.remove_after IS NULL AND c.how = 'linked' AND c.inode = t.inode"
		" AND c.recycle_path = t.recycle_path AND t.original_until > now() + interval '23 hours'");
}

/* The album is as it was before the run: each song but the first is its
 * original, with no name of Axis's beside it.  (The first: assert_names().) */
static void
assert_others_back(Fixture *fx)
{
	guint i;

	for (i = 2; i <= SONGS; i++) {
		g_autofree gchar *names = names_of(fx, i);

		if (strcmp(names, "O - -") != 0 && strcmp(names, "O - W") != 0)
			assert_names(fx, i, "O - -");
	}
	assert_q(fx, "2", "SELECT count(*) FROM music_file m JOIN library_file f ON f.id = m.file_id JOIN music_tag_file t"
		" ON t.music_file_id = m.id WHERE m.tags IS DISTINCT FROM 'axis' AND f.inode = t.inode AND f.size = t.size"
		" AND f.rel_path NOT LIKE '%/01.mp3'");
}

/* What the page that removes the library folder @root, or the disk @volume, lists
 * of Fix tags now: its form carries it. */
static gchar *
listed_now(
	Fixture *fx,
	gint64   root,
	gint64   volume
){
	g_autoptr(GPtrArray) places = NULL;
	g_autoptr(GError) error = NULL;

	g_assert_true(axis_library_renames_place(fx->t->pool, NULL, root, volume, &places, &error));
	g_assert_no_error(error);
	return axis_library_renames_listed(places);
}

/* ── Two albums of one run ──────────────────────────────────────── */

#define SECOND_FOLDER ARTIST_FOLDER "/Tidewater Hours (2020)"

/* A second album, "Tidewater Hours", with the same three songs of its own
 * release; a plan of both, and a person's yes to it. */
static void
two_albums(Fixture *fx)
{
	static const AxisMusicFixAsk all = { ALL_GROUPS, FALSE, FALSE, -1, -1 };
	g_autofree gchar *folder = g_build_filename(fx->disk, "music", SECOND_FOLDER, NULL);
	g_auto(AxisMusicFixBatch) batch = { 0 };
	g_autoptr(AxisScanResult) scan = NULL;
	g_autoptr(GError) error = NULL;
	gint64 run = 0;
	guint i;

	put_songs(fx, 12);
	make_album(fx);
	g_assert_cmpint(g_mkdir_with_parents(folder, 0755), ==, 0);
	for (i = 1; i <= SONGS; i++) {
		g_autofree gchar *from = song_path(fx, i);
		g_autofree gchar *name = g_strdup_printf("0%u.mp3", i);
		g_autofree gchar *to = g_build_filename(folder, name, NULL);
		g_autoptr(GBytes) bytes = bytes_of(from);

		g_assert_true(g_file_set_contents(to, g_bytes_get_data(bytes, NULL), (gssize)g_bytes_get_size(bytes), NULL));
		g_assert_cmpint(g_chmod(to, 0644), ==, 0);
	}
	scan = axis_test_library_scan(fx->t, fx->root_id);
	sql(fx, "INSERT INTO meta_title (kind, provider, provider_id, title, year) VALUES ('album', 'musicbrainz',"
		" '22222222-0000-4000-8000-000000000002', 'Tidewater Hours', 2020);"
		"INSERT INTO meta_music_group (title_id, primary_type, releases_fetched_at, releases_whole) SELECT max(id), 'album',"
		" now(), true FROM meta_title;"
		"INSERT INTO meta_music_credit (title_id, artist_id, position) SELECT (SELECT max(id) FROM meta_title), id, 0 FROM"
		" meta_music_artist;"
		"INSERT INTO meta_music_release (title_id, mbid, title, status, release_date, date_precision, country, barcode, label,"
		" catalogue, media_count, track_count) SELECT max(id), '11111111-0000-4000-8000-000000000002', 'Tidewater Hours',"
		" 'official', date '2020-03-01', 'day', 'GB', '0000000000024', 'Example Records', 'EX 2', 1, 3 FROM meta_title;"
		"INSERT INTO meta_music_medium (release_id, position, format, track_count) SELECT max(id), 1, 'CD', 3 FROM"
		" meta_music_release;"
		"INSERT INTO meta_music_recording (mbid, title, length_ms) SELECT '44444444-0000-4000-8000-00000000001' ||"
		" right(mbid, 1), title, length_ms FROM meta_music_recording;"
		"INSERT INTO meta_music_track (release_id, medium, position, mbid, title, length_ms, recording_id) SELECT (SELECT"
		" max(id) FROM meta_music_release), 1, t.position, '55555555-0000-4000-8000-00000000001' || t.position, t.title,"
		" t.length_ms, c.id FROM meta_music_track t JOIN meta_music_recording c ON c.mbid ="
		" '44444444-0000-4000-8000-00000000001' || t.position;"
		"INSERT INTO music_album (title_id, profile_id, chosen_release_id) SELECT (SELECT max(id) FROM meta_title), (SELECT"
		" min(id) FROM music_profile), (SELECT max(id) FROM meta_music_release);"
		"INSERT INTO music_file (album_id, file_id, track_id, recording_id, format, codec, length_ms, came, sha256) SELECT"
		" (SELECT max(id) FROM music_album), f.id, t.id, t.recording_id, 'mp3', 'mp3', t.length_ms + 40, 'identify',"
		" repeat('a', 64) FROM library_file f JOIN meta_music_track t ON t.position::text = substring(f.rel_path FROM"
		" '0([1-9])[.][a-z0-9]+$') WHERE f.rel_path LIKE '" SECOND_FOLDER "/%' AND t.release_id = (SELECT max(id) FROM"
		" meta_music_release);"
		"INSERT INTO music_disk_file (file_id, size, mtime_sec, mtime_nsec, inode, ok, codec, duration_ms, title, artist,"
		" album_artist, album, track, track_total) SELECT f.id, f.size, f.mtime_sec, f.mtime_nsec, f.inode, true, m.codec,"
		" m.length_ms, t.title, 'Bo Sample', 'Bo Sample', 'Old Album', t.position, 9 FROM music_file m JOIN library_file f"
		" ON f.id = m.file_id JOIN meta_music_track t ON t.id = m.track_id WHERE f.rel_path LIKE '" SECOND_FOLDER "/%';"
		"INSERT INTO music_disk_unit (root_id, path, shown, stamp, kind, files, file_ids, files_read, state, album_id,"
		" title_id, release_id, release_how, release_fits, release_fits_whole) SELECT f.root_id, '" SECOND_FOLDER "', '"
		SECOND_FOLDER "', repeat('1', 64), 'album', count(*), array_agg(f.id), true, 'sure', a.id, a.title_id,"
		" a.chosen_release_id, 'best_fit', ARRAY[a.chosen_release_id], true FROM library_file f, music_album a WHERE f.rel_path"
		" LIKE '" SECOND_FOLDER "/%' AND a.id = (SELECT max(id) FROM music_album) GROUP BY f.root_id, a.id");
	g_assert_true(axis_music_fix_plan(fx->music, AXIS_MUSIC_FIX_SCOPE_ALL, 0, "alice", &fx->plan, &error));
	g_assert_no_error(error);
	for (i = 0; i < 2; i++) {
		const gint64 row = axis_test_library_n(fx->t, "SELECT id FROM music_tag_album WHERE state = 'to_compare' ORDER BY id"
			" LIMIT 1");

		g_assert_true(axis_music_fix_compare(fx->music, row, NULL, &error));
		g_assert_no_error(error);
	}
	fx->row = axis_test_library_n(fx->t, "SELECT id FROM music_tag_album ORDER BY place LIMIT 1");
	for (i = 1; i <= SONGS; i++) {
		g_autofree gchar *path = song_path(fx, i);

		g_assert_cmpint(g_stat(path, &fx->st[i]), ==, 0);
		fx->inode[i] = fx->st[i].st_ino;
		fx->bytes[i] = bytes_of(path);
	}
	set_on(fx, "true");
	g_assert_true(axis_settings_set(fx->settings, AXIS_MUSIC_SETTING_FIX_TAGS_TRIED, "1 1798500000 alice", &error));
	g_assert_true(axis_music_fix_batch(fx->music, fx->plan, &all, &batch, &error));
	g_assert_no_error(error);
	g_assert_cmpuint(batch.albums, ==, 2);
	g_assert_true(axis_music_fix_run_confirm(fx->music, fx->plan, &all, batch.digest, "alice", &run, &error));
	g_assert_no_error(error);
	/* (The one whose songs the names of the tests are of comes first.) */
	assert_q(fx, "Copperfen Nights", "SELECT t.title FROM music_tag_album a JOIN music_album m ON m.id = a.album_id JOIN"
		" meta_title t ON t.id = m.title_id ORDER BY a.place LIMIT 1");
}

/* The states of the run and of its albums, in their order. */
#define STATES "SELECT concat_ws(' ', (SELECT concat_ws(' ', state, waits_for) FROM music_tag_run), string_agg(state, ' '" \
	" ORDER BY place)) FROM music_tag_album"

/* A case of one of a program's tables.  (AXIS_TEST_ADD_DB_CASE() has one place
 * for its data wherever it is written, so that in a loop every case would run
 * with the table's last entry.) */
static void
add_case(
	const gchar    *folder,
	const gchar    *name,
	gconstpointer   data,
	void          (*func)(Fixture *fx, gconstpointer data)
){
	static AxisTestDbCase slots[CASES_MAX];
	static guint n;
	g_autofree gchar *path = g_strconcat(folder, name, NULL);

	g_assert_cmpuint(n, <, G_N_ELEMENTS(slots));
	slots[n].func = func;
	slots[n].data = data;
	g_test_add(path, Fixture, &slots[n], axis_test_db_case_setup, axis_test_db_case_run, axis_test_db_case_teardown);
	n++;
}

#endif /* AXIS_TEST_FIX_TAGS_H */
