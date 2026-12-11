/*
 * axis-disc-assemble.h - one Matroska file from a DVD title, without
 * re-encoding, and the checks it must pass before it is used
 * SPDX-License-Identifier: AGPL-3.0-or-later
 *
 * A title is assembled by ffmpeg, one of two ways:
 *
 *  - With ffmpeg's DVD reader (the dvdvideo demuxer, built with libdvdnav
 *    and libdvdread) where the ffmpeg has it: `-f dvdvideo -title N -i dvd`,
 *    "dvd" a private folder in the scratch directory that holds copies of
 *    the information files Axis read (taken only when their SHA-256 is the
 *    daemon's) and, for each part, a link to /proc/self/fd/N, the part the
 *    caller opened and checked, passed to the tool as its descriptor N.
 *    libdvdread finds no other file there (given the disc folder itself, it
 *    looks first in the parent of a folder named VIDEO_TS, and follows
 *    links).  It follows the disc's navigation, so the timestamps are
 *    continuous across cells, the chapters and languages come from the
 *    disc, and the subtitles keep their palette.  Its file is taken only
 *    when it agrees with Axis's model of what the reader makes of the
 *    information files (its streams, with every subtitle presentation, and
 *    its chapters, one per part of title: AxisDiscTitle's dvd_ fields); on
 *    any disagreement the cells' way runs instead.
 *  - Otherwise from the title's cells: the sectors the information file
 *    lists, read from the VOB parts in the order they play and fed to
 *    ffmpeg's MPEG program stream reader through a socket, with timestamps
 *    generated (+genpts) and the file made to start at zero.  The chapters
 *    and languages are the information file's, given by Axis.  What this
 *    loses against the DVD reader: a cell whose clock starts again (an STC
 *    discontinuity) is joined by ffmpeg's timestamp correction, not by the
 *    disc's navigation; a stream that first appears after the reader's first
 *    minutes of analysis is not found (the assembly then fails and says so);
 *    and the subtitles carry no palette (players use their own colours).
 *
 * A title with several angles, of several program chains, or with
 * interleaved cells is refused before this (AxisDiscTitle.refusal).  When
 * the DVD reader fails or crashes on a folder (a malformed one can crash
 * libdvdnav), the title is assembled again from its cells, and the evidence
 * says so.
 *
 * Every tool is run through the probe runner (probe/axis-probe-run.h): its
 * own process group, lowest priority, limits; the output is descriptor 4.
 * Each runs in the helper programs' sandbox (probe/axis-sandbox.h) with the
 * probe profile: no network, nothing written but its pipes and the output
 * descriptor it is given; the assembly also reads the scratch directory
 * (the DVD reader's private folder, the cells' chapters) and opens the
 * parts again through /proc/self/fd, which the sandbox allows for the files
 * of those descriptors only.
 *
 * Nothing measured here is a verdict: axis_disc_judge() decides, on the
 * figures alone, whoever measured them (the daemon or a worker), with
 * numbered checks.  In libaxis-core.a.  Blocks.
 */

#ifndef AXIS_DISC_ASSEMBLE_H
#define AXIS_DISC_ASSEMBLE_H

#include <gio/gio.h>
#include <glib.h>

#include "disc/axis-disc.h"
#include "transcode/axis-verify.h"

G_BEGIN_DECLS

/* Bounds of a plan, as the worker protocol reads one. */
#define AXIS_DISC_PLAN_MAX_RANGES      AXIS_DISC_MAX_CELLS
#define AXIS_DISC_PLAN_MAX_CHAPTERS    AXIS_DISC_MAX_PROGRAMS
#define AXIS_DISC_MIN_TIMEOUT_MS       60000
#define AXIS_DISC_MAX_TIMEOUT_MS       86400000	/* a day */

/* The checks, by number. */
#define AXIS_DISC_CHECK_RAN            1
#define AXIS_DISC_CHECK_DURATION       2
#define AXIS_DISC_CHECK_DECODE         3
#define AXIS_DISC_CHECK_STREAMS        4
#define AXIS_DISC_CHECK_CHAPTERS       5
#define AXIS_DISC_CHECK_SIZE           6
#define AXIS_DISC_N_CHECKS             6

