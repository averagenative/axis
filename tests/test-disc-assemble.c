/*
 * test-disc-assemble.c - a DVD title made into one Matroska file, and the
 * checks it must pass
 * SPDX-License-Identifier: AGPL-3.0-or-later
 *
 * The discs are made up (tests/axis-test-dvd.c); the assembly runs real
 * ffmpeg and ffprobe where they are installed and skips otherwise.  The
 * machine's ffmpeg may or may not have the DVD reader (dvdvideo): the
 * cells' way runs everywhere, the DVD reader's only where it is there.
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
#include "disc/axis-disc-assemble.h"

/* The tools by their paths (the runner searches for nothing). */
static const gchar *ffmpeg[2];
static const gchar *ffprobe[2];

/* ── Without ffmpeg ─────────────────────────────────────────────── */

static AxisDiscPlan *
plan_by_hand(void)
{
	AxisDiscPlan *plan = axis_disc_plan_new();
	AxisDiscPart part;
	AxisDiscRange range;
	AxisDiscStream stream;
	gint64 at;
	guint i;

	plan->title = 2;
	plan->duration_ms = 6000;
	plan->width = 720;
	plan->height = 576;
	plan->timeout_ms = 120000;
	for (i = 0; i < 2; i++) {
		AxisDiscPart *p = g_new0(AxisDiscPart, 1);

		memset(&part, 0, sizeof(part));
		*p = part;
		p->number = i + 1;
		p->name = g_strdup_printf("VTS_01_%u.VOB", i + 1);
		p->size = 100 * AXIS_DISC_SECTOR;
		p->first_sector = (guint64)i * 100;
		g_ptr_array_add(plan->parts, p);
	}
	range.first = 0;
	range.last = 149;
	g_array_append_val(plan->ranges, range);
	plan->bytes = 150 * AXIS_DISC_SECTOR;
	memset(&stream, 0, sizeof(stream));
	stream.ps_id = 0x80;
	stream.coding = AXIS_DISC_AUDIO_AC3;
	stream.channels = 6;
	g_strlcpy(stream.language, "eng", sizeof(stream.language));
	g_array_append_val(plan->audio, stream);
	stream.ps_id = 0xA1;
	stream.coding = AXIS_DISC_AUDIO_LPCM;
	stream.channels = 2;
	stream.language[0] = '\0';
	g_array_append_val(plan->audio, stream);
	memset(&stream, 0, sizeof(stream));
	stream.ps_id = 0x22;
	g_strlcpy(stream.language, "ger", sizeof(stream.language));
	g_array_append_val(plan->subtitles, stream);
	at = 0;
	g_array_append_val(plan->chapters, at);
	at = 2500;
	g_array_append_val(plan->chapters, at);
	return plan;
}

static gboolean
has_args(
	gchar      **args,
	const gchar *a,
	const gchar *b
){
	guint i;

	for (i = 0; args[i] != NULL && args[i + 1] != NULL; i++) {
		if (strcmp(args[i], a) == 0 && (b == NULL || strcmp(args[i + 1], b) == 0))
			return TRUE;
	}
	return FALSE;
}

