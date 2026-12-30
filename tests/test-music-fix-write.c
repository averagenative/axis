/*
 * test-music-fix-write.c - Fix tags: a run that writes albums, what each
 * crash and power cut leaves of it, and what other programs do meanwhile, on
 * files made here, with a real database
 * SPDX-License-Identifier: AGPL-3.0-or-later
 *
 * (add-music-module, stage 6, task 8.7; design.md section 13, Each file.)  The
 * album is "Copperfen Nights" by Bo Sample, three songs of one release; its
 * rows are written by SQL, as an import and recognition would leave them.
 * Each title, name and id is made up.
 *
 * What the three names of a song hold is told as in the design's tables: S the
 * song's name, T the temporary one, R the one in the recycle folder; O the
 * original, W Axis's file, X another, - none.  A "+" says that its bytes are
 * not those that the person's file had, or that Axis wrote.
 *
 * tests/fix-tags-on-disk.sh runs these tests on a disk of a person's choice.
 */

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
#define ALL_GROUPS ((1u << AXIS_MUSIC_FIX_N_GROUPS) - 1)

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

/* ── What a crash or a power cut leaves ─────────────────────────── */

/* A run in which Axis ends at @point of song @n (0: 1), after @first happened
 * at the point @before; then @acts on that song's files, as a disk that lost
 * them or a program would do; then the next run. */
typedef struct
{
	const gchar *name;
	guint        n;
	const gchar *before;
	const gchar *first;
	const gchar *point;
	const gchar *acts;
	const gchar *unreadable;
	const gchar *left;	/* the names before the next run, nullable */
	const gchar *album;	/* what comes of the album */
	const gchar *names;	/* and of the song */
	const gchar *outcome;
} Cell;

static const Cell cells[] = {
	/* 1 */
	{ "nothing-made", 1, NULL, NULL, "writing", "", NULL, "O - -", "written", "W - O", "settled" },
	{ "ahead-all-lost", 1, NULL, NULL, "exchanged", "xtrB", NULL, "O - -", "written", "W - O", "settled" },
	/* 2 */
	{ "temp-unproven", 1, NULL, NULL, "written", "wB", NULL, "O W+ -", "written", "W - O", "settled" },
	{ "before-temp-inode", 1, NULL, NULL, "written", "wi", NULL, "O X -", "written", "W - O", "settled" },
	/* 3 */
	{ "proven-temp", 1, NULL, NULL, "written", "", NULL, "O W -", "written", "W - O", "settled" },
	{ "during-attributes", 1, NULL, NULL, "owned", "", NULL, "O W -", "written", "W - O", "settled" },
	{ "ahead-link-lost", 1, NULL, NULL, "linked", "rB", NULL, "O W -", "written", "W - O", "settled" },
	{ "back-recycle-removed", 1, "exchanged", "c", "back-unrecycled", "", NULL, "O W -", "put_back changed_during",
	  "O - -", "given_up changed_during" },
	{ "back-recycle-removed-written", 1, "exchanged", "c", "back-unrecycled", "W", NULL, "O W+ -",
	  "part_written new_file_opened", "O W+ -", "stuck new_file_opened" },
	/* 4 */
	{ "linking", 1, NULL, NULL, "link-made", "", NULL, "O W O", "written", "W - O", "settled" },
	{ "linked", 1, NULL, NULL, "linked", "", NULL, "O W O", "written", "W - O", "settled" },
	{ "ahead-exchange-lost", 1, NULL, NULL, "exchanged", "xB", NULL, "O W O", "written", "W - O", "settled" },
	{ "back-exchanged", 1, "exchanged", "c", "backed", "", NULL, "O W O", "put_back changed_during", "O - -",
	  "given_up changed_during" },
	{ "give-up-recycle-first", 1, "linked", "W", "given-up-recycled", "", NULL, "O W+ -", "written", "W - O", "settled" },
	/* 5 */
	{ "exchanged", 1, NULL, NULL, "exchanged", "", NULL, "W O O", "written", "W - O", "settled" },
	{ "exchanged-unrecorded", 1, NULL, NULL, "swapped", "", NULL, "W O O", "written", "W - O", "settled" },
	{ "exchanged-original-changed", 1, NULL, NULL, "exchanged", "O", NULL, "W O+ O+", "put_back changed_during", "O+ - -",
	  "given_up changed_during" },
	{ "exchanged-new-changed", 1, NULL, NULL, "exchanged", "W", NULL, "W+ O O", "written", "W+ - O", "settled" },
	{ "exchanged-new-changed-rebooted", 1, NULL, NULL, "exchanged", "WB", NULL, "W+ O O", "written", "W+ - O", "settled" },
	{ "exchanged-both-changed", 1, NULL, NULL, "exchanged", "OW", NULL, "W+ O+ O+", "part_written both_changed",
	  "W+ O+ O+", "stuck both_changed" },
	{ "before-record", 1, NULL, NULL, "placed", "", NULL, "W O O", "written", "W - O", "settled" },
	{ "ahead-unlink-lost", 1, NULL, NULL, "settled", "TB", NULL, "W O O", "written", "W - O", "settled" },
	{ "back-before-exchange", 1, "exchanged", "c", "back", "", NULL, "W O O", "put_back changed_during", "O - -",
	  "given_up changed_during" },
	{ "back-before-exchange-attribute", 1, "exchanged", "a", "back", "", NULL, "W O O", "put_back changed_during", "O - -",
	  "given_up changed_during" },
	{ "back-before-exchange-name", 1, "exchanged", "h", "back", "", NULL, "W O O", "put_back changed_during", "O - -",
	  "given_up changed_during" },
	{ "back-before-exchange-written", 1, "exchanged", "c", "back", "W", NULL, "W+ O O", "part_written new_file_opened",
	  "O W+ -", "stuck new_file_opened" },
	{ "exchanged-damaged", 1, NULL, NULL, "exchanged", "dB", NULL, "W+ O O", "put_back damaged", "O - W+", "undone damaged" },
	/* (A program's write, though the clock went back since the exchange.) */
	{ "exchanged-clock-back", 1, NULL, NULL, "exchanged", "WlB", NULL, "W+ O O", "written", "W+ - O", "settled" },
	/* (Within a boot no disk lost it: a program wrote it.) */
	{ "exchanged-not-damaged", 1, NULL, NULL, "exchanged", "d", NULL, "W+ O O", "written", "W+ - O", "settled" },
	{ "read-error-stuck", 1, NULL, NULL, "exchanged", "", "original", "W O O", "part_written read_error", "W O O",
	  "stuck read_error" },
	{ "read-error-stuck-new", 1, NULL, NULL, "exchanged", "", "written", "W O O", "part_written read_error", "W O O",
	  "stuck read_error" },
	/* 6 */
	{ "recycle-lost-after-exchange", 1, NULL, NULL, "exchanged", "rB", NULL, "W O -", "written", "W - O", "settled" },
	/* (The record that gives the original its name again must not hide the
	 * restart from the look that follows it.) */
	{ "recycle-lost-damaged", 1, NULL, NULL, "exchanged", "rdB", NULL, "W+ O -", "put_back damaged", "O - W+",
	  "undone damaged" },
	/* 7 */
	{ "after-temp-removed", 1, NULL, NULL, "unlinked", "", NULL, "W - O", "written", "W - O", "settled" },
	{ "original-written-after-place", 1, NULL, NULL, "unlinked", "O", NULL, "W - O+", "put_back original_written", "O+ - W",
	  "undone original_written" },
	{ "after-reboot-proven", 1, NULL, NULL, "settled", "B", NULL, "W - O", "written", "W - O", "settled" },
	{ "damaged-after-temp-removed", 1, NULL, NULL, "settled", "dB", NULL, "W+ - O", "put_back damaged", "O - W+",
	  "undone damaged" },
	/* 8 */
	{ "recycle-removed-by-hand", 1, NULL, NULL, "settled", "r", NULL, "W - -", "written", "W - -", "settled original_gone" },
	{ "recycle-lost-reordering", 1, NULL, NULL, "settled", "rdB", NULL, "W+ - -", "part_written damaged_gone", "W+ - -",
	  "stuck damaged_gone" },
	{ "recycle-lost-reordering-whole", 1, NULL, NULL, "settled", "rB", NULL, "W - -", "written", "W - -",
	  "settled original_gone" },
	/* 9 */
	{ "song-replaced-before-exchange", 1, NULL, NULL, "linked", "X", NULL, "X W O", "put_back song_replaced", "X - O",
	  "given_up song_replaced" },
	{ "song-replaced-after-exchange", 1, NULL, NULL, "exchanged", "X", NULL, "X O O", "put_back song_replaced", "X - O",
	  "given_up song_replaced" },
	{ "song-replaced-original-written", 1, NULL, NULL, "exchanged", "OX", NULL, "X O+ O+", "part_written song_replaced",
	  "X O+ O+", "stuck song_replaced" },
	{ "song-gone", 1, NULL, NULL, "exchanged", "s", NULL, "- O O", "put_back song_replaced", "- - O",
	  "given_up song_replaced" },
	/* 10 */
	{ "foreign-temp", 1, NULL, NULL, "linked", "f", NULL, "O X O", "part_written temp_foreign", "O X O",
	  "stuck temp_foreign" },
	/* 11 */
	{ "give-up-recycle-left", 1, NULL, NULL, "linked", "tB", NULL, "O - O", "written", "W - O", "settled" },
	/* The album's own. */
	{ "album-start", 1, NULL, NULL, "begun", "", NULL, "O - -", "written", "W - O", "settled" },
	{ "album-end", 1, NULL, NULL, "end", "", NULL, "W O O", "written", "W - O", "settled" },
	{ "putting-back", 3, "exchanged", "c", "undoing", "", NULL, "O - -", "put_back changed_during", "O - -",
	  "given_up changed_during" },
	{ "putting-back-exchanged", 3, "exchanged", "c", "undone-exchanged", "", NULL, "O - -", "put_back changed_during",
	  "O - -", "given_up changed_during" },
};

static void
test_crash(Fixture *fx, gconstpointer data)
{
	const Cell *cell = data;
	const gchar *a;

	ready(fx);
	fx->target = cell->n;
	if (cell->before != NULL)
		at(fx, cell->before, cell->first, NULL, cell->n - 1, FALSE);
	crash_at(fx, cell->point);
	for (a = cell->acts; *a != '\0'; a++)
		act(fx, *a);
	assert_names(fx, cell->n, cell->left);
	/* An import of the album waits, and no person's removal takes it. */
	assert_q(fx, "t", "SELECT state IN ('writing', 'putting_back') FROM music_tag_album");
	fx->unreadable = cell->unreadable;
	run_once(fx);
	fx->unreadable = NULL;
	assert_album(fx, cell->album);
	assert_names(fx, cell->n, cell->names);
	assert_outcome(fx, cell->n, cell->outcome);
	assert_q(fx, "done", "SELECT state FROM music_tag_run");
	if (strcmp(cell->album, "written") != 0) {
		assert_others_back(fx);
	} else if (strcmp(cell->names, "W - O") == 0) {
		assert_written(fx);
	} else {
		/* A sum only of bytes that Axis knows. */
		assert_q(fx, cell->names[1] == '+' ? "t" : "f", "SELECT sha256 IS NULL FROM music_file m JOIN library_file f"
			" ON f.id = m.file_id WHERE f.rel_path LIKE '%/01.mp3'");
		assert_names(fx, 2, "W - O");
		assert_names(fx, 3, "W - O");
	}
	if (fx->hooks.boot != NULL && strcmp(fx->hooks.boot, "another-boot") == 0 && strcmp(cell->album, "written") == 0 &&
	    strcmp(cell->left, "W - O") == 0)
		assert_q(fx, "3", "SELECT count(*) FROM music_tag_file WHERE proof_boot = 'another-boot'");
	/* Whatever was left, nothing of it is touched again. */
	run_once(fx);
	assert_names(fx, cell->n, cell->names);
}