/* The duration's tolerance: this much, or this share of the title's. */
#define AXIS_DISC_DURATION_SLACK_MS    2000
#define AXIS_DISC_DURATION_SLACK_PER_MILLE 2

/* Check 3: the lines of the null muxer's complaint about a decoded frame
 * whose timestamp equals the one before, or is one step earlier, that a file
 * may make, its decode saying nothing else
 * (axis_disc_decode_equal_dts_bound()).  The two kinds are counted together,
 * against one allowance.  They come from ffmpeg's correction of a clock that
 * starts again where the cells' way joins two cells, so they are allowed
 * only in a file the cells' way made of a title of two cells or more: at
 * most AXIS_DISC_DECODE_EQUAL_DTS_PER_JOIN for each join and each decoded
 * stream (the picture and each sound track), and
 * AXIS_DISC_DECODE_EQUAL_DTS_MAX in all.  Each line is one frame: 16 are
 * about half a second of a stream (40 ms a picture at 25 frames a second,
 * 32 ms an AC-3 frame), where the made-up joins made one or two, the first
 * real disc's one join at least three for its two streams, and a later real
 * disc's six joins (seven cells) 18, three of them one step back at the
 * starts of chapters; 64 are about two seconds, check 2's smallest slack.
 * 64 of the longest such line (AXIS_VERIFY_EQUAL_DTS_LINE_MAX, 160 bytes)
 * take 10 KiB, inside the AXIS_VERIFY_ERROR_CAP a decode's standard error is
 * kept to, so a file within the bound is always read whole. */
#define AXIS_DISC_DECODE_EQUAL_DTS_PER_JOIN 16
#define AXIS_DISC_DECODE_EQUAL_DTS_MAX 64

typedef enum
{
	AXIS_DISC_METHOD_DVDVIDEO,
	AXIS_DISC_METHOD_CELLS
} AxisDiscMethod;

/* "dvdvideo", "cells"; and back. */
const gchar *
axis_disc_method_name(AxisDiscMethod method);

gboolean
axis_disc_method_from_name(
	const gchar    *name,
	AxisDiscMethod *method
);

/**
 * AxisDiscPlan:
 * What to assemble, made by the daemon from the disc's information files
 * and sent to a worker as it is.
 * @title: the disc's title number (the DVD reader's -title)
 * @duration_ms: the title's playing time by the information file
 * @bytes: what its cells take of the VOBs
 * @ranges: (element-type AxisDiscRange): its cells' sectors, in order
 * @parts: (element-type AxisDiscPart): the title set's VOB parts, in order
 *   (their names, stamps and where each starts)
 * @audio, @subtitles: (element-type AxisDiscStream)
 * @chapters: (element-type gint64): where each starts
 * @width, @height: the picture by the information file
 * @timeout_ms: the wall-clock limit of each tool's run
 * @ifos: (element-type AxisDiscIfo): the video manager and the title's set's
 *   information file, as the daemon read them (name, size, SHA-256): the DVD
 *   reader is given these bytes and no others; empty, it is not tried
 * @dvd_subtitles: (element-type AxisDiscStream), @dvd_chapters: what the
 *   DVD reader makes of the title (AxisDiscTitle), against which a file it
 *   made is judged
 */
typedef struct
{
	guint      title;
	gint64     duration_ms;
	guint64    bytes;
	GArray    *ranges;
	GPtrArray *parts;
	GArray    *audio;
	GArray    *subtitles;
	GArray    *chapters;
	guint      width;
	guint      height;
	guint      timeout_ms;
	GPtrArray *ifos;
	GArray    *dvd_subtitles;
	guint      dvd_chapters;
} AxisDiscPlan;

AxisDiscPlan *
axis_disc_plan_new(void);

void
axis_disc_plan_free(AxisDiscPlan *plan);

