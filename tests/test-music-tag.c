/*
 * test-music-tag.c - Axis's own tag writer of the Music module (add-music-
 * module, stage 1c, tasks 3.2, 3.76 to 3.79): what it writes into an MP3
 * and a FLAC file, that it keeps every other byte, the proof refusing a
 * writer that spoils its file, what it refuses to write, hostile values, and
 * a stop
 * SPDX-License-Identifier: AGPL-3.0-or-later
 *
 * Spec scenarios (music): An album is tagged; The audio changed; A file
 * Axis does not write; An Ogg, Opus or M4A album; Axis stops while a song is
 * written.  (helper-sandbox): Hostile words; A hostile file.
 *
 * Every file is made here, byte by byte: the ID3v2 frames, the FLAC blocks
 * and the MPEG and FLAC frames (their headers, then made-up bytes), so that
 * nothing depends on another program or its version.  What the writer keeps
 * is checked by the tests' own reader (tests/axis-test-tags.c), never by the
 * writer's proof.  Every title, name and id is made up.
 */

#ifndef _GNU_SOURCE
#define _GNU_SOURCE
#endif

#include <fcntl.h>
#include <glib.h>
#include <glib/gstdio.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#include <gio/gio.h>

#include "axis-test-tags.h"
#include "modules/music/axis-music-tag.h"

#define RELEASE "c1000000-0000-4000-8000-000000000001"
#define GROUP "b1000000-0000-4000-8000-000000000001"
#define RECORDING "e1000000-0000-4000-8000-000000000004"
#define TRACK_ID "d1000000-0000-4000-8000-000000000004"
#define ARTIST_ID "a1000000-0000-4000-8000-000000000001"
#define OLD_ID "f1000000-0000-4000-8000-000000000009"
#define MB "http://musicbrainz.org"

/* Where the tests' files are made (main()). */
static gchar *scratch;

/* ── Values ─────────────────────────────────────────────────────── */

static void
test_clean(void)
{
	static const gchar bad_utf8[] = { 'O', 'k', (gchar)0xc3, '(', 0 };
	g_autofree gchar *controls = axis_music_tag_clean("Lantern\nWeather\t\r\x1b[31m\x7f");
	g_autofree gchar *bidi = axis_music_tag_clean("\xe2\x80\xaeLow Fen\xe2\x81\xa6 Light\xe2\x80\x8f");
	g_autofree gchar *c1 = axis_music_tag_clean("Harbour\xc2\x85 Clerk");
	g_autofree gchar *blank = axis_music_tag_clean("  \n\t ");
	g_autofree gchar *equals = axis_music_tag_clean("a=b;c=d");
	g_autoptr(GString) long_text = g_string_new(NULL);
	g_autofree gchar *cut = NULL;
	guint i;

	g_assert_cmpstr(controls, ==, "LanternWeather[31m");
	g_assert_cmpstr(bidi, ==, "Low Fen Light");
	g_assert_cmpstr(c1, ==, "Harbour Clerk");
	g_assert_null(blank);
	g_assert_null(axis_music_tag_clean(NULL));
	g_assert_null(axis_music_tag_clean(bad_utf8));
	g_assert_cmpstr(equals, ==, "a=b;c=d");
	/* Cut at the cap, never inside a character. */
	for (i = 0; i < 600; i++)
		g_string_append(long_text, "\xc3\xa9");
	cut = axis_music_tag_clean(long_text->str);
	g_assert_cmpuint(strlen(cut), <=, AXIS_MUSIC_TAG_VALUE_MAX);
	g_assert_cmpuint(strlen(cut), >=, AXIS_MUSIC_TAG_VALUE_MAX - 1);
	g_assert_true(g_utf8_validate(cut, -1, NULL));
}

static void
test_validators(void)
{
	g_assert_true(axis_music_tag_uuid_valid(RELEASE));
	g_assert_false(axis_music_tag_uuid_valid("C1000000-0000-4000-8000-000000000001"));
	g_assert_false(axis_music_tag_uuid_valid("c1000000-0000-4000-8000-00000000000"));
	g_assert_false(axis_music_tag_uuid_valid("c1000000-0000-4000-8000-0000000000012"));
	g_assert_false(axis_music_tag_uuid_valid("c1000000x0000-4000-8000-000000000001"));
	g_assert_false(axis_music_tag_uuid_valid(NULL));
	g_assert_true(axis_music_tag_date_valid("2019"));
	g_assert_true(axis_music_tag_date_valid("2019-03"));
	g_assert_true(axis_music_tag_date_valid("2019-03-21"));
	g_assert_false(axis_music_tag_date_valid("0999"));
	g_assert_false(axis_music_tag_date_valid("2019-13"));
	g_assert_false(axis_music_tag_date_valid("2019-03-32"));
	g_assert_false(axis_music_tag_date_valid("2019-3-1"));
	g_assert_false(axis_music_tag_date_valid("-2019"));
	g_assert_false(axis_music_tag_date_valid(NULL));
}

/* Made-up fields, every one set. */
static void
fields_fill(AxisMusicTagFields *f)
{
	memset(f, 0, sizeof(*f));
	f->title = g_strdup("A Quiet Orchard");
	f->artist = g_strdup("Bo Sample");
	f->album_artist = g_strdup("Bo Sample");
	f->album = g_strdup("Copperfen Nights");
	f->track = 4;
	f->track_total = 12;
	f->disc = 1;
	f->disc_total = 2;
	f->date = g_strdup("2019-03");
	f->original_date = g_strdup("2018-11-02");
	f->release_id = g_strdup(RELEASE);
	f->group_id = g_strdup(GROUP);
	f->recording_id = g_strdup(RECORDING);
	f->release_track_id = g_strdup(TRACK_ID);
	f->artist_id = g_strdup(ARTIST_ID);
	f->album_artist_id = g_strdup(ARTIST_ID);
	f->release_type = g_strdup("Album");
	f->release_status = g_strdup("Official");
	f->media = g_strdup("CD");
	f->barcode = g_strdup("0000000000017");
	f->catalogue = g_strdup("EX-001");
	f->label = g_strdup("Example Records");
	f->compilation = FALSE;
}

/* ── The plan ───────────────────────────────────────────────────── */

/* The values of @plan, one line each: "ID[:desc]=value". */
static gchar *
plan_text(const AxisMusicTagPlan *plan)
{
	GString *s = g_string_new(NULL);
	guint i;

	for (i = 0; i < plan->values->len; i++) {
		const AxisMusicTagValue *v = g_ptr_array_index(plan->values, i);

		g_string_append_printf(s, "%s%s%s=%s\n", v->id, v->desc != NULL ? ":" : "", v->desc != NULL ? v->desc :
			"", v->value);
	}
	return g_string_free(s, FALSE);
}

/*
 * The fixed keys of each container, in their order, with each value as
 * design.md section 8 writes it: ID3v2.3 (a month cut to its year, a full
 * date's day as TDAT), ID3v2.4 (TDRC and TDOR as dates), FLAC (the totals
 * twice); the recording id in an MP3 as UFID and TXXX.
 */
static void
test_plan(void)
{
	AxisMusicTagFields f;
	g_autoptr(AxisMusicTagPlan) v3 = NULL;
	g_autoptr(AxisMusicTagPlan) v4 = NULL;
	g_autoptr(AxisMusicTagPlan) flac = NULL;
	g_autoptr(AxisMusicTagPlan) day = NULL;
	g_autofree gchar *t3 = NULL;
	g_autofree gchar *t4 = NULL;
	g_autofree gchar *tf = NULL;
	g_autofree gchar *td = NULL;

	fields_fill(&f);
	v3 = axis_music_tag_plan_new(AXIS_MUSIC_TAG_MP3, 3, &f);
	v4 = axis_music_tag_plan_new(AXIS_MUSIC_TAG_MP3, 4, &f);
	flac = axis_music_tag_plan_new(AXIS_MUSIC_TAG_FLAC, 0, &f);
	t3 = plan_text(v3);
	t4 = plan_text(v4);
	tf = plan_text(flac);
	g_assert_cmpstr(t3, ==,
		"TIT2=A Quiet Orchard\nTPE1=Bo Sample\nTPE2=Bo Sample\nTALB=Copperfen Nights\nTRCK=4/12\nTPOS=1/2\n"
		"TYER=2019\nTORY=2018\n"
		"TXXX:MusicBrainz Album Id=" RELEASE "\nTXXX:MusicBrainz Release Group Id=" GROUP "\n"
		"UFID:" MB "=" RECORDING "\nTXXX:MusicBrainz Track Id=" RECORDING "\n"
		"TXXX:MusicBrainz Release Track Id=" TRACK_ID "\nTXXX:MusicBrainz Artist Id=" ARTIST_ID "\n"
		"TXXX:MusicBrainz Album Artist Id=" ARTIST_ID "\nTXXX:MusicBrainz Album Type=Album\n"
		"TXXX:MusicBrainz Album Status=Official\nTMED=CD\nTXXX:BARCODE=0000000000017\nTXXX:CATALOGNUMBER=EX-001\n"
		"TPUB=Example Records\n");
	g_assert_nonnull(strstr(t4, "TPOS=1/2\nTDRC=2019-03\nTDOR=2018-11-02\nTXXX:MusicBrainz Album Id="));
	g_assert_null(strstr(t4, "TYER"));
	g_assert_null(strstr(t4, "TORY"));
	g_assert_cmpstr(tf, ==,
		"TITLE=A Quiet Orchard\nARTIST=Bo Sample\nALBUMARTIST=Bo Sample\nALBUM=Copperfen Nights\nTRACKNUMBER=4\n"
		"TRACKTOTAL=12\nTOTALTRACKS=12\nDISCNUMBER=1\nDISCTOTAL=2\nTOTALDISCS=2\nDATE=2019-03\n"
		"ORIGINALDATE=2018-11-02\nORIGINALYEAR=2018\nMUSICBRAINZ_ALBUMID=" RELEASE "\n"
		"MUSICBRAINZ_RELEASEGROUPID=" GROUP "\nMUSICBRAINZ_TRACKID=" RECORDING "\n"
		"MUSICBRAINZ_RELEASETRACKID=" TRACK_ID "\nMUSICBRAINZ_ARTISTID=" ARTIST_ID "\n"
		"MUSICBRAINZ_ALBUMARTISTID=" ARTIST_ID "\nRELEASETYPE=Album\nRELEASESTATUS=Official\nMEDIA=CD\n"
		"BARCODE=0000000000017\nCATALOGNUMBER=EX-001\nLABEL=Example Records\n");
	/* A full date: TDAT, day then month. */
	g_free(f.date);
	f.date = g_strdup("2019-03-21");
	day = axis_music_tag_plan_new(AXIS_MUSIC_TAG_MP3, 3, &f);
	td = plan_text(day);
	g_assert_nonnull(strstr(td, "TYER=2019\nTDAT=2103\nTORY=2018\n"));
	axis_music_tag_fields_clear(&f);
}