/* ── A run ──────────────────────────────────────────────────────── */

/* The three songs written: the plan's tags, the audio and the attributes of
 * the originals, and the originals in the recycle folder. */
static void
test_written(Fixture *fx, gconstpointer data)
{
	guint i;

	fx->flac = data != NULL;
	put_songs(fx, 12);
	make_album(fx);
	for (i = 1; i <= SONGS; i++) {
		g_autofree gchar *path = song_path(fx, i);

		g_assert_cmpint(g_chmod(path, 0640), ==, 0);
		g_assert_cmpint(setxattr(path, "user.baloo.rating", "8", 1, 0), ==, 0);
	}
	sql(fx, "UPDATE library_file SET inode = inode");
	plan(fx);
	confirm(fx, NULL);
	/* The yes queued the job, and nothing was touched yet. */
	assert_q(fx, "1", "SELECT count(*) FROM job WHERE kind = 'music.tags_run' AND state = 'queued'");
	assert_names(fx, 1, "O - -");
	run_once(fx);
	assert_written(fx);
	for (i = 1; i <= SONGS; i++) {
		static const gchar *const titles[SONGS] = { "Lantern Song", "Paper Harbour", "Quiet Engine" };
		g_autofree gchar *path = song_path(fx, i);
		g_autofree gchar *old = recycle_path(fx, i);
		g_autoptr(GBytes) now = bytes_of(path);
		g_autoptr(GBytes) kept = bytes_of(old);
		const gsize audio = fx->flac && i == 3 ? 20 * 604 : 12 * 417;
		const guint8 *a = g_bytes_get_data(now, NULL);
		const guint8 *b = g_bytes_get_data(fx->bytes[i], NULL);
		gchar rating = 0;
		struct stat st;

		g_assert_true(g_bytes_equal(kept, fx->bytes[i]));
		g_assert_cmpmem(a + g_bytes_get_size(now) - audio, audio, b + g_bytes_get_size(fx->bytes[i]) - audio, audio);
		g_assert_nonnull(memmem(a, 1200, "Copperfen Nights", 16));
		g_assert_null(memmem(a, 1200, "Old Album", 9));
		g_assert_nonnull(memmem(a, 1200, titles[i - 1], strlen(titles[i - 1])));
		/* What Axis does not write stays. */
		g_assert_nonnull(memmem(a, 1200, "Folk", 4));
		g_assert_nonnull(memmem(a, 1200, "Quiet evening", 13));
		g_assert_cmpint(g_stat(path, &st), ==, 0);
		g_assert_cmpuint(st.st_mode & 07777, ==, 0640);
		g_assert_cmpuint(st.st_uid, ==, fx->st[i].st_uid);
		g_assert_cmpuint(st.st_gid, ==, fx->st[i].st_gid);
		g_assert_cmpint(st.st_nlink, ==, 1);
		g_assert_cmpint(getxattr(path, "user.baloo.rating", &rating, 1), ==, 1);
		g_assert_cmpint(rating, ==, '8');
	}
	assert_q(fx, "3", "SELECT count(*) FROM music_tag_file t JOIN music_file m ON m.id = t.music_file_id"
		" WHERE t.source_sum <> t.written_sum AND t.was_sha256 = repeat('a', 64) AND t.was_tags IS DISTINCT FROM 'axis'");
	assert_q(fx, "1", "SELECT count(*) FROM music_event WHERE kind = 'tags_written' AND text LIKE '%3 files%'");
	/* A new scan finds nothing to say of them. */
	{
		g_autoptr(AxisScanResult) scan = axis_test_library_scan(fx->t, fx->root_id);

		(void)scan;
		assert_q(fx, "3", "SELECT count(*) FROM library_file f JOIN music_file m ON m.file_id = f.id");
	}
}

/* The rows of a song keep their ids, and what recognition knows of its folder
 * holds. */
static void
test_rows_kept(Fixture *fx, gconstpointer data)
{
	static const gchar *const rows = "SELECT string_agg(concat_ws(',', m.id, m.file_id, m.album_id, m.track_id, f.rel_path),"
		" ' ' ORDER BY m.id) FROM music_file m JOIN library_file f ON f.id = m.file_id";
	g_autofree gchar *before = NULL;

	(void)data;
	ready(fx);
	before = axis_test_db_query(fx->t->db, rows);
	run_once(fx);
	assert_written(fx);
	assert_q(fx, before, rows);
	assert_q(fx, "3", "SELECT count(*) FROM music_disk_file d JOIN library_file f ON f.id = d.file_id WHERE d.inode = f.inode"
		" AND d.size = f.size AND d.mtime_sec = f.mtime_sec AND d.album = 'Copperfen Nights' AND d.track_total = 3");
	assert_q(fx, "sure", "SELECT state FROM music_disk_unit");
}

/* Nothing is written without a person's yes, and none after the switch went
 * off. */
static void
test_never_by_itself(Fixture *fx, gconstpointer data)
{
	(void)data;
	put_songs(fx, 12);
	make_album(fx);
	plan(fx);
	set_on(fx, "true");
	run_once(fx);
	assert_album(fx, "planned");
	confirm(fx, NULL);
	set_on(fx, "false");
	run_once(fx);
	assert_album(fx, "planned");
	assert_names(fx, 1, "O - -");
	assert_q(fx, "stopped 0", "SELECT concat_ws(' ', state, (SELECT count(*) FROM music_tag_album WHERE run_id IS NOT NULL))"
		" FROM music_tag_run");
	g_assert_cmpstr(fx->points->str, ==, "");
}

/* Storage went read-only, or replaced files are kept for less than a day,
 * after the yes: the run waits. */
static void
test_may_not_write(Fixture *fx, gconstpointer data)
{
	g_autoptr(GError) error = NULL;

	(void)data;
	ready(fx);
	g_assert_true(axis_settings_set(fx->t->settings, AXIS_STORAGE_SETTING_READ_ONLY, "true", &error));
	run_once(fx);
	assert_q(fx, "waiting read_only", "SELECT concat_ws(' ', state, waits_for) FROM music_tag_run");
	g_assert_true(axis_settings_set(fx->t->settings, AXIS_STORAGE_SETTING_READ_ONLY, "false", &error));
	g_assert_true(axis_settings_set(fx->settings, AXIS_IMPORT_SETTING_RETENTION, "1h", &error));
	g_assert_no_error(error);
	run_once(fx);
	assert_q(fx, "waiting retention", "SELECT concat_ws(' ', state, waits_for) FROM music_tag_run");
	assert_names(fx, 1, "O - -");
	assert_album(fx, "planned");
	g_assert_cmpstr(fx->points->str, ==, "");
}

/* What changed since the plan is not written. */
typedef struct
{
	const gchar *name;
	const gchar *sql;
	const gchar *acts;
	const gchar *album;
	const gchar *late;	/* a point, nullable: before the run */
} Stale;

static const Stale stales[] = {
	{ "stale-plan", NULL, "p", "not_written changed_since_plan", NULL },
	{ "stale-mode", NULL, "c", "not_written changed_since_plan", NULL },
	{ "stale-link", NULL, "h", "not_written changed_since_plan", NULL },
	{ "stale-track", "UPDATE music_file SET track_id = NULL WHERE file_id = (SELECT id FROM library_file"
	  " WHERE rel_path LIKE '%/01.mp3')", "", "not_written changed_since_plan", NULL },
	{ "stale-path", "UPDATE library_file SET rel_path = '" ARTIST_FOLDER "/01.mp3' WHERE rel_path LIKE '%/01.mp3'", "",
	  "not_written changed_since_plan", NULL },
	{ "stale-values", "UPDATE meta_music_track SET title = 'Lantern Song (Edit)' WHERE position = 1", "",
	  "not_written changed_since_plan", NULL },
	{ "stale-keep", "UPDATE music_album SET tags_keep = '{date}'", "", "not_written changed_since_plan", NULL },
	{ "stale-skipped", "UPDATE music_album SET tags_skipped = true, tags_skipped_by = 'alice', tags_skipped_at = now()", "",
	  "not_written changed_since_plan", NULL },
	{ "stale-import", "INSERT INTO import (module, owner_id, title_label, source_path, state) SELECT 'music', id,"
	  " 'Copperfen Nights', 'downloads/new', 'running' FROM music_album", "", "not_written changed_since_plan", NULL },
	{ "track-not-sure", "UPDATE music_tag_file SET track_by = NULL WHERE rel_path LIKE '%/02.mp3'", "",
	  "not_written track_not_sure", NULL },
	{ "stale-import-late", "INSERT INTO import (module, owner_id, title_label, source_path, state) SELECT 'music', id,"
	  " 'Copperfen Nights', 'downloads/new', 'running' FROM music_album", "", "not_written changed_since_plan", "checked" },
	{ "stale-keep-late", "UPDATE music_album SET tags_keep = '{date}'", "", "not_written changed_since_plan", "checked" },
	{ "stale-link-late", NULL, "h", "put_back stale", "checked" },
	{ "stale-track-begun", "UPDATE music_file SET track_id = NULL WHERE file_id = (SELECT id FROM library_file"
	  " WHERE rel_path LIKE '%/01.mp3')", "", "put_back stale_song", "begun" },
	{ "stale-path-begun", "UPDATE library_file SET rel_path = '" ARTIST_FOLDER "/01.mp3' WHERE rel_path LIKE '%/01.mp3'", "",
	  "put_back stale_song", "begun" },
	{ "stale-mode-begun", NULL, "c", "put_back stale", "begun" },
};

static const Stale *stale_now;

static void
stale_late(Fixture *fx)
{
	const gchar *a;

	if (stale_now->sql != NULL)
		sql(fx, stale_now->sql);
	for (a = stale_now->acts; *a != '\0'; a++)
		act(fx, *a);
}

static void
test_stale(Fixture *fx, gconstpointer data)
{
	const Stale *stale = data;

	ready(fx);
	stale_now = stale;
	if (stale->late != NULL)
		at(fx, stale->late, NULL, stale_late, 0, FALSE);
	else
		stale_late(fx);
	run_once(fx);
	assert_album(fx, stale->album);
	assert_names(fx, 1, strcmp(stale->acts, "p") == 0 ? "O+ - -" : "O - -");
	assert_names(fx, 2, "O - -");
	assert_names(fx, 3, "O - -");
	g_assert_null(strstr(fx->points->str, "writing"));
	assert_q(fx, "done", "SELECT state FROM music_tag_run");
}

/* What is written is what the plan stored. */
static void
test_stored_values(Fixture *fx, gconstpointer data)
{
	g_autofree gchar *path = NULL;
	g_autoptr(GBytes) bytes = NULL;

	(void)data;
	ready(fx);
	/* (Between the album's checks and its first file, so that they hold.) */
	at(fx, "begun", NULL, NULL, 0, TRUE);
	run_until_crash(fx);
	sql(fx, "UPDATE meta_music_track SET title = 'Lantern Song (Edit)' WHERE position = 1");
	run_once(fx);
	assert_written(fx);
	path = song_path(fx, 1);
	bytes = bytes_of(path);
	g_assert_null(memmem(g_bytes_get_data(bytes, NULL), 1200, "(Edit)", 6));
}