static void
test_argv(void)
{
	g_autoptr(AxisDiscPlan) plan = plan_by_hand();
	g_auto(GStrv) dvd = axis_disc_assemble_argv(plan, AXIS_DISC_METHOD_DVDVIDEO, NULL);
	g_auto(GStrv) cells = axis_disc_assemble_argv(plan, AXIS_DISC_METHOD_CELLS, "chapters.txt");
	g_auto(GStrv) bare = NULL;
	g_autofree gchar *chapters = NULL;
	guint n;

	/* The DVD reader: the folder as descriptor 3, the title, the disc's own
	 * chapters, the output as descriptor 4, nothing re-encoded but LPCM. */
	g_assert_true(has_args(dvd, "-f", "dvdvideo"));
	g_assert_true(has_args(dvd, "-title", "2"));
	g_assert_true(has_args(dvd, "-i", "/proc/self/fd/3"));
	g_assert_true(has_args(dvd, "-map_chapters", "0"));
	g_assert_true(has_args(dvd, "-c", "copy"));
	g_assert_true(has_args(dvd, "-c:a:1", "flac"));
	g_assert_true(has_args(dvd, "-disposition:s", "0"));
	g_assert_true(has_args(dvd, "-fd", "4"));
	g_assert_false(has_args(dvd, "-fflags", NULL));
	n = g_strv_length(dvd);
	g_assert_cmpstr(dvd[n - 1], ==, "fd:");

	/* The cells: the socket as descriptor 3, read as MPEG-PS with timestamps
	 * made; each stream by its id; the languages and chapters given. */
	g_assert_true(has_args(cells, "-fflags", "+genpts"));
	g_assert_true(has_args(cells, "-f", "mpeg"));
	g_assert_true(has_args(cells, "-fd", "3"));
	g_assert_true(has_args(cells, "-map", "0:v:0"));
	g_assert_true(has_args(cells, "-map", "0:i:0x80"));
	g_assert_true(has_args(cells, "-map", "0:i:0xa1"));
	g_assert_true(has_args(cells, "-map", "0:i:0x22"));
	g_assert_true(has_args(cells, "-metadata:s:a:0", "language=eng"));
	g_assert_true(has_args(cells, "-metadata:s:a:1", "language=und"));
	g_assert_true(has_args(cells, "-metadata:s:s:0", "language=ger"));
	g_assert_true(has_args(cells, "-f", "ffmetadata"));
	g_assert_true(has_args(cells, "-i", "chapters.txt"));
	g_assert_true(has_args(cells, "-map_chapters", "1"));
	g_assert_true(has_args(cells, "-avoid_negative_ts", "make_zero"));
	g_assert_false(has_args(cells, "-f", "dvdvideo"));
	bare = axis_disc_assemble_argv(plan, AXIS_DISC_METHOD_CELLS, NULL);
	g_assert_true(has_args(bare, "-map_chapters", "-1"));
	g_assert_false(has_args(bare, "-f", "ffmetadata"));

	chapters = axis_disc_chapters_text(plan);
	g_assert_cmpstr(chapters, ==, ";FFMETADATA1\n[CHAPTER]\nTIMEBASE=1/1000\nSTART=0\nEND=2500\ntitle=Chapter 1\n"
		"[CHAPTER]\nTIMEBASE=1/1000\nSTART=2500\nEND=6000\ntitle=Chapter 2\n");
}

static void
test_plan_check(void)
{
	g_autofree gchar *problem = NULL;
	AxisDiscPlan *plan = plan_by_hand();

	g_assert_true(axis_disc_plan_check(plan, &problem));
	g_assert_null(problem);
	axis_disc_plan_free(plan);

#define REFUSED(change) do { \
		AxisDiscPlan *p = plan_by_hand(); \
		gchar *why = NULL; \
		change; \
		g_assert_false(axis_disc_plan_check(p, &why)); \
		g_assert_nonnull(why); \
		g_free(why); \
		axis_disc_plan_free(p); \
	} while (0)

	REFUSED(p->title = 0);
	REFUSED(p->title = 100);
	REFUSED(p->duration_ms = 0);
	REFUSED(p->timeout_ms = 10);
	REFUSED(g_array_index(p->ranges, AxisDiscRange, 0).last = 200);
	REFUSED(g_array_index(p->ranges, AxisDiscRange, 0).first = 160);
	REFUSED(p->bytes += 1);
	REFUSED(((AxisDiscPart *)g_ptr_array_index(p->parts, 1))->first_sector = 99);
	REFUSED(((AxisDiscPart *)g_ptr_array_index(p->parts, 1))->number = 3);
	REFUSED(g_array_index(p->audio, AxisDiscStream, 0).ps_id = 0x20);
	REFUSED(g_array_index(p->audio, AxisDiscStream, 0).channels = 9);
	REFUSED(g_array_index(p->subtitles, AxisDiscStream, 0).ps_id = 0x40);
	REFUSED(g_strlcpy(g_array_index(p->subtitles, AxisDiscStream, 0).language, "G1r", 4));
	REFUSED(g_array_index(p->chapters, gint64, 1) = 6000);
	REFUSED(g_array_index(p->chapters, gint64, 0) = 5);
	REFUSED(g_array_set_size(p->ranges, 0));