/*
 * Which keys a plan owns: with every field, each key of the table (a TXXX
 * by its description in any case, and its Vorbis name; a UFID only of
 * MusicBrainz), never another frame; without values, only the fields that
 * are removed (ids and release facts), never a title or a number; the
 * compilation flag only of a Various Artists album.
 */
static void
test_plan_owned(void)
{
	AxisMusicTagFields f;
	AxisMusicTagFields none;
	g_autoptr(AxisMusicTagPlan) full = NULL;
	g_autoptr(AxisMusicTagPlan) empty = NULL;
	g_autoptr(AxisMusicTagPlan) flac = NULL;
	g_autoptr(AxisMusicTagPlan) flac_empty = NULL;
	g_autoptr(AxisMusicTagPlan) various = NULL;
	static const gchar *const kept[] = { "TCON", "COMM", "USLT", "APIC", "POPM", "TSSE", "TSOP", "TCOM", "TCMP",
		"TBPM", "PRIV", "GEOB", "TSRC", NULL };
	guint i;

	fields_fill(&f);
	memset(&none, 0, sizeof(none));
	full = axis_music_tag_plan_new(AXIS_MUSIC_TAG_MP3, 3, &f);
	empty = axis_music_tag_plan_new(AXIS_MUSIC_TAG_MP3, 3, &none);
	flac = axis_music_tag_plan_new(AXIS_MUSIC_TAG_FLAC, 0, &f);
	flac_empty = axis_music_tag_plan_new(AXIS_MUSIC_TAG_FLAC, 0, &none);
	g_assert_true(axis_music_tag_plan_owns_frame(full, "TIT2", NULL));
	g_assert_true(axis_music_tag_plan_owns_frame(full, "TDRC", NULL));
	g_assert_true(axis_music_tag_plan_owns_frame(full, "TDAT", NULL));
	g_assert_true(axis_music_tag_plan_owns_frame(full, "TDOR", NULL));
	g_assert_true(axis_music_tag_plan_owns_frame(full, "TXXX", "musicbrainz album id"));
	g_assert_true(axis_music_tag_plan_owns_frame(full, "TXXX", "MUSICBRAINZ_ALBUMID"));
	g_assert_true(axis_music_tag_plan_owns_frame(full, "UFID", MB));
	g_assert_false(axis_music_tag_plan_owns_frame(full, "UFID", "http://example.org"));
	g_assert_false(axis_music_tag_plan_owns_frame(full, "UFID", "HTTP://MUSICBRAINZ.ORG"));
	g_assert_false(axis_music_tag_plan_owns_frame(full, "TXXX", "comment"));
	g_assert_false(axis_music_tag_plan_owns_frame(full, "TXXX", "REPLAYGAIN_TRACK_GAIN"));
	g_assert_false(axis_music_tag_plan_owns_frame(full, "TXXX", NULL));
	for (i = 0; kept[i] != NULL; i++)
		g_assert_false(axis_music_tag_plan_owns_frame(full, kept[i], NULL));
	/* Without values. */
	g_assert_false(axis_music_tag_plan_owns_frame(empty, "TIT2", NULL));
	g_assert_false(axis_music_tag_plan_owns_frame(empty, "TRCK", NULL));
	g_assert_false(axis_music_tag_plan_owns_frame(empty, "TYER", NULL));
	g_assert_true(axis_music_tag_plan_owns_frame(empty, "TXXX", "MusicBrainz Album Id"));
	g_assert_true(axis_music_tag_plan_owns_frame(empty, "UFID", MB));
	g_assert_true(axis_music_tag_plan_owns_frame(empty, "TMED", NULL));
	g_assert_true(axis_music_tag_plan_owns_frame(empty, "TPUB", NULL));
	g_assert_cmpuint(empty->values->len, ==, 0);
	/* FLAC. */
	g_assert_true(axis_music_tag_plan_owns_comment(flac, "title"));
	g_assert_true(axis_music_tag_plan_owns_comment(flac, "ALBUM ARTIST"));
	g_assert_true(axis_music_tag_plan_owns_comment(flac, "album_artist"));
	g_assert_true(axis_music_tag_plan_owns_comment(flac, "TOTALTRACKS"));
	g_assert_false(axis_music_tag_plan_owns_comment(flac, "GENRE"));
	g_assert_false(axis_music_tag_plan_owns_comment(flac, "ENCODER"));
	g_assert_false(axis_music_tag_plan_owns_comment(flac, "ARTISTS"));
	g_assert_false(axis_music_tag_plan_owns_comment(flac, "COMPILATION"));
	g_assert_false(axis_music_tag_plan_owns_comment(flac, NULL));
	g_assert_false(axis_music_tag_plan_owns_comment(flac_empty, "TITLE"));
	g_assert_true(axis_music_tag_plan_owns_comment(flac_empty, "MUSICBRAINZ_ALBUMID"));
	/* Various Artists. */
	f.compilation = TRUE;
	various = axis_music_tag_plan_new(AXIS_MUSIC_TAG_MP3, 3, &f);
	g_assert_true(axis_music_tag_plan_owns_frame(various, "TCMP", NULL));
	axis_music_tag_fields_clear(&f);
}

/* ── Making files ───────────────────────────────────────────────── */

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

static void
ufid(
	GByteArray  *b,
	guint        version,
	const gchar *owner,
	const gchar *id
){
	g_autoptr(GByteArray) d = g_byte_array_new();

	g_byte_array_append(d, (const guint8 *)owner, (guint)strlen(owner) + 1);
	put_str(d, id);
	frame(b, version, "UFID", d->data, d->len);
}

/* An APIC frame of @mime holding made-up picture bytes. */
static void
apic(
	GByteArray  *b,
	guint        version,
	const gchar *mime,
	guint32      seed
){
	g_autoptr(GByteArray) d = g_byte_array_new();

	g_byte_array_append(d, (const guint8 *)"", 1);
	g_byte_array_append(d, (const guint8 *)mime, (guint)strlen(mime) + 1);
	g_byte_array_append(d, (const guint8 *)"\003", 1);
	g_byte_array_append(d, (const guint8 *)"Front\0", 6);
	put_noise(d, 3000, seed);
	frame(b, version, "APIC", d->data, d->len);
}

/* COMM and USLT: encoding, language, description, text. */
static void
comment(
	GByteArray  *b,
	guint        version,
	const gchar *id,
	const gchar *desc,
	const gchar *value
){
	g_autoptr(GByteArray) d = g_byte_array_new();

	g_byte_array_append(d, (const guint8 *)"\000eng", 4);
	g_byte_array_append(d, (const guint8 *)desc, (guint)strlen(desc) + 1);
	put_str(d, value);
	frame(b, version, id, d->data, d->len);
}

static void
popm(
	GByteArray *b,
	guint       version
){
	g_autoptr(GByteArray) d = g_byte_array_new();

	g_byte_array_append(d, (const guint8 *)"listener@example.org", 21);
	g_byte_array_append(d, (const guint8 *)"\xc4\x00\x00\x00\x07", 5);
	frame(b, version, "POPM", d->data, d->len);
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

/* A frame of the same size holding LAME's Info tag with a delay and a
 * padding. */
static void
info_frame(GByteArray *b)
{
	static const guint8 h[4] = { 0xff, 0xfb, 0x90, 0x64 };
	guint8 lame[36] = { 'L', 'A', 'M', 'E', '3', '.', '1', '0', '0' };
	guint start = b->len;

	g_byte_array_append(b, h, 4);
	g_byte_array_set_size(b, b->len + 32);
	memset(b->data + b->len - 32, 0, 32);
	put_str(b, "Info");
	put32(b, 0x01);
	put32(b, 120);
	lame[21] = 576 >> 4;
	lame[22] = (guint8)(((576 & 0x0f) << 4) | ((1234 >> 8) & 0x0f));
	lame[23] = 1234 & 0xff;
	g_byte_array_append(b, lame, sizeof(lame));
	g_byte_array_set_size(b, start + 417);
	memset(b->data + start + 4 + 32 + 12 + 36, 0, 417 - (4 + 32 + 12 + 36));
}

/* MP3Gain's APEv2 tag: header, two items, footer. */
static void
apev2(GByteArray *b)
{
	static const gchar *const items[][2] = { { "MP3GAIN_MINMAX", "112,201" },
		{ "REPLAYGAIN_TRACK_GAIN", "-6.500000 dB" } };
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

/* A FLAC file: "fLaC", a STREAMINFO block of made-up bytes, @blocks (each
 * its type, then its body), FLAC frames of made-up bytes. */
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
		g_byte_array_append(b, (const guint8 *)"\xff\xf8\x69\x08", 4);
		put_noise(b, 600, 77 + i);
	}
	return b;
}