/* A file that fails its proof, or its read-back, puts the album back, and no
 * name of the run stays. */
static void
spoil(Fixture *fx)
{
	axis_music_set_tag_hooks_for_test(fx->music, fx->tamper, NULL, NULL);
}

static void
test_put_back(Fixture *fx, gconstpointer data)
{
	const AxisMusicTagTamper tamper = (AxisMusicTagTamper)GPOINTER_TO_UINT(data);

	ready(fx);
	fx->tamper = tamper;
	at(fx, "done", NULL, spoil, 1, FALSE);
	run_once(fx);
	assert_album(fx, tamper == AXIS_MUSIC_TAG_TAMPER_AFTER_PROOF ? "put_back readback_differs" : "put_back proof_audio");
	assert_names(fx, 1, "O - W");
	assert_names(fx, 2, "O - W");
	assert_names(fx, 3, "O - -");
	assert_outcome(fx, 1, "undone");
	assert_q(fx, "2 1", "SELECT concat_ws(' ', count(*) FILTER (WHERE state = 'kept' AND remove_after > now()"
		" + interval '23 hours' AND how = 'moved'), count(DISTINCT owner_id)) FROM import_recycle WHERE state = 'kept'");
	assert_q(fx, "3", "SELECT count(*) FROM music_file m JOIN library_file f ON f.id = m.file_id JOIN music_tag_file t"
		" ON t.music_file_id = m.id WHERE m.tags IS DISTINCT FROM 'axis' AND f.inode = t.inode");
	assert_q(fx, "1", "SELECT count(*) FROM music_event WHERE kind = 'tags_put_back'");
}

/* ── Other programs during a write ──────────────────────────────── */

static void
writer_of_song(Fixture *fx)
{
	g_autofree gchar *path = song_path(fx, 1);

	start_writer(fx, path);
}

static void
writer_of_temp(Fixture *fx)
{
	g_autofree gchar *path = temp_path(fx, 1);

	start_writer(fx, path);
}

static void
writers_of_both(Fixture *fx)
{
	writer_of_song(fx);
	writer_of_temp(fx);
}

static void
writer_of_recycled(Fixture *fx)
{
	g_autofree gchar *path = recycle_path(fx, fx->target);

	start_writer(fx, path);
}

/* A program that opens for reading and empties the file. */
static void
truncate_temp(Fixture *fx)
{
	g_autofree gchar *path = temp_path(fx, 1);
	const gint fd = open(path, O_RDONLY | O_TRUNC | O_CLOEXEC);

	g_assert_cmpint(fd, >=, 0);
	close(fd);
}

/* The same with the file that Axis wrote, wherever it is. */
static void
truncate_written(Fixture *fx)
{
	g_autofree gchar *path = path_of(fx, fx->target, TRUE);
	const gint fd = open(path, O_RDONLY | O_TRUNC | O_CLOEXEC);

	g_assert_cmpint(fd, >=, 0);
	close(fd);
}

/* A program saves the song by a rename over it, just after the exchange. */
static void
save_over(gpointer data)
{
	axis_volume_write_test_exchanged_hook(NULL, NULL);
	act(data, 'X');
}

static void
save_after_exchange(Fixture *fx)
{
	axis_volume_write_test_exchanged_hook(save_over, fx);
}

/* A change that has the file's own time after it. */
static void
edit_and_restore(Fixture *fx)
{
	g_autofree gchar *path = path_of(fx, 1, FALSE);
	struct stat st;

	g_assert_cmpint(g_stat(path, &st), ==, 0);
	g_assert_cmpint(utimensat(AT_FDCWD, path, (const struct timespec[2]){ st.st_atim, st.st_mtim }, 0), ==, 0);
}

typedef struct
{
	const gchar *name;
	const gchar *point;
	void       (*call)(Fixture *fx);
	const gchar *acts;
	const gchar *second;	/* a point, nullable */
	void       (*then)(Fixture *fx);
	const gchar *then_acts;
	const gchar *album;
	const gchar *names;
	const gchar *outcome;
	const gchar *never;	/* a point that is not passed, nullable */
} Meddler;

static const Meddler meddlers[] = {
	{ "writer-before-exchange", "linked", writer_of_song, NULL, NULL, NULL, NULL, "put_back opened_during", "O+ - -",
	  "given_up opened_during", "exchanging" },
	{ "writer-just-before-exchange", "exchanging", writer_of_song, NULL, NULL, NULL, NULL, "put_back opened_during", "O+ - -",
	  "given_up opened_during", "swapped" },
	{ "writer-at-exchange", "swapped", writer_of_temp, NULL, NULL, NULL, NULL, "put_back opened_during", "O+ - -",
	  "given_up opened_during", NULL },
	{ "writer-after-last-look", "looked", writer_of_temp, NULL, NULL, NULL, NULL, "put_back opened_during", "O+ - -",
	  "given_up opened_during", NULL },
	{ "writer-of-new-file", "exchanged", writer_of_song, NULL, "placed", end_writers, NULL, "written", "W+ - O", "settled", NULL },
	{ "writer-after-back", "exchanged", writer_of_temp, NULL, "back", writer_of_song, NULL, "part_written new_file_opened",
	  "O+ W+ -", "stuck new_file_opened", NULL },
	{ "both-leases-broken", "exchanged", writers_of_both, NULL, NULL, NULL, NULL, "part_written both_changed", "W+ O+ O+",
	  "stuck both_changed", NULL },
	{ "back-by-change-time", "exchanged", NULL, "c", NULL, NULL, NULL, "put_back changed_during", "O - -",
	  "given_up changed_during", NULL },
	{ "back-by-names", "exchanged", NULL, "h", NULL, NULL, NULL, "put_back changed_during", "O - -",
	  "given_up changed_during", NULL },
	{ "changed-during-write", "written", NULL, "c", NULL, NULL, NULL, "put_back changed_during", "O - -",
	  "given_up changed_during", "linking" },
	{ "editor-restores-time", "ready", edit_and_restore, NULL, NULL, NULL, NULL, "put_back changed_during", "O - -",
	  "given_up changed_during", "linking" },
	{ "truncated-by-reader", "exchanged", truncate_temp, NULL, NULL, NULL, NULL, "put_back changed_during", "O+ - -",
	  "given_up changed_during", NULL },
	{ "truncated-before-ready", "owned", truncate_temp, NULL, NULL, NULL, NULL, "put_back new_file_opened", "O - -",
	  "given_up new_file_opened", "ready" },
	{ "song-saved-after-exchange", "exchanging", save_after_exchange, NULL, NULL, NULL, NULL, "put_back song_replaced",
	  "X - O", "given_up song_replaced", "swapped" },
	{ "song-written-before-record", "placed", NULL, "W", NULL, NULL, NULL, "written", "W+ - O", "settled", NULL },
	{ "third-hard-link", "linking", NULL, "h", NULL, NULL, NULL, "put_back link_during", "O - -", "given_up link_during", "exchanging" },
	{ "song-replaced-before-record", "placed", NULL, "X", NULL, NULL, NULL, "put_back song_replaced", "X - O",
	  "given_up song_replaced", NULL },
	{ "attributes-not-kept", "attributes", NULL, "C", NULL, NULL, NULL, "put_back attributes_not_kept", "O - -",
	  "given_up attributes_not_kept", "ready" },
	{ "attributes-order", "owned", NULL, "C", NULL, NULL, NULL, "put_back attributes_not_kept", "O - -",
	  "given_up attributes_not_kept", "ready" },
};

static void
test_meddler(Fixture *fx, gconstpointer data)
{
	const Meddler *m = data;

	ready(fx);
	at(fx, m->point, m->acts, m->call, 0, FALSE);
	if (m->second != NULL)
		at(fx, m->second, m->then_acts, m->then, 0, FALSE);
	run_once(fx);
	end_writers(fx);
	assert_album(fx, m->album);
	assert_not_passed(fx, m->never);
	assert_names(fx, 1, m->names);
	assert_outcome(fx, 1, m->outcome);
	if (strcmp(m->album, "written") != 0)
		assert_others_back(fx);
	else
		assert_q(fx, "t", "SELECT sha256 IS NULL FROM music_file m JOIN library_file f ON f.id = m.file_id"
			" WHERE f.rel_path LIKE '%/01.mp3'");
	/* Every program's bytes are in a file that still has a name. */
	{
		g_autofree gchar *song = song_path(fx, 1);
		g_autoptr(GBytes) bytes = bytes_of(song);
		gsize size = 0;
		const gchar *text_of = g_bytes_get_data(bytes, &size);

		if (m->call == writer_of_song || m->call == writer_of_temp)
			g_assert_nonnull(memmem(text_of, size, BY_A_WRITER, strlen(BY_A_WRITER)));
	}
}

/* A program keeps the song open: the album waits, three times, and nothing of
 * it is touched; let go of, it is written. */
static void
test_kept_open(Fixture *fx, gconstpointer data)
{
	const gboolean let_go = data != NULL;
	g_autofree gchar *path = NULL;

	ready(fx);
	path = song_path(fx, 2);
	fx->held = open(path, O_WRONLY | O_CLOEXEC);
	g_assert_cmpint(fx->held, >=, 0);
	run_once(fx);
	assert_album(fx, "planned");
	assert_q(fx, "waiting album 1", "SELECT concat_ws(' ', state, waits_for, (SELECT count(*) FROM job WHERE kind ="
		" 'music.tags_run' AND state = 'queued' AND run_at > now() + interval '9 minutes')) FROM music_tag_run");
	/* Not before its time. */
	run_once(fx);
	assert_q(fx, "1", "SELECT run_tries FROM music_tag_album");
	later(fx);
	if (let_go) {
		close(fx->held);
		fx->held = -1;
		run_once(fx);
		assert_written(fx);
		return;
	}
	run_once(fx);
	assert_album(fx, "planned");
	later(fx);
	run_once(fx);
	assert_album(fx, "not_written kept_open");
	assert_names(fx, 1, "O - -");
	assert_names(fx, 2, "O - -");
	g_assert_null(strstr(fx->points->str, "begun"));
}

/* A scan asks for its disk's lock while an album is written. */
static void
scan_waits(Fixture *fx)
{
	assert_q(fx, "f", "SELECT pg_try_advisory_lock(hashtext('axis.library.volume'), id::integer) FROM volume");
}

