/*
 * test-music-tag.c - Axis's own tag writer of the Music module (add-music-
 * module, stage 1c, tasks 3.2, 3.76 to 3.80): what it writes into an MP3
 * and a FLAC file, that it keeps every other byte, the proof refusing a
 * writer that spoils its file, what it refuses to write, hostile values, a
 * stop, several values as MusicBrainz Picard writes them, the facts of a
 * release kept in a file of that release, and the checksum of what was
 * proven; and (stage 6, task 8.2) the code of each refusal, the fields a
 * person keeps, the removal rule of a person's own files, what a write
 * would change, and that the import's files are written as before
 * SPDX-License-Identifier: AGPL-3.0-or-later
 *
 * Spec scenarios (music): An album is tagged; The audio changed; A file
 * Axis does not write; An Ogg, Opus or M4A album; Axis stops while a song is
 * written; A credit of several artists; A file of the same release; The
 * file read back is not the file proven.  (helper-sandbox): Hostile words;
 * A hostile file.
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
#include "probe/axis-probe-sniff.h"

#define RELEASE "c1000000-0000-4000-8000-000000000001"
#define GROUP "b1000000-0000-4000-8000-000000000001"
#define RECORDING "e1000000-0000-4000-8000-000000000004"
#define TRACK_ID "d1000000-0000-4000-8000-000000000004"
#define ARTIST_ID "a1000000-0000-4000-8000-000000000001"
#define ARTIST_TWO "a1000000-0000-4000-8000-000000000002"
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
	/* And said so: of what is dropped or trimmed besides, nothing is lost. */
	g_assert_true(axis_music_tag_clean_cuts(long_text->str));
	g_assert_false(axis_music_tag_clean_cuts(cut));
	g_string_assign(long_text, cut);
	for (i = 0; i < 600; i++)
		g_string_append(long_text, " \n");
	g_assert_false(axis_music_tag_clean_cuts(long_text->str));
	g_string_append_c(long_text, 'x');
	g_assert_true(axis_music_tag_clean_cuts(long_text->str));
	g_assert_false(axis_music_tag_clean_cuts(NULL));
	g_assert_false(axis_music_tag_clean_cuts(bad_utf8));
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
	f->artist_ids = g_strsplit(ARTIST_ID, ",", -1);
	f->album_artist_ids = g_strsplit(ARTIST_ID, ",", -1);
	f->release_types = g_strsplit("album", ",", -1);
	f->release_status = g_strdup("official");
	f->media = g_strdup("CD");
	f->barcode = g_strdup("0000000000017");
	f->catalogue = g_strdup("EX-001");
	f->label = g_strdup("Example Records");
	f->compilation = FALSE;
}

/* ── The plan ───────────────────────────────────────────────────── */

/* The values of @plan, one line each: "ID[:desc]=value", a NUL between
 * values (ID3v2.4's) shown as "\0". */