G_DEFINE_AUTOPTR_CLEANUP_FUNC(AxisDiscPlan, axis_disc_plan_free)

/* The plan for @title of @disc (its set's parts copied), or %NULL when the
 * title cannot be assembled (it has a refusal, or its set is not there).
 * @timeout_ms: 0 for one from the title's size (an hour, and a minute for
 * each 100 MiB). */
AxisDiscPlan *
axis_disc_plan_for(
	const AxisDisc      *disc,
	const AxisDiscTitle *title,
	guint                timeout_ms
);

/* Whether every field is within its bounds and the ranges fall in the
 * parts; @problem as the protocol's readers say it. */
gboolean
axis_disc_plan_check(
	const AxisDiscPlan  *plan,
	gchar              **problem
);

/**
 * AxisDiscSeen:
 * One stream of the assembled file as ffprobe read it.
 */
typedef struct
{
	gchar  kind;	/* 'v', 'a' or 's' */
	gchar *codec;
	gchar *language;	/* (nullable) */
	gint   width;
	gint   height;
} AxisDiscSeen;

/**
 * AxisDiscEvidence:
 * What the assembly did and what its file measured.
 * @method: how it was made
 * @fell_back: the DVD reader was tried and failed (@dvdvideo says how)
 * @assemble: ffmpeg's run that made the file
 * @output_size: the file's size
 * @probed: ffprobe read it: @probe, @duration_ms, @streams, @chapters
 * @decoded: the full decode ran: @decode (the conversion's check 5)
 */
typedef struct
{
	AxisDiscMethod method;
	gboolean       fell_back;
	AxisVerifyRun  dvdvideo;
	AxisVerifyRun  assemble;
	gint64         output_size;
	gboolean       probed;
	AxisVerifyRun  probe;
	gint64         duration_ms;
	GPtrArray     *streams;	/* AxisDiscSeen */
	guint          chapters;
	gboolean       decoded;
	AxisVerifyRun  decode;
} AxisDiscEvidence;

AxisDiscEvidence *
axis_disc_evidence_new(void);

void
axis_disc_evidence_free(AxisDiscEvidence *evidence);

G_DEFINE_AUTOPTR_CLEANUP_FUNC(AxisDiscEvidence, axis_disc_evidence_free)

/* Adds a stream to @evidence. */
void
axis_disc_evidence_add_stream(
	AxisDiscEvidence *evidence,
	gchar             kind,
	const gchar      *codec,
	const gchar      *language,
	gint              width,
	gint              height
);

/**
 * AxisDiscTools:
 * @ffmpeg, @ffprobe: the commands, ended by %NULL
 * @scratch: a private directory: the tools' working directory, and where
 *   the chapters of the cells' way are written
 * @threads: the decode's threads (0: ffmpeg's choice)
 * @cancellable: (nullable): kills a tool when cancelled
 * @progress: (nullable): told how far the assembly is (0 to 1) and in words
 * @sandbox_write: (nullable): folders a stand-in for the tools may write
 *   besides what its sandbox gives it (tests), ended by %NULL; the real
 *   tools write nothing by name
 */
typedef struct
{
	const gchar *const *ffmpeg;
	const gchar *const *ffprobe;
	const gchar        *scratch;
	guint               threads;
	GCancellable       *cancellable;
	void              (*progress)(gdouble fraction, const gchar *message, gpointer data);
	gpointer            progress_data;
	const gchar *const *sandbox_write;
} AxisDiscTools;

/* Whether @ffmpeg has the DVD reader (runs it once, a second at most). */
gboolean
axis_disc_tool_has_dvdvideo(const gchar *const *ffmpeg);

/* The arguments of either way (after the command), for tests.  @chapters:
 * the chapters file's name in the scratch directory, %NULL when the title
 * has fewer than two. */
gchar **
axis_disc_assemble_argv(
	const AxisDiscPlan *plan,
	AxisDiscMethod      method,
	const gchar        *chapters
);

/* The chapters file the cells' way gives ffmpeg (ffmetadata). */
gchar *
axis_disc_chapters_text(const AxisDiscPlan *plan);