/* The scan of the disk goes first: its album waits, with no file touched. */
static void
test_scan_lock(Fixture *fx, gconstpointer data)
{
	g_autofree gchar *volume = NULL;
	g_autoptr(GError) error = NULL;
	const gchar *params[1];
	AxisDbConn *conn;

	(void)data;
	ready(fx);
	volume = axis_test_library_q(fx->t, "SELECT id FROM volume");
	params[0] = volume;
	conn = axis_db_pool_acquire(fx->t->pool, &error);
	g_assert_no_error(error);
	g_assert_true(axis_db_conn_exec(conn, "SELECT pg_advisory_lock(" AXIS_LIBRARY_VOLUME_LOCK_KEY ")", 1, params, NULL,
	        &error));
	axis_db_conn_note_session_lock(conn);
	run_once(fx);
	assert_album(fx, "planned");
	assert_names(fx, 1, "O - -");
	g_assert_cmpstr(fx->points->str, ==, "");
	/* And a scan waits for the album while it is written. */
	g_assert_true(axis_db_conn_unlock(conn, "SELECT pg_advisory_unlock(" AXIS_LIBRARY_VOLUME_LOCK_KEY ")", 1, params,
	        &error));
	later(fx);
	at(fx, "exchanged", NULL, scan_waits, 0, FALSE);
	run_once(fx);
	assert_written(fx);
	/* Both are given back. */
	{
		g_autoptr(AxisDbResult) row = NULL;
		gboolean free_now = FALSE;

		g_assert_true(axis_db_conn_exec(conn, "SELECT pg_try_advisory_lock(" AXIS_LIBRARY_VOLUME_LOCK_KEY ")", 1, params,
		        &row, &error));
		g_assert_true(axis_db_result_get_boolean(row, 0, 0, &free_now));
		g_assert_true(free_now);
		g_assert_true(axis_db_conn_unlock(conn, "SELECT pg_advisory_unlock(" AXIS_LIBRARY_VOLUME_LOCK_KEY ")", 1, params,
		        &error));
	}
	axis_db_pool_release(fx->t->pool, conn);
}

/* A program opens the song in the middle of the new file's write: the write
 * stops at the next look, not at its end. */
static void
writer_at_copy(
	gpointer     data,
	const gchar *step
){
	Fixture *fx = data;

	if (strcmp(step, "copied") != 0)
		return;
	fx->copies++;
	if (fx->copies != 2)
		return;
	writer_of_song(fx);
	if (fx->outlast) {
		g_autofree gchar *limit = NULL;

		g_assert_true(g_file_get_contents("/proc/sys/fs/lease-break-time", &limit, NULL, NULL));
		g_usleep((gulong)(g_ascii_strtoull(limit, NULL, 10) + 3) * G_USEC_PER_SEC);
		end_writers(fx);
	}
}

static void
test_lease_looked(Fixture *fx, gconstpointer data)
{
	(void)data;
	put_songs(fx, 40000);
	make_album(fx);
	plan(fx);
	confirm(fx, NULL);
	fx->outlast = data != NULL;
	axis_music_set_tag_hooks_for_test(fx->music, AXIS_MUSIC_TAG_TAMPER_NONE, writer_at_copy, fx);
	run_once(fx);
	end_writers(fx);
	assert_album(fx, "put_back opened_during");
	assert_names(fx, 1, "O+ - -");
	assert_names(fx, 2, "O - -");
	/* (Of the 16 MB, a megabyte or two after the look.) */
	g_assert_cmpuint(fx->copies, <=, 3);
}

/* A flush that fails is an error of the disk: the file stops where it is, and
 * the album is put back once its disk may be looked at again. */
static void
fail_flush(Fixture *fx)
{
	struct stat st;

	g_assert_cmpint(g_stat(fx->folder, &st), ==, 0);
	axis_volume_write_test_fail_sync_of(st.st_ino);
}

static void
fail_file_flush(Fixture *fx)
{
	(void)fx;
	axis_volume_write_test_fail_file_sync(TRUE);
}

static void
no_exchange(Fixture *fx)
{
	(void)fx;
	axis_volume_write_test_no_exchange(TRUE);
}

typedef struct
{
	const gchar *name;
	const gchar *point;
	void       (*call)(Fixture *fx);
	const gchar *code;
	const gchar *names;	/* until the disk is looked at again */
	const gchar *never;	/* a point that is not passed */
} Fault;

static const Fault faults[] = {
	{ "failed-flush", "exchanging", fail_flush, "flush_failed", "W O O", "exchanged" },
	{ "failed-flush-link", "linking", fail_flush, "flush_failed", "O W O", "link-made" },
	{ "failed-flush-attributes", "owned", fail_file_flush, "flush_failed", "O W -", "ready" },
	{ "no-exchange", "exchanging", no_exchange, "no_exchange", "O W O", "swapped" },
};

static void
test_fault(Fixture *fx, gconstpointer data)
{
	const Fault *fault = data;
	g_autofree gchar *putting = g_strdup_printf("putting_back %s", fault->code);
	g_autofree gchar *back = g_strdup_printf("put_back %s", fault->code);

	ready(fx);
	at(fx, fault->point, NULL, fault->call, 0, FALSE);
	axis_test_log_allow(G_LOG_LEVEL_WARNING, "storage: a new file has its final name, but its folder could not be flushed*");
	run_once(fx);
	axis_volume_write_test_fail_sync_of(0);
	axis_volume_write_test_fail_file_sync(FALSE);
	axis_volume_write_test_no_exchange(FALSE);
	assert_album(fx, putting);
	assert_names(fx, 1, fault->names);
	assert_not_passed(fx, fault->never);
	assert_q(fx, "waiting album", "SELECT concat_ws(' ', state, waits_for) FROM music_tag_run");
	later(fx);
	run_once(fx);
	assert_album(fx, back);
	assert_names(fx, 1, strcmp(fault->names, "W O O") == 0 ? "O - W" : "O - -");
	assert_others_back(fx);
}

/* The original's label of SELinux, where the system has it. */
static void
test_label(Fixture *fx, gconstpointer data)
{
	static const gchar other[] = "unconfined_u:object_r:public_content_t:s0";
	g_autofree gchar *path = NULL;
	gchar had[256] = "";

	(void)data;
	put_songs(fx, 12);
	path = song_path(fx, 1);
	if (getxattr(path, "security.selinux", had, sizeof(had) - 1) <= 0 ||
	    setxattr(path, "security.selinux", other, sizeof(other), 0) != 0) {
		g_test_skip("no label of SELinux can be set here");
		return;
	}
	make_album(fx);
	plan(fx);
	confirm(fx, NULL);
	run_once(fx);
	assert_album(fx, "put_back attributes_not_kept");
	assert_names(fx, 1, "O - -");
}

/* Keep each file's date. */
static void
test_keep_date(Fixture *fx, gconstpointer data)
{
	const AxisMusicFixAsk ask = { ALL_GROUPS, FALSE, data != NULL, -1, -1 };
	const struct timespec old[2] = { { 1500000000, 0 }, { 1500000000, 123456789 } };
	guint i;

	put_songs(fx, 12);
	for (i = 1; i <= SONGS; i++) {
		g_autofree gchar *path = song_path(fx, i);

		g_assert_cmpint(utimensat(AT_FDCWD, path, old, 0), ==, 0);
	}
	make_album(fx);
	plan(fx);
	confirm(fx, &ask);
	run_once(fx);
	assert_written(fx);
	for (i = 1; i <= SONGS; i++) {
		g_autofree gchar *path = song_path(fx, i);
		struct stat st;

		g_assert_cmpint(g_stat(path, &st), ==, 0);
		g_assert_cmpint(st.st_mtim.tv_sec == 1500000000 && st.st_mtim.tv_nsec == 123456789, ==, data != NULL);
	}
}

/* Fix tags is switched off, or the run stopped, while an album is in hand. */
static void
test_while_off(Fixture *fx, gconstpointer data)
{
	const gchar *how = data;
	g_autoptr(GError) error = NULL;

	ready(fx);
	at(fx, strcmp(how, "whole") == 0 ? "end" : "exchanged", NULL, NULL, strcmp(how, "whole") == 0 ? 0 : 1, TRUE);
	run_until_crash(fx);
	if (strcmp(how, "stop") == 0)
		g_assert_true(axis_music_fix_run_stop(fx->music, axis_test_library_n(fx->t, "SELECT id FROM music_tag_run"),
		        &error));
	else
		set_on(fx, "false");
	g_assert_no_error(error);
	run_once(fx);
	if (strcmp(how, "off") == 0) {
		assert_album(fx, "put_back switched_off");
		assert_names(fx, 1, "O - W");
		assert_names(fx, 2, "O - W");
		assert_names(fx, 3, "O - -");
		assert_q(fx, "stopped", "SELECT state FROM music_tag_run");
	} else {
		assert_album(fx, "written");
		assert_names(fx, 3, "W - O");
	}
}

/* A read-only song: the album is not written, unless a person asks for the
 * files that Axis can write. */
static void
test_what_can(Fixture *fx, gconstpointer data)
{
	static const AxisMusicFixAsk whole = { ALL_GROUPS, FALSE, FALSE, -1, -1 };
	static const AxisMusicFixAsk partial = { ALL_GROUPS, TRUE, FALSE, -1, -1 };
	g_auto(AxisMusicFixBatch) batch = { 0 };
	g_autofree gchar *path = NULL;

	(void)data;
	put_songs(fx, 12);
	path = song_path(fx, 2);
	g_assert_cmpint(g_chmod(path, 0444), ==, 0);
	make_album(fx);
	plan(fx);
	set_on(fx, "true");
	g_assert_true(axis_music_fix_batch(fx->music, fx->plan, &whole, &batch, NULL));
	g_assert_cmpuint(batch.albums, ==, 0);
	confirm(fx, &partial);
	if (data != NULL) {
		/* The yes did not say so. */
		sql(fx, "UPDATE music_tag_run SET partial = false");
		run_once(fx);
		assert_album(fx, "not_written changed_since_plan");
		assert_names(fx, 1, "O - -");
		return;
	}
	run_once(fx);
	assert_album(fx, "written");
	assert_names(fx, 1, "W - O");
	assert_names(fx, 2, "O - -");
	assert_names(fx, 3, "W - O");
}

/* A group that was not ticked is as it was in the file, and what Axis never
 * writes is there byte for byte. */
static void
test_unticked(Fixture *fx, gconstpointer data)
{
	const AxisMusicFixAsk ask = { 1u << AXIS_MUSIC_FIX_GROUP_TRACK, FALSE, FALSE, -1, -1 };
	guint i;

	(void)data;
	put_songs(fx, 12);
	make_album(fx);
	plan(fx);
	confirm(fx, &ask);
	run_once(fx);
	assert_written(fx);
	for (i = 1; i <= SONGS; i++) {
		g_autofree gchar *path = song_path(fx, i);
		g_autofree gchar *track = g_strdup_printf("%u/3", i);
		g_autoptr(GBytes) bytes = bytes_of(path);
		const gchar *a = g_bytes_get_data(bytes, NULL);

		g_assert_nonnull(memmem(a, 600, track, 3));
		g_assert_nonnull(memmem(a, 600, "Old Album", 9));
		g_assert_null(memmem(a, 600, "Copperfen Nights", 16));
		g_assert_null(memmem(a, 600, "MusicBrainz", 11));
		g_assert_nonnull(memmem(a, 600, "Folk", 4));
		g_assert_nonnull(memmem(a, 600, "Quiet evening", 13));
	}
}

/* Recognition, on another connection, holds the folder and asks for the album
 * while a file is recorded: neither fails. */