#undef REFUSED
}

/* The judge on figures made by hand: every check says its sentence, and a
 * check that is switched off passes (to see a test fail without it). */
static void
test_judge_figures(void)
{
	g_autoptr(AxisDiscPlan) plan = plan_by_hand();
	g_autoptr(AxisDiscEvidence) evidence = axis_disc_evidence_new();
	g_autoptr(GPtrArray) checks = NULL;
	guint i;

	evidence->method = AXIS_DISC_METHOD_CELLS;
	evidence->assemble.status = AXIS_PROBE_RUN_OK;
	evidence->output_size = (gint64)plan->bytes * 9 / 10;
	evidence->probed = TRUE;
	evidence->probe.status = AXIS_PROBE_RUN_OK;
	evidence->duration_ms = 6500;
	evidence->chapters = 2;
	evidence->decoded = TRUE;
	evidence->decode.status = AXIS_PROBE_RUN_OK;
	axis_disc_evidence_add_stream(evidence, 'v', "mpeg2video", NULL, 720, 576);
	axis_disc_evidence_add_stream(evidence, 'a', "ac3", "eng", 0, 0);
	axis_disc_evidence_add_stream(evidence, 'a', "flac", "und", 0, 0);
	axis_disc_evidence_add_stream(evidence, 's', "dvd_subtitle", "deu", 0, 0);
	g_assert_true(axis_disc_judge(plan, evidence, &checks));
	g_assert_cmpuint(checks->len, ==, AXIS_DISC_N_CHECKS);
	for (i = 0; i < checks->len; i++) {
		const AxisDiscCheck *check = g_ptr_array_index(checks, i);

		g_assert_cmpuint(check->number, ==, i + 1);
		g_assert_true(check->passed);
		g_assert_nonnull(check->text);
	}
	g_clear_pointer(&checks, g_ptr_array_unref);

	/* Three seconds too long: the length check fails, the others pass. */
	evidence->duration_ms = 9000;
	g_assert_false(axis_disc_judge(plan, evidence, &checks));
	g_assert_false(((AxisDiscCheck *)g_ptr_array_index(checks, AXIS_DISC_CHECK_DURATION - 1))->passed);
	g_assert_true(((AxisDiscCheck *)g_ptr_array_index(checks, AXIS_DISC_CHECK_STREAMS - 1))->passed);
	g_clear_pointer(&checks, g_ptr_array_unref);
	axis_disc_test_skip_check(AXIS_DISC_CHECK_DURATION);
	g_assert_true(axis_disc_judge(plan, evidence, NULL));
	axis_disc_test_skip_check(0);
	evidence->duration_ms = 6000;

	/* A language that is not the title's, a stream missing, the wrong
	 * codec, a size that cannot be, too few chapters. */
	g_free(((AxisDiscSeen *)g_ptr_array_index(evidence->streams, 1))->language);
	((AxisDiscSeen *)g_ptr_array_index(evidence->streams, 1))->language = g_strdup("fre");
	g_assert_false(axis_disc_judge(plan, evidence, &checks));
	g_assert_nonnull(strstr(((AxisDiscCheck *)g_ptr_array_index(checks, AXIS_DISC_CHECK_STREAMS - 1))->text,
		"labelled French"));
	g_clear_pointer(&checks, g_ptr_array_unref);
	g_free(((AxisDiscSeen *)g_ptr_array_index(evidence->streams, 1))->language);
	((AxisDiscSeen *)g_ptr_array_index(evidence->streams, 1))->language = g_strdup("eng");
	g_ptr_array_remove_index(evidence->streams, 3);
	g_assert_false(axis_disc_judge(plan, evidence, NULL));
	axis_disc_evidence_add_stream(evidence, 's', "subrip", "ger", 0, 0);
	g_assert_false(axis_disc_judge(plan, evidence, NULL));
	g_ptr_array_remove_index(evidence->streams, 3);
	axis_disc_evidence_add_stream(evidence, 's', "dvd_subtitle", "ger", 0, 0);
	g_assert_true(axis_disc_judge(plan, evidence, NULL));
	evidence->output_size = (gint64)plan->bytes * 2;
	g_assert_false(axis_disc_judge(plan, evidence, NULL));
	evidence->output_size = (gint64)plan->bytes / 2;
	g_assert_true(axis_disc_judge(plan, evidence, NULL));	/* LPCM in FLAC */
	evidence->output_size = (gint64)plan->bytes / 3;
	g_assert_false(axis_disc_judge(plan, evidence, NULL));
	evidence->output_size = (gint64)plan->bytes * 9 / 10;
	evidence->chapters = 1;
	g_assert_false(axis_disc_judge(plan, evidence, NULL));
	evidence->chapters = 2;
	/* A decode that reported an error. */
	evidence->decode.status = AXIS_PROBE_RUN_EXITED;
	evidence->decode.code = 1;
	g_assert_false(axis_disc_judge(plan, evidence, &checks));
	g_assert_false(((AxisDiscCheck *)g_ptr_array_index(checks, AXIS_DISC_CHECK_DECODE - 1))->passed);
	g_clear_pointer(&checks, g_ptr_array_unref);
	evidence->decode.status = AXIS_PROBE_RUN_OK;
	/* Not made at all. */
	evidence->assemble.status = AXIS_PROBE_RUN_EXITED;
	evidence->assemble.said = g_strdup("Stream map '0:i:0x22' matches no streams.");
	g_assert_false(axis_disc_judge(plan, evidence, &checks));
	g_assert_nonnull(strstr(((AxisDiscCheck *)g_ptr_array_index(checks, 0))->text, "was not found"));
}