/**
 * axis_disc_assemble:
 * @folder: the disc's folder (the one with its VOBs), open; used by the DVD
 *   reader
 * @parts: (array length=n_parts): the plan's parts, open for reading, in
 *   the plan's order (each checked by the caller against its stamp)
 * @out: the output, open for writing, empty
 * @dvdvideo: try the DVD reader first (the ffmpeg has it)
 *
 * Makes the file into @out and fills @evidence's method and run parts.
 * After a DVD reader that fails, @out is emptied and the cells' way runs.
 */
void
axis_disc_assemble(
	const AxisDiscTools *tools,
	const AxisDiscPlan  *plan,
	gint                 folder,
	const gint          *parts,
	guint                n_parts,
	gint                 out,
	gboolean             dvdvideo,
	AxisDiscEvidence    *evidence
);

/* ffprobe's reading of the assembled file through @fd (read-only): fills
 * @evidence's @output_size and probe parts (cheap: the daemon makes it of
 * any file a worker assembled). */
void
axis_disc_measure_probe(
	const AxisDiscTools *tools,
	const AxisDiscPlan  *plan,
	gint                 fd,
	AxisDiscEvidence    *evidence
);

/* The full decode of the assembled file through @fd (the conversions'
 * check 5): fills @evidence's decode part. */
void
axis_disc_measure_decode(
	const AxisDiscTools *tools,
	const AxisDiscPlan  *plan,
	gint                 fd,
	AxisDiscEvidence    *evidence
);

/* Both: ffprobe's reading, then the full decode. */
void
axis_disc_measure(
	const AxisDiscTools *tools,
	const AxisDiscPlan  *plan,
	gint                 fd,
	AxisDiscEvidence    *evidence
);

/**
 * AxisDiscCheck:
 * @number: AXIS_DISC_CHECK_*
 * @passed: whether it passed
 * @text: the check's sentence, said either way
 */
typedef struct
{
	guint    number;
	gboolean passed;
	gchar   *text;
} AxisDiscCheck;

void
axis_disc_check_free(AxisDiscCheck *check);

/*
 * How many lines about a frame with the timestamp of the one before, or one
 * step earlier (the two counted together), check 3 allows in @evidence's
 * decode of a title of @plan: 0 unless the cells' way made the file and the
 * title has two cells or more; else
 * AXIS_DISC_DECODE_EQUAL_DTS_PER_JOIN for each join (a cell after the
 * first) and each decoded stream (the picture and each of the plan's sound
 * tracks), at most AXIS_DISC_DECODE_EQUAL_DTS_MAX.  Pure.
 */
guint
axis_disc_decode_equal_dts_bound(
	const AxisDiscPlan     *plan,
	const AxisDiscEvidence *evidence
);

/**
 * axis_disc_judge:
 * @checks: (out) (element-type AxisDiscCheck): every check, in order
 *
 * The checks of an assembled title, on @evidence alone: 1 it was made to its
 * end, 2 its length is the title's within AXIS_DISC_DURATION_SLACK_MS or
 * AXIS_DISC_DURATION_SLACK_PER_MILLE, 3 it decodes whole (its decode saying
 * nothing, or nothing but at most axis_disc_decode_equal_dts_bound() lines
 * about a frame with the timestamp of the one before or one step earlier,
 * which its sentence counts: axis_verify_judge_decode()), 4 its picture,
 * audio and subtitle streams are the title's with their languages, 5 its
 * chapters are the title's, 6 its size is plausible against its cells'.
 * Pure.
 *
 * Returns: %TRUE when every check passed
 */
gboolean
axis_disc_judge(
	const AxisDiscPlan      *plan,
	const AxisDiscEvidence  *evidence,
	GPtrArray              **checks
);

/* Tests: a check that is switched off always passes (to see a test fail
 * without it); 0 switches every one on again. */
void
axis_disc_test_skip_check(guint number);

G_END_DECLS

#endif /* AXIS_DISC_ASSEMBLE_H */