static gpointer
recognition(gpointer data)
{
	Fixture *fx = data;
	g_autoptr(GError) error = NULL;
	AxisDbConn *conn = axis_db_pool_acquire(fx->t->pool, &error);
	guint i;

	g_assert_no_error(error);
	g_assert_true(axis_db_conn_begin(conn, &error));
	g_assert_true(axis_db_conn_exec(conn, "SELECT id FROM music_disk_unit FOR UPDATE", 0, NULL, NULL, &error));
	g_atomic_int_set(&fx->locked, 1);
	/* (Until the run waits for it.) */
	for (i = 0; i < 1000; i++) {
		g_autoptr(AxisDbResult) row = NULL;
		gboolean waits = FALSE;

		g_assert_true(axis_db_conn_exec(conn, "SELECT EXISTS (SELECT 1 FROM pg_locks l JOIN pg_database d"
			" ON d.oid = l.database OR l.database IS NULL WHERE NOT l.granted AND d.datname = current_database())", 0,
			NULL, &row, &error));
		if (axis_db_result_get_boolean(row, 0, 0, &waits) && waits)
			break;
		g_usleep(10000);
	}
	g_assert_cmpuint(i, <, 1000);
	g_atomic_int_set(&fx->locked,
		axis_db_conn_exec(conn, "SELECT id FROM music_album FOR UPDATE", 0, NULL, NULL, &error) ? 2 : 3);
	(void)axis_db_conn_commit(conn, NULL);
	axis_db_pool_release(fx->t->pool, conn);
	return NULL;
}

static void
start_recognition(Fixture *fx)
{
	fx->thread = g_thread_new("recognition", recognition, fx);
	while (g_atomic_int_get(&fx->locked) == 0)
		g_usleep(1000);
}

static void
test_recognition(Fixture *fx, gconstpointer data)
{
	(void)data;
	ready(fx);
	at(fx, "placed", NULL, start_recognition, 0, FALSE);
	run_once(fx);
	g_thread_join(fx->thread);
	g_assert_cmpint(g_atomic_int_get(&fx->locked), ==, 2);
	assert_written(fx);
}

/* An original with its second name in the recycle folder is Axis's own: it goes
 * to the recovery, and no comparison counts its names meanwhile. */
static void
test_own_link(Fixture *fx, gconstpointer data)
{
	g_autoptr(GError) error = NULL;
	const gint64 album = 1;
	gint64 other = 0;

	(void)data;
	ready(fx);
	crash_at(fx, "linked");
	assert_names(fx, 1, "O W O");
	(void)axis_music_fix_plan(fx->music, AXIS_MUSIC_FIX_SCOPE_ALBUM, axis_test_library_n(fx->t, "SELECT id FROM music_album"
		" LIMIT %" G_GINT64_FORMAT, album), "alice", &other, &error);
	g_clear_error(&error);
	assert_q(fx, "1", "SELECT count(*) FROM music_tag_album WHERE state = 'writing'");
	run_once(fx);
	assert_written(fx);
	assert_q(fx, "0", "SELECT count(*) FROM music_tag_file WHERE reason = 'hard_link'");
}

/* The original is written into between the album's last file and its end. */
static void
test_changed_before_end(Fixture *fx, gconstpointer data)
{
	(void)data;
	ready(fx);
	fx->target = 2;
	at(fx, "end", "O", NULL, 0, FALSE);
	run_once(fx);
	assert_album(fx, "put_back changed_during");
	assert_names(fx, 1, "O - W");
	assert_names(fx, 2, "O+ - -");
	assert_names(fx, 3, "O - W");
}

/* Another program's write into a song that Axis wrote is never put aside: not
 * when the album is put back later, nor when the program opens it at the
 * moment of the exchange, nor when Axis ends right after that. */
static void
test_put_back_changed(Fixture *fx, gconstpointer data)
{
	const gchar *how = data;

	ready(fx);
	fx->tamper = AXIS_MUSIC_TAG_TAMPER_AUDIO_BYTE;
	if (strcmp(how, "before") == 0)
		at(fx, "done", "W", spoil, 1, FALSE);
	else
		at(fx, "done", NULL, spoil, 1, FALSE);
	if (g_str_has_prefix(how, "emptied")) {
		fx->target = 2;
		at(fx, strcmp(how, "emptied before") == 0 ? "undoing" : "undone-exchanged", NULL, truncate_written, 0, FALSE);
	} else if (strcmp(how, "before") != 0) {
		/* (Last written first: song 2 is put back first.) */
		fx->target = 2;
		at(fx, "undone-exchanged", NULL, strcmp(how, "during") == 0 ? writer_of_recycled : NULL, 0,
			g_str_has_prefix(how, "crash"));
	}
	if (g_str_has_prefix(how, "crash")) {
		run_until_crash(fx);
		act(fx, 'W');
		if (strcmp(how, "crash, restart") == 0)
			act(fx, 'B');
	}
	run_once(fx);
	end_writers(fx);
	assert_names(fx, fx->target, "W+ - O");
	assert_names(fx, 3 - fx->target, "O - W");
	assert_names(fx, 3, "O - -");
	assert_album(fx, "part_written proof_audio");
	assert_outcome(fx, fx->target, strcmp(how, "during") == 0 || strcmp(how, "emptied after") == 0 ?
		"settled opened_during" : "settled changed_since");
	/* The original has no end of its period until a person chooses. */
	assert_q(fx, "1", "SELECT count(*) FROM import_recycle c JOIN music_tag_file t ON t.recycle_id = c.id WHERE c.state ="
		" 'kept' AND c.remove_after IS NULL AND t.original_until IS NULL AND t.step = 'settled'");
	assert_q(fx, "1", "SELECT count(*) FROM music_event WHERE text LIKE '%part written: 1 of its files does not%'");
}

/* The room on the disk, the hours, and another action on the album's files:
 * each is looked at before anything is touched. */
static void
test_before(Fixture *fx, gconstpointer data)
{
	const gchar *what = data;
	g_autoptr(GError) error = NULL;
	AxisDbConn *conn = NULL;
	const gint64 album = 1;
	gboolean got = FALSE;

	put_songs(fx, 12);
	make_album(fx);
	plan(fx);
	if (strcmp(what, "hours") == 0) {
		g_autoptr(GDateTime) now = g_date_time_new_now_local();
		const gint minute = g_date_time_get_hour(now) * 60 + g_date_time_get_minute(now);
		const AxisMusicFixAsk ask = { ALL_GROUPS, FALSE, FALSE, (minute + 120) % 1440, (minute + 240) % 1440 };

		confirm(fx, &ask);
	} else {
		confirm(fx, NULL);
	}
	if (strcmp(what, "never-fits") == 0) {
		g_assert_true(axis_settings_set(fx->settings, AXIS_IMPORT_SETTING_FREE_FLOOR, "4000 TB", &error));
		g_assert_no_error(error);
	} else if (strcmp(what, "moving") == 0) {
		const gint64 id = axis_test_library_n(fx->t, "SELECT id FROM music_album LIMIT %" G_GINT64_FORMAT, album);

		conn = axis_db_pool_acquire(fx->t->pool, &error);
		g_assert_true(axis_music_moving_try(conn, id, &got, &error));
		g_assert_true(got);
	}
	run_once(fx);
	assert_names(fx, 1, "O - -");
	g_assert_cmpstr(fx->points->str, ==, "");
	if (strcmp(what, "never-fits") == 0) {
		assert_album(fx, "not_written never_fits");
		assert_q(fx, "done", "SELECT state FROM music_tag_run");
	} else {
		assert_album(fx, "planned");
		assert_q(fx, strcmp(what, "hours") == 0 ? "waiting hours" : "waiting album",
			"SELECT concat_ws(' ', state, waits_for) FROM music_tag_run");
	}
	if (conn != NULL) {
		axis_music_moving_leave(conn, axis_test_library_n(fx->t, "SELECT id FROM music_album LIMIT %" G_GINT64_FORMAT,
			album));
		axis_db_pool_release(fx->t->pool, conn);
		later(fx);
		run_once(fx);
		assert_written(fx);
	}
}

/* The database check: @n files at temporary names that nothing accounts for,
 * the first of which it says @what of. */
static void
assert_unrecorded(
	Fixture     *fx,
	guint        n,
	const gchar *what
){
	g_autoptr(AxisDatabaseCheckReport) report = axis_database_check_run(fx->t->pool, NULL);
	GPtrArray *listed = report->listed[AXIS_DATABASE_CHECK_PARTIAL_FILE_UNRECORDED];

	g_assert_null(report->not_run);
	g_assert_cmpuint(listed->len, ==, n);
	if (what != NULL)
		g_assert_nonnull(strstr(g_ptr_array_index(listed, 0), what));
}

/* A temporary name of an album in hand, or of a song that a person must look
 * at, is accounted for; any other is not called a leftover. */
static void
test_check(Fixture *fx, gconstpointer data)
{
	(void)data;
	ready(fx);
	assert_unrecorded(fx, 0, NULL);
	crash_at(fx, "exchanged");
	assert_unrecorded(fx, 0, NULL);
	act(fx, 'O');
	act(fx, 'W');
	run_once(fx);
	assert_album(fx, "part_written both_changed");
	assert_names(fx, 1, "W+ O+ O+");
	assert_unrecorded(fx, 0, NULL);
	sql(fx, "UPDATE music_tag_file SET step = 'given_up' WHERE step = 'stuck'");
	assert_unrecorded(fx, 1, "it may be the only copy of a person's song. Do not remove it");
	assert_unrecorded(fx, 1, "(given_up) named it)");
	sql(fx, "DELETE FROM music_tag_plan");
	assert_unrecorded(fx, 1, "it may be the only copy of a person's song. Do not remove it");
}

/* A run that has no job is given one. */
static void
test_wake(Fixture *fx, gconstpointer data)
{
	g_autoptr(GError) error = NULL;

	(void)data;
	put_songs(fx, 12);
	make_album(fx);
	g_assert_true(axis_music_fix_run_wake(fx->music, &error));
	assert_q(fx, "0", "SELECT count(*) FROM job WHERE kind = 'music.tags_run'");
	plan(fx);
	confirm(fx, NULL);
	g_assert_true(axis_music_fix_run_wake(fx->music, &error));
	assert_q(fx, "1", "SELECT count(*) FROM job WHERE kind = 'music.tags_run'");
	sql(fx, "UPDATE job SET state = 'failed', finished_at = now()");
	g_assert_true(axis_music_fix_run_wake(fx->music, &error));
	g_assert_no_error(error);
	assert_q(fx, "1", "SELECT count(*) FROM job WHERE kind = 'music.tags_run' AND state = 'queued'");
}

/* ── The reviewer's attacks (pull requests 266 and 267) ─────────── */

/* The disk loses Axis's file when the power goes in the middle of an undo:
 * after its exchange ("undone-exchanged"), or before ("undoing").  The
 * original is whole, and is the song. */
static void
test_attack_undo_damaged(Fixture *fx, gconstpointer data)
{
	const gboolean as_noted = strcmp(data, "undone-exchanged, noted") != 0;

	ready(fx);
	fx->tamper = AXIS_MUSIC_TAG_TAMPER_AUDIO_BYTE;
	at(fx, "done", NULL, spoil, 1, FALSE);
	fx->target = 2;
	at(fx, as_noted ? data : "undone-exchanged", NULL, NULL, 0, TRUE);
	run_until_crash(fx);
	/* (The undo's own exchange changed the times that Axis noted.) */
	act(fx, as_noted ? 'd' : 'D');
	act(fx, 'B');
	run_once(fx);
	assert_names(fx, 1, "O - W");
	assert_names(fx, 2, "O - W+");
	assert_outcome(fx, 2, "undone damaged");
	assert_album(fx, "put_back proof_audio");
}

static void
switch_off(Fixture *fx)
{
	set_on(fx, "false");
}

static void
press_stop(Fixture *fx)
{
	g_autoptr(GError) error = NULL;

	g_assert_true(axis_music_fix_run_stop(fx->music, axis_test_library_n(fx->t, "SELECT id FROM music_tag_run"), &error));
	g_assert_no_error(error);
}