/* ── With ffmpeg ────────────────────────────────────────────────── */

typedef struct
{
	gchar        *scratch;
	gchar        *folder;
	gchar        *work;
	AxisDisc     *disc;
	AxisDiscPlan *plan;
} Fixture;

static void
fixture_clear(Fixture *f)
{
	axis_disc_plan_free(f->plan);
	axis_disc_free(f->disc);
	g_free(f->folder);
	g_free(f->work);
	axis_test_storage_dir_free(f->scratch);
}

static gboolean
fixture_make(
	Fixture               *f,
	const AxisTestDvdSpec *spec
){
	gint dir;

	memset(f, 0, sizeof(*f));
	if (!axis_test_dvd_available()) {
		g_test_skip("ffmpeg cannot make a DVD's VOBs here");
		return FALSE;
	}
	f->scratch = axis_test_storage_dir_new();
	f->folder = axis_test_dvd_write(f->scratch, spec);
	f->work = g_build_filename(f->scratch, "work", NULL);
	g_assert_cmpint(g_mkdir(f->work, 0700), ==, 0);
	dir = open(f->folder, O_RDONLY | O_DIRECTORY | O_CLOEXEC);
	g_assert_cmpint(dir, >=, 0);
	f->disc = axis_disc_read(dir);
	close(dir);
	g_assert_cmpuint(f->disc->titles->len, >=, 1);
	f->plan = axis_disc_plan_for(f->disc, g_ptr_array_index(f->disc->titles, 0), 0);
	g_assert_nonnull(f->plan);
	g_assert_true(axis_disc_plan_check(f->plan, NULL));
	return TRUE;
}

/* Assembles @plan of @f's folder into work/out.mkv and measures it; the
 * evidence. */