static gchar *
plan_text(const AxisMusicTagPlan *plan)
{
	GString *s = g_string_new(NULL);
	guint i;
	gsize k;

	for (i = 0; i < plan->values->len; i++) {
		const AxisMusicTagValue *v = g_ptr_array_index(plan->values, i);

		/* Ended by a NUL after its length; a NUL within only in 2.4. */
		g_assert_cmpint(v->value[v->length], ==, '\0');
		g_assert_true(plan->version == 4 || strlen(v->value) == v->length);
		g_string_append_printf(s, "%s%s%s=", v->id, v->desc != NULL ? ":" : "", v->desc != NULL ? v->desc : "");
		for (k = 0; k < v->length; k++) {
			if (v->value[k] == '\0')
				g_string_append(s, "\\0");
			else
				g_string_append_c(s, v->value[k]);
		}
		g_string_append_c(s, '\n');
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
	v3 = axis_music_tag_plan_new(AXIS_MUSIC_TAG_MP3, 3, &f, TRUE);
	v4 = axis_music_tag_plan_new(AXIS_MUSIC_TAG_MP3, 4, &f, TRUE);
	flac = axis_music_tag_plan_new(AXIS_MUSIC_TAG_FLAC, 0, &f, TRUE);
	t3 = plan_text(v3);
	t4 = plan_text(v4);
	tf = plan_text(flac);
	g_assert_cmpstr(t3, ==,
		"TIT2=A Quiet Orchard\nTPE1=Bo Sample\nTPE2=Bo Sample\nTALB=Copperfen Nights\nTRCK=4/12\nTPOS=1/2\n"
		"TYER=2019\nTORY=2018\nTXXX:originalyear=2018\n"
		"TXXX:MusicBrainz Album Id=" RELEASE "\nTXXX:MusicBrainz Release Group Id=" GROUP "\n"
		"UFID:" MB "=" RECORDING "\nTXXX:MusicBrainz Track Id=" RECORDING "\n"
		"TXXX:MusicBrainz Release Track Id=" TRACK_ID "\nTXXX:MusicBrainz Artist Id=" ARTIST_ID "\n"
		"TXXX:MusicBrainz Album Artist Id=" ARTIST_ID "\nTXXX:MusicBrainz Album Type=album\n"
		"TXXX:MusicBrainz Album Status=official\nTMED=CD\nTXXX:BARCODE=0000000000017\nTXXX:CATALOGNUMBER=EX-001\n"
		"TPUB=Example Records\n");
	g_assert_nonnull(strstr(t4, "TPOS=1/2\nTDRC=2019-03\nTDOR=2018-11-02\nTXXX:originalyear=2018\n"
		"TXXX:MusicBrainz Album Id="));
	g_assert_null(strstr(t4, "TYER"));
	g_assert_null(strstr(t4, "TORY"));
	g_assert_cmpstr(tf, ==,
		"TITLE=A Quiet Orchard\nARTIST=Bo Sample\nALBUMARTIST=Bo Sample\nALBUM=Copperfen Nights\nTRACKNUMBER=4\n"
		"TRACKTOTAL=12\nTOTALTRACKS=12\nDISCNUMBER=1\nDISCTOTAL=2\nTOTALDISCS=2\nDATE=2019-03\n"
		"ORIGINALDATE=2018-11-02\nORIGINALYEAR=2018\nMUSICBRAINZ_ALBUMID=" RELEASE "\n"
		"MUSICBRAINZ_RELEASEGROUPID=" GROUP "\nMUSICBRAINZ_TRACKID=" RECORDING "\n"
		"MUSICBRAINZ_RELEASETRACKID=" TRACK_ID "\nMUSICBRAINZ_ARTISTID=" ARTIST_ID "\n"
		"MUSICBRAINZ_ALBUMARTISTID=" ARTIST_ID "\nRELEASETYPE=album\nRELEASESTATUS=official\nMEDIA=CD\n"
		"BARCODE=0000000000017\nCATALOGNUMBER=EX-001\nLABEL=Example Records\n");
	/* A full date: TDAT, day then month. */
	g_free(f.date);
	f.date = g_strdup("2019-03-21");
	day = axis_music_tag_plan_new(AXIS_MUSIC_TAG_MP3, 3, &f, TRUE);
	td = plan_text(day);
	g_assert_nonnull(strstr(td, "TYER=2019\nTDAT=2103\nTORY=2018\n"));
	axis_music_tag_fields_clear(&f);
}

/*
 * Several values as MusicBrainz Picard writes them: every artist of a
 * credit and of the album's, in the credit's order, and the release's types
 * in lower case, the primary first, each once: joined by "/" in one frame in
 * ID3v2.3, separated by NUL in one frame in 2.4, one comment each in FLAC.
 * A list with one value that is no id is not written.
 */
static void
test_plan_lists(void)
{
	AxisMusicTagFields f;
	g_autoptr(AxisMusicTagPlan) v3 = NULL;
	g_autoptr(AxisMusicTagPlan) v4 = NULL;
	g_autoptr(AxisMusicTagPlan) flac = NULL;
	g_autoptr(AxisMusicTagPlan) bad = NULL;
	g_autofree gchar *t3 = NULL;
	g_autofree gchar *t4 = NULL;
	g_autofree gchar *tf = NULL;
	g_autofree gchar *tb = NULL;

	fields_fill(&f);
	g_strfreev(f.artist_ids);
	f.artist_ids = g_strsplit(ARTIST_ID "," ARTIST_TWO, ",", -1);
	g_strfreev(f.album_artist_ids);
	f.album_artist_ids = g_strsplit(ARTIST_TWO "," ARTIST_ID, ",", -1);
	g_strfreev(f.release_types);
	f.release_types = g_strsplit("Album,live,album,Soundtrack", ",", -1);
	v3 = axis_music_tag_plan_new(AXIS_MUSIC_TAG_MP3, 3, &f, TRUE);
	v4 = axis_music_tag_plan_new(AXIS_MUSIC_TAG_MP3, 4, &f, TRUE);
	flac = axis_music_tag_plan_new(AXIS_MUSIC_TAG_FLAC, 0, &f, TRUE);
	t3 = plan_text(v3);
	t4 = plan_text(v4);
	tf = plan_text(flac);
	g_assert_nonnull(strstr(t3, "TXXX:MusicBrainz Artist Id=" ARTIST_ID "/" ARTIST_TWO "\n"
		"TXXX:MusicBrainz Album Artist Id=" ARTIST_TWO "/" ARTIST_ID "\n"
		"TXXX:MusicBrainz Album Type=album/live/soundtrack\n"));
	g_assert_nonnull(strstr(t4, "TXXX:MusicBrainz Artist Id=" ARTIST_ID "\\0" ARTIST_TWO "\n"
		"TXXX:MusicBrainz Album Artist Id=" ARTIST_TWO "\\0" ARTIST_ID "\n"
		"TXXX:MusicBrainz Album Type=album\\0live\\0soundtrack\n"));
	g_assert_nonnull(strstr(tf, "MUSICBRAINZ_ARTISTID=" ARTIST_ID "\nMUSICBRAINZ_ARTISTID=" ARTIST_TWO "\n"
		"MUSICBRAINZ_ALBUMARTISTID=" ARTIST_TWO "\nMUSICBRAINZ_ALBUMARTISTID=" ARTIST_ID "\n"
		"RELEASETYPE=album\nRELEASETYPE=live\nRELEASETYPE=soundtrack\n"));
	/* One of them no id: none written, and the field owned only as a fact
	 * of another release. */
	g_strfreev(f.artist_ids);
	f.artist_ids = g_strsplit(ARTIST_ID ",not-an-id", ",", -1);
	bad = axis_music_tag_plan_new(AXIS_MUSIC_TAG_MP3, 3, &f, FALSE);
	tb = plan_text(bad);
	g_assert_null(strstr(tb, "MusicBrainz Artist Id="));
	g_assert_false(axis_music_tag_plan_owns_frame(bad, "TXXX", "MusicBrainz Artist Id"));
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
	g_autoptr(AxisMusicTagPlan) same = NULL;
	g_autoptr(AxisMusicTagPlan) flac_same = NULL;
	g_autoptr(AxisMusicTagPlan) various = NULL;
	static const gchar *const release_only[] = { "MusicBrainz Album Release Country", "RELEASECOUNTRY", "ASIN",
		"SCRIPT", "MusicBrainz Disc Id", "MUSICBRAINZ_DISCID", NULL };
	static const gchar *const kept[] = { "TCON", "COMM", "USLT", "APIC", "POPM", "TSSE", "TSOP", "TCOM", "TCMP",
		"TBPM", "PRIV", "GEOB", "TSRC", NULL };
	guint i;

	fields_fill(&f);
	memset(&none, 0, sizeof(none));
	full = axis_music_tag_plan_new(AXIS_MUSIC_TAG_MP3, 3, &f, FALSE);
	empty = axis_music_tag_plan_new(AXIS_MUSIC_TAG_MP3, 3, &none, TRUE);
	same = axis_music_tag_plan_new(AXIS_MUSIC_TAG_MP3, 3, &none, FALSE);
	flac = axis_music_tag_plan_new(AXIS_MUSIC_TAG_FLAC, 0, &f, FALSE);
	flac_empty = axis_music_tag_plan_new(AXIS_MUSIC_TAG_FLAC, 0, &none, TRUE);
	flac_same = axis_music_tag_plan_new(AXIS_MUSIC_TAG_FLAC, 0, &none, FALSE);
	g_assert_true(axis_music_tag_plan_owns_frame(full, "TIT2", NULL));
	g_assert_true(axis_music_tag_plan_owns_frame(full, "TDRC", NULL));
	g_assert_true(axis_music_tag_plan_owns_frame(full, "TDAT", NULL));
	g_assert_true(axis_music_tag_plan_owns_frame(full, "TDOR", NULL));
	g_assert_true(axis_music_tag_plan_owns_frame(full, "TXXX", "musicbrainz album id"));
	g_assert_true(axis_music_tag_plan_owns_frame(full, "TXXX", "MUSICBRAINZ_ALBUMID"));
	g_assert_true(axis_music_tag_plan_owns_frame(full, "UFID", MB));
	g_assert_true(axis_music_tag_plan_owns_frame(full, "TXXX", "originalyear"));
	g_assert_true(axis_music_tag_plan_owns_frame(full, "TXXX", "ORIGINALYEAR"));
	g_assert_false(axis_music_tag_plan_owns_frame(full, "UFID", "http://example.org"));
	g_assert_false(axis_music_tag_plan_owns_frame(full, "UFID", "HTTP://MUSICBRAINZ.ORG"));
	g_assert_false(axis_music_tag_plan_owns_frame(full, "TXXX", "comment"));
	g_assert_false(axis_music_tag_plan_owns_frame(full, "TXXX", "REPLAYGAIN_TRACK_GAIN"));
	g_assert_false(axis_music_tag_plan_owns_frame(full, "TXXX", NULL));
	for (i = 0; kept[i] != NULL; i++)
		g_assert_false(axis_music_tag_plan_owns_frame(full, kept[i], NULL));
	/* The facts of a release that Axis has no value for, in a file of the
	 * same release: kept. */
	for (i = 0; release_only[i] != NULL; i++)
		g_assert_false(axis_music_tag_plan_owns_frame(full, "TXXX", release_only[i]));
	/* Without values, in a file of another release: the fields of the
	 * release, never a title or a number. */
	g_assert_false(axis_music_tag_plan_owns_frame(empty, "TIT2", NULL));
	g_assert_false(axis_music_tag_plan_owns_frame(empty, "TRCK", NULL));
	g_assert_false(axis_music_tag_plan_owns_frame(empty, "TYER", NULL));
	g_assert_false(axis_music_tag_plan_owns_frame(empty, "TXXX", "originalyear"));
	g_assert_true(axis_music_tag_plan_owns_frame(empty, "TXXX", "MusicBrainz Album Id"));
	g_assert_true(axis_music_tag_plan_owns_frame(empty, "UFID", MB));
	g_assert_true(axis_music_tag_plan_owns_frame(empty, "TMED", NULL));
	g_assert_true(axis_music_tag_plan_owns_frame(empty, "TPUB", NULL));
	g_assert_true(axis_music_tag_plan_owns_frame(empty, "TXXX", "MusicBrainz Artist Id"));
	g_assert_true(axis_music_tag_plan_owns_frame(empty, "TXXX", "MusicBrainz Album Type"));
	for (i = 0; release_only[i] != NULL; i++)
		g_assert_true(axis_music_tag_plan_owns_frame(empty, "TXXX", release_only[i]));
	g_assert_cmpuint(empty->values->len, ==, 0);
	/* Without values, in a file of the same release: nothing. */
	g_assert_false(axis_music_tag_plan_owns_frame(same, "TXXX", "MusicBrainz Album Id"));
	g_assert_false(axis_music_tag_plan_owns_frame(same, "UFID", MB));
	g_assert_false(axis_music_tag_plan_owns_frame(same, "TMED", NULL));
	g_assert_false(axis_music_tag_plan_owns_frame(same, "TPUB", NULL));
	g_assert_false(axis_music_tag_plan_owns_frame(same, "TXXX", "CATALOGNUMBER"));
	g_assert_false(axis_music_tag_plan_owns_frame(same, "TXXX", "ASIN"));
	g_assert_cmpuint(same->owned, ==, 0);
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
	g_assert_true(axis_music_tag_plan_owns_comment(flac_empty, "RELEASECOUNTRY"));
	g_assert_true(axis_music_tag_plan_owns_comment(flac_empty, "musicbrainz_discid"));
	g_assert_false(axis_music_tag_plan_owns_comment(flac_same, "LABEL"));
	g_assert_false(axis_music_tag_plan_owns_comment(flac_same, "ASIN"));
	g_assert_false(axis_music_tag_plan_owns_comment(flac, "ASIN"));
	/* YEAR beside DATE: Axis's date in DATE, an old YEAR gone; kept when Axis
	 * has no date. */
	g_assert_true(axis_music_tag_plan_owns_comment(flac, "YEAR"));
	g_assert_false(axis_music_tag_plan_owns_comment(flac_empty, "YEAR"));
	/* Various Artists. */
	f.compilation = TRUE;
	various = axis_music_tag_plan_new(AXIS_MUSIC_TAG_MP3, 3, &f, FALSE);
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

/* (import-unchanged.)  While set, what each write gave (whether it wrote,
 * and the written file's bytes) is added to it, and counted. */
static GChecksum *writes_sum;
static guint writes_counted;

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
	g_autofree gchar *sum = NULL;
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
	ok = axis_music_tag_write(options, fields, source, target, &proven, &sum, why);
	g_assert_cmpint(fstat(target, &st), ==, 0);
	if (ok) {
		g_assert_null(*why);
		g_assert_cmpint(proven.st_size, ==, st.st_size);
		g_assert_cmpuint((guint64)proven.st_ino, ==, (guint64)st.st_ino);
		g_assert_nonnull(sum);
	} else {
		g_assert_nonnull(*why);
		g_assert_null(sum);
		g_test_message("not written: %s", *why);
	}
	close(source);
	close(target);
	g_assert_true(g_file_get_contents(dst, &bytes, &length, &error));
	g_assert_no_error(error);
	*out = g_byte_array_new();
	g_byte_array_append(*out, (const guint8 *)bytes, (guint)length);
	if (writes_sum != NULL) {
		g_checksum_update(writes_sum, (const guchar *)(ok ? "+" : "-"), 1);
		g_checksum_update(writes_sum, (const guchar *)bytes, (gssize)length);
		writes_counted++;
	}
	/* The checksum of what was proven is the written file's, computed here
	 * from the file (all but with the tests' hook that changes the file
	 * after the proof: then it must differ). */
	if (ok) {
		g_autofree gchar *file_sum = g_compute_checksum_for_data(G_CHECKSUM_SHA256, (const guchar *)bytes, length);

		if (options != NULL && options->tamper == AXIS_MUSIC_TAG_TAMPER_AFTER_PROOF)
			g_assert_cmpstr(sum, !=, file_sum);
		else
			g_assert_cmpstr(sum, ==, file_sum);
	}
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
	g_assert_cmpstr(axis_test_tags_value(t, "TXXX", "MusicBrainz Album Type"), ==, "album");
	g_assert_cmpstr(axis_test_tags_value(t, "TXXX", "originalyear"), ==, "2018");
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
	/* The buffer the region is copied from spoilt: the proof reads the
	 * download again from its file, and the kept frame is not its. */
	assert_tamper_refused(mp3, AXIS_MUSIC_TAG_TAMPER_KEPT_SOURCE,
		"frames that Axis does not own are not the download's");
	assert_tamper_refused(flac, AXIS_MUSIC_TAG_TAMPER_KEPT_SOURCE,
		"comments that Axis does not own are not the download's");
}

/*
 * The checksum of what was proven: the written file's own (write_through()
 * computes it from the file each time); with a byte of the file changed after
 * the proof, as a fault of the memory or the disk would, not the file's, so
 * that the volume layer's reading back refuses it (test-volume-write,
 * test-music-import).
 */
static void
test_proven_sum(void)
{
	g_autoptr(GByteArray) frames = mp3_v23_frames();
	g_autoptr(GByteArray) mp3 = g_byte_array_new();
	g_autoptr(GByteArray) flac = flac_full();
	g_autoptr(GByteArray) out = NULL;
	g_autoptr(GByteArray) flac_out = NULL;
	g_autofree gchar *why = NULL;
	g_autofree gchar *flac_why = NULL;
	AxisMusicTagOptions options;
	AxisMusicTagFields f;

	id3(mp3, 3, 0, frames);
	mpeg_frames(mp3, 30, 43);
	fields_fill(&f);
	memset(&options, 0, sizeof(options));
	options.tamper = AXIS_MUSIC_TAG_TAMPER_AFTER_PROOF;
	g_assert_true(write_through(mp3->data, mp3->len, &options, &f, &out, &why));
	g_assert_true(write_through(flac->data, flac->len, &options, &f, &flac_out, &flac_why));
	axis_music_tag_fields_clear(&f);
}

/* ── Several values, and the release (3.80) ─────────────────────── */

/* A file read from memory, counting what was read. */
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

/* @fields with several artists, album artists and types. */
static void
fields_lists(AxisMusicTagFields *f)
{
	fields_fill(f);
	g_strfreev(f->artist_ids);
	f->artist_ids = g_strsplit(ARTIST_ID "," ARTIST_TWO, ",", -1);
	g_strfreev(f->album_artist_ids);
	f->album_artist_ids = g_strsplit(ARTIST_ID "," ARTIST_TWO, ",", -1);
	g_strfreev(f->release_types);
	f->release_types = g_strsplit("album,live", ",", -1);
}

/* @in written with @f: it must be written and keep all it does not own. */
static GByteArray *
written_with(
	GByteArray               *in,
	const AxisMusicTagFields *f
){
	GByteArray *out = NULL;
	g_autofree gchar *why = NULL;

	if (!write_through(in->data, in->len, NULL, f, &out, &why))
		g_error("not written: %s", why);
	axis_test_tags_assert_kept(in->data, in->len, out->data, out->len, f->compilation);
	return out;
}

/*
 * A credit of two artists, and a live album, as MusicBrainz Picard writes
 * them (the third review's m30 and f01, read by mutagen and metaflac):
 * ID3v2.3 one TXXX each, "id1/id2" and "album/live"; ID3v2.4 one TXXX each,
 * the values separated by NUL; FLAC one comment for each value.  Written
 * twice, the same bytes.
 */
static void
test_lists_written(void)
{
	g_autoptr(GByteArray) v3_frames = g_byte_array_new();
	g_autoptr(GByteArray) v4_frames = g_byte_array_new();
	g_autoptr(GByteArray) v3 = g_byte_array_new();
	g_autoptr(GByteArray) v4 = g_byte_array_new();
	g_autoptr(GByteArray) flac = flac_full();
	g_autoptr(GByteArray) o3 = NULL;
	g_autoptr(GByteArray) o4 = NULL;
	g_autoptr(GByteArray) of = NULL;
	g_autoptr(GByteArray) again = NULL;
	g_autoptr(AxisTestTags) t3 = NULL;
	g_autoptr(AxisTestTags) t4 = NULL;
	g_autoptr(AxisTestTags) tf = NULL;
	g_autofree gchar *a3 = NULL;
	g_autofree gchar *a4 = NULL;
	g_autofree gchar *af = NULL;
	g_autofree gchar *y3 = NULL;
	g_autofree gchar *y4 = NULL;
	g_autofree gchar *yf = NULL;
	g_autofree gchar *b4 = NULL;
	AxisMusicTagFields f;

	text(v3_frames, 3, "TIT2", 0, "Old Title");
	txxx(v3_frames, 3, "MusicBrainz Artist Id", OLD_ID "/" OLD_ID);
	id3(v3, 3, 0, v3_frames);
	mpeg_frames(v3, 8, 61);
	text(v4_frames, 4, "TIT2", 0, "Old Title");
	id3(v4, 4, 0, v4_frames);
	mpeg_frames(v4, 8, 62);
	fields_lists(&f);
	o3 = written_with(v3, &f);
	o4 = written_with(v4, &f);
	of = written_with(flac, &f);
	t3 = axis_test_tags_read(o3->data, o3->len);
	t4 = axis_test_tags_read(o4->data, o4->len);
	tf = axis_test_tags_read(of->data, of->len);
	a3 = axis_test_tags_values(t3, "TXXX", "MusicBrainz Artist Id");
	a4 = axis_test_tags_values(t4, "TXXX", "MusicBrainz Artist Id");
	af = axis_test_tags_values(tf, "MUSICBRAINZ_ARTISTID", NULL);
	y3 = axis_test_tags_values(t3, "TXXX", "MusicBrainz Album Type");
	y4 = axis_test_tags_values(t4, "TXXX", "MusicBrainz Album Type");
	yf = axis_test_tags_values(tf, "RELEASETYPE", NULL);
	b4 = axis_test_tags_values(t4, "TXXX", "MusicBrainz Album Artist Id");
	g_assert_cmpstr(a3, ==, ARTIST_ID "/" ARTIST_TWO);
	g_assert_cmpuint(axis_test_tags_count(t3, "TXXX", "MusicBrainz Artist Id"), ==, 1);
	g_assert_cmpstr(y3, ==, "album/live");
	g_assert_cmpstr(a4, ==, ARTIST_ID "|" ARTIST_TWO);
	g_assert_cmpuint(axis_test_tags_count(t4, "TXXX", "MusicBrainz Artist Id"), ==, 1);
	g_assert_cmpstr(b4, ==, ARTIST_ID "|" ARTIST_TWO);
	g_assert_cmpstr(y4, ==, "album|live");
	g_assert_cmpstr(af, ==, ARTIST_ID "|" ARTIST_TWO);
	g_assert_cmpuint(axis_test_tags_count(tf, "MUSICBRAINZ_ARTISTID", NULL), ==, 2);
	g_assert_cmpstr(yf, ==, "album|live");
	g_assert_cmpuint(axis_test_tags_count(tf, "RELEASETYPE", NULL), ==, 2);
	/* Nothing grows or moves when written again. */
	again = written_with(o4, &f);
	g_assert_cmpuint(again->len, ==, o4->len);
	g_assert_true(memcmp(again->data, o4->data, o4->len) == 0);
	axis_music_tag_fields_clear(&f);
}

/* The MP3 of the third review's m30: Picard's frames of a release @release,
 * the facts of it that MusicBrainz may lack among them. */
static GByteArray *
mp3_of_release(const gchar *release)
{
	g_autoptr(GByteArray) frames = g_byte_array_new();
	GByteArray *b = g_byte_array_new();

	txxx(frames, 3, "musicbrainz album id", release);
	txxx(frames, 3, "MusicBrainz Artist Id", OLD_ID "/" OLD_ID);
	txxx(frames, 3, "MusicBrainz Album Type", "album/live");
	txxx(frames, 3, "originalyear", "1970");
	text(frames, 3, "TPUB", 0, "A Label Of Mine");
	text(frames, 3, "TMED", 0, "Vinyl");
	txxx(frames, 3, "CATALOGNUMBER", "MINE-01");
	txxx(frames, 3, "BARCODE", "0000000000024");
	txxx(frames, 3, "ASIN", "B000000000");
	txxx(frames, 3, "MusicBrainz Album Release Country", "XE");
	txxx(frames, 3, "SCRIPT", "Latn");
	txxx(frames, 3, "MusicBrainz Disc Id", "made-up-disc-id-0001");
	txxx(frames, 3, "MusicBrainz Album Status", "official");
	id3(b, 3, 0, frames);
	mpeg_frames(b, 8, 63);
	return b;
}

/* The FLAC file of the third review's f01, of release @release. */
static GByteArray *
flac_of_release(const gchar *release)
{
	g_autofree gchar *id = g_strconcat("MUSICBRAINZ_ALBUMID=", release, NULL);
	const gchar *entries[] = { id, "MUSICBRAINZ_ARTISTID=" OLD_ID, "MUSICBRAINZ_ARTISTID=" OLD_ID,
		"RELEASETYPE=album", "RELEASETYPE=live", "LABEL=A Label Of Mine", "MEDIA=Vinyl", "CATALOGNUMBER=MINE-01",
		"YEAR=1999", "ASIN=B000000000", "RELEASECOUNTRY=XE", "SCRIPT=Latn", "MUSICBRAINZ_DISCID=made-up-disc-id-0001",
		NULL };
	g_autoptr(GPtrArray) blocks = g_ptr_array_new_with_free_func((GDestroyNotify)g_byte_array_unref);

	g_ptr_array_add(blocks, comments_of("Example", entries));
	return flac_of(blocks);
}

/* Fields as for a credit and a release that MusicBrainz knows little of: no
 * artist id, type, label, medium, catalogue number or barcode. */
static void
fields_little(AxisMusicTagFields *f)
{
	fields_fill(f);
	g_clear_pointer(&f->artist_ids, g_strfreev);
	g_clear_pointer(&f->album_artist_ids, g_strfreev);
	g_clear_pointer(&f->release_types, g_strfreev);
	g_clear_pointer(&f->media, g_free);
	g_clear_pointer(&f->label, g_free);
	g_clear_pointer(&f->catalogue, g_free);
	g_clear_pointer(&f->barcode, g_free);
	g_clear_pointer(&f->release_status, g_free);
}

/*
 * A fact of the release that Axis has no value for: kept in a file of the
 * same release (its release id Axis's, in any case of the TXXX's name);
 * removed from a file of another release, and from a file that names none;
 * Axis's value written over it whenever Axis has one.  TXXX originalyear is
 * Axis's in both, as ORIGINALYEAR is in FLAC.
 */
static void
test_release_facts_mp3(void)
{
	static const gchar *const facts[][2] = { { "TPUB", NULL }, { "TMED", NULL }, { "TXXX", "CATALOGNUMBER" },
		{ "TXXX", "BARCODE" }, { "TXXX", "ASIN" }, { "TXXX", "MusicBrainz Album Release Country" },
		{ "TXXX", "SCRIPT" }, { "TXXX", "MusicBrainz Disc Id" }, { "TXXX", "MusicBrainz Artist Id" },
		{ "TXXX", "MusicBrainz Album Type" }, { "TXXX", "MusicBrainz Album Status" } };
	g_autoptr(GByteArray) same = mp3_of_release(RELEASE);
	g_autoptr(GByteArray) other = mp3_of_release(OLD_ID);
	g_autoptr(GByteArray) so = NULL;
	g_autoptr(GByteArray) oo = NULL;
	g_autoptr(GByteArray) full = NULL;
	g_autoptr(AxisTestTags) st = NULL;
	g_autoptr(AxisTestTags) ot = NULL;
	g_autoptr(AxisTestTags) ft = NULL;
	AxisMusicTagFields f;
	AxisMusicTagFields all;
	guint i;

	fields_little(&f);
	so = written_with(same, &f);
	oo = written_with(other, &f);
	st = axis_test_tags_read(so->data, so->len);
	ot = axis_test_tags_read(oo->data, oo->len);
	g_assert_cmpstr(axis_test_tags_value(st, "TPUB", NULL), ==, "A Label Of Mine");
	g_assert_cmpstr(axis_test_tags_value(st, "TMED", NULL), ==, "Vinyl");
	g_assert_cmpstr(axis_test_tags_value(st, "TXXX", "CATALOGNUMBER"), ==, "MINE-01");
	g_assert_cmpstr(axis_test_tags_value(st, "TXXX", "ASIN"), ==, "B000000000");
	g_assert_cmpstr(axis_test_tags_value(st, "TXXX", "MusicBrainz Artist Id"), ==, OLD_ID "/" OLD_ID);
	g_assert_cmpstr(axis_test_tags_value(st, "TXXX", "MusicBrainz Album Type"), ==, "album/live");
	for (i = 0; i < G_N_ELEMENTS(facts); i++) {
		g_assert_cmpuint(axis_test_tags_count(st, facts[i][0], facts[i][1]), ==, 1);
		g_assert_cmpuint(axis_test_tags_count(ot, facts[i][0], facts[i][1]), ==, 0);
	}
	/* The release id Axis's, once, in Picard's name, in both. */
	g_assert_cmpstr(axis_test_tags_value(st, "TXXX", "MusicBrainz Album Id"), ==, RELEASE);
	g_assert_cmpuint(axis_test_tags_count(st, "TXXX", "MusicBrainz Album Id"), ==, 1);
	g_assert_cmpuint(axis_test_tags_count(ot, "TXXX", "MusicBrainz Album Id"), ==, 1);
	/* originalyear: Axis's. */
	g_assert_cmpstr(axis_test_tags_value(st, "TXXX", "originalyear"), ==, "2018");
	g_assert_cmpuint(axis_test_tags_count(st, "TXXX", "originalyear"), ==, 1);
	g_assert_cmpstr(axis_test_tags_value(ot, "TXXX", "originalyear"), ==, "2018");
	/* With Axis's values: Axis's, in a file of the same release too. */
	fields_lists(&all);
	full = written_with(same, &all);
	ft = axis_test_tags_read(full->data, full->len);
	g_assert_cmpstr(axis_test_tags_value(ft, "TPUB", NULL), ==, "Example Records");
	g_assert_cmpstr(axis_test_tags_value(ft, "TMED", NULL), ==, "CD");
	g_assert_cmpstr(axis_test_tags_value(ft, "TXXX", "MusicBrainz Artist Id"), ==, ARTIST_ID "/" ARTIST_TWO);
	g_assert_cmpstr(axis_test_tags_value(ft, "TXXX", "ASIN"), ==, "B000000000");
	axis_music_tag_fields_clear(&all);
	/* Axis with no release id of its own: every file is of another release. */
	g_clear_pointer(&f.release_id, g_free);
	g_clear_pointer(&so, g_byte_array_unref);
	g_clear_pointer(&st, axis_test_tags_free);
	so = written_with(same, &f);
	st = axis_test_tags_read(so->data, so->len);
	g_assert_cmpuint(axis_test_tags_count(st, "TPUB", NULL), ==, 0);
	g_assert_cmpuint(axis_test_tags_count(st, "TXXX", "musicbrainz album id"), ==, 0);
	axis_music_tag_fields_clear(&f);
}

/* The same in FLAC; and YEAR, beside DATE, Axis's to remove when it writes
 * DATE, kept when it has no date. */
static void
test_release_facts_flac(void)
{
	static const gchar *const facts[] = { "LABEL", "MEDIA", "CATALOGNUMBER", "ASIN", "RELEASECOUNTRY", "SCRIPT",
		"MUSICBRAINZ_DISCID", NULL };
	g_autoptr(GByteArray) same = flac_of_release(RELEASE);
	g_autoptr(GByteArray) other = flac_of_release(OLD_ID);
	g_autoptr(GByteArray) so = NULL;
	g_autoptr(GByteArray) oo = NULL;
	g_autoptr(GByteArray) dateless = NULL;
	g_autoptr(AxisTestTags) st = NULL;
	g_autoptr(AxisTestTags) ot = NULL;
	g_autoptr(AxisTestTags) dt = NULL;
	g_autofree gchar *ids = NULL;
	g_autofree gchar *types = NULL;
	AxisMusicTagFields f;
	guint i;

	fields_little(&f);
	so = written_with(same, &f);
	oo = written_with(other, &f);
	st = axis_test_tags_read(so->data, so->len);
	ot = axis_test_tags_read(oo->data, oo->len);
	for (i = 0; facts[i] != NULL; i++) {
		g_assert_cmpuint(axis_test_tags_count(st, facts[i], NULL), ==, 1);
		g_assert_cmpuint(axis_test_tags_count(ot, facts[i], NULL), ==, 0);
	}
	ids = axis_test_tags_values(st, "MUSICBRAINZ_ARTISTID", NULL);
	types = axis_test_tags_values(st, "RELEASETYPE", NULL);
	g_assert_cmpstr(ids, ==, OLD_ID "|" OLD_ID);
	g_assert_cmpstr(types, ==, "album|live");
	g_assert_cmpuint(axis_test_tags_count(ot, "MUSICBRAINZ_ARTISTID", NULL), ==, 0);
	g_assert_cmpuint(axis_test_tags_count(ot, "RELEASETYPE", NULL), ==, 0);
	/* YEAR: gone beside Axis's DATE. */
	g_assert_cmpuint(axis_test_tags_count(st, "YEAR", NULL), ==, 0);
	g_assert_cmpstr(axis_test_tags_value(st, "DATE", NULL), ==, "2019-03");
	g_clear_pointer(&f.date, g_free);
	dateless = written_with(same, &f);
	dt = axis_test_tags_read(dateless->data, dateless->len);
	g_assert_cmpstr(axis_test_tags_value(dt, "YEAR", NULL), ==, "1999");
	axis_music_tag_fields_clear(&f);
}

/*
 * Whether a file is of Axis's release: its every release id (Picard's TXXX
 * or the Vorbis name in a TXXX, in any case; MUSICBRAINZ_ALBUMID in FLAC) is
 * Axis's, with a terminator after it or not; none, or one that differs, and
 * it is of another; never when Axis has no valid id.
 */
static void
test_file_of_release(void)
{
	static const struct {
		const gchar *desc[2];
		const gchar *value[2];
		gboolean     terminated;	/* the first value with a NUL after it */
		gboolean     same;
	} cases[] = {
		{ { NULL, NULL }, { NULL, NULL }, FALSE, FALSE },
		{ { "MusicBrainz Album Id", NULL }, { RELEASE, NULL }, FALSE, TRUE },
		{ { "MUSICBRAINZ_ALBUMID", NULL }, { RELEASE, NULL }, FALSE, TRUE },
		{ { "musicbrainz album id", "MUSICBRAINZ_ALBUMID" }, { RELEASE, RELEASE }, FALSE, TRUE },
		{ { "MusicBrainz Album Id", "MUSICBRAINZ_ALBUMID" }, { RELEASE, OLD_ID }, FALSE, FALSE },
		{ { "MusicBrainz Album Id", NULL }, { OLD_ID, NULL }, FALSE, FALSE },
		{ { "MusicBrainz Album Id", NULL }, { RELEASE, NULL }, TRUE, TRUE },
		{ { "MusicBrainz Album Id ", NULL }, { RELEASE, NULL }, FALSE, FALSE },
	};
	guint i;

	for (i = 0; i < G_N_ELEMENTS(cases); i++) {
		g_autoptr(GByteArray) frames = g_byte_array_new();
		g_autoptr(GByteArray) b = g_byte_array_new();
		g_autoptr(AxisMusicTagFile) file = NULL;
		g_autofree gchar *why = NULL;
		Counted c = { NULL, 0 };
		guint k;

		text(frames, 3, "TIT2", 0, "Old Title");
		for (k = 0; k < 2 && cases[i].desc[k] != NULL; k++) {
			g_autoptr(GByteArray) d = g_byte_array_new();
			gsize n = strlen(cases[i].value[k]) + (k == 0 && cases[i].terminated ? 1 : 0);

			g_byte_array_append(d, (const guint8 *)"", 1);
			g_byte_array_append(d, (const guint8 *)cases[i].desc[k], (guint)strlen(cases[i].desc[k]) + 1);
			g_byte_array_append(d, (const guint8 *)cases[i].value[k], (guint)n);
			frame(frames, 3, "TXXX", d->data, d->len);
		}
		id3(b, 3, 0, frames);
		mpeg_frames(b, 4, 64);
		c.data = b;
		file = axis_music_tag_file_read(counted_read, &c, b->len, &why);
		g_assert_nonnull(file);
		if (axis_music_tag_file_of_release(file, RELEASE) != cases[i].same)
			g_error("case %u: of the release %s", i, cases[i].same ? "no" : "yes");
		g_assert_false(axis_music_tag_file_of_release(file, "not-an-id"));
		g_assert_false(axis_music_tag_file_of_release(file, NULL));
	}
	/* FLAC. */
	{
		g_autoptr(GByteArray) same = flac_of_release(RELEASE);
		g_autoptr(GByteArray) other = flac_of_release(OLD_ID);
		g_autoptr(AxisMusicTagFile) a = NULL;
		g_autoptr(AxisMusicTagFile) b = NULL;
		g_autofree gchar *why = NULL;
		Counted ca = { same, 0 };
		Counted cb = { other, 0 };

		a = axis_music_tag_file_read(counted_read, &ca, same->len, &why);
		b = axis_music_tag_file_read(counted_read, &cb, other->len, &why);
		g_assert_true(axis_music_tag_file_of_release(a, RELEASE));
		g_assert_false(axis_music_tag_file_of_release(b, RELEASE));
	}
}

/* A FLAC file whose ids, type, status, country and disc id are comments
 * named as an MP3's TXXX frames are described, with spaces, as some taggers
 * and ffmpeg's copy of an MP3's tags write them; its release id @release. */
static GByteArray *
flac_spaced(const gchar *release)
{
	g_autofree gchar *id = g_strconcat("MUSICBRAINZ ALBUM ID=", release, NULL);
	const gchar *entries[] = { "TITLE=Old Title", id, "MusicBrainz Release Group Id=" OLD_ID,
		"MusicBrainz Track Id=" OLD_ID, "musicbrainz release track id=" OLD_ID, "MUSICBRAINZ ARTIST ID=" OLD_ID,
		"MUSICBRAINZ ALBUM ARTIST ID=" OLD_ID, "MusicBrainz Album Type=live", "MusicBrainz Album Status=bootleg",
		"MUSICBRAINZ ALBUM RELEASE COUNTRY=XE", "MusicBrainz Disc Id=made-up-disc-id-0001", "GENRE=Folk",
		"MUSICBRAINZ ALBUM COMMENT=a made-up note", NULL };
	g_autoptr(GPtrArray) blocks = g_ptr_array_new_with_free_func((GDestroyNotify)g_byte_array_unref);

	g_ptr_array_add(blocks, comments_of("Example", entries));
	return flac_of(blocks);
}

/*
 * Those comments, with spaces in their names, are Axis's as the names
 * MusicBrainz Picard writes are, in any ASCII case: removed when Axis
 * writes the field, so that no file has both spellings; "MUSICBRAINZ ALBUM
 * ID" is the file's release id for the release rule (a file of Axis's
 * release keeps its country and disc id, one of another release does not);
 * a name with spaces that is no field of Axis's is kept.
 */
static void
test_kept_spaced(void)
{
	static const gchar *const spaced[] = { "MUSICBRAINZ ALBUM ID", "MUSICBRAINZ RELEASE GROUP ID",
		"MUSICBRAINZ TRACK ID", "MUSICBRAINZ RELEASE TRACK ID", "MUSICBRAINZ ARTIST ID",
		"MUSICBRAINZ ALBUM ARTIST ID", "MUSICBRAINZ ALBUM TYPE", "MUSICBRAINZ ALBUM STATUS", NULL };
	g_autoptr(GByteArray) other = flac_spaced(OLD_ID);
	g_autoptr(GByteArray) same = flac_spaced(RELEASE);
	g_autoptr(GByteArray) oo = NULL;
	g_autoptr(GByteArray) so = NULL;
	g_autoptr(AxisTestTags) ot = NULL;
	g_autoptr(AxisTestTags) st = NULL;
	g_autoptr(AxisMusicTagPlan) plan = NULL;
	g_autoptr(AxisMusicTagFile) file = NULL;
	g_autofree gchar *why = NULL;
	AxisMusicTagFields f;
	AxisMusicTagFields none;
	Counted c = { same, 0 };
	guint i;

	fields_fill(&f);
	memset(&none, 0, sizeof(none));
	plan = axis_music_tag_plan_new(AXIS_MUSIC_TAG_FLAC, 0, &f, FALSE);
	for (i = 0; spaced[i] != NULL; i++)
		g_assert_true(axis_music_tag_plan_owns_comment(plan, spaced[i]));
	g_assert_true(axis_music_tag_plan_owns_comment(plan, "MusicBrainz Track Id"));
	g_assert_false(axis_music_tag_plan_owns_comment(plan, "MUSICBRAINZ ALBUM COMMENT"));
	g_assert_false(axis_music_tag_plan_owns_comment(plan, "MUSICBRAINZ ALBUM ID "));
	g_clear_pointer(&plan, axis_music_tag_plan_free);
	plan = axis_music_tag_plan_new(AXIS_MUSIC_TAG_FLAC, 0, &none, TRUE);
	g_assert_true(axis_music_tag_plan_owns_comment(plan, "MUSICBRAINZ ALBUM RELEASE COUNTRY"));
	g_assert_true(axis_music_tag_plan_owns_comment(plan, "musicbrainz disc id"));
	/* Every field written: the spaced names gone, Axis's once. */
	oo = written_with(other, &f);
	ot = axis_test_tags_read(oo->data, oo->len);
	for (i = 0; spaced[i] != NULL; i++)
		g_assert_cmpuint(axis_test_tags_count(ot, spaced[i], NULL), ==, 0);
	g_assert_cmpuint(axis_test_tags_count(ot, "MUSICBRAINZ ALBUM RELEASE COUNTRY", NULL), ==, 0);
	g_assert_cmpuint(axis_test_tags_count(ot, "MUSICBRAINZ DISC ID", NULL), ==, 0);
	g_assert_cmpstr(axis_test_tags_value(ot, "MUSICBRAINZ_ALBUMID", NULL), ==, RELEASE);
	g_assert_cmpuint(axis_test_tags_count(ot, "MUSICBRAINZ_ALBUMID", NULL), ==, 1);
	g_assert_cmpstr(axis_test_tags_value(ot, "MUSICBRAINZ_TRACKID", NULL), ==, RECORDING);
	g_assert_cmpuint(axis_test_tags_count(ot, "MUSICBRAINZ_TRACKID", NULL), ==, 1);
	g_assert_cmpstr(axis_test_tags_value(ot, "RELEASESTATUS", NULL), ==, "official");
	g_assert_cmpstr(axis_test_tags_value(ot, "GENRE", NULL), ==, "Folk");
	g_assert_cmpstr(axis_test_tags_value(ot, "MUSICBRAINZ ALBUM COMMENT", NULL), ==, "a made-up note");
	/* The release rule reads the spaced release id. */
	file = axis_music_tag_file_read(counted_read, &c, same->len, &why);
	g_assert_nonnull(file);
	g_assert_true(axis_music_tag_file_of_release(file, RELEASE));
	axis_music_tag_fields_clear(&f);
	fields_little(&f);
	so = written_with(same, &f);
	st = axis_test_tags_read(so->data, so->len);
	g_assert_cmpstr(axis_test_tags_value(st, "MUSICBRAINZ ALBUM RELEASE COUNTRY", NULL), ==, "XE");
	g_assert_cmpstr(axis_test_tags_value(st, "MUSICBRAINZ DISC ID", NULL), ==, "made-up-disc-id-0001");
	g_assert_cmpstr(axis_test_tags_value(st, "MUSICBRAINZ ALBUM TYPE", NULL), ==, "live");
	g_assert_cmpuint(axis_test_tags_count(st, "MUSICBRAINZ ALBUM ID", NULL), ==, 0);
	g_clear_pointer(&oo, g_byte_array_unref);
	g_clear_pointer(&ot, axis_test_tags_free);
	oo = written_with(other, &f);
	ot = axis_test_tags_read(oo->data, oo->len);
	g_assert_cmpuint(axis_test_tags_count(ot, "MUSICBRAINZ ALBUM RELEASE COUNTRY", NULL), ==, 0);
	g_assert_cmpuint(axis_test_tags_count(ot, "MUSICBRAINZ DISC ID", NULL), ==, 0);
	g_assert_cmpuint(axis_test_tags_count(ot, "MUSICBRAINZ ALBUM TYPE", NULL), ==, 0);
	axis_music_tag_fields_clear(&f);
}

/*
 * (The probe's look past an ID3v2 tag, probe-large-id3.)  An MP3 written
 * with a cover so large that its tag ends 1,454 bytes before the end of the
 * first megabyte, as in the report that change answers, in ID3v2.3 and in
 * a download's ID3v2.4: the probe names the demuxer "mp3" for the written
 * file, so ffmpeg's guess from what is left of that megabyte never decides
 * how it is read.  The writer's tag has no flag, and its padding is inside
 * its size.
 */
static void
test_probe_sniff(void)
{
	static const guint versions[] = { 3, 4 };
	const gsize end = 1048576 - 1454;
	guint v;

	for (v = 0; v < G_N_ELEMENTS(versions); v++) {
		gsize picture = 1000000;
		guint round;

		for (round = 0; round < 2; round++) {
			g_autoptr(GByteArray) frames = g_byte_array_new();
			g_autoptr(GByteArray) pic = g_byte_array_new();
			g_autoptr(GByteArray) in = g_byte_array_new();
			g_autoptr(GByteArray) out = NULL;
			g_autoptr(AxisTestTags) t = NULL;
			g_autoptr(GError) error = NULL;
			g_autofree gchar *path = g_strdup_printf("%s/sniff-%u-%u.mp3", scratch, versions[v], round);
			AxisMusicTagFields f;
			gint fd;

			text(frames, versions[v], "TIT2", 0, "Old Title");
			g_byte_array_append(pic, (const guint8 *)"\0image/jpeg\0\003Front\0", 19);
			put_noise(pic, picture, 900 + v);
			frame(frames, versions[v], "APIC", pic->data, pic->len);
			id3(in, versions[v], 0, frames);
			info_frame(in);
			mpeg_frames(in, 40, 9);
			fields_fill(&f);
			out = written_with(in, &f);
			axis_music_tag_fields_clear(&f);
			t = axis_test_tags_read(out->data, out->len);
			g_assert_cmpuint(t->version, ==, versions[v]);
			if (round == 0) {
				/* The picture's size that puts the tag's end there. */
				g_assert_cmpuint(t->region, <, end);
				picture += end - t->region;
				continue;
			}
			g_assert_cmpuint(t->region, ==, end);
			g_assert_true(g_file_set_contents(path, (const gchar *)out->data, (gssize)out->len, &error));
			g_assert_no_error(error);
			fd = open(path, O_RDONLY | O_CLOEXEC);
			g_assert_cmpint(fd, >=, 0);
			g_assert_cmpstr(axis_probe_sniff_format(fd), ==, "mp3");
			close(fd);
			g_assert_cmpint(g_unlink(path), ==, 0);
		}
	}
}

/* @s (UTF-8) in UTF-16LE after its byte order mark, then two NULs, as
 * ffmpeg ends every UTF-16 text of an ID3v2.3 frame. */
static void
put_utf16_terminated(
	GByteArray  *b,
	const gchar *s
){
	g_autofree gunichar2 *units = g_utf8_to_utf16(s, -1, NULL, NULL, NULL);
	glong i;

	g_assert_nonnull(units);
	g_byte_array_append(b, (const guint8 *)"\xff\xfe", 2);
	for (i = 0; units[i] != 0; i++) {
		guint8 two[2] = { (guint8)(units[i] & 0xff), (guint8)(units[i] >> 8) };

		g_byte_array_append(b, two, 2);
	}
	g_byte_array_append(b, (const guint8 *)"\0\0", 2);
}

/* A frame @id of @version whose body is @enc and then the @n bytes @text
 * (a NUL among them is written as one). */
static void
raw_frame(
	GByteArray  *b,
	guint        version,
	const gchar *id,
	guint8       enc,
	const gchar *text,
	gsize        n
){
	g_autoptr(GByteArray) d = g_byte_array_new();

	g_byte_array_append(d, &enc, 1);
	g_byte_array_append(d, (const guint8 *)text, (guint)n);
	frame(b, version, id, d->data, d->len);
}

/*
 * Frames whose texts end in a terminator, as ffmpeg (and many taggers)
 * write them: ISO-8859-1 with one NUL, UTF-16 with its byte order mark and
 * two NULs, UTF-8 of ID3v2.4 with one NUL and NULs between several values,
 * and an empty value that is only its terminator.  (@data: "iso", the
 * release id in ISO-8859-1; "utf16", in UTF-16; "utf8", in ID3v2.4's
 * UTF-8.)  The download is read; its release id, with its terminator, is
 * Axis's release, so that the fact Axis never has a value for (TXXX ASIN)
 * stays; each frame Axis owns is replaced, never left beside Axis's; every
 * other frame stays byte for byte; and the tests' own reader reads the
 * download's values without their terminators.
 */
static void
test_kept_terminated(gconstpointer data)
{
	const gchar *how = data;
	guint version = g_strcmp0(how, "utf8") == 0 ? 4 : 3;
	g_autoptr(GByteArray) frames = g_byte_array_new();
	g_autoptr(GByteArray) in = g_byte_array_new();
	g_autoptr(GByteArray) out = NULL;
	g_autoptr(AxisMusicTagFile) file = NULL;
	g_autoptr(AxisTestTags) a = NULL;
	g_autoptr(AxisTestTags) b = NULL;
	g_autofree gchar *why = NULL;
	g_autofree gchar *artists = NULL;
	AxisMusicTagFields f;
	Counted c = { NULL, 0 };

	if (version == 3) {
		g_autoptr(GByteArray) artist = g_byte_array_new();
		g_autoptr(GByteArray) group = g_byte_array_new();
		g_autoptr(GByteArray) mine = g_byte_array_new();

		raw_frame(frames, 3, "TIT2", 0, "Old Title\0", 10);
		put_utf16_terminated(artist, "B\xc3\xb6 S\xc3\xa4mple");
		raw_frame(frames, 3, "TPE1", 1, (const gchar *)artist->data, artist->len);
		raw_frame(frames, 3, "TALB", 0, "\0", 1);
		raw_frame(frames, 3, "TPE2", 1, "\xff\xfe\0\0", 4);
		if (g_strcmp0(how, "utf16") == 0) {
			g_autoptr(GByteArray) release = g_byte_array_new();

			put_utf16_terminated(release, "MusicBrainz Album Id");
			put_utf16_terminated(release, RELEASE);
			raw_frame(frames, 3, "TXXX", 1, (const gchar *)release->data, release->len);
		} else {
			raw_frame(frames, 3, "TXXX", 0, "MusicBrainz Album Id\0" RELEASE "\0", 21 + 36 + 1);
		}
		put_utf16_terminated(group, "MusicBrainz Release Group Id");
		put_utf16_terminated(group, OLD_ID);
		raw_frame(frames, 3, "TXXX", 1, (const gchar *)group->data, group->len);
		put_utf16_terminated(mine, "Comment Of Mine");
		put_utf16_terminated(mine, "Kept as it is");
		raw_frame(frames, 3, "TXXX", 1, (const gchar *)mine->data, mine->len);
		raw_frame(frames, 3, "TXXX", 0, "ASIN\0B000EXAMPL\0", 16);
		raw_frame(frames, 3, "TSSE", 0, "Lavf63.1.103\0", 13);
	} else {
		raw_frame(frames, 4, "TIT2", 3, "Old T\xc3\xadtle\0", 11);
		raw_frame(frames, 4, "TPE1", 3, "B\xc3\xb6\0S\xc3\xa4mple\0", 12);
		raw_frame(frames, 4, "TALB", 3, "\0", 1);
		raw_frame(frames, 4, "TXXX", 3, "MusicBrainz Album Id\0" RELEASE "\0", 21 + 36 + 1);
		raw_frame(frames, 4, "TXXX", 3, "MusicBrainz Artist Id\0" OLD_ID "\0" ARTIST_TWO "\0", 22 + 36 + 1 + 36 + 1);
		raw_frame(frames, 4, "TXXX", 3, "Comment Of Mine\0Kept\0as it is\0", 30);
		raw_frame(frames, 4, "TXXX", 3, "ASIN\0B000EXAMPL\0", 16);
		raw_frame(frames, 4, "TSSE", 3, "Lavf63.1.103\0", 13);
	}
	id3(in, version, 0, frames);
	mpeg_frames(in, 6, 37);

	/* Read: nothing refused, and of Axis's release. */
	c.data = in;
	file = axis_music_tag_file_read(counted_read, &c, in->len, &why);
	if (file == NULL)
		g_error("refused: %s", why);
	g_assert_true(axis_music_tag_file_of_release(file, RELEASE));
	g_assert_false(axis_music_tag_file_of_release(file, OLD_ID));

	/* The tests' reader: the values without their terminators. */
	a = axis_test_tags_read(in->data, in->len);
	g_assert_nonnull(a);
	g_assert_cmpstr(axis_test_tags_value(a, "TSSE", NULL), ==, "Lavf63.1.103");
	g_assert_cmpstr(axis_test_tags_value(a, "TALB", NULL), ==, "");
	g_assert_cmpstr(axis_test_tags_value(a, "TXXX", "MusicBrainz Album Id"), ==, RELEASE);
	if (version == 3) {
		g_assert_cmpstr(axis_test_tags_value(a, "TIT2", NULL), ==, "Old Title");
		g_assert_cmpstr(axis_test_tags_value(a, "TPE1", NULL), ==, "B\xc3\xb6 S\xc3\xa4mple");
		g_assert_cmpstr(axis_test_tags_value(a, "TPE2", NULL), ==, "");
		g_assert_cmpstr(axis_test_tags_value(a, "TXXX", "MusicBrainz Release Group Id"), ==, OLD_ID);
	} else {
		g_autofree gchar *two = axis_test_tags_values(a, "TPE1", NULL);
		g_autofree gchar *ids = axis_test_tags_values(a, "TXXX", "MusicBrainz Artist Id");

		g_assert_cmpstr(two, ==, "B\xc3\xb6|S\xc3\xa4mple");
		g_assert_cmpstr(ids, ==, OLD_ID "|" ARTIST_TWO);
	}

	/* Written: every frame Axis owns once, with Axis's value; the rest kept
	 * (written_with() checks it byte for byte). */
	fields_fill(&f);
	out = written_with(in, &f);
	b = axis_test_tags_read(out->data, out->len);
	g_assert_nonnull(b);
	g_assert_cmpuint(b->version, ==, version);
	g_assert_cmpuint(axis_test_tags_count(b, "TIT2", NULL), ==, 1);
	g_assert_cmpstr(axis_test_tags_value(b, "TIT2", NULL), ==, "A Quiet Orchard");
	g_assert_cmpuint(axis_test_tags_count(b, "TPE1", NULL), ==, 1);
	g_assert_cmpstr(axis_test_tags_value(b, "TPE1", NULL), ==, "Bo Sample");
	g_assert_cmpuint(axis_test_tags_count(b, "TALB", NULL), ==, 1);
	g_assert_cmpstr(axis_test_tags_value(b, "TALB", NULL), ==, "Copperfen Nights");
	g_assert_cmpuint(axis_test_tags_count(b, "TPE2", NULL), ==, 1);
	g_assert_cmpstr(axis_test_tags_value(b, "TPE2", NULL), ==, "Bo Sample");
	g_assert_cmpuint(axis_test_tags_count(b, "TXXX", "MusicBrainz Album Id"), ==, 1);
	g_assert_cmpstr(axis_test_tags_value(b, "TXXX", "MusicBrainz Album Id"), ==, RELEASE);
	g_assert_cmpuint(axis_test_tags_count(b, "TXXX", "MusicBrainz Release Group Id"), ==, 1);
	g_assert_cmpstr(axis_test_tags_value(b, "TXXX", "MusicBrainz Release Group Id"), ==, GROUP);
	g_assert_cmpuint(axis_test_tags_count(b, "TXXX", "MusicBrainz Artist Id"), ==, 1);
	artists = axis_test_tags_values(b, "TXXX", "MusicBrainz Artist Id");
	g_assert_cmpstr(artists, ==, ARTIST_ID);
	/* Of Axis's release: the fact it never has a value for stays. */
	g_assert_cmpuint(axis_test_tags_count(b, "TXXX", "ASIN"), ==, 1);
	g_assert_cmpstr(axis_test_tags_value(b, "TXXX", "ASIN"), ==, "B000EXAMPL");
	g_assert_cmpstr(axis_test_tags_value(b, "TSSE", NULL), ==, "Lavf63.1.103");
	g_assert_cmpuint(axis_test_tags_count(b, "TXXX", "Comment Of Mine"), ==, 1);
	/* Axis's own frames hold no terminator: each one's last byte is no NUL. */
	{
		static const gchar *const ids[] = { "TIT2", "TPE1", "TPE2", "TALB", NULL };
		guint i;
		guint k;

		for (i = 0; ids[i] != NULL; i++) {
			for (k = 0; k < b->items->len; k++) {
				const AxisTestTagItem *item = g_ptr_array_index(b->items, k);
				gsize n = 0;
				const guint8 *p;

				if (strcmp(item->id, ids[i]) != 0)
					continue;
				p = g_bytes_get_data(item->bytes, &n);
				g_assert_cmpuint(n, >, 11);
				g_assert_cmpuint(p[n - 1], !=, 0);
			}
		}
	}
	axis_music_tag_fields_clear(&f);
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

/*
 * A FLAC padding block that is not all zeros (the third review's f07, whose
 * padding covers the first audio frame, and f08, whose padding runs to the
 * file's end), and metadata with no audio after it: refused, since the
 * written file would lack what the padding covers.
 */
static void
test_refuse_padding(void)
{
	static const gchar *const one[] = { "TITLE=Old", NULL };
	g_autoptr(GPtrArray) blocks = g_ptr_array_new_with_free_func((GDestroyNotify)g_byte_array_unref);
	g_autoptr(GByteArray) pad = g_byte_array_new();
	g_autoptr(GByteArray) b = NULL;
	gsize at;
	guint32 len;

	g_byte_array_set_size(pad, 100);
	memset(pad->data, 0, 100);
	g_ptr_array_add(blocks, comments_of("Example", one));
	g_ptr_array_add(blocks, block_of(1, pad->data, pad->len));
	/* One byte that is not zero. */
	b = flac_of(blocks);
	{
		g_autoptr(AxisTestTags) t = axis_test_tags_read(b->data, b->len);

		at = t->region - 100;
		b->data[at + 50] = 0x01;
	}
	assert_refused(b, "padding block whose bytes are not all zero");
	g_clear_pointer(&b, g_byte_array_unref);
	/* Its length over the first frame (604 bytes). */
	b = flac_of(blocks);
	len = 100 + 604;
	b->data[at - 3] = (guint8)(len >> 16);
	b->data[at - 2] = (guint8)(len >> 8);
	b->data[at - 1] = (guint8)len;
	assert_refused(b, "padding block whose bytes are not all zero");
	g_clear_pointer(&b, g_byte_array_unref);
	/* Its length to the file's end. */
	b = flac_of(blocks);
	len = (guint32)(b->len - at);
	b->data[at - 3] = (guint8)(len >> 16);
	b->data[at - 2] = (guint8)(len >> 8);
	b->data[at - 1] = (guint8)len;
	assert_refused(b, "padding block whose bytes are not all zero");
	g_clear_pointer(&b, g_byte_array_unref);
	/* The metadata alone, no audio. */
	b = flac_of(blocks);
	g_byte_array_set_size(b, (guint)(at + 100));
	assert_refused(b, "no FLAC audio follows its metadata");
	g_clear_pointer(&b, g_byte_array_unref);
	/* All zeros: written, the padding replaced by Axis's. */
	b = flac_of(blocks);
	{
		g_autoptr(GByteArray) out = written(b, FALSE);
	}
}

/* @n MPEG-1 Layer III frames as mpeg_frames(), their header's fourth byte
 * @fourth. */
static void
mpeg_frames_with(
	GByteArray *b,
	guint       n,
	guint32     seed,
	guint8      fourth
){
	guint8 h[4] = { 0xff, 0xfb, 0x90, fourth };
	guint i;

	for (i = 0; i < n; i++) {
		g_byte_array_append(b, h, 4);
		put_noise(b, 413, seed + i);
	}
}

/* @b's first FLAC frame header (at @at, of 6 bytes) with byte @k @value and
 * its CRC-8 made again. */
static void
flac_header_set(
	GByteArray *b,
	gsize       at,
	guint       k,
	guint8      value
){
	b->data[at + k] = value;
	b->data[at + 5] = header_crc(b->data + at, 5);
}

/*
 * The proof's second reading of where the audio begins, by code that is
 * not the reader's, refuses a file whose first audio frame the reader takes
 * and it does not: a FLAC frame header whose CRC-8 is wrong, which is not
 * frame 0, or whose channels or sampling rate are not STREAMINFO's; an MPEG
 * frame of the reserved emphasis.  Given another start than the reader's,
 * it says no; the reader's own start it takes.
 */
static void
test_refuse_second_reading(void)
{
	static const gchar *const one[] = { "TITLE=Old", NULL };
	g_autoptr(GPtrArray) blocks = g_ptr_array_new_with_free_func((GDestroyNotify)g_byte_array_unref);
	g_autoptr(GByteArray) frames = g_byte_array_new();
	g_autoptr(GByteArray) b = NULL;
	gsize at;

	g_ptr_array_add(blocks, comments_of("Example", one));
	b = flac_of(blocks);
	{
		g_autoptr(AxisTestTags) t = axis_test_tags_read(b->data, b->len);

		at = t->region;
	}
	g_clear_pointer(&b, g_byte_array_unref);
	/* The CRC-8. */
	b = flac_of(blocks);
	b->data[at + 5] ^= 0x5a;
	assert_refused(b, "by a second reading");
	g_clear_pointer(&b, g_byte_array_unref);
	/* Frame 1 first. */
	b = flac_of(blocks);
	flac_header_set(b, at, 4, 0x01);
	assert_refused(b, "by a second reading");
	g_clear_pointer(&b, g_byte_array_unref);
	/* One channel (STREAMINFO says two). */
	b = flac_of(blocks);
	flac_header_set(b, at, 3, 0x08);
	assert_refused(b, "by a second reading");
	g_clear_pointer(&b, g_byte_array_unref);
	/* 48 kHz (STREAMINFO says 44.1). */
	b = flac_of(blocks);
	flac_header_set(b, at, 2, 0xca);
	assert_refused(b, "by a second reading");
	g_clear_pointer(&b, g_byte_array_unref);
	/* The sampling rate and size from STREAMINFO (codes 0): written. */
	b = flac_of(blocks);
	flac_header_set(b, at, 2, 0xc0);
	flac_header_set(b, at, 3, 0x10);
	{
		g_autoptr(GByteArray) out = written(b, FALSE);
	}
	g_clear_pointer(&b, g_byte_array_unref);
	/* MPEG: the reserved emphasis. */
	text(frames, 3, "TIT2", 0, "Old Title");
	b = g_byte_array_new();
	id3(b, 3, 0, frames);
	mpeg_frames_with(b, 4, 12, 0x66);
	assert_refused(b, "by a second reading");
	g_clear_pointer(&b, g_byte_array_unref);
	/* The second reading itself, given the reader's start and another. */
	{
		g_autoptr(GByteArray) mp3 = g_byte_array_new();
		g_autoptr(GByteArray) flac = flac_of(blocks);
		g_autoptr(AxisMusicTagFile) m = NULL;
		g_autoptr(AxisMusicTagFile) f = NULL;
		g_autofree gchar *why = NULL;
		Counted cm = { NULL, 0 };
		Counted cf = { NULL, 0 };

		id3(mp3, 3, 0, frames);
		mpeg_frames(mp3, 4, 13);
		cm.data = mp3;
		cf.data = flac;
		m = axis_music_tag_file_read(counted_read, &cm, mp3->len, &why);
		f = axis_music_tag_file_read(counted_read, &cf, flac->len, &why);
		g_assert_nonnull(m);
		g_assert_nonnull(f);
		g_assert_true(axis_music_tag_audio_begins(counted_read, &cm, mp3->len, m));
		g_assert_true(axis_music_tag_audio_begins(counted_read, &cf, flac->len, f));
		m->audio += 1;
		f->audio += 1;
		g_assert_false(axis_music_tag_audio_begins(counted_read, &cm, mp3->len, m));
		g_assert_false(axis_music_tag_audio_begins(counted_read, &cf, flac->len, f));
		m->audio -= 2;
		f->audio -= 2;
		g_assert_false(axis_music_tag_audio_begins(counted_read, &cm, mp3->len, m));
		g_assert_false(axis_music_tag_audio_begins(counted_read, &cf, flac->len, f));
	}
}

/*
 * MP3 refusals the third review named: an ID3v2.4 ASPI or SEEK frame (and
 * either in 2.3), whose offsets into the file would be wrong once the tag
 * changes size; 12 bytes that are not zeros between the tag and the first
 * frame (m07); a frame of ID3v2.4 whose size is written plain, as old
 * iTunes did, with a byte of eight bits (m20).
 */
static void
test_refuse_review(void)
{
	static const gchar *const ids[] = { "ASPI", "SEEK", NULL };
	g_autoptr(GByteArray) one = g_byte_array_new();
	g_autoptr(GByteArray) b = NULL;
	guint8 offsets[10] = { 0, 0, 0x10, 0, 0, 0, 0x01, 0, 0x02, 0x10 };
	guint i;
	guint v;

	for (i = 0; ids[i] != NULL; i++) {
		for (v = 3; v <= 4; v++) {
			g_autoptr(GByteArray) frames = g_byte_array_new();
			g_autofree gchar *reason = g_strdup_printf("has a %s frame", ids[i]);

			text(frames, v, "TIT2", 0, "Old Title");
			frame(frames, v, ids[i], offsets, sizeof(offsets));
			b = mp3_with(v, 0, frames);
			assert_refused(b, reason);
			g_clear_pointer(&b, g_byte_array_unref);
		}
	}
	/* Junk between the tag and the audio. */
	text(one, 3, "TIT2", 0, "Old Title");
	b = g_byte_array_new();
	id3(b, 3, 0, one);
	put_str(b, "made-up junk");
	mpeg_frames(b, 4, 14);
	assert_refused(b, "after the tag are not MP3 audio");
	g_clear_pointer(&b, g_byte_array_unref);
	/* A plain size of 200 in an ID3v2.4 frame. */
	{
		g_autoptr(GByteArray) frames = g_byte_array_new();
		g_autoptr(GByteArray) body = g_byte_array_new();

		g_byte_array_append(body, (const guint8 *)"\0", 1);
		put_noise(body, 199, 15);
		put_str(frames, "TXXX");
		put32(frames, 200);
		g_byte_array_append(frames, (const guint8 *)"\0\0", 2);
		g_byte_array_append(frames, body->data, body->len);
		b = mp3_with(4, 0, frames);
		assert_refused(b, "not written as ID3v2.4 writes it");
	}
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

/* ── The codes of the refusals (8.2, R1) ────────────────────────── */

/* A bit for each code that assert_code() saw. */
static guint32 codes_seen;

/* @in is not written with every field, for the code @code, nothing of it
 * written; and when it is the reader that refuses it, by the same code. */
static void
assert_code(
	GByteArray          *in,
	AxisMusicTagRefusal  code
){
	AxisMusicTagOptions options;
	AxisMusicTagFields f;
	AxisMusicTagRefusal said = AXIS_MUSIC_TAG_REFUSAL_NONE;
	AxisMusicTagRefusal read = AXIS_MUSIC_TAG_REFUSAL_NONE;
	g_autoptr(GByteArray) out = NULL;
	g_autoptr(AxisMusicTagFile) file = NULL;
	g_autofree gchar *why = NULL;
	g_autofree gchar *read_why = NULL;
	Counted c = { in, 0 };

	fields_fill(&f);
	memset(&options, 0, sizeof(options));
	options.refusal = &said;
	g_assert_false(write_through(in->data, in->len, &options, &f, &out, &why));
	if (said != code)
		g_error("refused \"%s\" as %s, not %s", why, axis_music_tag_refusal_name(said),
			axis_music_tag_refusal_name(code));
	g_assert_cmpuint(out->len, ==, 0);
	file = axis_music_tag_file_read_full(counted_read, &c, in->len, &read, &read_why);
	if (file == NULL) {
		g_assert_cmpint(read, ==, code);
		g_assert_cmpstr(read_why, ==, why);
	} else {
		g_assert_cmpint(read, ==, AXIS_MUSIC_TAG_REFUSAL_NONE);
		g_assert_null(read_why);
	}
	codes_seen |= 1u << code;
	axis_music_tag_fields_clear(&f);
}

/* An MP3 of @version and @flags around @frames, which it takes, refused by
 * @code. */
static void
assert_mp3_code(
	guint                version,
	guint8               flags,
	GByteArray          *frames,
	AxisMusicTagRefusal  code
){
	g_autoptr(GByteArray) held = frames;
	g_autoptr(GByteArray) b = mp3_with(version, flags, held);

	assert_code(b, code);
}

/* One frame @id of @version with a body of 5 bytes and the flags @status
 * and @format. */
static GByteArray *
one_frame(
	guint        version,
	const gchar *id,
	guint8       status,
	guint8       format
){
	GByteArray *b = g_byte_array_new();

	frame_flags(b, version, id, "\0Old", 4, status, format);
	return b;
}

/* The write of @in with its source or its new file opened so that it cannot
 * be read, or written (@out_flags: the new file's). */
static AxisMusicTagRefusal
code_of_descriptors(
	GByteArray *in,
	gint        source_flags,
	gint        out_flags
){
	g_autofree gchar *src = g_strdup_printf("%s/fd-in", scratch);
	g_autofree gchar *dst = g_strdup_printf("%s/fd-out", scratch);
	g_autofree gchar *sum = NULL;
	g_autofree gchar *why = NULL;
	AxisMusicTagRefusal said = AXIS_MUSIC_TAG_REFUSAL_NONE;
	AxisMusicTagOptions options;
	AxisMusicTagFields f;
	struct stat proven;
	gint source;
	gint target;

	fields_fill(&f);
	memset(&options, 0, sizeof(options));
	options.refusal = &said;
	g_assert_true(g_file_set_contents(src, (const gchar *)in->data, (gssize)in->len, NULL));
	source = open(src, source_flags | O_CLOEXEC);
	target = open(dst, out_flags | O_CREAT | O_EXCL | O_CLOEXEC, 0644);
	g_assert_cmpint(source, >=, 0);
	g_assert_cmpint(target, >=, 0);
	g_assert_false(axis_music_tag_write(&options, &f, source, target, &proven, &sum, &why));
	g_assert_nonnull(why);
	g_assert_null(sum);
	close(source);
	close(target);
	g_assert_cmpint(g_unlink(src), ==, 0);
	g_assert_cmpint(g_unlink(dst), ==, 0);
	axis_music_tag_fields_clear(&f);
	codes_seen |= 1u << said;
	return said;
}

/*
 * (Task 8.2, R1.)  Each reason for which a file is not written (design.md
 * section 8) has its code, the reader's and the writer's the same, and none
 * of the codes that say what a file is, or what stopped the write, is
 * without a file here that gives it.  A written file gives none; the names
 * are the ones that are stored.
 */
static void
test_refusal_codes(void)
{
	static const gchar *const names[] = { "none", "id3v22", "unsynchronised", "extended_header", "footer",
		"tag_flags", "frame_flags", "plain_size_24", "aspi_seek", "junk_before_audio", "second_tag", "tag_at_end",
		"too_large", "too_many_items", "no_audio", "flac_id3_before", "flac_padding", "flac_blocks",
		"not_mp3_or_flac", "other", "stopped", "read_failed", "write_failed", "region_changed", "proof_size",
		"proof_audio_start", "proof_source_region", "proof_items", "proof_values", "proof_audio", "written_unreadable" };
	static const gchar *const one[] = { "TITLE=Old", NULL };
	g_autoptr(GPtrArray) blocks = g_ptr_array_new_with_free_func((GDestroyNotify)g_byte_array_unref);
	g_autoptr(GByteArray) good = NULL;
	g_autoptr(GByteArray) b = NULL;
	AxisMusicTagFields f;
	gsize at;
	guint i;

	g_assert_cmpuint(G_N_ELEMENTS(names), ==, AXIS_MUSIC_TAG_N_REFUSALS);
	for (i = 0; i < G_N_ELEMENTS(names); i++)
		g_assert_cmpstr(axis_music_tag_refusal_name((AxisMusicTagRefusal)i), ==, names[i]);
	codes_seen = 0;

	/* The ID3v2 tag. */
	assert_mp3_code(2, 0, one_frame(3, "TIT2", 0, 0), AXIS_MUSIC_TAG_REFUSAL_ID3V22);
	assert_mp3_code(5, 0, one_frame(3, "TIT2", 0, 0), AXIS_MUSIC_TAG_REFUSAL_OTHER);
	assert_mp3_code(3, 0x80, one_frame(3, "TIT2", 0, 0), AXIS_MUSIC_TAG_REFUSAL_UNSYNCHRONISED);
	assert_mp3_code(4, 0x40, one_frame(4, "TIT2", 0, 0), AXIS_MUSIC_TAG_REFUSAL_EXTENDED_HEADER);
	assert_mp3_code(4, 0x10, one_frame(4, "TIT2", 0, 0), AXIS_MUSIC_TAG_REFUSAL_FOOTER);
	assert_mp3_code(3, 0x20, one_frame(3, "TIT2", 0, 0), AXIS_MUSIC_TAG_REFUSAL_TAG_FLAGS);
	assert_mp3_code(3, 0x01, one_frame(3, "TIT2", 0, 0), AXIS_MUSIC_TAG_REFUSAL_TAG_FLAGS);
	/* Its frames. */
	assert_mp3_code(3, 0, one_frame(3, "TIT2", 0, 0x80), AXIS_MUSIC_TAG_REFUSAL_FRAME_FLAGS);
	assert_mp3_code(3, 0, one_frame(3, "TIT2", 0, 0x40), AXIS_MUSIC_TAG_REFUSAL_FRAME_FLAGS);
	assert_mp3_code(3, 0, one_frame(3, "TIT2", 0, 0x20), AXIS_MUSIC_TAG_REFUSAL_FRAME_FLAGS);
	assert_mp3_code(3, 0, one_frame(3, "TIT2", 0x01, 0), AXIS_MUSIC_TAG_REFUSAL_FRAME_FLAGS);
	assert_mp3_code(4, 0, one_frame(4, "TIT2", 0, 0x08), AXIS_MUSIC_TAG_REFUSAL_FRAME_FLAGS);
	assert_mp3_code(4, 0, one_frame(4, "TIT2", 0, 0x04), AXIS_MUSIC_TAG_REFUSAL_FRAME_FLAGS);
	assert_mp3_code(4, 0, one_frame(4, "TIT2", 0, 0x02), AXIS_MUSIC_TAG_REFUSAL_FRAME_FLAGS);
	assert_mp3_code(4, 0, one_frame(4, "TIT2", 0, 0x01), AXIS_MUSIC_TAG_REFUSAL_FRAME_FLAGS);
	assert_mp3_code(4, 0, one_frame(4, "TIT2", 0x80, 0), AXIS_MUSIC_TAG_REFUSAL_FRAME_FLAGS);
	assert_mp3_code(3, 0, one_frame(3, "ASPI", 0, 0), AXIS_MUSIC_TAG_REFUSAL_ASPI_SEEK);
	assert_mp3_code(4, 0, one_frame(4, "SEEK", 0, 0), AXIS_MUSIC_TAG_REFUSAL_ASPI_SEEK);
	assert_mp3_code(3, 0, one_frame(3, "tit2", 0, 0), AXIS_MUSIC_TAG_REFUSAL_OTHER);
	{
		GByteArray *plain = g_byte_array_new();
		GByteArray *many = g_byte_array_new();

		put_str(plain, "TIT2");
		put32(plain, 200);
		g_byte_array_append(plain, (const guint8 *)"\0\0\0", 3);
		put_noise(plain, 199, 15);
		assert_mp3_code(4, 0, plain, AXIS_MUSIC_TAG_REFUSAL_PLAIN_SIZE_24);
		for (i = 0; i <= AXIS_MUSIC_TAG_ITEMS; i++)
			frame(many, 3, "PRIV", "x", 1);
		assert_mp3_code(3, 0, many, AXIS_MUSIC_TAG_REFUSAL_TOO_MANY_ITEMS);
	}
	/* Read whole, but not with Axis's frames beside its own (the writer's
	 * own refusal). */
	{
		GByteArray *full = g_byte_array_new();

		for (i = 0; i < AXIS_MUSIC_TAG_ITEMS; i++)
			frame(full, 3, "PRIV", "x", 1);
		assert_mp3_code(3, 0, full, AXIS_MUSIC_TAG_REFUSAL_TOO_MANY_ITEMS);
	}
	/* What is around the tag. */
	{
		g_autoptr(GByteArray) f1 = one_frame(3, "TIT2", 0, 0);

		good = mp3_with(3, 0, f1);
		b = g_byte_array_new();
		id3(b, 3, 0, f1);
		id3(b, 3, 0, f1);
		mpeg_frames(b, 4, 1);
		assert_code(b, AXIS_MUSIC_TAG_REFUSAL_SECOND_TAG);
		g_clear_pointer(&b, g_byte_array_unref);
		b = mp3_with(3, 0, f1);
		g_byte_array_append(b, (const guint8 *)"3DI\004\000\020\000\000\000\020", 10);
		assert_code(b, AXIS_MUSIC_TAG_REFUSAL_TAG_AT_END);
		id3v1(b);
		assert_code(b, AXIS_MUSIC_TAG_REFUSAL_TAG_AT_END);
		g_clear_pointer(&b, g_byte_array_unref);
		/* Junk, then the audio; a tag and nothing that is audio; a tag and
		 * nothing. */
		b = g_byte_array_new();
		id3(b, 3, 0, f1);
		put_str(b, "made-up junk");
		mpeg_frames(b, 4, 14);
		assert_code(b, AXIS_MUSIC_TAG_REFUSAL_JUNK_BEFORE_AUDIO);
		g_clear_pointer(&b, g_byte_array_unref);
		b = g_byte_array_new();
		id3(b, 3, 0, f1);
		put_str(b, "words, and no audio at all");
		assert_code(b, AXIS_MUSIC_TAG_REFUSAL_NO_AUDIO);
		g_clear_pointer(&b, g_byte_array_unref);
		b = g_byte_array_new();
		id3(b, 3, 0, f1);
		assert_code(b, AXIS_MUSIC_TAG_REFUSAL_NO_AUDIO);
		g_byte_array_set_size(b, b->len - 20);
		assert_code(b, AXIS_MUSIC_TAG_REFUSAL_OTHER);
		g_clear_pointer(&b, g_byte_array_unref);
	}
	/* Junk before the audio of a file without a tag; no MP3 at all. */
	b = g_byte_array_new();
	put_str(b, "made-up junk");
	mpeg_frames(b, 4, 14);
	assert_code(b, AXIS_MUSIC_TAG_REFUSAL_JUNK_BEFORE_AUDIO);
	g_clear_pointer(&b, g_byte_array_unref);
	b = g_byte_array_new();
	put_str(b, "not audio at all");
	assert_code(b, AXIS_MUSIC_TAG_REFUSAL_NOT_MP3_OR_FLAC);
	g_clear_pointer(&b, g_byte_array_unref);
	b = g_byte_array_new();
	put_str(b, "OggS");
	put_noise(b, 200, 1);
	assert_code(b, AXIS_MUSIC_TAG_REFUSAL_NOT_MP3_OR_FLAC);
	g_clear_pointer(&b, g_byte_array_unref);
	/* A tag that says it takes 100 MiB. */
	b = g_byte_array_new();
	g_byte_array_append(b, (const guint8 *)"ID3\003\000\000", 6);
	put_safe(b, 100 * 1024 * 1024);
	mpeg_frames(b, 4, 2);
	assert_code(b, AXIS_MUSIC_TAG_REFUSAL_TOO_LARGE);
	g_clear_pointer(&b, g_byte_array_unref);

	/* FLAC. */
	g_ptr_array_add(blocks, comments_of("Example", one));
	{
		g_autoptr(GByteArray) flac = flac_of(blocks);
		g_autoptr(GByteArray) f1 = one_frame(3, "TIT2", 0, 0);
		g_autoptr(AxisTestTags) t = axis_test_tags_read(flac->data, flac->len);

		at = t->region;
		b = g_byte_array_new();
		id3(b, 3, 0, f1);
		g_byte_array_append(b, flac->data, flac->len);
		assert_code(b, AXIS_MUSIC_TAG_REFUSAL_FLAC_ID3_BEFORE);
		g_clear_pointer(&b, g_byte_array_unref);
	}
	b = flac_of(blocks);
	b->data[4] = 0x02;
	assert_code(b, AXIS_MUSIC_TAG_REFUSAL_FLAC_BLOCKS);
	g_clear_pointer(&b, g_byte_array_unref);
	b = flac_of(blocks);
	b->data[4 + 38 + 4 + 4 + 7 + 4] = 0xff;
	assert_code(b, AXIS_MUSIC_TAG_REFUSAL_FLAC_BLOCKS);
	g_clear_pointer(&b, g_byte_array_unref);
	b = flac_of(blocks);
	b->data[4 + 38 + 4 + 4 + 7 + 2] = 0xff;
	assert_code(b, AXIS_MUSIC_TAG_REFUSAL_TOO_MANY_ITEMS);
	g_clear_pointer(&b, g_byte_array_unref);
	b = flac_of(blocks);
	b->data[at] = 0x00;
	assert_code(b, AXIS_MUSIC_TAG_REFUSAL_NO_AUDIO);
	g_byte_array_set_size(b, (guint)at);
	assert_code(b, AXIS_MUSIC_TAG_REFUSAL_NO_AUDIO);
	g_clear_pointer(&b, g_byte_array_unref);
	g_ptr_array_add(blocks, block_of(1, (const guint8 *)"\0\0\001\0", 4));
	b = flac_of(blocks);
	assert_code(b, AXIS_MUSIC_TAG_REFUSAL_FLAC_PADDING);
	g_clear_pointer(&b, g_byte_array_unref);

	/* What stopped it: a file that cannot be read, one that cannot be
	 * written, one that can be written and not read back; a stop. */
	g_assert_cmpint(code_of_descriptors(good, O_WRONLY, O_RDWR), ==, AXIS_MUSIC_TAG_REFUSAL_READ_FAILED);
	g_assert_cmpint(code_of_descriptors(good, O_RDONLY, O_RDONLY), ==, AXIS_MUSIC_TAG_REFUSAL_WRITE_FAILED);
	g_assert_cmpint(code_of_descriptors(good, O_RDONLY, O_WRONLY), ==, AXIS_MUSIC_TAG_REFUSAL_WRITTEN_UNREADABLE);
	fields_fill(&f);
	{
		static const gchar *const steps[] = { "read", "write", "copied", "proof", "compared", NULL };

		for (i = 0; steps[i] != NULL; i++) {
			g_autoptr(GCancellable) cancellable = g_cancellable_new();
			g_autoptr(GByteArray) out = NULL;
			g_autofree gchar *why = NULL;
			AxisMusicTagRefusal said = AXIS_MUSIC_TAG_REFUSAL_NONE;
			AxisMusicTagOptions options;
			StopAt s = { cancellable, steps[i], 0 };

			memset(&options, 0, sizeof(options));
			options.refusal = &said;
			options.cancellable = cancellable;
			options.progress = stop_at;
			options.progress_data = &s;
			/* (In one piece, the copy's stop is seen at the proof's start.) */
			g_assert_false(write_through(good->data, good->len, &options, &f, &out, &why));
			g_assert_cmpint(said, ==, AXIS_MUSIC_TAG_REFUSAL_STOPPED);
			codes_seen |= 1u << said;
		}
	}
	/* Tags other than the plan's (R11; test_region_changed()). */
	{
		g_autoptr(GByteArray) out = NULL;
		g_autofree gchar *why = NULL;
		AxisMusicTagRefusal said = AXIS_MUSIC_TAG_REFUSAL_NONE;
		AxisMusicTagOptions options;

		memset(&options, 0, sizeof(options));
		options.refusal = &said;
		options.region_sha256 = "";
		g_assert_false(write_through(good->data, good->len, &options, &f, &out, &why));
		g_assert_cmpint(said, ==, AXIS_MUSIC_TAG_REFUSAL_REGION_CHANGED);
		codes_seen |= 1u << said;
	}
	/* Written: no code, whatever was there before. */
	{
		g_autoptr(GByteArray) out = NULL;
		g_autofree gchar *why = NULL;
		AxisMusicTagRefusal said = AXIS_MUSIC_TAG_REFUSAL_OTHER;
		AxisMusicTagOptions options;

		memset(&options, 0, sizeof(options));
		options.refusal = &said;
		g_assert_true(write_through(good->data, good->len, &options, &f, &out, &why));
		g_assert_cmpint(said, ==, AXIS_MUSIC_TAG_REFUSAL_NONE);
	}
	axis_music_tag_fields_clear(&f);
	/* Every code before the proof's was given by a file here. */
	for (i = AXIS_MUSIC_TAG_REFUSAL_ID3V22; i < AXIS_MUSIC_TAG_REFUSAL_PROOF_SIZE; i++) {
		if ((codes_seen & (1u << i)) == 0)
			g_error("no file was refused as %s", names[i]);
	}
}

/*
 * (Task 8.2, R1.)  Each step of the proof has its code, in MP3 and FLAC, so
 * that a fault of the writer is told from a file it does not write: by the
 * hook that spoils the written file, and, for where the audio begins, by a
 * file whose first frame the second reading does not take (nothing is
 * written then).  The reading back's codes are the volume layer's:
 * test-volume-write.
 */
static void
test_proof_codes(void)
{
	static const struct {
		AxisMusicTagTamper  tamper;
		AxisMusicTagRefusal code;
	} cases[] = {
		{ AXIS_MUSIC_TAG_TAMPER_AUDIO_END, AXIS_MUSIC_TAG_REFUSAL_PROOF_SIZE },
		{ AXIS_MUSIC_TAG_TAMPER_KEPT_SOURCE, AXIS_MUSIC_TAG_REFUSAL_PROOF_SOURCE_REGION },
		{ AXIS_MUSIC_TAG_TAMPER_SWAP, AXIS_MUSIC_TAG_REFUSAL_PROOF_ITEMS },
		{ AXIS_MUSIC_TAG_TAMPER_PICTURE_BYTE, AXIS_MUSIC_TAG_REFUSAL_PROOF_ITEMS },
		{ AXIS_MUSIC_TAG_TAMPER_OWNED_VALUE, AXIS_MUSIC_TAG_REFUSAL_PROOF_VALUES },
		{ AXIS_MUSIC_TAG_TAMPER_AUDIO_BYTE, AXIS_MUSIC_TAG_REFUSAL_PROOF_AUDIO },
	};
	g_autoptr(GByteArray) frames = mp3_v23_frames();
	g_autoptr(GByteArray) mp3 = g_byte_array_new();
	g_autoptr(GByteArray) flac = flac_full();
	g_autoptr(GByteArray) b = NULL;
	AxisMusicTagFields f;
	guint i;
	guint k;

	id3(mp3, 3, 0, frames);
	mpeg_frames(mp3, 30, 41);
	fields_fill(&f);
	for (i = 0; i < G_N_ELEMENTS(cases); i++) {
		for (k = 0; k < 2; k++) {
			GByteArray *in = k == 0 ? mp3 : flac;
			g_autoptr(GByteArray) out = NULL;
			g_autofree gchar *why = NULL;
			AxisMusicTagRefusal said = AXIS_MUSIC_TAG_REFUSAL_NONE;
			AxisMusicTagOptions options;

			memset(&options, 0, sizeof(options));
			options.refusal = &said;
			options.tamper = cases[i].tamper;
			g_assert_false(write_through(in->data, in->len, &options, &f, &out, &why));
			if (said != cases[i].code)
				g_error("case %u of the %s: \"%s\" is %s, not %s", i, k == 0 ? "MP3" : "FLAC", why,
					axis_music_tag_refusal_name(said), axis_music_tag_refusal_name(cases[i].code));
		}
	}
	axis_music_tag_fields_clear(&f);
	/* MPEG's reserved emphasis; FLAC's CRC-8. */
	b = g_byte_array_new();
	id3(b, 3, 0, frames);
	mpeg_frames_with(b, 4, 12, 0x66);
	assert_code(b, AXIS_MUSIC_TAG_REFUSAL_PROOF_AUDIO_START);
	g_clear_pointer(&b, g_byte_array_unref);
	b = flac_full();
	{
		g_autoptr(AxisTestTags) t = axis_test_tags_read(b->data, b->len);

		b->data[t->region + 5] ^= 0x5a;
	}
	assert_code(b, AXIS_MUSIC_TAG_REFUSAL_PROOF_AUDIO_START);
}

/* ── What a run asks of the writer (8.6, R3, R11) ───────────────── */

/* A change made to the source while it is written. */
typedef struct
{
	const gchar *step;	/* at the first of these */
	gint         fd;	/* the source, open for writing */
	guint64      at;	/* this byte changed ... */
	gboolean     grow;	/* ... or, instead, one byte added at the end */
	gboolean     done;
} Meanwhile;

static void
change_meanwhile(
	gpointer     data,
	const gchar *step
){
	Meanwhile *m = data;
	guint8 b = 0;

	if (m->step == NULL || m->done || strcmp(step, m->step) != 0)
		return;
	m->done = TRUE;
	if (m->grow) {
		struct stat st;

		g_assert_cmpint(fstat(m->fd, &st), ==, 0);
		g_assert_cmpint(pwrite(m->fd, "x", 1, st.st_size), ==, 1);
		return;
	}
	g_assert_cmpint(pread(m->fd, &b, 1, (off_t)m->at), ==, 1);
	b ^= 0x01;
	g_assert_cmpint(pwrite(m->fd, &b, 1, (off_t)m->at), ==, 1);
}

/* @in written, with what a run gives: the code; the bytes that reached the
 * new file in *@written; the source's sum in *@source_sum. */
static AxisMusicTagRefusal
run_write(
	GByteArray    *in,
	const gchar   *region_sha256,
	Meanwhile     *meanwhile,
	gboolean       ask,
	goffset       *written,
	gchar        **source_sum
){
	g_autofree gchar *src = g_strdup_printf("%s/run-in", scratch);
	g_autofree gchar *dst = g_strdup_printf("%s/run-out", scratch);
	g_autofree gchar *sum = NULL;
	g_autofree gchar *why = NULL;
	AxisMusicTagRefusal said = AXIS_MUSIC_TAG_REFUSAL_NONE;
	AxisMusicTagOptions options;
	AxisMusicTagFields f;
	struct stat proven;
	struct stat st;
	gboolean ok;
	gint source;
	gint target;

	fields_fill(&f);
	*source_sum = g_strdup("what was there before");
	g_assert_true(g_file_set_contents(src, (const gchar *)in->data, (gssize)in->len, NULL));
	source = open(src, O_RDWR | O_CLOEXEC);
	target = open(dst, O_RDWR | O_CREAT | O_EXCL | O_CLOEXEC, 0600);
	g_assert_cmpint(source, >=, 0);
	g_assert_cmpint(target, >=, 0);
	memset(&options, 0, sizeof(options));
	options.refusal = &said;
	options.region_sha256 = region_sha256;
	if (ask) {
		g_clear_pointer(source_sum, g_free);
		*source_sum = GINT_TO_POINTER(1);	/* (Set by the writer whatever comes.) */
		options.source_sha256 = source_sum;
	}
	if (meanwhile != NULL) {
		meanwhile->fd = source;
		options.progress = change_meanwhile;
		options.progress_data = meanwhile;
	}
	ok = axis_music_tag_write(&options, &f, source, target, &proven, &sum, &why);
	g_assert_true(ok == (said == AXIS_MUSIC_TAG_REFUSAL_NONE));
	g_assert_true(ok == (why == NULL));
	g_assert_cmpint(fstat(target, &st), ==, 0);
	*written = st.st_size;
	close(source);
	close(target);
	g_assert_cmpint(g_unlink(src), ==, 0);
	g_assert_cmpint(g_unlink(dst), ==, 0);
	axis_music_tag_fields_clear(&f);
	return said;
}

/* An MP3 with a tag, an MP3 without one, and a FLAC of more than one piece
 * of the audio. */
static GByteArray *
run_song(guint which)
{
	GByteArray *b;

	if (which == 2) {
		b = flac_full();
		put_noise(b, AXIS_MUSIC_TAG_CHUNK + 4321, 86);
		return b;
	}
	b = g_byte_array_new();
	if (which == 0) {
		g_autoptr(GByteArray) frames = mp3_v23_frames();

		id3(b, 3, 0, frames);
	}
	mpeg_frames(b, 30, 41);
	return b;
}

/*
 * (Task 8.6, R3.)  The writer gives the SHA-256 of the source as it read it,
 * which is the file's own, for an MP3 with a tag and without one, and for a
 * FLAC of several pieces.  A source that changed under the write has no sum:
 * neither one whose tags changed in a value that the write replaces (which
 * the proof of what is kept does not see), nor one that grew.  Without the
 * question, both are written as before.
 */
static void
test_source_sum(void)
{
	guint i;

	for (i = 0; i < 3; i++) {
		g_autoptr(GByteArray) in = run_song(i);
		g_autofree gchar *want = g_compute_checksum_for_data(G_CHECKSUM_SHA256, in->data, in->len);
		g_autofree gchar *got = NULL;
		goffset written = 0;

		g_assert_cmpint(run_write(in, NULL, NULL, TRUE, &written, &got), ==, AXIS_MUSIC_TAG_REFUSAL_NONE);
		g_assert_cmpstr(got, ==, want);
	}
	for (i = 0; i < 4; i++) {
		g_autoptr(GByteArray) in = run_song(0);
		const gboolean ask = i < 2;
		g_autofree gchar *got = NULL;
		Meanwhile m = { "proof", -1, 0, (i & 1) != 0, FALSE };
		const guint8 *title = memmem(in->data, in->len, "TIT2", 4);
		goffset written = 0;
		AxisMusicTagRefusal said;

		g_assert_nonnull(title);
		m.at = (guint64)(title - in->data) + 11;
		said = run_write(in, NULL, &m, ask, &written, &got);
		g_assert_true(m.done);
		if (!ask) {
			g_assert_cmpint(said, ==, AXIS_MUSIC_TAG_REFUSAL_NONE);
			continue;
		}
		g_assert_cmpint(said, ==, m.grow ? AXIS_MUSIC_TAG_REFUSAL_READ_FAILED :
			AXIS_MUSIC_TAG_REFUSAL_PROOF_SOURCE_REGION);
		g_assert_null(got);
	}
}

/*
 * (Task 8.6, R11.)  With the checksum of the tags that the plan read, a file
 * with those tags is written, and one whose tags differ in one byte, in a
 * value or in the padding, is refused before a byte is written.  A change of
 * the audio alone is not the region's.  Without a checksum nothing is asked.
 */
static void
test_region_changed(void)
{
	guint i;

	for (i = 0; i < 3; i++) {
		g_autoptr(GByteArray) in = run_song(i);
		g_autoptr(AxisTestTags) read = axis_test_tags_read(in->data, in->len);
		const guint64 length = read->region;
		g_autofree gchar *planned = g_compute_checksum_for_data(G_CHECKSUM_SHA256, in->data, (gsize)length);
		g_autofree gchar *got = NULL;
		g_autofree gchar *again = NULL;
		g_autofree gchar *other = NULL;
		goffset written = 0;

		g_assert_true((length == 0) == (i == 1));
		g_assert_cmpint(run_write(in, planned, NULL, TRUE, &written, &got), ==, AXIS_MUSIC_TAG_REFUSAL_NONE);
		g_assert_cmpint(written, >, 0);
		/* The audio's last byte. */
		in->data[in->len - 1] ^= 0x01;
		g_assert_cmpint(run_write(in, planned, NULL, TRUE, &written, &again), ==, AXIS_MUSIC_TAG_REFUSAL_NONE);
		g_assert_cmpstr(got, !=, again);
		in->data[in->len - 1] ^= 0x01;
		if (i == 1) {
			/* A tag where the plan saw none. */
			g_autoptr(GByteArray) tagged = run_song(0);

			g_assert_cmpint(run_write(tagged, planned, NULL, TRUE, &written, &other), ==,
				AXIS_MUSIC_TAG_REFUSAL_REGION_CHANGED);
		} else {
			guint8 *title = memmem(in->data, (gsize)length, i == 0 ? "TIT2" : "TITLE=", i == 0 ? 4 : 6);

			g_assert_nonnull(title);
			title[i == 0 ? 11 : 6] ^= 0x01;
			g_assert_cmpint(run_write(in, planned, NULL, TRUE, &written, &other), ==,
				AXIS_MUSIC_TAG_REFUSAL_REGION_CHANGED);
		}
		g_assert_cmpint(written, ==, 0);
		g_assert_null(other);
	}
}

/* ── What is kept, and what a write would change (8.2, R2, R4) ──── */

#define BIT(name) AXIS_MUSIC_TAG_BIT(AXIS_MUSIC_TAG_FIELD_##name)

/* Every field. */
#define ALL_FIELDS ((1u << AXIS_MUSIC_TAG_N_FIELDS) - 1)

/* "The release" (design.md section 13, Keeping a field). */
#define THE_RELEASE (BIT(RELEASE_ID) | BIT(GROUP_ID) | BIT(RECORDING_ID) | BIT(RELEASE_TRACK_ID) | BIT(RELEASE_TYPE) | \
	BIT(RELEASE_STATUS) | BIT(MEDIA) | BIT(BARCODE) | BIT(CATALOGUE) | BIT(LABEL) | BIT(RELEASE_COUNTRY) | BIT(ASIN) | \
	BIT(SCRIPT) | BIT(DISC_ID))

/* @in written with @f, the fields @kept kept, by the import's rule or, with
 * @unless_named, a person's own files'. */
static GByteArray *
written_keeping(
	GByteArray               *in,
	const AxisMusicTagFields *f,
	guint32                   kept,
	gboolean                  unless_named
){
	AxisMusicTagOptions options;
	GByteArray *out = NULL;
	g_autofree gchar *why = NULL;

	memset(&options, 0, sizeof(options));
	options.keep.fields = kept;
	options.keep.unless_named = unless_named;
	if (!write_through(in->data, in->len, &options, f, &out, &why))
		g_error("not written: %s", why);
	return out;
}

/* Each frame or comment @id (with @desc) of @in is in @out, the same bytes
 * in the same order, and @out has no other of it. */
static void
assert_key_kept(
	GByteArray  *in,
	GByteArray  *out,
	const gchar *id,
	const gchar *desc
){
	g_autoptr(AxisTestTags) a = axis_test_tags_read(in->data, in->len);
	g_autoptr(AxisTestTags) b = axis_test_tags_read(out->data, out->len);
	guint i;
	guint k = 0;

	g_assert_cmpuint(axis_test_tags_count(a, id, desc), ==, axis_test_tags_count(b, id, desc));
	for (i = 0; i < a->items->len; i++) {
		const AxisTestTagItem *x = g_ptr_array_index(a->items, i);

		if (g_ascii_strcasecmp(x->id, id) != 0 || (desc != NULL && (x->desc == NULL ||
		    g_ascii_strcasecmp(x->desc, desc) != 0)))
			continue;
		for (; k < b->items->len; k++) {
			const AxisTestTagItem *y = g_ptr_array_index(b->items, k);

			if (g_bytes_equal(x->bytes, y->bytes))
				break;
		}
		if (k++ == b->items->len)
			g_error("%s %s is not kept", id, desc != NULL ? desc : "");
	}
}

/*
 * (Task 8.2, R2.)  A field kept is not the writer's in that file: its frames
 * and comments stay byte for byte, in their order, and none of Axis's is
 * written beside them, though Axis has a value; "The release" kept in a file
 * of another release stays whole, its facts that Axis has no value for among
 * them, while the title and the rest are written; an MP3's number and total
 * are one frame, kept with either, and FLAC's are two; with every field kept
 * no frame changes.  A field that the file lacks and the mask keeps is not
 * added.
 */
static void
test_keep_mask(void)
{
	static const gchar *const facts[] = { "musicbrainz album id", "MusicBrainz Album Type", "CATALOGNUMBER", "BARCODE",
		"ASIN", "MusicBrainz Album Release Country", "SCRIPT", "MusicBrainz Disc Id", "MusicBrainz Album Status", NULL };
	static const gchar *const comments[] = { "MUSICBRAINZ_ALBUMID", "RELEASETYPE", "LABEL", "MEDIA", "CATALOGNUMBER",
		"ASIN", "RELEASECOUNTRY", "SCRIPT", "MUSICBRAINZ_DISCID", NULL };
	static const gchar *const numbers[] = { "TRACKNUMBER=9", "TRACKTOTAL=11", "TOTALTRACKS=11", "DISCNUMBER=3", NULL };
	g_autoptr(GByteArray) mp3 = mp3_of_release(OLD_ID);
	g_autoptr(GByteArray) flac = flac_of_release(OLD_ID);
	g_autoptr(GByteArray) out = NULL;
	g_autoptr(GByteArray) flac_out = NULL;
	AxisMusicTagFields f;
	guint pass;
	guint i;

	/* With every value of Axis's, and with few. */
	for (pass = 0; pass < 2; pass++) {
		g_autoptr(AxisTestTags) t = NULL;
		g_autoptr(AxisTestTags) ft = NULL;

		if (pass == 0)
			fields_fill(&f);
		else
			fields_little(&f);
		out = written_keeping(mp3, &f, THE_RELEASE, FALSE);
		flac_out = written_keeping(flac, &f, THE_RELEASE, FALSE);
		for (i = 0; facts[i] != NULL; i++)
			assert_key_kept(mp3, out, "TXXX", facts[i]);
		assert_key_kept(mp3, out, "TPUB", NULL);
		assert_key_kept(mp3, out, "TMED", NULL);
		assert_key_kept(mp3, out, "UFID", MB);
		assert_key_kept(mp3, out, "TXXX", "MusicBrainz Release Group Id");
		for (i = 0; comments[i] != NULL; i++)
			assert_key_kept(flac, flac_out, comments[i], NULL);
		assert_key_kept(flac, flac_out, "MUSICBRAINZ_TRACKID", NULL);
		t = axis_test_tags_read(out->data, out->len);
		ft = axis_test_tags_read(flac_out->data, flac_out->len);
		g_assert_cmpstr(axis_test_tags_value(t, "TIT2", NULL), ==, "A Quiet Orchard");
		g_assert_cmpstr(axis_test_tags_value(t, "TXXX", "originalyear"), ==, "2018");
		g_assert_cmpstr(axis_test_tags_value(ft, "TITLE", NULL), ==, "A Quiet Orchard");
		g_assert_cmpstr(axis_test_tags_value(t, "TPUB", NULL), ==, "A Label Of Mine");
		/* (The artists' ids are of another group, written, or removed as
		 * the other release's.) */
		g_assert_cmpstr(axis_test_tags_value(t, "TXXX", "MusicBrainz Artist Id"), ==, pass == 0 ? ARTIST_ID : NULL);
		g_assert_cmpstr(axis_test_tags_value(ft, "MUSICBRAINZ_ARTISTID", NULL), ==, pass == 0 ? ARTIST_ID : NULL);
		g_clear_pointer(&out, g_byte_array_unref);
		g_clear_pointer(&flac_out, g_byte_array_unref);
		axis_music_tag_fields_clear(&f);
	}
	fields_fill(&f);
	/* The numbers. */
	{
		g_autoptr(GByteArray) frames = g_byte_array_new();
		g_autoptr(GByteArray) in = NULL;
		g_autoptr(GPtrArray) blocks = g_ptr_array_new_with_free_func((GDestroyNotify)g_byte_array_unref);
		g_autoptr(GByteArray) in_flac = NULL;
		g_autoptr(AxisTestTags) t = NULL;
		g_autoptr(AxisTestTags) ft = NULL;

		text(frames, 3, "TRCK", 0, "9/11");
		text(frames, 3, "TPOS", 0, "3");
		in = mp3_with(3, 0, frames);
		out = written_keeping(in, &f, BIT(TRACK_TOTAL), FALSE);
		assert_key_kept(in, out, "TRCK", NULL);
		t = axis_test_tags_read(out->data, out->len);
		g_assert_cmpstr(axis_test_tags_value(t, "TPOS", NULL), ==, "1/2");
		g_clear_pointer(&out, g_byte_array_unref);
		out = written_keeping(in, &f, BIT(DISC), FALSE);
		assert_key_kept(in, out, "TPOS", NULL);
		g_clear_pointer(&out, g_byte_array_unref);
		g_ptr_array_add(blocks, comments_of("Example", numbers));
		in_flac = flac_of(blocks);
		flac_out = written_keeping(in_flac, &f, BIT(TRACK_TOTAL), FALSE);
		assert_key_kept(in_flac, flac_out, "TRACKTOTAL", NULL);
		assert_key_kept(in_flac, flac_out, "TOTALTRACKS", NULL);
		ft = axis_test_tags_read(flac_out->data, flac_out->len);
		g_assert_cmpstr(axis_test_tags_value(ft, "TRACKNUMBER", NULL), ==, "4");
		g_assert_cmpstr(axis_test_tags_value(ft, "DISCTOTAL", NULL), ==, "2");
		g_clear_pointer(&flac_out, g_byte_array_unref);
	}
	/* Everything kept: every item as it was, and no other. */
	out = written_keeping(mp3, &f, ALL_FIELDS, FALSE);
	{
		g_autoptr(AxisTestTags) a = axis_test_tags_read(mp3->data, mp3->len);
		g_autoptr(AxisTestTags) b = axis_test_tags_read(out->data, out->len);

		g_assert_cmpuint(a->items->len, ==, b->items->len);
		for (i = 0; i < a->items->len; i++) {
			const AxisTestTagItem *x = g_ptr_array_index(a->items, i);
			const AxisTestTagItem *y = g_ptr_array_index(b->items, i);

			g_assert_true(g_bytes_equal(x->bytes, y->bytes));
		}
	}
	axis_music_tag_fields_clear(&f);
}

/*
 * (Task 8.2, R2.)  The rule of a person's own files: a fact of the release
 * that Axis has no value for goes only from a file that names another
 * release.  It stays in a file with no release id, with one that cannot be
 * read, with Axis's (in capitals too), with Axis's and another's, and when
 * Axis has no release id; the import's rule removes it from each of them but
 * the file of Axis's release.  What Axis has a value for is written in all.
 */
static void
test_removal_rule(void)
{
	static const struct {
		const gchar *first;	/* its release ids */
		const gchar *second;
		gboolean     ours;	/* Axis has its id */
		gboolean     named;	/* the label goes from a person's own file */
		gboolean     import;	/* and from an import's */
	} cases[] = {
		{ NULL, NULL, TRUE, FALSE, TRUE },
		{ OLD_ID, NULL, TRUE, TRUE, TRUE },
		{ RELEASE, NULL, TRUE, FALSE, FALSE },
		{ "C1000000-0000-4000-8000-000000000001", NULL, TRUE, FALSE, TRUE },
		{ "F1000000-0000-4000-8000-000000000009", NULL, TRUE, TRUE, TRUE },
		{ "not an id", NULL, TRUE, FALSE, TRUE },
		{ "", NULL, TRUE, FALSE, TRUE },
		{ OLD_ID, RELEASE, TRUE, FALSE, TRUE },
		{ OLD_ID, "not an id", TRUE, FALSE, TRUE },
		{ OLD_ID, TRACK_ID, TRUE, TRUE, TRUE },
		{ OLD_ID, NULL, FALSE, FALSE, TRUE },
	};
	guint i;
	guint k;

	for (i = 0; i < G_N_ELEMENTS(cases); i++) {
		g_autoptr(GByteArray) frames = g_byte_array_new();
		g_autoptr(GByteArray) mp3 = NULL;
		g_autoptr(GByteArray) flac = NULL;
		g_autoptr(GPtrArray) blocks = g_ptr_array_new_with_free_func((GDestroyNotify)g_byte_array_unref);
		g_autofree gchar *one = g_strconcat("MUSICBRAINZ_ALBUMID=", cases[i].first, NULL);
		g_autofree gchar *two = g_strconcat("MusicBrainz Album Id=", cases[i].second, NULL);
		const gchar *entries[5];
		AxisMusicTagFields f;
		guint n = 0;

		text(frames, 3, "TIT2", 0, "Old Title");
		text(frames, 3, "TPUB", 0, "A Label Of Mine");
		entries[n++] = "TITLE=Old Title";
		entries[n++] = "LABEL=A Label Of Mine";
		if (cases[i].first != NULL) {
			txxx(frames, 3, "MusicBrainz Album Id", cases[i].first);
			entries[n++] = one;
		}
		if (cases[i].second != NULL) {
			txxx(frames, 3, "MUSICBRAINZ_ALBUMID", cases[i].second);
			entries[n++] = two;
		}
		entries[n] = NULL;
		mp3 = mp3_with(3, 0, frames);
		g_ptr_array_add(blocks, comments_of("Example", entries));
		flac = flac_of(blocks);
		fields_little(&f);
		if (!cases[i].ours)
			g_clear_pointer(&f.release_id, g_free);
		for (k = 0; k < 2; k++) {
			gboolean goes = k == 0 ? cases[i].import : cases[i].named;
			g_autoptr(GByteArray) out = written_keeping(mp3, &f, 0, k == 1);
			g_autoptr(GByteArray) flac_out = written_keeping(flac, &f, 0, k == 1);
			g_autoptr(AxisTestTags) t = axis_test_tags_read(out->data, out->len);
			g_autoptr(AxisTestTags) ft = axis_test_tags_read(flac_out->data, flac_out->len);

			if (axis_test_tags_count(t, "TPUB", NULL) != (goes ? 0 : 1) ||
			    axis_test_tags_count(ft, "LABEL", NULL) != (goes ? 0 : 1))
				g_error("case %u, %s: the label %s", i, k == 0 ? "the import" : "a person's file",
					goes ? "stays" : "is gone");
			if (!goes) {
				assert_key_kept(mp3, out, "TPUB", NULL);
				assert_key_kept(flac, flac_out, "LABEL", NULL);
			}
			g_assert_cmpstr(axis_test_tags_value(t, "TIT2", NULL), ==, "A Quiet Orchard");
			if (cases[i].ours) {
				g_assert_cmpstr(axis_test_tags_value(t, "TXXX", "MusicBrainz Album Id"), ==, RELEASE);
				g_assert_cmpstr(axis_test_tags_value(ft, "MUSICBRAINZ_ALBUMID", NULL), ==, RELEASE);
				g_assert_cmpuint(axis_test_tags_count(t, "TXXX", "MUSICBRAINZ_ALBUMID"), ==, 0);
			}
		}
		axis_music_tag_fields_clear(&f);
	}
}

/* What a write of @f into @in would change, by @keep: read from memory
 * alone, which it leaves as it was. */
static AxisMusicTagChanges *
changes_of(
	GByteArray               *in,
	const AxisMusicTagFields *f,
	const AxisMusicTagKeep   *keep
){
	g_autoptr(AxisMusicTagFile) file = NULL;
	g_autoptr(AxisMusicTagPlan) plan = NULL;
	g_autofree gchar *why = NULL;
	g_autofree gchar *before = g_compute_checksum_for_data(G_CHECKSUM_SHA256, in->data, in->len);
	g_autofree gchar *after = NULL;
	AxisMusicTagRefusal refusal = AXIS_MUSIC_TAG_REFUSAL_OTHER;
	AxisMusicTagChanges *changes;
	Counted c = { in, 0 };
	guint64 read;

	file = axis_music_tag_file_read(counted_read, &c, in->len, &why);
	if (file == NULL)
		g_error("refused: %s", why);
	read = c.read;
	plan = axis_music_tag_plan_for_file(file, f, keep);
	changes = axis_music_tag_would_change(file, plan, &refusal, &why);
	if (changes == NULL)
		g_error("refused: %s", why);
	g_assert_cmpint(refusal, ==, AXIS_MUSIC_TAG_REFUSAL_NONE);
	g_assert_null(why);
	/* Nothing more of the file read, its region in memory as it was. */
	g_assert_cmpuint(c.read, ==, read);
	g_assert_true(memcmp(file->region, in->data, file->audio) == 0);
	after = g_compute_checksum_for_data(G_CHECKSUM_SHA256, in->data, in->len);
	g_assert_cmpstr(after, ==, before);
	return changes;
}

/* The key @id (with @desc) of @changes; %NULL without it. */
static const AxisMusicTagChange *
change_at(
	const AxisMusicTagChanges *changes,
	const gchar               *id,
	const gchar               *desc
){
	guint i;

	for (i = 0; i < changes->keys->len; i++) {
		const AxisMusicTagChange *c = g_ptr_array_index(changes->keys, i);

		if (strcmp(c->id, id) == 0 && g_strcmp0(c->desc, desc) == 0)
			return c;
	}
	return NULL;
}

static void
assert_effect(
	const AxisMusicTagChanges *changes,
	const gchar               *id,
	const gchar               *desc,
	AxisMusicTagEffect         effect,
	const gchar               *before,
	const gchar               *after
){
	const AxisMusicTagChange *c = change_at(changes, id, desc);

	if (c == NULL)
		g_error("%s %s is not listed", id, desc != NULL ? desc : "");
	if (c->effect != effect)
		g_error("%s %s is %d, not %d", id, desc != NULL ? desc : "", c->effect, effect);
	g_assert_cmpuint(c->before->len, ==, before != NULL ? 1 : 0);
	g_assert_cmpuint(c->after->len, ==, after != NULL ? 1 : 0);
	if (before != NULL)
		g_assert_cmpstr(((const AxisMusicTagHeld *)g_ptr_array_index(c->before, 0))->value, ==, before);
	if (after != NULL)
		g_assert_cmpstr(((const AxisMusicTagValue *)g_ptr_array_index(c->after, 0))->value, ==, after);
}

/*
 * What would_change() lists of @in with @f and @keep is what the writer does
 * to it, checked by the tests' own reader: each item it says the write takes
 * out is in the file, its very bytes, and each key has in the written file
 * exactly what is listed after; the written file has no other item than
 * those and the file's others; the fields it says are the same, added to
 * what is kept, stay byte for byte; and the written file, asked again, would
 * not change at all.
 */
static void
assert_changes_written(
	GByteArray               *in,
	const AxisMusicTagFields *f,
	const AxisMusicTagKeep   *keep
){
	g_autoptr(AxisMusicTagChanges) changes = changes_of(in, f, keep);
	g_autoptr(AxisMusicTagChanges) again = NULL;
	g_autoptr(GByteArray) out = written_keeping(in, f, keep->fields, keep->unless_named);
	g_autoptr(GByteArray) same_out = NULL;
	g_autoptr(AxisTestTags) a = axis_test_tags_read(in->data, in->len);
	g_autoptr(AxisTestTags) b = axis_test_tags_read(out->data, out->len);
	guint gone = 0;
	guint made = 0;
	guint i;
	guint k;
	guint m;

	for (i = 0; i < changes->keys->len; i++) {
		const AxisMusicTagChange *c = g_ptr_array_index(changes->keys, i);
		gboolean same = (changes->same & AXIS_MUSIC_TAG_BIT(c->field)) != 0;

		g_assert_cmpuint(axis_test_tags_count(a, c->id, c->desc), ==, c->before->len);
		g_assert_cmpuint(axis_test_tags_count(b, c->id, c->desc), ==, c->after->len);
		g_assert_true(same != ((changes->changed & AXIS_MUSIC_TAG_BIT(c->field)) != 0));
		g_assert_true(!same || c->effect == AXIS_MUSIC_TAG_SAME);
		g_assert_true((c->effect == AXIS_MUSIC_TAG_ADDED) == (c->before->len == 0));
		g_assert_true((c->effect == AXIS_MUSIC_TAG_REMOVED) == (c->after->len == 0));
		gone += c->before->len;
		made += c->after->len;
		for (k = 0; k < c->before->len; k++) {
			const AxisMusicTagHeld *held = g_ptr_array_index(c->before, k);
			gboolean found = FALSE;

			for (m = 0; m < a->items->len && !found; m++)
				found = g_bytes_equal(((const AxisTestTagItem *)g_ptr_array_index(a->items, m))->bytes, held->bytes);
			g_assert_true(found);
		}
		if (c->after->len > 0) {
			const AxisMusicTagValue *first = g_ptr_array_index(c->after, 0);

			/* (The tests' reader gives the first of several values.) */
			g_assert_cmpstr(axis_test_tags_value(b, c->id, c->desc), ==, first->value);
		}
	}
	g_assert_cmpuint(a->items->len - gone, ==, b->items->len - made);
	{
		AxisMusicTagKeep more = *keep;

		more.fields |= changes->same;
		same_out = written_keeping(in, f, more.fields, more.unless_named);
		for (i = 0; i < changes->keys->len; i++) {
			const AxisMusicTagChange *c = g_ptr_array_index(changes->keys, i);

			if ((changes->same & AXIS_MUSIC_TAG_BIT(c->field)) != 0)
				assert_key_kept(in, same_out, c->id, c->desc);
		}
	}
	again = changes_of(out, f, keep);
	g_assert_cmpuint(again->changed, ==, 0);
}

/*
 * (Task 8.2, R4.)  What a write would change, key by key, from the writer's
 * own rule: an MP3 of another tagger's, one of ID3v2.4 with terminators and
 * several values, a FLAC file with spaced names, files of the same release
 * and of another, with fields kept and not; each against what the writer
 * then writes into the same file.  The same value in another encoding, a
 * number written "04", and a description in another case are no change; a
 * total added is.  What cannot be decoded is listed without a value, with
 * its bytes.  A file the writer could not write gives the refusal.
 */
static void
test_would_change(void)
{
	static const AxisMusicTagKeep import_rule;
	AxisMusicTagKeep named = { 0, TRUE };
	AxisMusicTagKeep release = { THE_RELEASE | BIT(DATE), TRUE };
	const AxisMusicTagKeep *keeps[] = { &import_rule, &named, &release };
	g_autoptr(GByteArray) frames = mp3_v23_frames();
	g_autoptr(GPtrArray) inputs = g_ptr_array_new_with_free_func((GDestroyNotify)g_byte_array_unref);
	g_autoptr(AxisMusicTagChanges) c = NULL;
	AxisMusicTagFields f;
	guint i;
	guint k;

	g_ptr_array_add(inputs, mp3_with(3, 0, frames));
	g_ptr_array_add(inputs, mp3_of_release(RELEASE));
	g_ptr_array_add(inputs, mp3_of_release(OLD_ID));
	g_ptr_array_add(inputs, flac_full());
	g_ptr_array_add(inputs, flac_spaced(OLD_ID));
	g_ptr_array_add(inputs, flac_of_release(RELEASE));
	{
		g_autoptr(GByteArray) v4 = g_byte_array_new();
		GByteArray *bare = g_byte_array_new();

		raw_frame(v4, 4, "TIT2", 3, "Old T\xc3\xadtle\0", 11);
		raw_frame(v4, 4, "TPE1", 3, "B\xc3\xb6\0S\xc3\xa4mple\0", 12);
		raw_frame(v4, 4, "TXXX", 3, "MusicBrainz Artist Id\0" ARTIST_ID "\0" ARTIST_TWO "\0", 22 + 36 + 1 + 36 + 1);
		text(v4, 4, "TDRC", 0, "2019-03");
		text(v4, 4, "TYER", 0, "2019");
		g_ptr_array_add(inputs, mp3_with(4, 0, v4));
		mpeg_frames(bare, 4, 5);
		g_ptr_array_add(inputs, bare);
	}
	for (i = 0; i < inputs->len; i++) {
		for (k = 0; k < G_N_ELEMENTS(keeps); k++) {
			fields_fill(&f);
			assert_changes_written(g_ptr_array_index(inputs, i), &f, keeps[k]);
			axis_music_tag_fields_clear(&f);
			fields_lists(&f);
			assert_changes_written(g_ptr_array_index(inputs, i), &f, keeps[k]);
			axis_music_tag_fields_clear(&f);
			fields_little(&f);
			assert_changes_written(g_ptr_array_index(inputs, i), &f, keeps[k]);
			axis_music_tag_fields_clear(&f);
		}
	}

	/* The other tagger's MP3, by name. */
	fields_fill(&f);
	c = changes_of(g_ptr_array_index(inputs, 0), &f, &import_rule);
	assert_effect(c, "TIT2", NULL, AXIS_MUSIC_TAG_CHANGED, "Old Title", "A Quiet Orchard");
	assert_effect(c, "TALB", NULL, AXIS_MUSIC_TAG_ADDED, NULL, "Copperfen Nights");
	assert_effect(c, "TYER", NULL, AXIS_MUSIC_TAG_CHANGED, "1999", "2019");
	assert_effect(c, "TDAT", NULL, AXIS_MUSIC_TAG_REMOVED, "0101", NULL);
	assert_effect(c, "TXXX", "MusicBrainz Album Id", AXIS_MUSIC_TAG_CHANGED, OLD_ID, RELEASE);
	assert_effect(c, "TXXX", "MUSICBRAINZ_ALBUMID", AXIS_MUSIC_TAG_REMOVED, OLD_ID, NULL);
	assert_effect(c, "UFID", MB, AXIS_MUSIC_TAG_CHANGED, OLD_ID, RECORDING);
	g_assert_null(change_at(c, "TCON", NULL));
	g_assert_null(change_at(c, "TCMP", NULL));
	g_clear_pointer(&c, axis_music_tag_changes_free);

	/* The same values, written otherwise; a total added; a text that cannot
	 * be decoded; two values where Axis has one. */
	{
		g_autoptr(GByteArray) d = g_byte_array_new();
		g_autoptr(GByteArray) wide = g_byte_array_new();
		g_autoptr(GByteArray) in = NULL;
		const AxisMusicTagChange *bad;
		gsize n = 0;

		put_utf16_terminated(wide, "A Quiet Orchard");
		raw_frame(d, 3, "TIT2", 1, (const gchar *)wide->data, wide->len);
		raw_frame(d, 3, "TPE1", 1, "no mark", 7);
		raw_frame(d, 3, "TPE2", 0, "Bo Sample\0", 10);
		text(d, 3, "TALB", 0, "Copperfen Nights");
		text(d, 3, "TALB", 0, "Copperfen Nights");
		text(d, 3, "TRCK", 0, "04/012");
		text(d, 3, "TPOS", 0, "1");
		txxx(d, 3, "MUSICBRAINZ ALBUM ID", RELEASE);
		in = mp3_with(3, 0, d);
		c = changes_of(in, &f, &named);
		assert_effect(c, "TIT2", NULL, AXIS_MUSIC_TAG_SAME, "A Quiet Orchard", "A Quiet Orchard");
		assert_effect(c, "TPE2", NULL, AXIS_MUSIC_TAG_SAME, "Bo Sample", "Bo Sample");
		assert_effect(c, "TRCK", NULL, AXIS_MUSIC_TAG_SAME, "04/012", "4/12");
		assert_effect(c, "TPOS", NULL, AXIS_MUSIC_TAG_CHANGED, "1", "1/2");
		assert_effect(c, "TXXX", "MusicBrainz Album Id", AXIS_MUSIC_TAG_SAME, RELEASE, RELEASE);
		g_assert_cmpint(change_at(c, "TALB", NULL)->effect, ==, AXIS_MUSIC_TAG_CHANGED);
		g_assert_cmpuint(change_at(c, "TALB", NULL)->before->len, ==, 2);
		g_assert_cmpuint(c->same, ==, BIT(TITLE) | BIT(ALBUM_ARTIST) | BIT(TRACK) | BIT(RELEASE_ID));
		bad = change_at(c, "TPE1", NULL);
		g_assert_cmpint(bad->effect, ==, AXIS_MUSIC_TAG_CHANGED);
		g_assert_null(((const AxisMusicTagHeld *)g_ptr_array_index(bad->before, 0))->value);
		(void)g_bytes_get_data(((const AxisMusicTagHeld *)g_ptr_array_index(bad->before, 0))->bytes, &n);
		g_assert_cmpuint(n, ==, 10 + 1 + 7);
		g_clear_pointer(&c, axis_music_tag_changes_free);
		assert_changes_written(in, &f, &named);
	}

	/* The writer's own refusal: no room for Axis's frames. */
	{
		g_autoptr(GByteArray) full = g_byte_array_new();
		g_autoptr(GByteArray) in = NULL;
		g_autoptr(AxisMusicTagFile) file = NULL;
		g_autoptr(AxisMusicTagPlan) plan = NULL;
		g_autofree gchar *why = NULL;
		AxisMusicTagRefusal refusal = AXIS_MUSIC_TAG_REFUSAL_NONE;
		Counted m = { NULL, 0 };

		for (i = 0; i < AXIS_MUSIC_TAG_ITEMS; i++)
			frame(full, 3, "PRIV", "x", 1);
		in = mp3_with(3, 0, full);
		m.data = in;
		file = axis_music_tag_file_read(counted_read, &m, in->len, &why);
		g_assert_nonnull(file);
		plan = axis_music_tag_plan_for_file(file, &f, NULL);
		g_assert_null(axis_music_tag_would_change(file, plan, &refusal, &why));
		g_assert_cmpint(refusal, ==, AXIS_MUSIC_TAG_REFUSAL_TOO_MANY_ITEMS);
		g_assert_nonnull(why);
	}
	axis_music_tag_fields_clear(&f);
}

/* ── The import's bytes, unchanged by stage 6 (8.2) ─────────────── */

/*
 * (Task 8.2, R2.)  What the writer wrote before stage 6 changed it: each
 * test of stage 1c's files run again, with the SHA-256 of all that its writes
 * gave (whether each wrote, and every byte of its file), taken with the
 * writer as it was at 6cc73cdc.  The import gives the writer no field to
 * keep and its own rule of removal, as these tests do.  A sum that differs
 * is a file that an import now writes otherwise: never take a new sum
 * unless the test's own file was changed, and then with a writer that is
 * known to be the import's.
 */
static void
test_import_unchanged(void)
{
	static const struct {
		const gchar  *name;
		void        (*run)(void);
		void        (*run_with)(gconstpointer data);
		const gchar  *data;
		guint         writes;
		const gchar  *sum;
	} cases[] = {
		{ "exact/mp3-v23", test_exact_mp3_v23, NULL, NULL, 1,
			"79785c0ead773c24be1fc517d71ad388c7b3903280324e0ba8c4b57a99816dec" },
		{ "exact/mp3-v24", test_exact_mp3_v24, NULL, NULL, 1,
			"9d83500764b39dcd79e7a84433a7b3d4c7e46c3c3fe22971d0048f0a0ac21a22" },
		{ "exact/mp3-unicode", test_exact_mp3_unicode, NULL, NULL, 1,
			"6488fbab9d412109d973a9df40c6eb5326817edee83bee1b016371c059fb7735" },
		{ "exact/mp3-no-tag", test_exact_mp3_no_tag, NULL, NULL, 1,
			"bfd3ed4d95e575f799e217bebcbab8bf79666b0eca5532330ce8bd8da3498869" },
		{ "exact/flac", test_exact_flac, NULL, NULL, 1,
			"7d3dc2eac3b854592bef350931db0269027d1ad03063fe5ab5ecdb794bc8f2d4" },
		{ "exact/flac-no-comments", test_exact_flac_no_comments, NULL, NULL, 1,
			"d355ab503e97bf5070f70215e4311dace292e7a761d1d5f10c69f2544a842b10" },
		{ "exact/again", test_exact_again, NULL, NULL, 4,
			"b2be4b59d1e2ef6b5e050aa192e42900f02dc4f6e6f3003663c71a519fdd9391" },
		{ "kept/genres", test_kept_genres, NULL, NULL, 12,
			"5541719416c222885a4d52c3ec88862d02216e087818e452a90a773ff788d244" },
		{ "kept/pictures", test_kept_pictures, NULL, NULL, 8,
			"7372e19fb93c3e7d6687496a6ec3554540f1af66d1d42ff4471ede35683a01ca" },
		{ "kept/apev2-id3v1", test_kept_apev2, NULL, NULL, 1,
			"9d6688a33d0d081105b08cb47b6ce38a17b19585aa94475c1bf0f36ea4ba8547" },
		{ "kept/frames", test_kept_frames, NULL, NULL, 1,
			"fd754cd9909478c3014246177c298e81183e62f006ad92ba6381d6eac63f6502" },
		{ "kept/store", test_kept_store, NULL, NULL, 1,
			"f42febf251e41186951b13669fc5431c9e852f6d98c8980ade0c46c9e90e681c" },
		{ "kept/terminated/iso", NULL, test_kept_terminated, "iso", 1,
			"ba8e7ab8be99838b05c7631fda3f8deae2e43cf97972048f3ee3c65f50d7d29b" },
		{ "kept/terminated/utf16", NULL, test_kept_terminated, "utf16", 1,
			"ba8e7ab8be99838b05c7631fda3f8deae2e43cf97972048f3ee3c65f50d7d29b" },
		{ "kept/terminated/utf8", NULL, test_kept_terminated, "utf8", 1,
			"4dd526f15fe01da9596d2cecbc0f1b19d35ee68d9fe9c5e316c2cf35bd64c1e1" },
		{ "kept/spaced-names", test_kept_spaced, NULL, NULL, 3,
			"43f01d46aca7e1eb81b7737a59151d6e53bc5520d7864636947aee7d03ba83f8" },
		{ "lists/written", test_lists_written, NULL, NULL, 4,
			"04b6f4de63296e517e980cac9c5e7654e3b1bb301fb08438197d09dcd5263036" },
		{ "release/mp3", test_release_facts_mp3, NULL, NULL, 4,
			"05d79780cf6415d4b0f474dad2ccab9f1cfe3e5e8caa471aaa569b7c54ac7269" },
		{ "release/flac", test_release_facts_flac, NULL, NULL, 3,
			"3eead421857a7c9e16b6d748116e3de65f7eafc67320c9257195004361b3beaf" },
		{ "probe-sniff/large-cover", test_probe_sniff, NULL, NULL, 4,
			"a0f8e9b97d9380d39c525ce6f916efbcc56e53ba66e00b651a8ed73629431836" },
		{ "refuse/mp3", test_refuse_mp3, NULL, NULL, 22,
			"fa84bfdfc8b282c2a2094ebd77dd6f7d9448759760d5bb4c6bb8f0540c25e8a6" },
		{ "refuse/oversize", test_refuse_oversize, NULL, NULL, 2,
			"d8156bae0c4243d3742fc4e9774d8aceabe0410249d720c855f98afc88ff846c" },
		{ "refuse/flac", test_refuse_flac, NULL, NULL, 8,
			"370d9b71060be968d97de6de91fff200e4dd739e4e1fd7d6e983d9a7c60bdbb0" },
		{ "refuse/padding", test_refuse_padding, NULL, NULL, 5,
			"ba549a742654f7e47ee33cd3783ca9878182b1c74ad82690c6aa65ebf8d3dbd1" },
		{ "refuse/second-reading", test_refuse_second_reading, NULL, NULL, 6,
			"369ea7a9950a21be4d4c289a4d985133b4f20be649217b01300db36ced094daa" },
		{ "refuse/review", test_refuse_review, NULL, NULL, 6,
			"839e6a242e27de4f93c54005fcc7edcb0819b4ba95394884dd88b7b8dc9c93cb" },
		{ "refuse/formats", test_refuse_formats, NULL, NULL, 4,
			"bd64bb8efa5b3f27e6442f23600c3b516127ea17e23724b41e50da4c22883edd" },
		{ "hostile/values", test_hostile_values, NULL, NULL, 2,
			"b1256a768065d3cb025b35f3435757dcf744f94346305006dcc2d2990462ffc6" },
		{ "hostile/flac-limit", test_hostile_flac_limit, NULL, NULL, 1,
			"3973e022e93220f9212c18d0d0c543ae7c309e46640da93a4a0314de999f5112" },
	};
	guint i;

	for (i = 0; i < G_N_ELEMENTS(cases); i++) {
		g_autoptr(GChecksum) sum = g_checksum_new(G_CHECKSUM_SHA256);

		writes_sum = sum;
		writes_counted = 0;
		if (cases[i].run != NULL)
			cases[i].run();
		else
			cases[i].run_with(cases[i].data);
		writes_sum = NULL;
		if (writes_counted != cases[i].writes || strcmp(g_checksum_get_string(sum), cases[i].sum) != 0) {
			g_test_message("%s: %u writes, %s", cases[i].name, writes_counted, g_checksum_get_string(sum));
			g_test_fail();
		}
	}
}

/* A write of @bytes as the frame @key of ID3v2.@version, in the album's field
 * alone. */
static gboolean
old_written(
	GByteArray   *in,
	const gchar  *key,
	guint         version,
	GByteArray   *bytes,
	GByteArray  **out,
	gchar       **why
){
	g_autoptr(GPtrArray) items = g_ptr_array_new_with_free_func((GDestroyNotify)axis_music_tag_old_item_free);
	AxisMusicTagOptions options = { 0 };
	AxisMusicTagOld old = { BIT(ALBUM), version, items };
	AxisMusicTagFields f;
	gboolean ok;

	if (bytes != NULL) {
		AxisMusicTagOldItem *item = g_new0(AxisMusicTagOldItem, 1);

		item->key = g_strdup(key);
		item->bytes = g_bytes_new(bytes->data, bytes->len);
		g_ptr_array_add(items, item);
	}
	fields_fill(&f);
	options.expected = AXIS_MUSIC_TAG_MP3;
	options.old = &old;
	ok = write_through(in->data, in->len, &options, &f, out, why);
	axis_music_tag_fields_clear(&f);
	return ok;
}

/* An old frame goes back byte for byte, also one that is no text; every other
 * frame stays, and what is not a whole frame of the field and of the file's
 * version is not written. */
static void
test_old_values(void)
{
	g_autoptr(GByteArray) frames = g_byte_array_new();
	g_autoptr(GByteArray) in = NULL;
	g_autoptr(GByteArray) broken = g_byte_array_new();
	g_autoptr(GByteArray) title = g_byte_array_new();
	static const struct
	{
		const gchar *key;
		guint        version;
		gint         cut;	/* bytes off its end */
		gboolean     title;	/* the frame of another field */
	} bad[] = { { "TALB", 4, 0, FALSE }, { "TALB", 3, 1, FALSE }, { "TIT2", 3, 0, FALSE }, { "TIT2", 3, 0, TRUE },
		{ "TALB", 3, 0, TRUE }, { "TXXX:Album", 3, 0, FALSE } };
	guint i;

	text(frames, 3, "TIT2", 0, "Lantern Song");
	text(frames, 3, "TALB", 0, "Copperfen Nights");
	in = mp3_with(3, 0, frames);
	raw_frame(broken, 3, "TALB", 1, "\xff\xfeO\0l", 5);
	text(title, 3, "TIT2", 0, "Paper Harbour");
	{
		g_autoptr(GByteArray) out = NULL;
		g_autofree gchar *why = NULL;

		g_assert_true(old_written(in, "TALB", 3, broken, &out, &why));
		g_assert_nonnull(memmem(out->data, out->len, broken->data, broken->len));
		g_assert_nonnull(memmem(out->data, out->len, "Lantern Song", 12));
		g_assert_null(memmem(out->data, out->len, "Copperfen Nights", 16));
	}
	{
		g_autoptr(GByteArray) out = NULL;
		g_autofree gchar *why = NULL;

		/* (The file had none.) */
		g_assert_true(old_written(in, "TALB", 3, NULL, &out, &why));
		g_assert_null(memmem(out->data, out->len, "TALB", 4));
		g_assert_nonnull(memmem(out->data, out->len, "Lantern Song", 12));
	}
	for (i = 0; i < G_N_ELEMENTS(bad); i++) {
		g_autoptr(GByteArray) bytes = g_byte_array_new();
		g_autoptr(GByteArray) out = NULL;
		g_autofree gchar *why = NULL;
		const GByteArray *from = bad[i].title ? title : broken;

		g_test_message("item %u", i);
		g_byte_array_append(bytes, from->data, from->len - (guint)bad[i].cut);
		g_assert_false(old_written(in, bad[i].key, bad[i].version, bytes, &out, &why));
		g_assert_cmpuint(out->len, ==, 0);
	}
}

static gboolean
read_array(
	gpointer  data,
	guint64   offset,
	guint8   *buffer,
	gsize     length
){
	const GByteArray *b = data;

	/* (Nothing in front of the audio, nor behind the file, is asked for.) */
	g_assert_cmpuint(offset, >=, 40);
	g_assert_cmpuint(offset + length, <=, b->len);
	memcpy(buffer, b->data + offset, length);
	return TRUE;
}

/* The audio ends before the tags at the file's end, one of each kind in any
 * order: V an ID3v1, A an APEv2 and L a Lyrics3v2 tag.  What only looks like a
 * Lyrics3v2 tag is none: its size is too large (l) or too small (s), is no
 * number (x), or is more than the file has (h). */
static void
test_audio_end(void)
{
	static const struct
	{
		const gchar *parts;
		guint        stay;	/* of the parts, those that are not taken off */
	} cases[] = { { "", 0 }, { "V", 0 }, { "A", 0 }, { "L", 0 }, { "LV", 0 }, { "AV", 0 }, { "VA", 0 }, { "ALV", 0 },
		{ "LAV", 0 }, { "LVA", 0 }, { "lV", 1 }, { "sV", 1 }, { "xV", 1 }, { "hV", 1 }, { "lA", 1 }, { "VV", 1 },
		{ "LLV", 1 }, { "AAV", 1 } };
	guint i;
	guint k;

	for (i = 0; i < G_N_ELEMENTS(cases); i++) {
		g_autoptr(GByteArray) b = g_byte_array_new();
		guint64 end = 0;
		guint64 expected;

		put_noise(b, 200, 7);
		expected = b->len;
		for (k = 0; cases[i].parts[k] != '\0'; k++) {
			const gchar part = cases[i].parts[k];
			guint8 v1[128] = "TAGLantern Song";
			guint8 mark[32] = "APETAGEX";

			mark[12] = sizeof(mark);
			if (part == 'V') {
				g_byte_array_append(b, v1, sizeof(v1));
			} else if (part == 'A') {
				g_byte_array_append(b, mark, sizeof(mark));
			} else {
				put_str(b, "LYRICSBEGININD0000200LYR00005Hello");
				put_str(b, part == 'L' ? "000034" : part == 'l' ? "000040" : part == 's' ? "000033" : part == 'x' ? "00 034" :
					"999999");
				put_str(b, "LYRICS200");
			}
			if (k < cases[i].stay)
				expected = b->len;
		}
		g_test_message("the parts %s", cases[i].parts);
		g_assert_true(axis_music_tag_audio_end(read_array, b, 40, b->len, &end));
		g_assert_cmpuint(end, ==, expected);
	}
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
	g_test_add_func("/music-tag/plan/lists", test_plan_lists);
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
	g_test_add_data_func("/music-tag/kept/terminated/iso", "iso", test_kept_terminated);
	g_test_add_data_func("/music-tag/kept/terminated/utf16", "utf16", test_kept_terminated);
	g_test_add_data_func("/music-tag/kept/terminated/utf8", "utf8", test_kept_terminated);
	g_test_add_func("/music-tag/proof/spoilt", test_proof);
	g_test_add_func("/music-tag/proof/sum", test_proven_sum);
	g_test_add_func("/music-tag/lists/written", test_lists_written);
	g_test_add_func("/music-tag/release/mp3", test_release_facts_mp3);
	g_test_add_func("/music-tag/release/flac", test_release_facts_flac);
	g_test_add_func("/music-tag/release/of-file", test_file_of_release);
	g_test_add_func("/music-tag/kept/spaced-names", test_kept_spaced);
	g_test_add_func("/music-tag/probe-sniff/large-cover", test_probe_sniff);
	g_test_add_func("/music-tag/refuse/mp3", test_refuse_mp3);
	g_test_add_func("/music-tag/refuse/oversize", test_refuse_oversize);
	g_test_add_func("/music-tag/refuse/flac", test_refuse_flac);
	g_test_add_func("/music-tag/refuse/padding", test_refuse_padding);
	g_test_add_func("/music-tag/refuse/second-reading", test_refuse_second_reading);
	g_test_add_func("/music-tag/refuse/review", test_refuse_review);
	g_test_add_func("/music-tag/refuse/formats", test_refuse_formats);
	g_test_add_func("/music-tag/hostile/values", test_hostile_values);
	g_test_add_func("/music-tag/hostile/flac-limit", test_hostile_flac_limit);
	g_test_add_func("/music-tag/write/cancelled", test_cancelled);
	g_test_add_func("/music/tag/refusal-codes", test_refusal_codes);
	g_test_add_func("/music/tag/proof-codes", test_proof_codes);
	g_test_add_func("/music/tag/source-sum", test_source_sum);
	g_test_add_func("/music/tag/region-changed", test_region_changed);
	g_test_add_func("/music/tag/keep-mask", test_keep_mask);
	g_test_add_func("/music/tag/removal-rule", test_removal_rule);
	g_test_add_func("/music/tag/import-unchanged", test_import_unchanged);
	g_test_add_func("/music/tag/would-change", test_would_change);
	g_test_add_func("/music/tag/old-values", test_old_values);
	g_test_add_func("/music/tag/audio-end", test_audio_end);
	status = g_test_run();
	g_rmdir(scratch);
	g_free(scratch);
	return status;
}