/* Fix tags goes off, or Stop is pressed, while the album's checks are made:
 * nothing of it was begun, so nothing of it is written. */
static void
test_attack_off_during_checks(Fixture *fx, gconstpointer data)
{
	ready(fx);
	at(fx, "checked", NULL, data != NULL ? press_stop : switch_off, 0, FALSE);
	run_once(fx);
	assert_names(fx, 1, "O - -");
	assert_names(fx, 2, "O - -");
	assert_names(fx, 3, "O - -");
	assert_album(fx, "planned");
	assert_q(fx, "stopped 0", "SELECT concat_ws(' ', state, (SELECT count(*) FROM music_tag_album WHERE run_id IS NOT NULL))"
		" FROM music_tag_run");
}

/* A program changes the new file between its read-back and its lease, with as
 * many bytes as before. */
static void
flip_temp(Fixture *fx)
{
	g_autofree gchar *path = temp_path(fx, 1);
	const gint fd = open(path, O_RDWR | O_CLOEXEC);
	struct stat st;

	g_assert_cmpint(fd, >=, 0);
	g_assert_cmpint(fstat(fd, &st), ==, 0);
	g_assert_cmpint(pwrite(fd, "DAMAGED!", 8, st.st_size - 200), ==, 8);
	close(fd);
}

/* And gives it its old modification time. */
static void
flip_temp_and_date(Fixture *fx)
{
	g_autofree gchar *path = temp_path(fx, 1);
	struct stat st;

	g_assert_cmpint(g_stat(path, &st), ==, 0);
	flip_temp(fx);
	g_assert_cmpint(utimensat(AT_FDCWD, path, (const struct timespec[2]){ st.st_atim, st.st_mtim }, 0), ==, 0);
}

static void
test_attack_unproven_new_file(Fixture *fx, gconstpointer data)
{
	ready(fx);
	at(fx, "written", NULL, data != NULL ? flip_temp_and_date : flip_temp, 0, FALSE);
	run_once(fx);
	assert_names(fx, 1, "O - -");
	assert_album(fx, "put_back new_file_opened");
}

/* Both files were written into after the temporary name went. */
static void
test_attack_both_changed_late(Fixture *fx, gconstpointer data)
{
	(void)data;
	ready(fx);
	crash_at(fx, "unlinked");
	act(fx, 'O');
	act(fx, 'W');
	run_once(fx);
	assert_names(fx, 1, "W+ - O+");
	assert_outcome(fx, 1, "stuck both_changed");
}

/* A song begun again after a restart, and Axis ends once more, in this boot:
 * a program's write is no damage. */
static void
test_attack_stale_boot(Fixture *fx, gconstpointer data)
{
	ready(fx);
	crash_at(fx, "written");
	act(fx, 'B');
	crash_at(fx, "swapped");
	act(fx, data != NULL ? 'e' : 'W');
	run_once(fx);
	assert_names(fx, 1, "W+ - O");
}

/* A field that is kept in every album since the yes. */
static void
keep_every(Fixture *fx)
{
	g_autoptr(GError) error = NULL;

	g_assert_true(axis_settings_set(fx->settings, AXIS_MUSIC_SETTING_FIX_TAGS_KEEP, "date", &error));
	g_assert_no_error(error);
}

static void
test_attack_keep_every(Fixture *fx, gconstpointer data)
{
	(void)data;
	ready(fx);
	keep_every(fx);
	run_once(fx);
	assert_names(fx, 1, "O - -");
	assert_album(fx, "not_written changed_since_plan");
}

static void
read_only_on(Fixture *fx)
{
	g_autoptr(GError) error = NULL;

	g_assert_true(axis_settings_set(fx->t->settings, AXIS_STORAGE_SETTING_READ_ONLY, "true", &error));
	g_assert_no_error(error);
}

/* Storage goes read-only in the middle of a file: no name moves until it is
 * writable again, and then the album ends. */
static void
test_attack_read_only_middle(Fixture *fx, gconstpointer data)
{
	g_autoptr(GError) error = NULL;
	g_autofree gchar *before = NULL;
	g_autofree gchar *after = NULL;

	ready(fx);
	at(fx, data, NULL, read_only_on, 0, FALSE);
	run_once(fx);
	before = names_of(fx, 1);
	g_test_message("with storage read-only: %s", before);
	later(fx);
	run_once(fx);
	after = names_of(fx, 1);
	g_assert_cmpstr(after, ==, before);
	g_assert_true(axis_settings_set(fx->t->settings, AXIS_STORAGE_SETTING_READ_ONLY, "false", &error));
	later(fx);
	run_once(fx);
	assert_q(fx, "t", "SELECT state IN ('written', 'put_back') FROM music_tag_album");
}

/* Axis ends between the removal of the original's recycle name and the record
 * of it, going back: the recycle row names no file any more. */
static void
test_attack_recycle_row_left(Fixture *fx, gconstpointer data)
{
	(void)data;
	ready(fx);
	at(fx, "exchanged", "c", NULL, 0, FALSE);
	crash_at(fx, "backed");
	act(fx, 'r');
	run_once(fx);
	assert_names(fx, 1, "O - -");
	assert_q(fx, "0", "SELECT count(*) FROM import_recycle WHERE state = 'kept' AND how = 'linked'");
}

/* A person renames the album's folder while Axis is down in the middle of the
 * album: Stop must end the run, and the album must not be held for good. */
static void
test_attack_folder_renamed(Fixture *fx, gconstpointer data)
{
	g_autofree gchar *moved = g_strdup_printf("%s, renamed", fx->folder);
	guint i;

	(void)data;
	ready(fx);
	crash_at(fx, "exchanged");
	g_assert_cmpint(g_rename(fx->folder, moved), ==, 0);
	press_stop(fx);
	for (i = 0; i < 5; i++) {
		later(fx);
		run_once(fx);
	}
	assert_q(fx, "stopped", "SELECT concat_ws(' ', state, waits_for) FROM music_tag_run");
	assert_q(fx, "f", "SELECT state IN ('writing', 'putting_back') FROM music_tag_album");
}

/* The album is left for a person: its names as they were, and its originals
 * held, and another run may begin. */
static void
assert_let_go(Fixture *fx)
{
	assert_q(fx, "stopped", "SELECT concat_ws(' ', state, waits_for) FROM music_tag_run");
	assert_album(fx, "part_written not_reached");
	assert_outcome(fx, 1, "stuck not_reached");
	assert_outcome(fx, 2, "-");
	assert_q(fx, "t", "SELECT said LIKE '01.mp3: %music/" FOLDER "/01.mp3 and at music/" FOLDER "/.axis-partial-2%, and at"
		" .axis-recycle/%/01.mp3, which%' FROM music_tag_file WHERE step = 'stuck'");
	assert_q(fx, "1", "SELECT count(*) FROM import_recycle c JOIN music_tag_file t ON t.recycle_id = c.id WHERE c.state ="
		" 'kept' AND c.remove_after IS NULL AND t.original_until IS NULL");
	assert_q(fx, "1", "SELECT count(*) FROM music_event WHERE text LIKE '%could not be reached: 1 of them may have%'");
}

/* The folder, or the library folder's row, is gone.  Without a person's stop
 * the album waits as long as it takes; a switch that went off is one. */
static void
test_attack_gone(Fixture *fx, gconstpointer data)
{
	const gchar *how = data;
	g_autofree gchar *moved = g_strdup_printf("%s, renamed", fx->folder);
	guint i;

	ready(fx);
	crash_at(fx, "exchanged");
	g_assert_cmpint(g_rename(fx->folder, moved), ==, 0);
	if (strcmp(how, "off") == 0)
		set_on(fx, "false");
	for (i = 0; i < 5; i++) {
		later(fx);
		run_once(fx);
	}
	if (strcmp(how, "off") != 0) {
		assert_q(fx, "waiting album", "SELECT concat_ws(' ', state, waits_for) FROM music_tag_run");
		/* (An error of the disk puts the album back, once it can be.) */
		assert_album(fx, "putting_back disk_error");
		g_assert_cmpint(g_rename(moved, fx->folder), ==, 0);
		later(fx);
		run_once(fx);
		assert_album(fx, "put_back disk_error");
		assert_names(fx, 1, "O - W");
		return;
	}
	assert_let_go(fx);
	g_assert_cmpint(g_rename(moved, fx->folder), ==, 0);
	assert_names(fx, 1, "W O O");
	assert_unrecorded(fx, 0, NULL);
}

/* Read-only storage is a setting, not a disk that is gone: a stopped run keeps
 * its album until it is off again. */
static void
test_attack_stop_read_only(Fixture *fx, gconstpointer data)
{
	g_autoptr(GError) error = NULL;
	guint i;

	(void)data;
	ready(fx);
	crash_at(fx, "exchanged");
	read_only_on(fx);
	press_stop(fx);
	for (i = 0; i < 5; i++) {
		later(fx);
		run_once(fx);
	}
	assert_album(fx, "writing");
	g_assert_true(axis_settings_set(fx->t->settings, AXIS_STORAGE_SETTING_READ_ONLY, "false", &error));
	later(fx);
	run_once(fx);
	assert_album(fx, "written");
	assert_q(fx, "stopped", "SELECT state FROM music_tag_run");
}

/* A program opened the song at the moment of the exchange, and Axis and then
 * the system ended: its write is no damage, though Axis noted no time. */
static void
test_attack_opened_unnoted(Fixture *fx, gconstpointer data)
{
	(void)data;
	ready(fx);
	at(fx, "swapped", NULL, writer_of_song, 0, FALSE);
	crash_at(fx, "exchanged");
	end_writers(fx);
	act(fx, 'B');
	assert_q(fx, "t", "SELECT placed_ctime_ns IS NULL FROM music_tag_file WHERE rel_path LIKE '%/01.mp3'");
	run_once(fx);
	assert_names(fx, 1, "W+ - O");
	assert_album(fx, "written");
}

/* Axis's file is emptied, by a program that opens it for reading, at the end
 * of its proof: its name stays, for a person. */
static void
test_attack_emptied_at_proof(Fixture *fx, gconstpointer data)
{
	(void)data;
	ready(fx);
	at(fx, "exchanged", "c", NULL, 0, FALSE);
	crash_at(fx, "back-unrecycled");
	at(fx, "proved", NULL, truncate_written, 0, FALSE);
	run_once(fx);
	assert_names(fx, 1, "O W+ -");
	assert_album(fx, "writing");
	later(fx);
	run_once(fx);
	assert_names(fx, 1, "O W+ -");
	assert_outcome(fx, 1, "stuck new_file_opened");
}

/* No original loses its temporary name before the disk was flushed whole. */
static void
test_flush_at_end(Fixture *fx, gconstpointer data)
{
	(void)data;
	ready(fx);
	fx->flush_error = EIO;
	run_once(fx);
	g_assert_cmpint(fx->flushes, ==, 1);
	assert_names(fx, 1, "W O O");
	assert_names(fx, 3, "W O O");
	assert_album(fx, "writing");
	assert_not_passed(fx, "settling");
	later(fx);
	run_once(fx);
	g_assert_cmpint(fx->flushes, ==, 2);
	assert_written(fx);
}

/* Its tags are changed, with as many bytes, between the album's checks and the
 * file's write: only the sum of its tags tells. */