static AxisDiscEvidence *
assemble(
	Fixture            *f,
	const AxisDiscPlan *plan,
	gboolean            dvdvideo,
	const gchar        *folder
){
	AxisDiscEvidence *evidence = axis_disc_evidence_new();
	g_autofree gchar *out_path = g_build_filename(f->work, "out.mkv", NULL);
	gint parts[AXIS_DISC_MAX_PARTS];
	AxisDiscTools tools;
	gint dir;
	gint out;
	gint in;
	guint i;

	memset(&tools, 0, sizeof(tools));
	tools.ffmpeg = ffmpeg;
	tools.ffprobe = ffprobe;
	tools.scratch = f->work;
	tools.threads = 2;
	dir = open(folder != NULL ? folder : f->folder, O_RDONLY | O_DIRECTORY | O_CLOEXEC);
	g_assert_cmpint(dir, >=, 0);
	for (i = 0; i < plan->parts->len; i++) {
		const AxisDiscPart *part = g_ptr_array_index(plan->parts, i);

		parts[i] = openat(dir, part->name, O_RDONLY | O_CLOEXEC);
		g_assert_cmpint(parts[i], >=, 0);
	}
	(void)g_unlink(out_path);
	out = open(out_path, O_WRONLY | O_CREAT | O_EXCL | O_CLOEXEC, 0600);
	g_assert_cmpint(out, >=, 0);
	axis_disc_assemble(&tools, plan, dir, parts, plan->parts->len, out, dvdvideo, evidence);
	g_assert_cmpint(fsync(out), ==, 0);
	close(out);
	for (i = 0; i < plan->parts->len; i++)
		close(parts[i]);
	close(dir);
	in = open(out_path, O_RDONLY | O_CLOEXEC);
	g_assert_cmpint(in, >=, 0);
	if (evidence->assemble.status == AXIS_PROBE_RUN_OK)
		axis_disc_measure(&tools, plan, in, evidence);
	close(in);
	return evidence;
}

static void
print_checks(GPtrArray *checks)
{
	guint i;

	for (i = 0; i < checks->len; i++) {
		const AxisDiscCheck *check = g_ptr_array_index(checks, i);

		g_test_message("check %u %s: %s", check->number, check->passed ? "passed" : "FAILED", check->text);
	}
}

/* The title of a made-up disc, from its cells: one file that passes every
 * check, starting at zero, with the title's length, chapters and
 * languages. */
static void
test_cells(void)
{
	AxisTestDvdSpec spec;
	Fixture f;
	g_autoptr(AxisDiscEvidence) evidence = NULL;
	g_autoptr(GPtrArray) checks = NULL;
	const AxisDiscSeen *s;

	axis_test_dvd_spec_one(&spec);
	if (!fixture_make(&f, &spec))
		return;
	evidence = assemble(&f, f.plan, FALSE, NULL);
	g_assert_cmpint(evidence->method, ==, AXIS_DISC_METHOD_CELLS);
	g_assert_false(evidence->fell_back);
	g_assert_true(axis_disc_judge(f.plan, evidence, &checks) || (print_checks(checks), FALSE));
	print_checks(checks);
	g_assert_cmpint(ABS(evidence->duration_ms - 6000), <=, 500);
	g_assert_cmpuint(evidence->chapters, ==, 2);
	g_assert_cmpuint(evidence->streams->len, ==, 3);
	s = g_ptr_array_index(evidence->streams, 1);
	g_assert_cmpstr(s->codec, ==, "ac3");
	g_assert_cmpstr(s->language, ==, "eng");
	s = g_ptr_array_index(evidence->streams, 2);
	g_assert_cmpstr(s->language, ==, "fre");
	fixture_clear(&f);
}

/* A title of the disc's first half (the second title), assembled alone. */
static void
test_cells_second_title(void)
{
	AxisTestDvdSpec spec;
	Fixture f;
	g_autoptr(AxisDiscEvidence) evidence = NULL;
	g_autoptr(AxisDiscPlan) plan = NULL;
	g_autoptr(GPtrArray) checks = NULL;
	guint n;

	axis_test_dvd_spec_one(&spec);
	n = axis_test_dvd_vobus(spec.seconds);
	spec.n_titles = 2;
	spec.titles[1].n_cells = 1;
	spec.titles[1].cells[0].first_vobu = n / 2;
	spec.titles[1].cells[0].last_vobu = n - 1;
	if (!fixture_make(&f, &spec))
		return;
	plan = axis_disc_plan_for(f.disc, g_ptr_array_index(f.disc->titles, 1), 0);
	g_assert_nonnull(plan);
	g_assert_cmpuint(plan->title, ==, 2);
	evidence = assemble(&f, plan, FALSE, NULL);
	g_assert_true(axis_disc_judge(plan, evidence, &checks) || (print_checks(checks), FALSE));
	g_assert_cmpint(ABS(evidence->duration_ms - axis_test_dvd_vobus_ms(spec.seconds, n / 2, n - 1)), <=, 500);
	fixture_clear(&f);
}