/* A block of @type with @data (type first, as flac_of() takes it). */
static GByteArray *
block_of(
	guint8        type,
	const guint8 *data,
	gsize         n
){
	GByteArray *b = g_byte_array_new();

	g_byte_array_append(b, &type, 1);
	g_byte_array_append(b, data, (guint)n);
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

/* A PICTURE block of @mime. */
static GByteArray *
picture_of(
	const gchar *mime,
	guint32      seed
){
	GByteArray *b = g_byte_array_new();
	guint8 type = 6;

	g_byte_array_append(b, &type, 1);
	put32(b, 3);
	put32(b, (guint32)strlen(mime));
	put_str(b, mime);
	put32(b, 5);
	put_str(b, "Front");
	put32(b, 300);
	put32(b, 300);
	put32(b, 24);
	put32(b, 0);
	put32(b, 2000);
	put_noise(b, 2000, seed);
	return b;
}

/* ── Writing ────────────────────────────────────────────────────── */

static guint files;

/* @in written into a new file by the writer with @options and @fields:
 * whether it wrote; the written bytes in *@out, why not in *@why. */
static gboolean
write_through(
	const guint8               *in,
	gsize                       n,
	const AxisMusicTagOptions  *options,
	const AxisMusicTagFields   *fields,
	GByteArray                **out,
	gchar                     **why
){
	g_autofree gchar *src = g_strdup_printf("%s/in-%u", scratch, files);
	g_autofree gchar *dst = g_strdup_printf("%s/out-%u", scratch, files);
	g_autoptr(GError) error = NULL;
	g_autofree gchar *bytes = NULL;
	struct stat proven;
	struct stat st;
	gsize length = 0;
	gboolean ok;
	gint source;
	gint target;

	files++;
	g_assert_true(g_file_set_contents(src, (const gchar *)in, (gssize)n, &error));
	g_assert_no_error(error);
	source = open(src, O_RDONLY | O_CLOEXEC);
	target = open(dst, O_RDWR | O_CREAT | O_EXCL | O_CLOEXEC, 0644);
	g_assert_cmpint(source, >=, 0);
	g_assert_cmpint(target, >=, 0);
	ok = axis_music_tag_write(options, fields, source, target, &proven, why);
	g_assert_cmpint(fstat(target, &st), ==, 0);
	if (ok) {
		g_assert_null(*why);
		g_assert_cmpint(proven.st_size, ==, st.st_size);
		g_assert_cmpuint((guint64)proven.st_ino, ==, (guint64)st.st_ino);
	} else {
		g_assert_nonnull(*why);
		g_test_message("not written: %s", *why);
	}
	close(source);
	close(target);
	g_assert_true(g_file_get_contents(dst, &bytes, &length, &error));
	g_assert_no_error(error);
	*out = g_byte_array_new();
	g_byte_array_append(*out, (const guint8 *)bytes, (guint)length);
	/* The download's file is only read. */
	{
		g_autofree gchar *again = NULL;
		gsize again_n = 0;

		g_assert_true(g_file_get_contents(src, &again, &again_n, NULL));
		g_assert_cmpuint(again_n, ==, n);
		g_assert_true(memcmp(again, in, n) == 0);
	}
	g_assert_cmpint(g_unlink(src), ==, 0);
	g_assert_cmpint(g_unlink(dst), ==, 0);
	return ok;
}

/* @in written with every field (@compilation as given): it must be
 * written, and keep all it does not own (by the tests' reader). */
static GByteArray *
written(
	GByteArray *in,
	gboolean    compilation
){
	AxisMusicTagFields f;
	GByteArray *out = NULL;
	g_autofree gchar *why = NULL;

	fields_fill(&f);
	f.compilation = compilation;
	if (!write_through(in->data, in->len, NULL, &f, &out, &why))
		g_error("not written: %s", why);
	axis_music_tag_fields_clear(&f);
	axis_test_tags_assert_kept(in->data, in->len, out->data, out->len, compilation);
	return out;
}

/* Why @in is not written. */
static gchar *
refused(
	const guint8 *in,
	gsize         n
){
	AxisMusicTagFields f;
	g_autoptr(GByteArray) out = NULL;
	gchar *why = NULL;

	fields_fill(&f);
	g_assert_false(write_through(in, n, NULL, &f, &out, &why));
	/* Nothing written. */
	g_assert_cmpuint(out->len, ==, 0);
	axis_music_tag_fields_clear(&f);
	return why;
}

static void
assert_refused(
	GByteArray  *in,
	const gchar *reason
){
	g_autofree gchar *why = refused(in->data, in->len);

	if (strstr(why, reason) == NULL)
		g_error("refused \"%s\", not \"%s\"", why, reason);
}

/* Axis's values in a written MP3, read back by the tests' reader. */
static void
assert_mp3_values(const AxisTestTags *t)
{
	g_assert_cmpstr(axis_test_tags_value(t, "TIT2", NULL), ==, "A Quiet Orchard");
	g_assert_cmpstr(axis_test_tags_value(t, "TPE1", NULL), ==, "Bo Sample");
	g_assert_cmpstr(axis_test_tags_value(t, "TPE2", NULL), ==, "Bo Sample");
	g_assert_cmpstr(axis_test_tags_value(t, "TALB", NULL), ==, "Copperfen Nights");
	g_assert_cmpstr(axis_test_tags_value(t, "TRCK", NULL), ==, "4/12");
	g_assert_cmpstr(axis_test_tags_value(t, "TPOS", NULL), ==, "1/2");
	g_assert_cmpstr(axis_test_tags_value(t, "TXXX", "MusicBrainz Album Id"), ==, RELEASE);
	g_assert_cmpstr(axis_test_tags_value(t, "TXXX", "MusicBrainz Release Group Id"), ==, GROUP);
	g_assert_cmpstr(axis_test_tags_value(t, "TXXX", "MusicBrainz Track Id"), ==, RECORDING);
	g_assert_cmpstr(axis_test_tags_value(t, "UFID", MB), ==, RECORDING);
	g_assert_cmpstr(axis_test_tags_value(t, "TXXX", "MusicBrainz Release Track Id"), ==, TRACK_ID);
	g_assert_cmpstr(axis_test_tags_value(t, "TXXX", "MusicBrainz Album Type"), ==, "Album");
	g_assert_cmpstr(axis_test_tags_value(t, "TMED", NULL), ==, "CD");
	g_assert_cmpstr(axis_test_tags_value(t, "TPUB", NULL), ==, "Example Records");
	g_assert_cmpstr(axis_test_tags_value(t, "TXXX", "CATALOGNUMBER"), ==, "EX-001");
	/* Each once. */
	g_assert_cmpuint(axis_test_tags_count(t, "TIT2", NULL), ==, 1);
	g_assert_cmpuint(axis_test_tags_count(t, "UFID", MB), ==, 1);
	g_assert_cmpuint(axis_test_tags_count(t, "TXXX", "MusicBrainz Album Id"), ==, 1);
	g_assert_cmpuint(axis_test_tags_count(t, "TXXX", "MUSICBRAINZ_ALBUMID"), ==, 0);
}

/* The bytes of @in from @from are in @out right after its tag. */
static void
assert_tail(
	GByteArray *in,
	gsize       from,
	GByteArray *out
){
	g_autoptr(AxisTestTags) t = axis_test_tags_read(out->data, out->len);

	g_assert_cmpuint(out->len - t->region, ==, in->len - from);
	g_assert_true(memcmp(out->data + t->region, in->data + from, in->len - from) == 0);
}

/* ── Byte for byte (3.79) ───────────────────────────────────────── */

/* A download's ID3v2.3 tag as a store and a few taggers leave it. */
static GByteArray *
mp3_v23_frames(void)
{
	GByteArray *f = g_byte_array_new();

	text(f, 3, "TIT2", 0, "Old Title");
	text(f, 3, "TPE1", 0, "Old Artist");
	comment(f, 3, "COMM", "", "Bought at a made-up shop");
	apic(f, 3, "image/jpeg", 1);
	text(f, 3, "TCON", 0, "80s");
	txxx(f, 3, "comment", "a made-up note");
	txxx(f, 3, "MusicBrainz Album Id", OLD_ID);
	txxx(f, 3, "musicbrainz_albumid", OLD_ID);
	ufid(f, 3, "http://example.org", "made-up-id-0001");
	ufid(f, 3, MB, OLD_ID);
	popm(f, 3);
	comment(f, 3, "USLT", "", "la la la");
	text(f, 3, "TSSE", 0, "LAME 3.100");
	text(f, 3, "TCMP", 0, "1");
	text(f, 3, "TSOP", 0, "Sample, Bo");
	txxx(f, 3, "REPLAYGAIN_TRACK_GAIN", "-6.50 dB");
	text(f, 3, "TYER", 0, "1999");
	text(f, 3, "TDAT", 0, "0101");
	text(f, 3, "TDRC", 0, "1999");
	return f;
}

/*
 * An MP3 with an ID3v2.3 tag of 19 frames, LAME's Info frame, audio and an
 * ID3v1 tag: written in ID3v2.3, with Axis's frames first, every frame it
 * does not own (COMM, APIC, TCON "80s", a TXXX of another name, a UFID of
 * another owner, POPM, USLT, TSSE, TCMP, TSOP, ReplayGain) the same bytes in
 * the same order, its own old frames gone (the old ids, a TXXX of the Vorbis
 * name, the MusicBrainz UFID, TYER, TDAT and TDRC), 4,096 bytes of padding,
 * and every byte after the tag (the Info frame, the audio, the ID3v1 tag)
 * the download's.
 */
static void
test_exact_mp3_v23(void)
{
	g_autoptr(GByteArray) frames = mp3_v23_frames();
	g_autoptr(GByteArray) in = g_byte_array_new();
	g_autoptr(GByteArray) out = NULL;
	g_autoptr(AxisTestTags) t = NULL;
	gsize tag;
	gsize i;

	id3(in, 3, 0, frames);
	tag = in->len;
	info_frame(in);
	mpeg_frames(in, 30, 5);
	id3v1(in);
	out = written(in, FALSE);
	t = axis_test_tags_read(out->data, out->len);
	g_assert_cmpuint(t->version, ==, 3);
	g_assert_true(memcmp(out->data, "ID3\003\000\000", 6) == 0);
	assert_mp3_values(t);
	g_assert_cmpstr(axis_test_tags_value(t, "TYER", NULL), ==, "2019");
	g_assert_cmpuint(axis_test_tags_count(t, "TDAT", NULL), ==, 0);
	g_assert_cmpuint(axis_test_tags_count(t, "TDRC", NULL), ==, 0);
	g_assert_cmpstr(axis_test_tags_value(t, "TORY", NULL), ==, "2018");
	g_assert_cmpstr(axis_test_tags_value(t, "TCON", NULL), ==, "80s");
	g_assert_cmpstr(axis_test_tags_value(t, "TCMP", NULL), ==, "1");
	g_assert_cmpstr(axis_test_tags_value(t, "UFID", "http://example.org"), ==, "made-up-id-0001");
	/* Axis's frames first. */
	{
		const AxisTestTagItem *first = g_ptr_array_index(t->items, 0);

		g_assert_cmpstr(first->id, ==, "TIT2");
	}
	/* The padding: 4,096 zeros, then the Info frame. */
	for (i = t->region - AXIS_MUSIC_TAG_PADDING; i < t->region; i++)
		g_assert_cmpuint(out->data[i], ==, 0);
	assert_tail(in, tag, out);
	g_assert_true(memcmp(out->data + t->region + 36, "Info", 4) == 0);
}

/*
 * An ID3v2.4 tag stays 2.4: its frames in 2.4's form (synchsafe sizes, a
 * value beyond ASCII in UTF-8), TDRC and TDOR as dates, 2.4's own frames
 * (TSOP, TIPL, TDRL) kept byte for byte.
 */
static void
test_exact_mp3_v24(void)
{
	g_autoptr(GByteArray) frames = g_byte_array_new();
	g_autoptr(GByteArray) in = g_byte_array_new();
	g_autoptr(GByteArray) out = NULL;
	g_autoptr(AxisTestTags) t = NULL;
	AxisMusicTagFields f;
	g_autofree gchar *why = NULL;
	gsize tag;
	guint i;

	text(frames, 4, "TIT2", 3, "Old \xc5\xa4itle");
	text(frames, 4, "TDRC", 0, "2001-05-06");
	text(frames, 4, "TDOR", 0, "2000");
	text(frames, 4, "TSOP", 3, "Sample, Bo");
	text(frames, 4, "TIPL", 3, "producer\0Made Up Person");
	text(frames, 4, "TDRL", 0, "2001");
	apic(frames, 4, "image/png", 2);
	txxx(frames, 4, "MusicBrainz Album Id", OLD_ID);
	id3(in, 4, 0, frames);
	tag = in->len;
	mpeg_frames(in, 12, 9);
	fields_fill(&f);
	g_free(f.title);
	f.title = g_strdup("\xc3\x9cnder the Fen");
	g_assert_true(write_through(in->data, in->len, NULL, &f, &out, &why));
	axis_music_tag_fields_clear(&f);
	axis_test_tags_assert_kept(in->data, in->len, out->data, out->len, FALSE);
	t = axis_test_tags_read(out->data, out->len);
	g_assert_cmpuint(t->version, ==, 4);
	g_assert_cmpstr(axis_test_tags_value(t, "TIT2", NULL), ==, "\xc3\x9cnder the Fen");
	g_assert_cmpstr(axis_test_tags_value(t, "TDRC", NULL), ==, "2019-03");
	g_assert_cmpstr(axis_test_tags_value(t, "TDOR", NULL), ==, "2018-11-02");
	g_assert_cmpstr(axis_test_tags_value(t, "TDRL", NULL), ==, "2001");
	g_assert_cmpuint(axis_test_tags_count(t, "TYER", NULL), ==, 0);
	/* UTF-8 (encoding 3) for the title, ISO-8859-1 for an ASCII value. */
	for (i = 0; i < t->items->len; i++) {
		const AxisTestTagItem *item = g_ptr_array_index(t->items, i);
		const guint8 *b = g_bytes_get_data(item->bytes, NULL);

		if (strcmp(item->id, "TIT2") == 0)
			g_assert_cmpuint(b[10], ==, 3);
		if (strcmp(item->id, "TALB") == 0)
			g_assert_cmpuint(b[10], ==, 0);
	}
	assert_tail(in, tag, out);
}

/*
 * ID3v2.3 beyond ASCII: UTF-16 with its byte order mark, a character beyond
 * U+FFFF as a surrogate pair, read back by GLib's own converter.
 */
static void
test_exact_mp3_unicode(void)
{
	g_autoptr(GByteArray) frames = g_byte_array_new();
	g_autoptr(GByteArray) in = g_byte_array_new();
	g_autoptr(GByteArray) out = NULL;
	g_autoptr(AxisTestTags) t = NULL;
	AxisMusicTagFields f;
	g_autofree gchar *why = NULL;
	guint i;

	text(frames, 3, "TCON", 0, "Folk");
	id3(in, 3, 0, frames);
	mpeg_frames(in, 8, 3);
	fields_fill(&f);
	g_free(f.title);
	f.title = g_strdup("Fen \xf0\x9d\x84\x9e and \xc3\xa9t\xc3\xa9");
	g_free(f.catalogue);
	f.catalogue = g_strdup("EX-\xc3\x98\xc3\x98");
	g_assert_true(write_through(in->data, in->len, NULL, &f, &out, &why));
	axis_music_tag_fields_clear(&f);
	axis_test_tags_assert_kept(in->data, in->len, out->data, out->len, FALSE);
	t = axis_test_tags_read(out->data, out->len);
	g_assert_cmpstr(axis_test_tags_value(t, "TIT2", NULL), ==, "Fen \xf0\x9d\x84\x9e and \xc3\xa9t\xc3\xa9");
	g_assert_cmpstr(axis_test_tags_value(t, "TXXX", "CATALOGNUMBER"), ==, "EX-\xc3\x98\xc3\x98");
	for (i = 0; i < t->items->len; i++) {
		const AxisTestTagItem *item = g_ptr_array_index(t->items, i);
		const guint8 *b = g_bytes_get_data(item->bytes, NULL);

		if (strcmp(item->id, "TIT2") == 0) {
			g_assert_cmpuint(b[10], ==, 1);
			g_assert_cmpuint(b[11], ==, 0xff);
			g_assert_cmpuint(b[12], ==, 0xfe);
		}
	}
}

/* An MP3 without a tag gets an ID3v2.3 tag before its very bytes. */
static void
test_exact_mp3_no_tag(void)
{
	g_autoptr(GByteArray) in = g_byte_array_new();
	g_autoptr(GByteArray) out = NULL;
	g_autoptr(AxisTestTags) t = NULL;

	info_frame(in);
	mpeg_frames(in, 20, 11);
	out = written(in, FALSE);
	t = axis_test_tags_read(out->data, out->len);
	g_assert_cmpuint(t->version, ==, 3);
	assert_mp3_values(t);
	assert_tail(in, 0, out);
}

/*
 * MP3Gain's APEv2 tag and an ID3v1 tag at the end, after the audio: the
 * download's bytes, kept as they are (the write touches nothing after the
 * ID3v2 tag).
 */
static void
test_kept_apev2(void)
{
	g_autoptr(GByteArray) frames = g_byte_array_new();
	g_autoptr(GByteArray) in = g_byte_array_new();
	g_autoptr(GByteArray) out = NULL;
	gsize tag;
	gsize ape;

	text(frames, 3, "TIT2", 0, "Old Title");
	id3(in, 3, 0, frames);
	tag = in->len;
	mpeg_frames(in, 10, 21);
	ape = in->len;
	apev2(in);
	id3v1(in);
	out = written(in, FALSE);
	assert_tail(in, tag, out);
	g_assert_true(memcmp(out->data + out->len - (in->len - ape), "APETAGEX", 8) == 0);
	g_assert_true(memcmp(out->data + out->len - 128, "TAGOld Title From Version One", 29) == 0);
}

/* A FLAC file with two pictures, a seek table, an application block, a cue
 * sheet, repeated comments and a comment without a name. */
static GByteArray *
flac_full(void)
{
	static const gchar *const entries[] = { "TITLE=Old Title", "ARTIST=Old Artist", "GENRE=80s", "GENRE=Folk",
		"ARTISTS=Bo Sample", "ARTISTS=Ada Example", "a comment without a name",
		"REPLAYGAIN_TRACK_GAIN=-6.50 dB", "MUSICBRAINZ_ALBUMID=" OLD_ID, "ALBUM ARTIST=Old Artist",
		"ENCODER=Example encoder 1.0", "title=old in lower case", NULL };
	g_autoptr(GPtrArray) blocks = g_ptr_array_new_with_free_func((GDestroyNotify)g_byte_array_unref);
	g_autoptr(GByteArray) seek = g_byte_array_new();
	g_autoptr(GByteArray) app = g_byte_array_new();
	g_autoptr(GByteArray) cue = g_byte_array_new();
	g_autoptr(GByteArray) pad = g_byte_array_new();

	put_noise(seek, 36, 4);
	put_str(app, "EXMP");
	put_noise(app, 40, 6);
	put_noise(cue, 420, 8);
	g_byte_array_set_size(pad, 100);
	memset(pad->data, 0, 100);
	g_ptr_array_add(blocks, block_of(3, seek->data, seek->len));
	g_ptr_array_add(blocks, picture_of("image/jpeg", 12));
	g_ptr_array_add(blocks, comments_of("Example encoder 1.0", entries));
	g_ptr_array_add(blocks, block_of(2, app->data, app->len));
	g_ptr_array_add(blocks, picture_of("image/pjpeg", 13));
	g_ptr_array_add(blocks, block_of(5, cue->data, cue->len));
	g_ptr_array_add(blocks, block_of(1, pad->data, pad->len));
	return flac_of(blocks);
}

/*
 * A FLAC file: STREAMINFO byte for byte, Axis's comments, every comment it
 * does not own in order (GENRE and ARTISTS twice each, ReplayGain, ENCODER,
 * a comment without a name), its own old ones gone (in any case, ALBUM
 * ARTIST among them), the vendor string kept, every other block the same
 * bytes in the same order, one padding block of 4,096 bytes last, the audio
 * the download's.
 */
static void
test_exact_flac(void)
{
	g_autoptr(GByteArray) in = flac_full();
	g_autoptr(GByteArray) out = written(in, FALSE);
	g_autoptr(AxisTestTags) a = axis_test_tags_read(in->data, in->len);
	g_autoptr(AxisTestTags) t = axis_test_tags_read(out->data, out->len);
	GBytes *last;

	g_assert_true(t->flac);
	g_assert_cmpstr(axis_test_tags_value(t, "TITLE", NULL), ==, "A Quiet Orchard");
	g_assert_cmpuint(axis_test_tags_count(t, "TITLE", NULL), ==, 1);
	g_assert_cmpstr(axis_test_tags_value(t, "ALBUMARTIST", NULL), ==, "Bo Sample");
	g_assert_cmpuint(axis_test_tags_count(t, "ALBUM ARTIST", NULL), ==, 0);
	g_assert_cmpstr(axis_test_tags_value(t, "TRACKNUMBER", NULL), ==, "4");
	g_assert_cmpstr(axis_test_tags_value(t, "TRACKTOTAL", NULL), ==, "12");
	g_assert_cmpstr(axis_test_tags_value(t, "TOTALTRACKS", NULL), ==, "12");
	g_assert_cmpstr(axis_test_tags_value(t, "DATE", NULL), ==, "2019-03");
	g_assert_cmpstr(axis_test_tags_value(t, "ORIGINALDATE", NULL), ==, "2018-11-02");
	g_assert_cmpstr(axis_test_tags_value(t, "MUSICBRAINZ_ALBUMID", NULL), ==, RELEASE);
	g_assert_cmpuint(axis_test_tags_count(t, "MUSICBRAINZ_ALBUMID", NULL), ==, 1);
	g_assert_cmpstr(axis_test_tags_value(t, "MUSICBRAINZ_TRACKID", NULL), ==, RECORDING);
	g_assert_cmpstr(axis_test_tags_value(t, "LABEL", NULL), ==, "Example Records");
	g_assert_cmpuint(axis_test_tags_count(t, "GENRE", NULL), ==, 2);
	g_assert_cmpuint(axis_test_tags_count(t, "ARTISTS", NULL), ==, 2);
	g_assert_cmpstr(axis_test_tags_value(t, "ENCODER", NULL), ==, "Example encoder 1.0");
	g_assert_cmpuint(axis_test_tags_count(t, "COMPILATION", NULL), ==, 0);
	/* The comment block second, the padding last and of 4,096 bytes. */
	g_assert_cmpuint(((const guint8 *)g_bytes_get_data(g_ptr_array_index(t->blocks, 1), NULL))[0], ==, 4);
	last = g_ptr_array_index(t->blocks, t->blocks->len - 1);
	g_assert_cmpuint(((const guint8 *)g_bytes_get_data(last, NULL))[0], ==, 1);
	g_assert_cmpuint(g_bytes_get_size(last), ==, 1 + AXIS_MUSIC_TAG_PADDING);
	/* Seven blocks in, seven out: STREAMINFO, comments, seek table, two
	 * pictures, application, cue sheet, padding (eight). */
	g_assert_cmpuint(a->blocks->len, ==, 8);
	g_assert_cmpuint(t->blocks->len, ==, 8);
	assert_tail(in, a->region, out);
}

/* A FLAC file without comments gets a comment block with an empty vendor
 * string. */
static void
test_exact_flac_no_comments(void)
{
	g_autoptr(GPtrArray) blocks = g_ptr_array_new_with_free_func((GDestroyNotify)g_byte_array_unref);
	g_autoptr(GByteArray) in = flac_of(blocks);
	g_autoptr(GByteArray) out = written(in, FALSE);
	g_autoptr(AxisTestTags) t = axis_test_tags_read(out->data, out->len);

	g_assert_cmpuint(g_bytes_get_size(t->vendor), ==, 0);
	g_assert_cmpstr(axis_test_tags_value(t, "ALBUM", NULL), ==, "Copperfen Nights");
}

/* Writing a written file again with the same values gives the same bytes:
 * nothing grows or moves. */
static void
test_exact_again(void)
{
	g_autoptr(GByteArray) frames = mp3_v23_frames();
	g_autoptr(GByteArray) mp3 = g_byte_array_new();
	g_autoptr(GByteArray) flac = flac_full();
	g_autoptr(GByteArray) once = NULL;
	g_autoptr(GByteArray) twice = NULL;
	g_autoptr(GByteArray) flac_once = NULL;
	g_autoptr(GByteArray) flac_twice = NULL;

	id3(mp3, 3, 0, frames);
	mpeg_frames(mp3, 10, 2);
	once = written(mp3, FALSE);
	twice = written(once, FALSE);
	g_assert_cmpuint(once->len, ==, twice->len);
	g_assert_true(memcmp(once->data, twice->data, once->len) == 0);
	flac_once = written(flac, FALSE);
	flac_twice = written(flac_once, FALSE);
	g_assert_cmpuint(flac_once->len, ==, flac_twice->len);
	g_assert_true(memcmp(flac_once->data, flac_twice->data, flac_once->len) == 0);
}

/* ── The second review's cases (3.79) ───────────────────────────── */

/* Genres that begin with a number stay as they are, in MP3 and FLAC. */
static void
test_kept_genres(void)
{
	static const gchar *const genres[] = { "80s", "90s", "8-bit", "2 Tone", "(17)", "17", NULL };
	guint i;

	for (i = 0; genres[i] != NULL; i++) {
		g_autoptr(GByteArray) frames = g_byte_array_new();
		g_autoptr(GByteArray) mp3 = g_byte_array_new();
		g_autoptr(GByteArray) out = NULL;
		g_autoptr(GByteArray) flac_out = NULL;
		g_autoptr(GByteArray) flac = NULL;
		g_autoptr(GPtrArray) blocks = g_ptr_array_new_with_free_func((GDestroyNotify)g_byte_array_unref);
		g_autofree gchar *entry = g_strdup_printf("GENRE=%s", genres[i]);
		const gchar *entries[] = { entry, NULL };
		g_autoptr(AxisTestTags) t = NULL;
		g_autoptr(AxisTestTags) ft = NULL;

		text(frames, 3, "TCON", 0, genres[i]);
		id3(mp3, 3, 0, frames);
		mpeg_frames(mp3, 4, i);
		out = written(mp3, FALSE);
		t = axis_test_tags_read(out->data, out->len);
		g_assert_cmpstr(axis_test_tags_value(t, "TCON", NULL), ==, genres[i]);
		g_ptr_array_add(blocks, comments_of("Example", entries));
		flac = flac_of(blocks);
		flac_out = written(flac, FALSE);
		ft = axis_test_tags_read(flac_out->data, flac_out->len);
		g_assert_cmpstr(axis_test_tags_value(ft, "GENRE", NULL), ==, genres[i]);
	}
}

/* Pictures of an unusual MIME type (image/pjpeg, empty, unknown) stay byte
 * for byte, in MP3 and FLAC. */
static void
test_kept_pictures(void)
{
	static const gchar *const mimes[] = { "image/pjpeg", "", "image/x-made-up", "-->", NULL };
	guint i;

	for (i = 0; mimes[i] != NULL; i++) {
		g_autoptr(GByteArray) frames = g_byte_array_new();
		g_autoptr(GByteArray) mp3 = g_byte_array_new();
		g_autoptr(GByteArray) out = NULL;
		g_autoptr(GByteArray) flac_out = NULL;
		g_autoptr(GByteArray) flac = NULL;
		g_autoptr(GPtrArray) blocks = g_ptr_array_new_with_free_func((GDestroyNotify)g_byte_array_unref);
		g_autoptr(AxisTestTags) t = NULL;

		apic(frames, 3, mimes[i], 40 + i);
		id3(mp3, 3, 0, frames);
		mpeg_frames(mp3, 4, 50 + i);
		out = written(mp3, FALSE);
		t = axis_test_tags_read(out->data, out->len);
		g_assert_cmpuint(axis_test_tags_count(t, "APIC", NULL), ==, 1);
		g_ptr_array_add(blocks, picture_of(mimes[i], 60 + i));
		flac = flac_of(blocks);
		flac_out = written(flac, FALSE);
	}
}

/* COMM, USLT, a UFID of another owner, POPM, TCMP, TSOP and TSSE: each the
 * same bytes after the write (by the tests' reader). */
static void
test_kept_frames(void)
{
	static const gchar *const ids[] = { "COMM", "USLT", "UFID", "POPM", "TCMP", "TSOP", "TSSE", NULL };
	g_autoptr(GByteArray) frames = mp3_v23_frames();
	g_autoptr(GByteArray) in = g_byte_array_new();
	g_autoptr(GByteArray) out = NULL;
	g_autoptr(AxisTestTags) a = NULL;
	g_autoptr(AxisTestTags) b = NULL;
	guint i;
	guint k;

	id3(in, 3, 0, frames);
	mpeg_frames(in, 6, 31);
	out = written(in, FALSE);
	a = axis_test_tags_read(in->data, in->len);
	b = axis_test_tags_read(out->data, out->len);
	for (i = 0; ids[i] != NULL; i++) {
		for (k = 0; k < a->items->len; k++) {
			const AxisTestTagItem *item = g_ptr_array_index(a->items, k);
			guint m;
			gboolean found = FALSE;

			if (strcmp(item->id, ids[i]) != 0 || g_strcmp0(item->desc, MB) == 0)
				continue;
			for (m = 0; m < b->items->len; m++)
				found = found || g_bytes_equal(item->bytes, ((AxisTestTagItem *)g_ptr_array_index(b->items, m))->bytes);
			if (!found)
				g_error("the frame %s is not kept", ids[i]);
		}
	}
}

/* A typical store MP3 of 15 frames is written (filed with its tags), all it
 * does not own kept. */
static void
test_kept_store(void)
{
	g_autoptr(GByteArray) f = g_byte_array_new();
	g_autoptr(GByteArray) in = g_byte_array_new();
	g_autoptr(GByteArray) out = NULL;
	g_autoptr(AxisTestTags) t = NULL;

	text(f, 3, "TIT2", 0, "Old Title");
	text(f, 3, "TPE1", 0, "Old Artist");
	text(f, 3, "TPE2", 0, "Old Artist");
	text(f, 3, "TALB", 0, "Old Album");
	text(f, 3, "TRCK", 0, "4/12");
	text(f, 3, "TPOS", 0, "1/1");
	text(f, 3, "TYER", 0, "2019");
	text(f, 3, "TCON", 0, "Electronic");
	text(f, 3, "TCOM", 0, "Ada Example");
	text(f, 3, "TCOP", 0, "2019 Example Records");
	text(f, 3, "TPUB", 0, "Example Records");
	text(f, 3, "TSRC", 0, "XXA001900004");
	comment(f, 3, "COMM", "", "Bought at a made-up shop");
	apic(f, 3, "image/jpeg", 70);
	txxx(f, 3, "CATALOGNUMBER", "EX-001");
	id3(in, 3, 0, f);
	info_frame(in);
	mpeg_frames(in, 12, 71);
	out = written(in, FALSE);
	t = axis_test_tags_read(in->data, in->len);
	g_assert_cmpuint(t->items->len, ==, 15);
	g_clear_pointer(&t, axis_test_tags_free);
	t = axis_test_tags_read(out->data, out->len);
	assert_mp3_values(t);
	g_assert_cmpstr(axis_test_tags_value(t, "TCON", NULL), ==, "Electronic");
	g_assert_cmpstr(axis_test_tags_value(t, "TSRC", NULL), ==, "XXA001900004");
}

/* ── The proof refuses a spoilt file (3.79) ─────────────────────── */

/* Written with the writer made to spoil it by @tamper: refused, saying
 * @reason; and without, written. */
static void
assert_tamper_refused(
	GByteArray         *in,
	AxisMusicTagTamper  tamper,
	const gchar        *reason
){
	AxisMusicTagOptions options;
	AxisMusicTagFields f;
	g_autoptr(GByteArray) out = NULL;
	g_autoptr(GByteArray) good = NULL;
	g_autofree gchar *why = NULL;
	g_autofree gchar *good_why = NULL;

	fields_fill(&f);
	memset(&options, 0, sizeof(options));
	g_assert_true(write_through(in->data, in->len, &options, &f, &good, &good_why));
	options.tamper = tamper;
	g_assert_false(write_through(in->data, in->len, &options, &f, &out, &why));
	if (strstr(why, reason) == NULL)
		g_error("refused \"%s\", not \"%s\"", why, reason);
	axis_music_tag_fields_clear(&f);
}

/*
 * The proof refuses each way of spoiling the written file, in MP3 and
 * FLAC: one byte of the audio changed, the audio's end left out, two kept
 * frames or comments swapped, one byte of a picture changed, one byte of an
 * owned value changed.
 */
static void
test_proof(void)
{
	g_autoptr(GByteArray) frames = mp3_v23_frames();
	g_autoptr(GByteArray) mp3 = g_byte_array_new();
	g_autoptr(GByteArray) flac = flac_full();

	id3(mp3, 3, 0, frames);
	mpeg_frames(mp3, 30, 41);
	assert_tamper_refused(mp3, AXIS_MUSIC_TAG_TAMPER_AUDIO_BYTE, "audio is not the download's, byte for byte");
	assert_tamper_refused(mp3, AXIS_MUSIC_TAG_TAMPER_AUDIO_END, "predicted");
	assert_tamper_refused(mp3, AXIS_MUSIC_TAG_TAMPER_SWAP, "frames that Axis does not own are not the download's");
	assert_tamper_refused(mp3, AXIS_MUSIC_TAG_TAMPER_PICTURE_BYTE,
		"frames that Axis does not own are not the download's");
	assert_tamper_refused(mp3, AXIS_MUSIC_TAG_TAMPER_OWNED_VALUE, "does not read back as written");
	assert_tamper_refused(flac, AXIS_MUSIC_TAG_TAMPER_AUDIO_BYTE, "audio is not the download's, byte for byte");
	assert_tamper_refused(flac, AXIS_MUSIC_TAG_TAMPER_AUDIO_END, "predicted");
	assert_tamper_refused(flac, AXIS_MUSIC_TAG_TAMPER_SWAP,
		"comments that Axis does not own are not the download's");
	assert_tamper_refused(flac, AXIS_MUSIC_TAG_TAMPER_PICTURE_BYTE, "metadata blocks are not the download's");
	assert_tamper_refused(flac, AXIS_MUSIC_TAG_TAMPER_OWNED_VALUE, "does not read back as written");
}

/* ── Refusals (3.79) ────────────────────────────────────────────── */

/* An MP3 of @version and @flags around one frame @frames, with audio. */
static GByteArray *
mp3_with(
	guint       version,
	guint8      flags,
	GByteArray *frames
){
	GByteArray *b = g_byte_array_new();

	id3(b, version, flags, frames);
	mpeg_frames(b, 4, 90);
	return b;
}

static void
test_refuse_mp3(void)
{
	g_autoptr(GByteArray) one = g_byte_array_new();
	g_autoptr(GByteArray) compressed = g_byte_array_new();
	g_autoptr(GByteArray) encrypted = g_byte_array_new();
	g_autoptr(GByteArray) grouped = g_byte_array_new();
	g_autoptr(GByteArray) v4_unsync = g_byte_array_new();
	g_autoptr(GByteArray) v4_dli = g_byte_array_new();
	g_autoptr(GByteArray) unknown = g_byte_array_new();
	g_autoptr(GByteArray) bad_desc = g_byte_array_new();
	g_autoptr(GByteArray) b = NULL;
	guint8 bad[] = { 5, 'x', 0, 'y' };

	text(one, 3, "TIT2", 0, "Old Title");
	frame_flags(compressed, 3, "TIT2", "\0Old", 4, 0, 0x80);
	frame_flags(encrypted, 3, "TIT2", "\0Old", 4, 0, 0x40);
	frame_flags(grouped, 3, "TIT2", "\0Old", 4, 0, 0x20);
	frame_flags(v4_unsync, 4, "TIT2", "\0Old", 4, 0, 0x02);
	frame_flags(v4_dli, 4, "TIT2", "\0Old", 4, 0, 0x01);
	frame_flags(unknown, 3, "TIT2", "\0Old", 4, 0x01, 0);
	frame(bad_desc, 3, "TXXX", bad, sizeof(bad));

	/* ID3v2.2, and a version not known. */
	b = mp3_with(2, 0, one);
	assert_refused(b, "ID3v2.2");
	g_clear_pointer(&b, g_byte_array_unref);
	b = mp3_with(5, 0, one);
	assert_refused(b, "version Axis does not know");
	g_clear_pointer(&b, g_byte_array_unref);
	/* The tag's flags. */
	b = mp3_with(3, 0x80, one);
	assert_refused(b, "unsynchronised");
	g_clear_pointer(&b, g_byte_array_unref);
	b = mp3_with(3, 0x40, one);
	assert_refused(b, "extended header");
	g_clear_pointer(&b, g_byte_array_unref);
	b = mp3_with(4, 0x10, one);
	assert_refused(b, "footer");
	g_clear_pointer(&b, g_byte_array_unref);
	b = mp3_with(3, 0x20, one);
	assert_refused(b, "experimental");
	g_clear_pointer(&b, g_byte_array_unref);
	/* The frames' flags. */
	b = mp3_with(3, 0, compressed);
	assert_refused(b, "compressed");
	g_clear_pointer(&b, g_byte_array_unref);
	b = mp3_with(3, 0, encrypted);
	assert_refused(b, "encrypted");
	g_clear_pointer(&b, g_byte_array_unref);
	b = mp3_with(3, 0, grouped);
	assert_refused(b, "a flag Axis does not write");
	g_clear_pointer(&b, g_byte_array_unref);
	b = mp3_with(4, 0, v4_unsync);
	assert_refused(b, "unsynchronised");
	g_clear_pointer(&b, g_byte_array_unref);
	b = mp3_with(4, 0, v4_dli);
	assert_refused(b, "a flag Axis does not write");
	g_clear_pointer(&b, g_byte_array_unref);
	b = mp3_with(3, 0, unknown);
	assert_refused(b, "a flag Axis does not know");
	g_clear_pointer(&b, g_byte_array_unref);
	b = mp3_with(3, 0, bad_desc);
	assert_refused(b, "description Axis cannot read");
	g_clear_pointer(&b, g_byte_array_unref);
	/* A frame past its tag. */
	{
		g_autoptr(GByteArray) f = g_byte_array_new();

		put_str(f, "TIT2");
		put32(f, 500);
		g_byte_array_append(f, (const guint8 *)"\0\0\0Old", 6);
		b = g_byte_array_new();
		g_byte_array_append(b, (const guint8 *)"ID3\003\000\000", 6);
		put_safe(b, f->len);
		g_byte_array_append(b, f->data, f->len);
		mpeg_frames(b, 4, 1);
		assert_refused(b, "runs past the end of its tag");
		g_clear_pointer(&b, g_byte_array_unref);
	}
	/* Bytes after the padding begins. */
	b = mp3_with(3, 0, one);
	b->data[10 + one->len + 30] = 'X';
	assert_refused(b, "after its padding begins");
	g_clear_pointer(&b, g_byte_array_unref);
	/* Cut short: the tag says more than the file has. */
	b = g_byte_array_new();
	id3(b, 3, 0, one);
	g_byte_array_set_size(b, b->len - 20);
	assert_refused(b, "cut short");
	g_clear_pointer(&b, g_byte_array_unref);
	/* A second tag right after the first. */
	b = g_byte_array_new();
	id3(b, 3, 0, one);
	id3(b, 3, 0, one);
	mpeg_frames(b, 4, 1);
	assert_refused(b, "second ID3v2 tag");
	g_clear_pointer(&b, g_byte_array_unref);
	/* A tag at the end (2.4's footer), alone and before an ID3v1 tag. */
	b = mp3_with(3, 0, one);
	g_byte_array_append(b, (const guint8 *)"3DI\004\000\020\000\000\000\020", 10);
	assert_refused(b, "at its end");
	g_clear_pointer(&b, g_byte_array_unref);
	b = mp3_with(3, 0, one);
	g_byte_array_append(b, (const guint8 *)"3DI\004\000\020\000\000\000\020", 10);
	id3v1(b);
	assert_refused(b, "at its end");
	g_clear_pointer(&b, g_byte_array_unref);
	/* No MP3 audio after the tag; no tag and no audio. */
	b = g_byte_array_new();
	id3(b, 3, 0, one);
	put_noise(b, 2000, 3);
	b->data[10 + one->len + 64] = 0x12;
	assert_refused(b, "not MP3 audio");
	g_clear_pointer(&b, g_byte_array_unref);
	b = g_byte_array_new();
	put_str(b, "RIFF\x10\0\0\0WAVEfmt ");
	put_noise(b, 200, 1);
	assert_refused(b, AXIS_MUSIC_TAG_NOT_WRITTEN);
	g_clear_pointer(&b, g_byte_array_unref);
	b = g_byte_array_new();
	put_str(b, "not audio at all");
	assert_refused(b, "not MP3 audio");
	g_clear_pointer(&b, g_byte_array_unref);
}

/* A tag whose header declares 100 MiB is refused from its header: the
 * reader reads no more than its first bytes. */
typedef struct
{
	GByteArray *data;
	guint64     read;
} Counted;

static gboolean
counted_read(
	gpointer  data,
	guint64   offset,
	guint8   *buffer,
	gsize     length
){
	Counted *c = data;

	g_assert_cmpuint(offset + length, <=, c->data->len);
	memcpy(buffer, c->data->data + offset, length);
	c->read += length;
	return TRUE;
}

static void
test_refuse_oversize(void)
{
	g_autoptr(GByteArray) b = g_byte_array_new();
	g_autofree gchar *why = NULL;
	Counted c = { NULL, 0 };
	AxisMusicTagFile *file;

	g_byte_array_append(b, (const guint8 *)"ID3\003\000\000", 6);
	put_safe(b, 100 * 1024 * 1024);
	mpeg_frames(b, 40, 2);
	c.data = b;
	file = axis_music_tag_file_read(counted_read, &c, b->len, &why);
	g_assert_null(file);
	g_assert_nonnull(strstr(why, "more than 16 MiB"));
	g_assert_cmpuint(c.read, <=, 12);
	assert_refused(b, "more than 16 MiB");
	g_clear_pointer(&why, g_free);
	/* A FLAC block of 16 MiB, past the file's end: refused from its
	 * header, having read the file's first 12 bytes (what kind of file it
	 * is) and the two headers. */
	g_byte_array_set_size(b, 0);
	put_str(b, "fLaC");
	g_byte_array_append(b, (const guint8 *)"\0\0\0\x22", 4);
	g_byte_array_set_size(b, b->len + 34);
	memset(b->data + 8, 0x11, 34);
	g_byte_array_append(b, (const guint8 *)"\x84\xff\xff\xff", 4);
	put_noise(b, 4000, 9);
	c.read = 0;
	file = axis_music_tag_file_read(counted_read, &c, b->len, &why);
	g_assert_null(file);
	g_assert_nonnull(strstr(why, "runs past the end of the file"));
	g_assert_cmpuint(c.read, <=, 20);
	assert_refused(b, "runs past the end of the file");
}

static void
test_refuse_flac(void)
{
	static const gchar *const one[] = { "TITLE=Old", NULL };
	g_autoptr(GPtrArray) blocks = g_ptr_array_new_with_free_func((GDestroyNotify)g_byte_array_unref);
	g_autoptr(GByteArray) b = NULL;
	g_autoptr(GByteArray) with_id3 = g_byte_array_new();
	g_autoptr(GByteArray) tag = g_byte_array_new();

	/* An ID3v2 tag before fLaC. */
	text(tag, 3, "TIT2", 0, "Old");
	g_ptr_array_add(blocks, comments_of("Example", one));
	b = flac_of(blocks);
	id3(with_id3, 3, 0, tag);
	g_byte_array_append(with_id3, b->data, b->len);
	assert_refused(with_id3, "FLAC file with an ID3v2 tag before it");
	/* A block past the end of the file. */
	g_clear_pointer(&b, g_byte_array_unref);
	b = flac_of(blocks);
	g_byte_array_set_size(b, 4 + 38 + 10);
	assert_refused(b, "runs past the end of the file");
	/* The first block not STREAMINFO. */
	g_clear_pointer(&b, g_byte_array_unref);
	b = flac_of(blocks);
	b->data[4] = 0x02;
	assert_refused(b, "not a STREAMINFO block");
	/* The invalid type, and two comment blocks. */
	g_clear_pointer(&b, g_byte_array_unref);
	b = flac_of(blocks);
	b->data[4 + 38] = 0x7f | 0x80;
	assert_refused(b, "invalid type 127");
	g_ptr_array_add(blocks, comments_of("Example", one));
	g_clear_pointer(&b, g_byte_array_unref);
	b = flac_of(blocks);
	assert_refused(b, "two comment blocks");
	g_ptr_array_remove_index(blocks, 1);
	/* A comment longer than its block, bytes after the last comment. */
	g_clear_pointer(&b, g_byte_array_unref);
	b = flac_of(blocks);
	b->data[4 + 38 + 4 + 4 + 7 + 4] = 0xff;
	assert_refused(b, "runs past the end of its comment block");
	g_clear_pointer(&b, g_byte_array_unref);
	{
		g_autoptr(GByteArray) c = comments_of("Example", one);
		g_autoptr(GPtrArray) more = g_ptr_array_new_with_free_func((GDestroyNotify)g_byte_array_unref);

		g_byte_array_append(c, (const guint8 *)"\001", 1);
		g_ptr_array_add(more, g_byte_array_ref(c));
		b = flac_of(more);
		assert_refused(b, "bytes after its last comment");
	}
	/* Bytes after the metadata that are not FLAC frames. */
	g_clear_pointer(&b, g_byte_array_unref);
	b = flac_of(blocks);
	{
		g_autoptr(AxisTestTags) t = axis_test_tags_read(b->data, b->len);

		b->data[t->region] = 0x00;
	}
	assert_refused(b, "not FLAC audio");
}

/* Ogg Vorbis, Opus and M4A are filed as they came, with the one reason. */
static void
test_refuse_formats(void)
{
	g_autoptr(GByteArray) ogg = g_byte_array_new();
	g_autoptr(GByteArray) opus = g_byte_array_new();
	g_autoptr(GByteArray) m4a = g_byte_array_new();
	g_autoptr(GByteArray) mp3 = g_byte_array_new();
	g_autoptr(GByteArray) one = g_byte_array_new();
	AxisMusicTagOptions options;
	AxisMusicTagFields f;
	g_autoptr(GByteArray) out = NULL;
	g_autofree gchar *why = NULL;

	put_str(ogg, "OggS");
	put_noise(ogg, 60, 1);
	g_byte_array_append(ogg, (const guint8 *)"\001vorbis", 7);
	put_noise(ogg, 400, 2);
	put_str(opus, "OggS");
	put_noise(opus, 24, 3);
	put_str(opus, "OpusHead");
	put_noise(opus, 400, 4);
	g_byte_array_append(m4a, (const guint8 *)"\0\0\0\x20" "ftypM4A \0\0\0\0M4A mp42isom\0\0\0\0", 32);
	put_noise(m4a, 400, 5);
	assert_refused(ogg, AXIS_MUSIC_TAG_NOT_WRITTEN);
	assert_refused(opus, AXIS_MUSIC_TAG_NOT_WRITTEN);
	assert_refused(m4a, AXIS_MUSIC_TAG_NOT_WRITTEN);
	/* What the probe said must be what the bytes say. */
	text(one, 3, "TIT2", 0, "Old");
	id3(mp3, 3, 0, one);
	mpeg_frames(mp3, 4, 1);
	fields_fill(&f);
	memset(&options, 0, sizeof(options));
	options.expected = AXIS_MUSIC_TAG_FLAC;
	g_assert_false(write_through(mp3->data, mp3->len, &options, &f, &out, &why));
	g_assert_cmpstr(why, ==, "its bytes are not those of a FLAC file");
	axis_music_tag_fields_clear(&f);
}

/* ── Hostile values (3.79) ──────────────────────────────────────── */

/*
 * Values that break their bounds: text that looks like a program's
 * option written as text, newlines and controls removed, invalid
 * UTF-8 no value (the file's own title kept), 10,000 bytes cut to 1,000 at
 * a character's boundary, an id that is no UUID and a date that is no date
 * not written (an id removed, the file's date kept); read back by the
 * tests' reader in MP3 (UTF-16) and FLAC.  (A NUL cannot be in a value: the
 * store's text has none, and a C string ends there.)
 */
static void
test_hostile_values(void)
{
	static const gchar *const entries[] = { "TITLE=Old Title", "DATE=1999", NULL };
	g_autoptr(GByteArray) frames = g_byte_array_new();
	g_autoptr(GByteArray) mp3 = g_byte_array_new();
	g_autoptr(GPtrArray) blocks = g_ptr_array_new_with_free_func((GDestroyNotify)g_byte_array_unref);
	g_autoptr(GByteArray) flac = NULL;
	g_autoptr(GByteArray) out = NULL;
	g_autoptr(GByteArray) flac_out = NULL;
	g_autoptr(AxisTestTags) t = NULL;
	g_autoptr(AxisTestTags) ft = NULL;
	g_autoptr(GString) huge = g_string_new(NULL);
	AxisMusicTagFields f;
	g_autofree gchar *why = NULL;
	g_autofree gchar *flac_why = NULL;
	const gchar *album;
	guint i;

	text(frames, 3, "TIT2", 0, "Old Title");
	text(frames, 3, "TYER", 0, "1999");
	id3(mp3, 3, 0, frames);
	mpeg_frames(mp3, 4, 8);
	g_ptr_array_add(blocks, comments_of("Example", entries));
	flac = flac_of(blocks);
	fields_fill(&f);
	g_free(f.title);
	f.title = g_strdup("Bad\xc3(UTF-8");
	g_free(f.artist);
	f.artist = g_strdup("Bo\nSample\r\x1b\x7f\xe2\x80\xae");
	for (i = 0; i < 2500; i++)
		g_string_append(huge, "Fen\xc3\xa9");
	g_free(f.album);
	f.album = g_strdup(huge->str);
	g_free(f.release_id);
	f.release_id = g_strdup("not-a-uuid");
	g_free(f.date);
	f.date = g_strdup("19-3");
	g_free(f.label);
	f.label = g_strdup("Example\0Hidden");
	g_free(f.album_artist);
	f.album_artist = g_strdup("-i /etc/passwd");
	g_assert_true(write_through(mp3->data, mp3->len, NULL, &f, &out, &why));
	g_assert_true(write_through(flac->data, flac->len, NULL, &f, &flac_out, &flac_why));
	axis_music_tag_fields_clear(&f);
	axis_test_tags_assert_kept(mp3->data, mp3->len, out->data, out->len, FALSE);
	t = axis_test_tags_read(out->data, out->len);
	ft = axis_test_tags_read(flac_out->data, flac_out->len);
	/* The title is the file's own; the date too. */
	g_assert_cmpstr(axis_test_tags_value(t, "TIT2", NULL), ==, "Old Title");
	g_assert_cmpstr(axis_test_tags_value(ft, "TITLE", NULL), ==, "Old Title");
	g_assert_cmpstr(axis_test_tags_value(t, "TYER", NULL), ==, "1999");
	g_assert_cmpstr(axis_test_tags_value(ft, "DATE", NULL), ==, "1999");
	g_assert_cmpstr(axis_test_tags_value(t, "TPE1", NULL), ==, "BoSample");
	g_assert_cmpstr(axis_test_tags_value(ft, "ARTIST", NULL), ==, "BoSample");
	g_assert_null(axis_test_tags_value(t, "TXXX", "MusicBrainz Album Id"));
	g_assert_null(axis_test_tags_value(ft, "MUSICBRAINZ_ALBUMID", NULL));
	g_assert_cmpstr(axis_test_tags_value(t, "TPUB", NULL), ==, "Example");
	g_assert_cmpstr(axis_test_tags_value(t, "TPE2", NULL), ==, "-i /etc/passwd");
	g_assert_cmpstr(axis_test_tags_value(ft, "ALBUMARTIST", NULL), ==, "-i /etc/passwd");
	album = axis_test_tags_value(t, "TALB", NULL);
	g_assert_cmpuint(strlen(album), <=, AXIS_MUSIC_TAG_VALUE_MAX);
	g_assert_cmpuint(strlen(album), >=, AXIS_MUSIC_TAG_VALUE_MAX - 1);
	g_assert_true(g_str_has_prefix(huge->str, album));
	g_assert_cmpstr(axis_test_tags_value(ft, "ALBUM", NULL), ==, album);
}

/* A FLAC file whose comment block is near FLAC's limit: Axis's values would
 * push it past its 24-bit length, so the song is filed as it came. */
static void
test_hostile_flac_limit(void)
{
	g_autoptr(GPtrArray) blocks = g_ptr_array_new_with_free_func((GDestroyNotify)g_byte_array_unref);
	g_autoptr(GByteArray) c = g_byte_array_new();
	g_autoptr(GByteArray) b = NULL;
	guint8 type = 4;
	guint32 body = 16777000;
	guint32 text = body - 4 - 4 - 4;

	g_byte_array_append(c, &type, 1);
	put32le(c, 0);
	put32le(c, 1);
	put32le(c, text);
	put_str(c, "X=");
	g_byte_array_set_size(c, 1 + body);
	memset(c->data + 1 + 14, 'a', body - 14);
	g_ptr_array_add(blocks, g_byte_array_ref(c));
	b = flac_of(blocks);
	assert_refused(b, "longer than FLAC allows");
}

/* ── A stop (3.79) ──────────────────────────────────────────────── */

typedef struct
{
	GCancellable *cancellable;
	const gchar  *at;
	guint         seen;
} StopAt;

static void
stop_at(
	gpointer     data,
	const gchar *step
){
	StopAt *s = data;

	if (strcmp(step, s->at) == 0 && s->seen++ == 0)
		g_cancellable_cancel(s->cancellable);
}

/*
 * A stop at each step of a write ends it there: "it was stopped", and when
 * it is in the copy or the comparison of the audio (2.5 MiB, three pieces),
 * within the piece (the written file shorter than it would be).  Without
 * the stop the same write succeeds.
 */
static void
test_cancelled(void)
{
	static const gchar *const steps[] = { "read", "write", "copied", "proof", "compared", NULL };
	g_autoptr(GByteArray) frames = g_byte_array_new();
	g_autoptr(GByteArray) in = g_byte_array_new();
	g_autoptr(GByteArray) whole = NULL;
	g_autofree gchar *whole_why = NULL;
	AxisMusicTagFields f;
	guint i;

	text(frames, 3, "TIT2", 0, "Old Title");
	id3(in, 3, 0, frames);
	mpeg_frames(in, 6300, 1);
	g_assert_cmpuint(in->len, >, 2 * AXIS_MUSIC_TAG_CHUNK);
	fields_fill(&f);
	{
		AxisMusicTagOptions options;
		g_autoptr(GCancellable) cancellable = g_cancellable_new();

		memset(&options, 0, sizeof(options));
		options.cancellable = cancellable;
		g_assert_true(write_through(in->data, in->len, &options, &f, &whole, &whole_why));
	}
	for (i = 0; steps[i] != NULL; i++) {
		AxisMusicTagOptions options;
		g_autoptr(GCancellable) cancellable = g_cancellable_new();
		g_autoptr(GByteArray) out = NULL;
		g_autofree gchar *why = NULL;
		StopAt s = { cancellable, steps[i], 0 };

		memset(&options, 0, sizeof(options));
		options.cancellable = cancellable;
		options.progress = stop_at;
		options.progress_data = &s;
		g_assert_false(write_through(in->data, in->len, &options, &f, &out, &why));
		g_assert_cmpstr(why, ==, "it was stopped");
		g_assert_cmpuint(s.seen, >=, 1);
		if (strcmp(steps[i], "copied") == 0)
			g_assert_cmpuint(out->len, <, whole->len);
		if (strcmp(steps[i], "read") == 0 || strcmp(steps[i], "write") == 0)
			g_assert_cmpuint(out->len, ==, 0);
	}
	axis_music_tag_fields_clear(&f);
}

int
main(int argc, char *argv[])
{
	g_autoptr(GError) error = NULL;
	gint status;

	g_test_init(&argc, &argv, NULL);
	scratch = g_dir_make_tmp("test-music-tag-XXXXXX", &error);
	g_assert_no_error(error);

	g_test_add_func("/music-tag/clean", test_clean);
	g_test_add_func("/music-tag/validators", test_validators);
	g_test_add_func("/music-tag/plan/keys", test_plan);
	g_test_add_func("/music-tag/plan/owned", test_plan_owned);
	g_test_add_func("/music-tag/exact/mp3-v23", test_exact_mp3_v23);
	g_test_add_func("/music-tag/exact/mp3-v24", test_exact_mp3_v24);
	g_test_add_func("/music-tag/exact/mp3-unicode", test_exact_mp3_unicode);
	g_test_add_func("/music-tag/exact/mp3-no-tag", test_exact_mp3_no_tag);
	g_test_add_func("/music-tag/exact/flac", test_exact_flac);
	g_test_add_func("/music-tag/exact/flac-no-comments", test_exact_flac_no_comments);
	g_test_add_func("/music-tag/exact/again", test_exact_again);
	g_test_add_func("/music-tag/kept/genres", test_kept_genres);
	g_test_add_func("/music-tag/kept/pictures", test_kept_pictures);
	g_test_add_func("/music-tag/kept/apev2-id3v1", test_kept_apev2);
	g_test_add_func("/music-tag/kept/frames", test_kept_frames);
	g_test_add_func("/music-tag/kept/store", test_kept_store);
	g_test_add_func("/music-tag/proof/spoilt", test_proof);
	g_test_add_func("/music-tag/refuse/mp3", test_refuse_mp3);
	g_test_add_func("/music-tag/refuse/oversize", test_refuse_oversize);
	g_test_add_func("/music-tag/refuse/flac", test_refuse_flac);
	g_test_add_func("/music-tag/refuse/formats", test_refuse_formats);
	g_test_add_func("/music-tag/hostile/values", test_hostile_values);
	g_test_add_func("/music-tag/hostile/flac-limit", test_hostile_flac_limit);
	g_test_add_func("/music-tag/write/cancelled", test_cancelled);
	status = g_test_run();
	g_rmdir(scratch);
	g_free(scratch);
	return status;
}