static void
test_tags_changed_late(Fixture *fx, gconstpointer data)
{
	(void)data;
	ready(fx);
	at(fx, "begun", "p", NULL, 0, FALSE);
	run_once(fx);
	assert_names(fx, 1, "O+ - -");
	assert_album(fx, "put_back region_changed");
	assert_others_back(fx);
}

/* A fact of a release that Axis has no value for stays in a person's own file
 * that names no release. */
static void
test_fact_stays(Fixture *fx, gconstpointer data)
{
	guint i;

	(void)data;
	put_songs(fx, 12);
	for (i = 1; i <= SONGS; i++) {
		g_autofree gchar *path = song_path(fx, i);
		g_autoptr(GByteArray) f = g_byte_array_new();
		g_autoptr(GByteArray) b = g_byte_array_new();

		text(f, 3, "TIT2", 0, (const gchar *[]){ "Lantern Song", "Paper Harbour", "Quiet Engine" }[i - 1]);
		text(f, 3, "TALB", 0, "Old Album");
		txxx(f, 3, "ASIN", "B000EXAMPLE");
		id3(b, 3, 0, f);
		mpeg_frames(b, 12, 5 + i);
		g_assert_true(g_file_set_contents(path, (const gchar *)b->data, (gssize)b->len, NULL));
		g_assert_cmpint(g_chmod(path, 0644), ==, 0);
	}
	make_album(fx);
	plan(fx);
	assert_q(fx, "0", "SELECT count(*) FROM music_tag_change WHERE action = 'removed'");
	confirm(fx, NULL);
	run_once(fx);
	assert_written(fx);
	for (i = 1; i <= SONGS; i++) {
		g_autofree gchar *path = song_path(fx, i);
		g_autoptr(GBytes) bytes = bytes_of(path);

		g_assert_nonnull(memmem(g_bytes_get_data(bytes, NULL), 1200, "B000EXAMPLE", 11));
	}
}

/* The room that Fix tags holds: the originals of what it wrote, and its own
 * files where it put originals back. */
static void
test_held(Fixture *fx, gconstpointer data)
{
	g_autoptr(GError) error = NULL;
	guint64 held = 0;
	gint64 expected;

	ready(fx);
	fx->tamper = AXIS_MUSIC_TAG_TAMPER_AUDIO_BYTE;
	if (data != NULL)
		at(fx, "done", NULL, spoil, 1, FALSE);
	run_once(fx);
	assert_names(fx, 1, data != NULL ? "O - W" : "W - O");
	expected = axis_test_library_n(fx->t, data != NULL ? "SELECT sum(written_size)::bigint FROM music_tag_file WHERE step ="
		" 'undone'" : "SELECT sum(source_size)::bigint FROM music_tag_file");
	g_assert_cmpint(expected, >, 0);
	g_assert_true(axis_music_fix_held_bytes(fx->music, axis_test_library_n(fx->t, "SELECT id FROM volume"), &held, &error));
	g_assert_no_error(error);
	g_assert_cmpint((gint64)held, ==, expected);
}

/* The share is taken by originals, which nothing removes: the run leaves the
 * album and ends.  It must not wait, since that would be for good. */
static void
test_share_full(Fixture *fx, gconstpointer data)
{
	(void)data;
	ready(fx);
	sql(fx, "INSERT INTO import_recycle (volume_id, original_path, recycle_path, size, inode, how, state, owner_module,"
		" owner_id, owner_items) SELECT f.volume_id, 'music/made-up.mp3', '.axis-recycle/made-up.mp3', 1000000000000000, 1, 'linked',"
		" 'kept', 'music', a.id, '{}' FROM library_file f, music_album a LIMIT 1;"
		"UPDATE music_tag_file SET recycle_id = (SELECT max(id) FROM import_recycle) WHERE id = (SELECT min(id) FROM"
		" music_tag_file)");
	run_once(fx);
	g_assert_cmpstr(fx->points->str, ==, "");
	assert_names(fx, 1, "O - -");
	assert_album(fx, "not_written share_full");
	assert_q(fx, "done", "SELECT state FROM music_tag_run");
	g_assert_nonnull(axis_music_fix_album_reason_words("share_full"));
}

/* ── From the press to the written file ─────────────────────────── */

static gboolean
over(gpointer data)
{
	Fixture *fx = data;

	return axis_test_library_n(fx->t, "SELECT count(*) FROM music_tag_run WHERE state = 'done'") == 1;
}

/* A program that knows nothing of Axis: @length bytes at the end of the file
 * at @path. */
static GBytes *
end_of(
	const gchar *path,
	gsize        length
){
	g_autoptr(GBytes) all = bytes_of(path);

	g_assert_cmpuint(g_bytes_get_size(all), >, length);
	return g_bytes_new_from_bytes(all, g_bytes_get_size(all) - length, length);
}

/*
 * Spec (music): A run starts by a person's yes alone, and what it writes is
 * what the page showed.  One case with all of it: the album's plan leads to
 * the page that confirms; the form that this page has is posted; the job that
 * the press queued runs on the real queue; each song is then a new file with
 * the new tags and the original's audio, and each original is in the recycle
 * folder byte for byte; and the album's page asks whether it looks right.
 */
static void
test_press_to_file(Fixture *fx, gconstpointer data)
{
	static const gchar field[] = "name=\"digest\" value=\"";
	const AxisJobHandlerInfo *handlers = axis_music_get_module()->job_handlers;
	const gsize audio = 12 * 417;
	g_autoptr(AxisJobRegistry) kinds = NULL;
	g_autoptr(AxisJobQueue) jobs = NULL;
	g_autoptr(GError) error = NULL;
	g_autoptr(SoupSession) session = NULL;
	g_autoptr(GString) body = NULL;
	g_autofree gchar *page = NULL;
	g_autofree gchar *path = NULL;
	g_autofree gchar *token = NULL;
	g_autofree gchar *admin = NULL;
	HtmxServer *server = htmx_server_new();
	AxisWebAuth *auth;
	AxisWeb *web;
	AxisTestReply reply;
	const gchar *at_digest;
	guint16 port;
	guint i;

	(void)data;
	put_songs(fx, 12);
	make_album(fx);
	plan(fx);
	set_on(fx, "true");
	g_assert_true(htmx_server_listen_on(server, "127.0.0.1", 0, &error));
	auth = axis_web_auth_new(NULL, "", AXIS_SECURE_COOKIES_AUTO, &error);
	g_assert_no_error(error);
	web = axis_web_new(server, fx->registry, auth);
	g_assert_true(axis_module_registry_set_enabled(fx->registry, AXIS_MUSIC_MODULE_ID, TRUE, &error));
	g_assert_true(htmx_server_start(server, &error));
	g_assert_no_error(error);
	admin = axis_web_auth_open_test_session(auth, "root", AXIS_USER_ROLE_ADMIN);
	port = axis_test_web_port(server);
	session = soup_session_new_with_options("timeout", 30, NULL);

	page = g_strdup_printf("/music/tags/albums/%" G_GINT64_FORMAT, axis_test_library_n(fx->t, "SELECT id FROM music_album"));
	path = g_strdup_printf("/music/tags/plans/%" G_GINT64_FORMAT "/write", fx->plan);
	reply = axis_test_web_request(session, port, "GET", page, admin, NULL, NULL);
	g_assert_cmpuint(reply.status, ==, 200);
	g_assert_nonnull(strstr(reply.body, path));
	axis_test_reply_clear(&reply);
	reply = axis_test_web_request(session, port, "GET", path, admin, NULL, NULL);
	g_assert_cmpuint(reply.status, ==, 200);
	assert_q(fx, "0", "SELECT count(*) FROM music_tag_run");
	/* The form as the page has it: its token, digest and ticks. */
	token = axis_test_web_csrf_token(reply.body);
	g_assert_nonnull(token);
	{
		g_autofree gchar *escaped = g_uri_escape_string(token, NULL, TRUE);

		body = g_string_new("_csrf=");
		g_string_append(body, escaped);
	}
	at_digest = strstr(reply.body, field);
	g_assert_nonnull(at_digest);
	g_string_append_printf(body, "&digest=%.32s", at_digest + strlen(field));
	for (i = 0; i < AXIS_MUSIC_FIX_N_GROUPS; i++) {
		g_autofree gchar *name = g_strdup_printf("tick_%s", axis_music_fix_group_name(i));
		g_autofree gchar *hidden = g_strdup_printf("name=\"%s\" value=\"yes\"", name);

		if (strstr(reply.body, hidden) != NULL)
			g_string_append_printf(body, "&%s=yes", name);
	}
	axis_test_reply_clear(&reply);
	reply = axis_test_web_request(session, port, "POST", path, admin, NULL, body->str);
	g_assert_cmpuint(reply.status, ==, 303);
	g_assert_nonnull(strstr(axis_test_reply_header(&reply, "Location"), "done=write-started"));
	axis_test_reply_clear(&reply);
	assert_names(fx, 1, "O - -");

	/* (plan() compared the album by hand.) */
	sql(fx, "UPDATE job SET state = 'succeeded', finished_at = now() WHERE kind = 'music.tags_compare'");
	kinds = axis_job_registry_new();
	for (i = 0; handlers[i].kind != NULL; i++) {
		if (strcmp(handlers[i].kind, AXIS_MUSIC_FIX_TAGS_KIND) == 0)
			g_assert_true(axis_job_registry_add(kinds, &handlers[i], fx->music, &error));
	}
	jobs = axis_job_queue_new(fx->t->pool, kinds);
	axis_job_queue_set_poll_interval(jobs, 50);
	g_assert_true(axis_job_queue_start(jobs, &error));
	g_assert_no_error(error);
	g_assert_true(axis_test_pump_until(over, fx, AXIS_TEST_WAIT_MS));
	axis_job_queue_stop(jobs, 10000);
	g_assert_true(axis_job_queue_wait_threads(jobs, AXIS_TEST_WAIT_MS));

	assert_written(fx);
	for (i = 1; i <= SONGS; i++) {
		g_autofree gchar *song = song_path(fx, i);
		g_autofree gchar *base = g_path_get_basename(song);
		g_autofree gchar *kept = g_build_filename(fx->recycled, base, NULL);
		g_autoptr(GBytes) now = bytes_of(song);
		g_autoptr(GBytes) original = bytes_of(kept);
		g_autoptr(GBytes) old_audio = NULL;
		g_autoptr(GBytes) new_audio = NULL;

		g_assert_true(g_bytes_equal(original, fx->bytes[i]));
		g_assert_false(g_bytes_equal(now, original));
		old_audio = end_of(kept, audio);
		new_audio = end_of(song, audio);
		g_assert_true(g_bytes_equal(old_audio, new_audio));
		/* (The tag is UTF-16 or Latin-1: the album's id is plain in either.) */
		g_assert_nonnull(memmem(g_bytes_get_data(now, NULL), g_bytes_get_size(now), "MusicBrainz Album Id", 20));
		g_assert_null(memmem(g_bytes_get_data(original, NULL), g_bytes_get_size(original), "MusicBrainz Album Id", 20));
	}
	reply = axis_test_web_request(session, port, "GET", page, admin, NULL, NULL);
	g_assert_nonnull(strstr(reply.body, "Fix tags wrote this album."));
	g_assert_nonnull(strstr(reply.body, "They look right"));
	axis_test_reply_clear(&reply);

	htmx_server_stop(server);
	axis_web_stop(web);
	while (g_main_context_iteration(NULL, FALSE))
		;
	axis_web_free(web);
	axis_web_auth_free(auth);
	g_object_unref(server);
}