/* An information file that claims a length the VOBs do not have: check 2
 * fails, and with it switched off the same file would pass. */
static void
test_cells_wrong_length(void)
{
	AxisTestDvdSpec spec;
	Fixture f;
	g_autoptr(AxisDiscEvidence) evidence = NULL;
	g_autoptr(GPtrArray) checks = NULL;

	axis_test_dvd_spec_one(&spec);
	spec.titles[0].claimed_ms = 95 * 60 * 1000;
	if (!fixture_make(&f, &spec))
		return;
	g_assert_cmpint(f.plan->duration_ms, ==, 95 * 60 * 1000);
	/* (The chapters' times are the cells' own, which stay inside.) */
	evidence = assemble(&f, f.plan, FALSE, NULL);
	g_assert_false(axis_disc_judge(f.plan, evidence, &checks));
	print_checks(checks);
	g_assert_false(((AxisDiscCheck *)g_ptr_array_index(checks, AXIS_DISC_CHECK_DURATION - 1))->passed);
	g_assert_nonnull(strstr(((AxisDiscCheck *)g_ptr_array_index(checks, AXIS_DISC_CHECK_DURATION - 1))->text,
		"1 h 35 min"));
	axis_disc_test_skip_check(AXIS_DISC_CHECK_DURATION);
	g_assert_true(axis_disc_judge(f.plan, evidence, NULL));
	axis_disc_test_skip_check(0);
	fixture_clear(&f);
}

/* A stream the information file lists that the VOBs do not have: ffmpeg
 * finds no such stream, and check 1 says so. */
static void
test_cells_missing_stream(void)
{
	AxisTestDvdSpec spec;
	Fixture f;
	g_autoptr(AxisDiscEvidence) evidence = NULL;
	g_autoptr(GPtrArray) checks = NULL;
	AxisDiscStream extra;

	axis_test_dvd_spec_one(&spec);
	if (!fixture_make(&f, &spec))
		return;
	memset(&extra, 0, sizeof(extra));
	extra.ps_id = 0x82;
	extra.coding = AXIS_DISC_AUDIO_AC3;
	extra.channels = 2;
	g_strlcpy(extra.language, "spa", sizeof(extra.language));
	g_array_append_val(f.plan->audio, extra);
	evidence = assemble(&f, f.plan, FALSE, NULL);
	g_assert_false(axis_disc_judge(f.plan, evidence, &checks));
	print_checks(checks);
	g_assert_false(((AxisDiscCheck *)g_ptr_array_index(checks, 0))->passed);
	fixture_clear(&f);
}

/* The DVD reader asked of a folder it cannot read (an empty one; on an
 * ffmpeg without the reader, any): the title is made from its cells all
 * the same, and the evidence says the reader failed. */
static void
test_dvdvideo_falls_back(void)
{
	AxisTestDvdSpec spec;
	Fixture f;
	g_autoptr(AxisDiscEvidence) evidence = axis_disc_evidence_new();
	g_autoptr(GPtrArray) checks = NULL;
	g_autofree gchar *empty = NULL;
	g_autofree gchar *out_path = NULL;
	gint parts[AXIS_DISC_MAX_PARTS];
	AxisDiscTools tools;
	gint real;
	gint dir;
	gint out;
	gint in;
	guint i;

	axis_test_dvd_spec_one(&spec);
	if (!fixture_make(&f, &spec))
		return;
	empty = g_build_filename(f.scratch, "empty", NULL);
	g_assert_cmpint(g_mkdir(empty, 0700), ==, 0);
	out_path = g_build_filename(f.work, "out.mkv", NULL);
	memset(&tools, 0, sizeof(tools));
	tools.ffmpeg = ffmpeg;
	tools.ffprobe = ffprobe;
	tools.scratch = f.work;
	real = open(f.folder, O_RDONLY | O_DIRECTORY | O_CLOEXEC);
	dir = open(empty, O_RDONLY | O_DIRECTORY | O_CLOEXEC);
	g_assert_cmpint(real, >=, 0);
	g_assert_cmpint(dir, >=, 0);
	for (i = 0; i < f.plan->parts->len; i++) {
		parts[i] = openat(real, ((AxisDiscPart *)g_ptr_array_index(f.plan->parts, i))->name, O_RDONLY | O_CLOEXEC);
		g_assert_cmpint(parts[i], >=, 0);
	}
	out = open(out_path, O_WRONLY | O_CREAT | O_EXCL | O_CLOEXEC, 0600);
	g_assert_cmpint(out, >=, 0);
	axis_disc_assemble(&tools, f.plan, dir, parts, f.plan->parts->len, out, TRUE, evidence);
	close(out);
	in = open(out_path, O_RDONLY | O_CLOEXEC);
	g_assert_cmpint(in, >=, 0);
	axis_disc_measure(&tools, f.plan, in, evidence);
	close(in);
	for (i = 0; i < f.plan->parts->len; i++)
		close(parts[i]);
	close(dir);
	close(real);
	g_assert_cmpint(evidence->method, ==, AXIS_DISC_METHOD_CELLS);
	g_assert_true(evidence->fell_back);
	g_assert_cmpint(evidence->dvdvideo.status, !=, AXIS_PROBE_RUN_OK);
	g_assert_true(axis_disc_judge(f.plan, evidence, &checks) || (print_checks(checks), FALSE));
	g_assert_nonnull(strstr(((AxisDiscCheck *)g_ptr_array_index(checks, 0))->text, "failed on this folder"));
	fixture_clear(&f);
}

/* Where this machine's ffmpeg has the DVD reader, the title passes every
 * check whichever way it was made.  The made-up VOBs carry the empty
 * navigation packs ffmpeg's DVD muxer writes, which libdvdnav cannot follow:
 * the reader then reads nothing of the title (ffmpeg 7.1 ends well all the
 * same), and the cells' way makes the file. */
static void
test_dvdvideo(void)
{
	AxisTestDvdSpec spec;
	Fixture f;
	g_autoptr(AxisDiscEvidence) evidence = NULL;
	g_autoptr(GPtrArray) checks = NULL;

	if (ffmpeg[0] == NULL || !axis_disc_tool_has_dvdvideo(ffmpeg)) {
		g_test_skip("this machine's ffmpeg has no DVD reader (dvdvideo); the cells' way was tested instead");
		return;
	}
	axis_test_dvd_spec_one(&spec);
	if (!fixture_make(&f, &spec))
		return;
	evidence = assemble(&f, f.plan, TRUE, NULL);
	g_test_message("made by %s%s", axis_disc_method_name(evidence->method), evidence->fell_back ?
		" after the DVD reader failed" : "");
	g_assert_true(evidence->method == AXIS_DISC_METHOD_DVDVIDEO || evidence->fell_back);
	g_assert_true(axis_disc_judge(f.plan, evidence, &checks) || (print_checks(checks), FALSE));
	fixture_clear(&f);
}

int
main(
	int    argc,
	char **argv
){
	g_test_init(&argc, &argv, NULL);
	ffmpeg[0] = g_find_program_in_path("ffmpeg");
	ffprobe[0] = g_find_program_in_path("ffprobe");
	g_test_add_func("/disc-assemble/argv", test_argv);
	g_test_add_func("/disc-assemble/plan-check", test_plan_check);
	g_test_add_func("/disc-assemble/judge-figures", test_judge_figures);
	g_test_add_func("/disc-assemble/cells", test_cells);
	g_test_add_func("/disc-assemble/cells/second-title", test_cells_second_title);
	g_test_add_func("/disc-assemble/cells/wrong-length", test_cells_wrong_length);
	g_test_add_func("/disc-assemble/cells/missing-stream", test_cells_missing_stream);
	g_test_add_func("/disc-assemble/dvdvideo/falls-back", test_dvdvideo_falls_back);
	g_test_add_func("/disc-assemble/dvdvideo", test_dvdvideo);
	{
		gint status = g_test_run();

		g_free((gchar *)ffmpeg[0]);
		g_free((gchar *)ffprobe[0]);
		return status;
	}
}