/* A plan from before the migration is not offered for a yes. */
static void
test_attack_old_plan(Fixture *fx, gconstpointer data)
{
	static const AxisMusicFixAsk all = { ALL_GROUPS, FALSE, FALSE, -1, -1 };
	g_auto(AxisMusicFixBatch) batch = { 0 };

	(void)data;
	put_songs(fx, 12);
	make_album(fx);
	plan(fx);
	set_on(fx, "true");
	sql(fx, "UPDATE music_tag_file SET track_by = NULL, track_writes = NULL");
	g_assert_true(axis_music_fix_batch(fx->music, fx->plan, &all, &batch, NULL));
	g_assert_cmpuint(batch.albums, ==, 0);
}

/* A case of one of the tables above.  (AXIS_TEST_ADD_DB_CASE() has one place
 * for its data wherever it is written, so that in a loop every case would run
 * with the table's last entry.) */
static void
add_case(
	const gchar    *folder,
	const gchar    *name,
	gconstpointer   data,
	void          (*func)(Fixture *fx, gconstpointer data)
){
	static AxisTestDbCase slots[G_N_ELEMENTS(cells) + G_N_ELEMENTS(meddlers) + G_N_ELEMENTS(stales) +
		G_N_ELEMENTS(faults)];
	static guint n;
	g_autofree gchar *path = g_strconcat(folder, name, NULL);

	g_assert_cmpuint(n, <, G_N_ELEMENTS(slots));
	slots[n].func = func;
	slots[n].data = data;
	g_test_add(path, Fixture, &slots[n], axis_test_db_case_setup, axis_test_db_case_run, axis_test_db_case_teardown);
	n++;
}

int
main(int argc, char **argv)
{
	guint i;

	g_test_init(&argc, &argv, NULL);
	for (i = 0; i < G_N_ELEMENTS(cells); i++)
		add_case("/music/fix/crash/", cells[i].name, &cells[i], test_crash);
	for (i = 0; i < G_N_ELEMENTS(meddlers); i++)
		add_case("/music/fix/", meddlers[i].name, &meddlers[i], test_meddler);
	for (i = 0; i < G_N_ELEMENTS(stales); i++)
		add_case("/music/fix/", stales[i].name, &stales[i], test_stale);
	for (i = 0; i < G_N_ELEMENTS(faults); i++)
		add_case("/music/fix/", faults[i].name, &faults[i], test_fault);
	AXIS_TEST_ADD_DB_CASE("/music/fix/written", Fixture, NULL, test_written);
	AXIS_TEST_ADD_DB_CASE("/music/fix/written-flac", Fixture, "flac", test_written);
	AXIS_TEST_ADD_DB_CASE("/music/fix/rows-kept", Fixture, NULL, test_rows_kept);
	AXIS_TEST_ADD_DB_CASE("/music/fix/never-by-itself", Fixture, NULL, test_never_by_itself);
	AXIS_TEST_ADD_DB_CASE("/music/fix/may-not-write", Fixture, NULL, test_may_not_write);
	AXIS_TEST_ADD_DB_CASE("/music/fix/stored-values", Fixture, NULL, test_stored_values);
	AXIS_TEST_ADD_DB_CASE("/music/fix/whole-album", Fixture, GUINT_TO_POINTER(AXIS_MUSIC_TAG_TAMPER_AUDIO_BYTE),
		test_put_back);
	AXIS_TEST_ADD_DB_CASE("/music/fix/read-back-differs", Fixture, GUINT_TO_POINTER(AXIS_MUSIC_TAG_TAMPER_AFTER_PROOF),
		test_put_back);
	AXIS_TEST_ADD_DB_CASE("/music/fix/write-what-can", Fixture, NULL, test_what_can);
	AXIS_TEST_ADD_DB_CASE("/music/fix/write-what-can-not-asked", Fixture, "not asked", test_what_can);
	AXIS_TEST_ADD_DB_CASE("/music/fix/unticked-group-kept", Fixture, NULL, test_unticked);
	AXIS_TEST_ADD_DB_CASE("/music/fix/never-owned", Fixture, NULL, test_unticked);
	AXIS_TEST_ADD_DB_CASE("/music/fix/kept-open-for-writing", Fixture, NULL, test_kept_open);
	AXIS_TEST_ADD_DB_CASE("/music/fix/lease-wait-ends-job", Fixture, "let go", test_kept_open);
	AXIS_TEST_ADD_DB_CASE("/music/fix/scan-lock-album", Fixture, NULL, test_scan_lock);
	AXIS_TEST_ADD_DB_CASE("/music/fix/lease-looked-during-write", Fixture, NULL, test_lease_looked);
	AXIS_TEST_ADD_DB_CASE("/music/fix/lease-outlasted", Fixture, "outlast", test_lease_looked);
	AXIS_TEST_ADD_DB_CASE("/music/fix/record-beside-recognition", Fixture, NULL, test_recognition);
	AXIS_TEST_ADD_DB_CASE("/music/fix/own-recycle-link", Fixture, NULL, test_own_link);
	AXIS_TEST_ADD_DB_CASE("/music/fix/selinux-label", Fixture, NULL, test_label);
	AXIS_TEST_ADD_DB_CASE("/music/fix/keep-date", Fixture, "keep", test_keep_date);
	AXIS_TEST_ADD_DB_CASE("/music/fix/keep-date-not-asked", Fixture, NULL, test_keep_date);
	AXIS_TEST_ADD_DB_CASE("/music/fix/repairs-while-off", Fixture, "off", test_while_off);
	AXIS_TEST_ADD_DB_CASE("/music/fix/repairs-while-off-whole", Fixture, "whole", test_while_off);
	AXIS_TEST_ADD_DB_CASE("/music/fix/stop-finishes-album", Fixture, "stop", test_while_off);
	AXIS_TEST_ADD_DB_CASE("/music/fix/changed-before-end", Fixture, NULL, test_changed_before_end);
	AXIS_TEST_ADD_DB_CASE("/music/fix/put-back-changed", Fixture, "before", test_put_back_changed);
	AXIS_TEST_ADD_DB_CASE("/music/fix/put-back-opened", Fixture, "during", test_put_back_changed);
	AXIS_TEST_ADD_DB_CASE("/music/fix/crash/putting-back-written", Fixture, "crash", test_put_back_changed);
	AXIS_TEST_ADD_DB_CASE("/music/fix/never-fits", Fixture, "never-fits", test_before);
	AXIS_TEST_ADD_DB_CASE("/music/fix/run-hours", Fixture, "hours", test_before);
	AXIS_TEST_ADD_DB_CASE("/music/fix/run-moving", Fixture, "moving", test_before);
	AXIS_TEST_ADD_DB_CASE("/check/database/fix-temp-names", Fixture, NULL, test_check);
	AXIS_TEST_ADD_DB_CASE("/music/fix/run-wake", Fixture, NULL, test_wake);
	AXIS_TEST_ADD_DB_CASE("/music/fix/attack/undo-exchanged-damaged", Fixture, "undone-exchanged", test_attack_undo_damaged);
	AXIS_TEST_ADD_DB_CASE("/music/fix/attack/undoing-damaged", Fixture, "undoing", test_attack_undo_damaged);
	AXIS_TEST_ADD_DB_CASE("/music/fix/attack/off-during-checks", Fixture, NULL, test_attack_off_during_checks);
	AXIS_TEST_ADD_DB_CASE("/music/fix/attack/stop-during-checks", Fixture, "stop", test_attack_off_during_checks);
	AXIS_TEST_ADD_DB_CASE("/music/fix/attack/unproven-new-file", Fixture, NULL, test_attack_unproven_new_file);
	AXIS_TEST_ADD_DB_CASE("/music/fix/attack/unproven-new-file-date", Fixture, "date", test_attack_unproven_new_file);
	AXIS_TEST_ADD_DB_CASE("/music/fix/attack/both-changed-late", Fixture, NULL, test_attack_both_changed_late);
	AXIS_TEST_ADD_DB_CASE("/music/fix/attack/stale-boot", Fixture, NULL, test_attack_stale_boot);
	AXIS_TEST_ADD_DB_CASE("/music/fix/attack/stale-boot-date", Fixture, "date", test_attack_stale_boot);
	AXIS_TEST_ADD_DB_CASE("/music/fix/attack/keep-every", Fixture, NULL, test_attack_keep_every);
	AXIS_TEST_ADD_DB_CASE("/music/fix/attack/read-only-ready", Fixture, "ready", test_attack_read_only_middle);
	AXIS_TEST_ADD_DB_CASE("/music/fix/attack/read-only-linked", Fixture, "linked", test_attack_read_only_middle);
	AXIS_TEST_ADD_DB_CASE("/music/fix/attack/read-only-exchanged", Fixture, "exchanged", test_attack_read_only_middle);
	AXIS_TEST_ADD_DB_CASE("/music/fix/attack/recycle-row-left", Fixture, NULL, test_attack_recycle_row_left);
	AXIS_TEST_ADD_DB_CASE("/music/fix/attack/folder-renamed", Fixture, NULL, test_attack_folder_renamed);
	AXIS_TEST_ADD_DB_CASE("/music/fix/attack/folder-renamed-off", Fixture, "off", test_attack_gone);
	AXIS_TEST_ADD_DB_CASE("/music/fix/attack/folder-comes-back", Fixture, "back", test_attack_gone);
	AXIS_TEST_ADD_DB_CASE("/music/fix/attack/stop-read-only", Fixture, NULL, test_attack_stop_read_only);
	AXIS_TEST_ADD_DB_CASE("/music/fix/attack/undo-exchanged-damaged-noted", Fixture, "undone-exchanged, noted",
		test_attack_undo_damaged);
	AXIS_TEST_ADD_DB_CASE("/music/fix/attack/opened-unnoted", Fixture, NULL, test_attack_opened_unnoted);
	AXIS_TEST_ADD_DB_CASE("/music/fix/attack/emptied-at-proof", Fixture, NULL, test_attack_emptied_at_proof);
	AXIS_TEST_ADD_DB_CASE("/music/fix/put-back-emptied-before", Fixture, "emptied before", test_put_back_changed);
	AXIS_TEST_ADD_DB_CASE("/music/fix/put-back-emptied-after", Fixture, "emptied after", test_put_back_changed);
	AXIS_TEST_ADD_DB_CASE("/music/fix/crash/putting-back-written-restart", Fixture, "crash, restart", test_put_back_changed);
	AXIS_TEST_ADD_DB_CASE("/music/fix/flush-at-end", Fixture, NULL, test_flush_at_end);
	AXIS_TEST_ADD_DB_CASE("/music/fix/tags-changed-late", Fixture, NULL, test_tags_changed_late);
	AXIS_TEST_ADD_DB_CASE("/music/fix/release-fact-stays", Fixture, NULL, test_fact_stays);
	AXIS_TEST_ADD_DB_CASE("/music/fix/held-originals", Fixture, NULL, test_held);
	AXIS_TEST_ADD_DB_CASE("/music/fix/held-put-back", Fixture, "put back", test_held);
	AXIS_TEST_ADD_DB_CASE("/music/fix/share-full", Fixture, NULL, test_share_full);
	AXIS_TEST_ADD_DB_CASE("/music/fix/press-to-file", Fixture, NULL, test_press_to_file);
	AXIS_TEST_ADD_DB_CASE("/music/fix/attack/old-plan", Fixture, NULL, test_attack_old_plan);
	return g_test_run();
}
