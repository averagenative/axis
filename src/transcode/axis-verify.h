/*
 * axis-verify.h - the measurements of a converted file's checks 5 to 8, and
 * the judges that decide those checks from them
 * SPDX-License-Identifier: AGPL-3.0-or-later
 *
 * The daemon's ten checks (transcode/axis-conversion-verify.c) decide
 * whether a converted file may take its original's place.  Four of them
 * need tool runs that read whole files and decode pictures: the full decode
 * (5), the picture's packet counts (6), the copied tracks' data (7, with the
 * output's hashes made by 5's reading) and the picture comparison (8).
 * Those measurements are made here, by one code path that the daemon runs
 * on its own disk and that axis-worker runs through its mount
 * (convert.verify, worker protocol 3), and they are judged here, by pure
 * functions that only the daemon calls: a worker reports figures, never a
 * verdict.  A check passes on exactly the same figures whoever measured
 * them, and says the same sentence.
 *
 * Every tool is ffmpeg or ffprobe run through the probe runner
 * (probe/axis-probe-run.h): its own process group, the lowest CPU priority
 * and the idle I/O class, an address-space limit, a CPU-time limit and the
 * plan's wall-clock limit; the files are descriptors 3 and 4, read only, and
 * only the fd protocol and the probe's container whitelist are allowed.
 * With a thread count, each input's decoder and the filters get that many
 * threads (the daemon's convert.check_threads); without one ffmpeg chooses
 * (as many as the machine has cores).
 *
 * In libaxis-core.a: GLib, GIO and the probe runner only.  Blocks.
 */

#ifndef AXIS_VERIFY_H
#define AXIS_VERIFY_H

#include <gio/gio.h>
#include <glib.h>

#include "probe/axis-probe-run.h"
#include "transcode/axis-convert.h"

G_BEGIN_DECLS

#define AXIS_VERIFY_MAX_POINTS      20
#define AXIS_VERIFY_MAX_TRACKS      512	/* AXIS_PROBE_MAX_STREAMS */
#define AXIS_VERIFY_SAID_MAX_CHARS  300
#define AXIS_VERIFY_MIN_TIMEOUT_MS  1000
#define AXIS_VERIFY_MAX_TIMEOUT_MS  604800000	/* a week */
#define AXIS_VERIFY_MAX_COUNT       G_GINT64_CONSTANT(4503599627370496)
#define AXIS_VERIFY_MAX_START_MS    G_GINT64_CONSTANT(31536000000)	/* a year */
#define AXIS_VERIFY_MAX_THREADS     64
/* The most standard error a measurement keeps of a run: what it wrote past
 * this is dropped, so a run that wrote this much may have said more. */
#define AXIS_VERIFY_ERROR_CAP       (16 * 1024)
/* The same for a copied track decoded alone to its end by check 5's second
 * look (AxisVerifyAlone): every damaged packet of a whole track says a line
 * or two, and standard error cut here has no signature (a rejection). */
#define AXIS_VERIFY_ALONE_ERROR_CAP (256 * 1024)
/* The coarsest clock a copied track's packet times are compared on by the
 * second look: a time base whose tick is longer (100 ms) is not compared. */
#define AXIS_VERIFY_TICK_MAX_NS     G_GUINT64_CONSTANT(100000000)
/* The shortest and the longest line the null muxer writes about a
 * timestamp equal to the one before or one step earlier
 * (axis_verify_equal_dts_line()), with its newline: one hex digit of
 * address, stream 0 and "0 >= 0" (or "1 >= 0"); sixteen, stream 511 and two
 * numbers of twenty characters. */
#define AXIS_VERIFY_EQUAL_DTS_LINE_MIN 105
#define AXIS_VERIFY_EQUAL_DTS_LINE_MAX 160
/* Check 6's tracks (axis_verify_judge_spans()): the most a track's start
 * against the picture, or a sound or subtitle track's own length, may
 * differ from the original's, whatever the clocks and the codecs (49 ms).
 * Below half of 100 ms, so that a track moved or cut by 100 ms or more is
 * a rejection: a fault of 100 ms measures at least 100 ms less the
 * picture's snap (half a frame) and two ticks, which is more than 49 ms
 * for a picture of 11 frames a second or more on clocks of a millisecond
 * or finer. */
#define AXIS_VERIFY_SPAN_MAX_NS     G_GINT64_CONSTANT(49000000)
/* The highest stream index a packet list may name. */
#define AXIS_VERIFY_MAX_STREAM_INDEX 65535

/* ── The plan ───────────────────────────────────────────────────── */

/**
 * AxisVerifyTrack:
 * @source: the copied track's index in the original (ffprobe's)
 * @output: its position in the converted file
 * @aac: it is AAC, brought to one framing (aac_adtstoasc) before hashing
 */
typedef struct
{
	gint     source;
	guint    output;
	gboolean aac;
} AxisVerifyTrack;

/**
 * AxisVerifyPoint:
 * @start_ms: where the compared window starts in both files
 * @length_ms: how long it is
 */
typedef struct
{
	gint64 start_ms;
	gint64 length_ms;
} AxisVerifyPoint;

/**
 * AxisVerifyPlan:
 * @picture_source: the picture's index in the original
 * @picture_output: its position in the converted file
 * @n_tracks: how many tracks the plan copies as packets (attachments are
 *   compared by the daemon from the headers, not here)
 * @tracks: (array length=n_tracks): in the plan's order
 * @n_points: where the pictures are compared, 0 to AXIS_VERIFY_MAX_POINTS
 *   (0 when the movie's length is not known: check 8 then fails)
 * @timeout_ms: the wall-clock limit of each tool run
 *
 * What to measure: made by the daemon from its plan of the conversion, sent
 * to a worker as it is.
 */
typedef struct
{
	gint             picture_source;
	guint            picture_output;
	guint            n_tracks;
	AxisVerifyTrack *tracks;
	guint            n_points;
	AxisVerifyPoint  points[AXIS_VERIFY_MAX_POINTS];
	guint            timeout_ms;
} AxisVerifyPlan;

AxisVerifyPlan *
axis_verify_plan_new(void);

void
axis_verify_plan_free(AxisVerifyPlan *plan);

G_DEFINE_AUTOPTR_CLEANUP_FUNC(AxisVerifyPlan, axis_verify_plan_free)

AxisVerifyPlan *
axis_verify_plan_copy(const AxisVerifyPlan *plan);

/* Appends a copied track (the plan's order is the order of calls). */
void
axis_verify_plan_add_track(
	AxisVerifyPlan *plan,
	gint            source,
	guint           output,
	gboolean        aac
);

/**
 * axis_verify_plan_make:
 * @plan: the conversion's plan (its first stream is the picture)
 * @duration_ms: the original's length, 0 or less when not known
 * @points: how many points to compare at (0: five)
 * @timeout_ms: each tool run's limit
 *
 * What checks 5 to 8 measure for @plan: its copied tracks (packets, not
 * attachments) in order, and @points windows of at most a second, evenly
 * spread, at the same instants the checks always used.  %NULL when @plan has
 * no streams.
 */
AxisVerifyPlan *
axis_verify_plan_make(
	const AxisConvertPlan *plan,
	gint64                 duration_ms,
	guint                  points,
	guint                  timeout_ms
);

/* Whether every field is within its bounds; @problem as the protocol's
 * readers say it. */
gboolean
axis_verify_plan_check(
	const AxisVerifyPlan  *plan,
	gchar                **problem
);

/* ── The evidence ───────────────────────────────────────────────── */

/**
 * AxisVerifyRun:
 * @status: how the tool's run ended
 * @code: its exit status, or the signal it died of
 * @error_bytes: how much it wrote on standard error (up to the runner's cap)
 * @said: (nullable): that, cleaned, at most AXIS_VERIFY_SAID_MAX_CHARS
 *   characters; for a DVD title's full decode (AxisVerifyTools.said_others),
 *   when it said more than the lines counted in @equal_dts, only the other
 *   lines (all of it when those are blank)
 * @equal_dts: the full decode's only: how many lines of its standard error
 *   were the null muxer's complaint of a timestamp equal to the one before
 *   or one step earlier (axis_verify_errors_classify(); the name is from
 *   when only equal ones were counted); 0 when its standard error was cut at
 *   AXIS_VERIFY_ERROR_CAP or not read to its end, and for every other run
 * @other_bytes: the full decode's only, with @equal_dts: the bytes of its
 *   standard error that are not such lines (all of them when it was cut)
 *
 * A run made before the decode counted those lines, or reported without
 * them, has @equal_dts 0: its standard error is all unexplained.
 */
typedef struct
{
	AxisProbeRunStatus status;
	gint               code;
	guint64            error_bytes;
	gchar             *said;
	guint              equal_dts;
	guint64            other_bytes;
} AxisVerifyRun;

/**
 * AxisVerifyCount:
 * @run: the ffprobe run
 * @read: its output was the packet list it writes
 * @count, @bytes: the picture's packets and their bytes, when @read
 */
typedef struct
{
	AxisVerifyRun run;
	gboolean      read;
	guint64       count;
	guint64       bytes;
} AxisVerifyCount;

/**
 * AxisVerifySpan:
 * @index: the stream's index in its file
 * @packets: its packets
 * @timed: those of them with a timestamp: a presentation time, or failing
 *   that a decoding time (an AVI's or an MPEG program stream's picture), which
 *   is then counted as presented the decoder's delay later (the stream's
 *   has_b_frames packets of its most common duration)
 * @time_base_num, @time_base_den: its clock, or 0 and 0 when ffprobe gave none
 *   (then nothing is timed)
 * @start_ns: the earliest time of a packet, in nanoseconds, as the file
 *   counts them (0 when @timed is 0, as are the others)
 * @latest_ns: the latest time of a packet
 * @end_ns: the latest end of a packet: its time plus its duration
 * @last_ns: the duration of the packet that ends at @end_ns (the first one
 *   read, when several do)
 * @common_ns: the duration most of its packets have (of the first sixteen
 *   durations seen; the earliest seen, of two as common)
 * @largest_ns: the largest duration of a packet
 *
 * Check 6's figures of one stream of a file, read from its packets as
 * ffprobe lists them (not from the container's header, which gives every
 * stream of a Matroska file the file's duration).  Durations ffprobe does not
 * know count as 0.
 */
typedef struct
{
	guint   index;
	guint64 packets;
	guint64 timed;
	gint    time_base_num;
	gint    time_base_den;
	gint64  start_ns;
	gint64  latest_ns;
	gint64  end_ns;
	gint64  last_ns;
	gint64  common_ns;
	gint64  largest_ns;
} AxisVerifySpan;

/**
 * AxisVerifyPicture:
 * @run: the comparison's run
 * @read: its statistics were read and had frames to count
 * @lowest: the lowest of Y, U and V over the frames counted, when @read
 * @frames: how many frames were counted
 */
typedef struct
{
	AxisVerifyRun run;
	gboolean      read;
	gdouble       lowest;
	guint         frames;
} AxisVerifyPicture;

/**
 * AxisVerifyAlone:
 * @measured: the track was decoded alone
 * @run: that decode's run (its @said all of what it said, cleaned and cut)
 * @dts: how many lines of its standard error were the null muxer's
 *   complaint that a decoded frame's timestamp did not increase, by any step
 *   (axis_verify_dts_line()); 0 when its standard error was cut
 * @other_bytes: the bytes of its other lines (all of it when it was cut)
 * @signature: (nullable): the SHA-256 of its standard error with the
 *   addresses, the stream numbers and the timestamps the lines name taken
 *   out (axis_verify_alone_said()); %NULL when it said nothing or was
 *   cut.  For the decode that stops at the first error (@first of
 *   AxisVerifyEvidence), the stream numbers are kept
 *   (axis_verify_decode_signature()), as the full decode's are
 * @listed: (a decode to the end only) the track's packets were listed whole
 *   in the same reading, copied as the conversion copies a track (ffmpeg's
 *   framecrc muxer): the run ended well and the list was one Axis reads
 * @packets: how many packets the list has, when @listed
 * @time_base_num, @time_base_den: the clock of its timestamps, when @listed
 * @content: (nullable): the SHA-256 of each packet's size and CRC
 *   (Adler-32), in order, when @listed: the packets' boundaries and data
 *
 * One copied track decoded alone, in the converted file or in the original,
 * by check 5's second look (axis_verify_measure_copied()).
 */
typedef struct
{
	gboolean      measured;
	AxisVerifyRun run;
	guint         dts;
	guint64       other_bytes;
	gchar        *signature;
	gboolean      listed;
	guint64       packets;
	gint          time_base_num;
	gint          time_base_den;
	gchar        *content;
} AxisVerifyAlone;

/**
 * AxisVerifyTimes:
 * @compared: both files' lists of a copied track were read and compared,
 *   packet by packet (up to the shorter's end)
 * @largest_ns: the largest difference, in nanoseconds rounded up, between
 *   the two files of a packet's decode or presentation timestamp (each
 *   relative to its track's first packet) or of its duration
 * @unmatched: how many packets have a timestamp, or a duration, in one file
 *   and none in the other
 *
 * How a copied track's packet times in the converted file compare with the
 * original's (check 5's second look): figures, which the daemon judges
 * against the two clocks' ticks.
 */
typedef struct
{
	gboolean compared;
	guint64  largest_ns;
	guint64  unmatched;
} AxisVerifyTimes;

/**
 * AxisVerifyEvidence:
 * @output_digest, @output_sample, @source_sample: (nullable): a worker's
 *   digests of the converted file (whole, samples) and of the original's
 *   samples (storage/axis-file-check.h), which the daemon compares with its
 *   own; the daemon's own measurement leaves them unset
 * @decoded: check 5 was measured: @decode, and @output_hashes (the output's
 *   copied tracks' SHA-256 in the plan's order, %NULL when they could not
 *   be read; with @copied, read by @rest)
 * @decode_signature: (nullable): the full decode's standard error as
 *   axis_verify_decode_signature() signs it (%NULL when it said nothing, or
 *   was cut); sent with the second look only
 * @copied: check 5's second look was made (its decode did not end cleanly
 *   and the plan copies tracks): @rest, the converted file decoded whole
 *   without its copied tracks (its picture and the tracks made anew), with
 *   the copied tracks hashed in the same reading; and for each copied track
 *   (plan order, @n_alone of them, the plan's n_tracks), @output_alone, the
 *   track decoded alone to its end in the converted file, its packets
 *   listed, and, where that did not end cleanly, @source_alone, the same
 *   track of the original decoded alone the same way, @times, its packets'
 *   times compared with the converted file's, and @output_first, the
 *   converted file's track decoded alone as the full decode decodes it,
 *   stopping at its first error (with check 7's @tracks and @source_hashes
 *   measured then)
 * @counted: check 6's packets were measured: @source_packets,
 *   @output_packets
 * @spanned: with @counted, every stream's packets were listed in the same
 *   reading, in both files and whole: @source_spans and @output_spans
 *   (@n_source_spans and @n_output_spans of them, the file's streams of
 *   pictures, sound, subtitles and data in the order ffprobe lists them;
 *   at most AXIS_VERIFY_MAX_TRACKS each).  A worker of an earlier release
 *   reports none: check 6 is then judged as it was before
 * @hashed: check 7's tracks were measured: @tracks, and @source_hashes
 *   (%NULL when they could not be read)
 * @n_points: how many points of check 8 were measured, in order
 */
typedef struct
{
	gchar             *output_digest;
	gchar             *output_sample;
	gchar             *source_sample;
	gboolean           decoded;
	AxisVerifyRun      decode;
	gchar            **output_hashes;
	gchar             *decode_signature;
	gboolean           copied;
	AxisVerifyRun      rest;
	guint              n_alone;
	AxisVerifyAlone   *output_alone;
	AxisVerifyAlone   *source_alone;
	AxisVerifyAlone   *output_first;
	AxisVerifyTimes   *times;
	gboolean           counted;
	AxisVerifyCount    source_packets;
	AxisVerifyCount    output_packets;
	gboolean           spanned;
	guint              n_source_spans;
	AxisVerifySpan    *source_spans;
	guint              n_output_spans;
	AxisVerifySpan    *output_spans;
	gboolean           hashed;
	AxisVerifyRun      tracks;
	gchar            **source_hashes;
	guint              n_points;
	AxisVerifyPicture  points[AXIS_VERIFY_MAX_POINTS];
} AxisVerifyEvidence;

AxisVerifyEvidence *
axis_verify_evidence_new(void);

void
axis_verify_evidence_free(AxisVerifyEvidence *evidence);

G_DEFINE_AUTOPTR_CLEANUP_FUNC(AxisVerifyEvidence, axis_verify_evidence_free)

void
axis_verify_run_clear(AxisVerifyRun *run);

void
axis_verify_alone_clear(AxisVerifyAlone *alone);

/* Check 5's second look forgotten (@copied FALSE, its runs cleared), with
 * the converted file's hashes it read: the evidence as a worker before it
 * reported it (to a daemon that does not read the second look). */
void
axis_verify_evidence_drop_copied(AxisVerifyEvidence *evidence);

/* Check 6's tracks forgotten (@spanned FALSE, the spans freed), the packet
 * counts kept: the result as a worker of an earlier release reports it, for
 * a daemon that does not read them. */
void
axis_verify_evidence_drop_spans(AxisVerifyEvidence *evidence);

/* The span of stream @index among @n @spans, or NULL. */
const AxisVerifySpan *
axis_verify_span_find(
	const AxisVerifySpan *spans,
	guint                 n,
	guint                 index
);

/* Whether the run died of a signal nobody here sent it (as
 * axis_probe_run_crashed() says of the runner's result). */
gboolean
axis_verify_run_crashed(const AxisVerifyRun *run);

/* Whether a run's outcome is a measurement a worker may report: it ended by
 * itself or by the runner's limits (exit, a signal of the runner's limits,
 * a timeout, too much output); not a cancellation, a tool that could not
 * start or would not die, or a crash. */
gboolean
axis_verify_run_reportable(const AxisVerifyRun *run);

/* Whether every run the evidence holds is reportable, and it is complete
 * for @plan (every measurement made, every point). */
gboolean
axis_verify_evidence_complete(
	const AxisVerifyEvidence *evidence,
	const AxisVerifyPlan     *plan
);

/* Whether @evidence fits @plan: as many hashes as tracks where read, as many
 * points, figures within their bounds and within @output_size and
 * @source_size.  What the daemon requires of a worker's report. */
gboolean
axis_verify_evidence_fits(
	const AxisVerifyEvidence  *evidence,
	const AxisVerifyPlan      *plan,
	gint64                     output_size,
	gint64                     source_size,
	gchar                    **problem
);

/* ── Measuring ──────────────────────────────────────────────────── */

/**
 * AxisVerifyTools:
 * @ffmpeg, @ffprobe: the tools' commands, ended by %NULL
 * @scratch: the tools' working directory (a private directory)
 * @threads: each input's decoder threads and the filters' (0: ffmpeg's own
 *   choice)
 * @cancellable: (nullable): kills a tool when cancelled
 * @sandbox_write: (nullable): folders a stand-in for the tools may write
 *   besides what its sandbox gives it (tests), ended by %NULL
 * @said_others: the full decode's @said quotes only what it said besides
 *   the lines counted in AxisVerifyRun.equal_dts, when it said both (a DVD
 *   title's check 3, which counts those lines in its sentence); FALSE, as
 *   for a conversion's check 5, it quotes all of it
 */
typedef struct
{
	const gchar *const *ffmpeg;
	const gchar *const *ffprobe;
	const gchar        *scratch;
	guint               threads;
	GCancellable       *cancellable;
	const gchar *const *sandbox_write;
	gboolean            said_others;
} AxisVerifyTools;

/* The commands, ended by %NULL (tests, and the measurements below). */
gchar **
axis_verify_decode_argv(
	const AxisVerifyTools *tools,
	const AxisVerifyPlan  *plan
);

/* Check 6's: every packet of every stream listed, and every stream's index,
 * kind, decoder delay and clock (ffprobe, demuxing only). */
gchar **
axis_verify_packets_argv(const AxisVerifyTools *tools);

gchar **
axis_verify_tracks_argv(
	const AxisVerifyTools *tools,
	const AxisVerifyPlan  *plan
);

gchar **
axis_verify_point_argv(
	const AxisVerifyTools *tools,
	const AxisVerifyPlan  *plan,
	guint                  k
);

/* Check 5's measurement: the full decode of @out_fd, its copied tracks
 * hashed in the same reading.  Fills @evidence's decode part. */
void
axis_verify_measure_decode(
	const AxisVerifyTools *tools,
	const AxisVerifyPlan  *plan,
	gint                   out_fd,
	AxisVerifyEvidence    *evidence
);

/* The commands of check 5's second look: the converted file decoded whole
 * without the plan's copied tracks, which are hashed in the same reading
 * (as the full decode hashes them, so that one whose timestamps go back
 * stops it); one track (@index in the file read) decoded alone, as the full
 * decode decodes it, stopping at its first error (a subtitle or data track
 * is copied to the null muxer, not decoded, as the full decode leaves them
 * out); and one track decoded alone to its end, its packets copied in the
 * same reading to ffmpeg's framecrc muxer on standard output (@aac: brought
 * to one framing first, as for its hash). */
gchar **
axis_verify_rest_argv(
	const AxisVerifyTools *tools,
	const AxisVerifyPlan  *plan
);

gchar **
axis_verify_alone_argv(
	const AxisVerifyTools *tools,
	gint                   index
);

gchar **
axis_verify_whole_argv(
	const AxisVerifyTools *tools,
	gint                   index,
	gboolean               aac
);

/*
 * Check 5's second look, after axis_verify_measure_decode() and in the same
 * place (this daemon, or the worker that measured the decode): made only
 * when the decode did not end cleanly but ended by itself (no time limit,
 * no crash), the plan copies tracks, and what the decode said does not name
 * the picture's decoder (that is a rejection as before, with nothing more
 * to measure).  It decodes the converted file whole without its copied
 * tracks (@rest, hashing them in the same reading), and, when that ends
 * cleanly, each copied track alone in the converted file, to its end, its
 * packets listed in the same reading; for each that does not end cleanly,
 * the same track of the original (@src_fd) the same way, its packets'
 * times compared with the converted file's as they are read (@times), and
 * the converted file's track again as the full decode decodes it, stopping
 * at its first error (@output_first); then the original's copied tracks
 * hashed (check 7's measurement, made here once).  Every run has the plan's
 * time limit and the runner's limits, as the decode; a list longer than
 * Axis keeps is not listed.  The look ends at the first run that did not
 * end by itself.  Fills @evidence's copied part; leaves it unset (@copied
 * FALSE) when none of it was to be made.
 */
void
axis_verify_measure_copied(
	const AxisVerifyTools *tools,
	const AxisVerifyPlan  *plan,
	gint                   out_fd,
	gint                   src_fd,
	AxisVerifyEvidence    *evidence
);

/*
 * Check 6's: every packet of both files listed (axis_verify_packets_argv()),
 * each file in one reading, as ffprobe writes the list: the picture's packets
 * counted, with their bytes (@source_packets, @output_packets), and every
 * stream's span (axis_verify_span_list_finish()).  Each run has the plan's
 * time limit and the runner's limits, and its list is read as it is written,
 * not kept; one stopped by a limit, or a list that is not one ffprobe writes,
 * is not read (check 6 rejects the file).
 */
void
axis_verify_measure_packets(
	const AxisVerifyTools *tools,
	const AxisVerifyPlan  *plan,
	gint                   src_fd,
	gint                   out_fd,
	AxisVerifyEvidence    *evidence
);

/* Check 7's: the original's copied tracks hashed (nothing to run when the
 * plan copies none). */
void
axis_verify_measure_tracks(
	const AxisVerifyTools *tools,
	const AxisVerifyPlan  *plan,
	gint                   src_fd,
	AxisVerifyEvidence    *evidence
);

/* Check 8's point @k (the next one: @k must be evidence->n_points). */
void
axis_verify_measure_point(
	const AxisVerifyTools *tools,
	const AxisVerifyPlan  *plan,
	guint                  k,
	gint                   src_fd,
	gint                   out_fd,
	AxisVerifyEvidence    *evidence
);

/*
 * Whether @line (@length bytes, without its newline) is, whole, the null
 * muxer's complaint about a timestamp equal to the one before, or one step
 * earlier:
 *
 *   [null @ 0xHEX] Application provided invalid, non monotonically
 *   increasing dts to muxer in stream N: X >= Y
 *
 * (one line), N a stream below AXIS_VERIFY_MAX_TRACKS, X and Y whole numbers
 * written as ffmpeg writes one (no sign but a minus, no leading zero), and
 * X equal to Y or exactly one more (Y one step, one unit of the stream's
 * clock, before the timestamp before it).  The full decode writes its
 * frames to that muxer, and a decoded frame of one stream whose timestamp
 * is not after the one before makes it say so: the frames were decoded.
 * Where ffmpeg joins two cells whose clock starts again, its correction
 * puts a frame on the timestamp before, or one step before it.  A timestamp
 * that goes back by two steps or more (X > Y + 1), one that goes forward
 * (X < Y), "NOPTS", or any other text is not such a line.  Pure.
 */
gboolean
axis_verify_equal_dts_line(
	const gchar *line,
	gsize        length
);

/*
 * Whether @line (@length bytes, without its newline) is, whole, the null
 * muxer's complaint about a timestamp that did not increase, by any step
 * (axis_verify_equal_dts_line()'s form, with X and Y any whole numbers, X
 * not below Y).  Pure.
 */
gboolean
axis_verify_dts_line(
	const gchar *line,
	gsize        length
);

/*
 * A track decoded alone: its standard error (@length bytes of @data, kept
 * up to @cap; @ended FALSE when it was not read to its end) into @alone,
 * whose run's status and code are left as they are: its bytes and what it
 * said (cleaned and cut), its lines of axis_verify_dts_line() counted, the
 * bytes of the others, and its signature: the SHA-256 of the standard error
 * with every address ("0x" and hexadecimal digits), every stream number
 * ("#0:N", "stream N") and every number of a timestamp line taken out, so
 * that the same faults of the same data say the same signature in two files
 * whose tracks have other numbers.  Standard error cut at @cap, not read to
 * its end, or empty has no signature and nothing counted.  Pure.
 */
void
axis_verify_alone_said(
	AxisVerifyAlone *alone,
	const guint8    *data,
	gsize            length,
	gsize            cap,
	gboolean         ended
);

/*
 * The signature by which the full decode's standard error (@length bytes of
 * @data, kept up to @cap; @ended FALSE when not read to its end) is tied to
 * a copied track: the SHA-256 of it with every address and every number of
 * a timestamp line taken out, as axis_verify_alone_said() takes them out,
 * but the stream numbers kept ("[aist#0:1/eac3 @ 0x]"), so that it equals
 * the signature of a track decoded alone, stopping at its first error, only
 * when the full decode said exactly what that track says, of the same
 * track.  %NULL when it is empty, cut or not read to its end.  Pure.
 */
gchar *
axis_verify_decode_signature(
	const guint8 *data,
	gsize         length,
	gsize         cap,
	gboolean      ended
);

/*
 * A list of a track's packets as ffmpeg's framecrc muxer writes it: lines
 * "#tb 0: N/D" (the clock), other "#" lines (ignored), and one line a
 * packet, "0, dts, pts, duration, size, 0xCRC" and what the muxer adds
 * after (flags, side data: ignored).  Fed in pieces as the tool writes it.
 * With @against, the list of the same track in the other file, its packets'
 * times are compared, packet by packet, as they are read; without, they are
 * kept (at most a bound of memory: a longer list is not one Axis reads).
 */
typedef struct _AxisVerifyList AxisVerifyList;

AxisVerifyList *
axis_verify_list_new(const AxisVerifyList *against);

void
axis_verify_list_free(AxisVerifyList *list);

G_DEFINE_AUTOPTR_CLEANUP_FUNC(AxisVerifyList, axis_verify_list_free)

void
axis_verify_list_feed(
	AxisVerifyList *list,
	const guint8   *data,
	gsize           length
);

/*
 * The list's end: TRUE when it was a whole list (at least one packet, a
 * clock before the first, every line finished and understood, within the
 * bound), with @alone's @listed, @packets, clock and @content set; FALSE
 * with them cleared.  With @times (and a list made with @against), the
 * comparison's figures, @compared only when both lists were read whole.
 */
gboolean
axis_verify_list_finish(
	AxisVerifyList  *list,
	AxisVerifyAlone *alone,
	AxisVerifyTimes *times
);

/*
 * ffprobe's list of every packet and every stream of a file, as
 * axis_verify_packets_argv() asks for it, in CSV: one line a packet,
 * "packet,STREAM,PTS,DTS,DURATION,SIZE" (PTS, DTS and DURATION may be "N/A"),
 * one line a stream, "stream,INDEX,KIND,N/D", a picture's with its decoder
 * delay before its clock ("stream,0,video,2,1/1000"), either followed by a
 * comma and anything (side data); a program's lines (an MPEG transport
 * stream's) are passed over.  Fed in pieces as the tool writes it, nothing of
 * it kept but each stream's figures.
 */
typedef struct _AxisVerifySpanList AxisVerifySpanList;

AxisVerifySpanList *
axis_verify_span_list_new(void);

void
axis_verify_span_list_free(AxisVerifySpanList *list);

G_DEFINE_AUTOPTR_CLEANUP_FUNC(AxisVerifySpanList, axis_verify_span_list_free)

void
axis_verify_span_list_feed(
	AxisVerifySpanList *list,
	const guint8       *data,
	gsize               length
);

/*
 * The list's end: TRUE when it was a whole list (every line finished and
 * understood, every stream with packets described, at most
 * AXIS_VERIFY_MAX_TRACKS streams of pictures, sound, subtitles and data,
 * every time within AXIS_VERIFY_MAX_COUNT nanoseconds), with @count read
 * (stream @picture's packets and their bytes; none when the file has no such
 * stream) and *@spans (*@n_spans of them, freed with g_free()) every
 * stream's; FALSE with @count not read and no spans.  Attachments, which have
 * no packets, have no span.  @count's run is left as it is.
 */
gboolean
axis_verify_span_list_finish(
	AxisVerifySpanList  *list,
	gint                 picture,
	AxisVerifyCount     *count,
	AxisVerifySpan     **spans,
	guint               *n_spans
);

/*
 * Whether @said (a run's text as AxisVerifyRun.said keeps it: cleaned, its
 * newlines spaces, cut) begins as the null muxer's line about a timestamp
 * equal to the one before (or one step earlier) does: "[null @ 0x", then
 * hexadecimal digits and the line's fixed text.  What a decode whose
 * standard error was nothing but such lines said.  Pure.
 */
gboolean
axis_verify_said_equal_dts(const gchar *said);

/*
 * The full decode's standard error (@length bytes of @data, kept up to
 * @cap): *@equal_dts its lines that are axis_verify_equal_dts_line()'s,
 * *@other_bytes the bytes of the rest (a last line without its newline
 * among them), and *@others (optional; %NULL when there are none) the
 * rest's text.  Standard error of @cap bytes or more was cut, may have said
 * anything after, and is counted as unexplained: *@equal_dts 0,
 * *@other_bytes @length.  Pure.
 */
void
axis_verify_errors_classify(
	const guint8  *data,
	gsize          length,
	gsize          cap,
	guint         *equal_dts,
	guint64       *other_bytes,
	gchar        **others
);

/*
 * A full decode's standard error (@length bytes of @data; @ended FALSE when
 * the runner stopped reading it before its end) into @run, whose status and
 * code are left as they are: its bytes and what it said as @run keeps them
 * (cleaned, at most AXIS_VERIFY_SAID_MAX_CHARS characters), its lines about
 * a timestamp equal to the one before or one step earlier counted
 * (axis_verify_errors_classify(); nothing counted when @ended is FALSE, as
 * it may have said more).  With
 * @said_others (AxisVerifyTools.said_others: a DVD title's check 3) what it
 * said is trimmed and, when it said other lines too, only those (all of it
 * when they are blank); without, all of it, as a conversion's check 5
 * always quoted it.  What axis_verify_measure_decode() keeps.
 */
void
axis_verify_run_said(
	AxisVerifyRun *run,
	const guint8  *data,
	gsize          length,
	gboolean       ended,
	gboolean       said_others
);

/* ── Judging (the daemon) ───────────────────────────────────────── */

/* Check 5: a decode that ran to its end without an error.  *@detail is the
 * check's sentence. */
gboolean
axis_verify_judge_whole(
	const AxisVerifyEvidence  *evidence,
	gchar                    **detail
);

/*
 * The same, but a decode whose standard error was nothing but at most
 * @equal_dts_max lines of the null muxer's complaint of a timestamp equal to
 * the one before or one step earlier, the two kinds counted together
 * (AxisVerifyRun.equal_dts, its standard error not cut), passes, and its
 * sentence says how many there were.  More of them, any other line (a
 * timestamp two steps back or more among them), standard error that was
 * cut, or a run that did not end well fails.  With @equal_dts_max 0 it is
 * axis_verify_judge_whole(), word for word (a conversion's check 5 allows
 * none).
 */
gboolean
axis_verify_judge_decode(
	const AxisVerifyEvidence  *evidence,
	guint                      equal_dts_max,
	gchar                    **detail
);

/* Whether @run's text names the picture's decoder (@picture_output, the
 * converted file's picture stream): ffmpeg (6.1 and later) puts
 * "[vist#0:N/codec @ 0x...]" before what an input stream's decoder says.
 * Pure. */
gboolean
axis_verify_said_names_picture(
	const AxisVerifyRun *run,
	guint                picture_output
);

/*
 * Check 5 of a conversion: axis_verify_judge_whole(), and, when its decode
 * did not end cleanly and check 5's second look was made (@evidence's
 * copied part, axis_verify_measure_copied()), a pass when every fault is a
 * copied sound track's that the original has too: the converted file
 * decoded without its copied tracks (@checks' tracks) ends cleanly; at
 * least one copied track does not decode cleanly alone, and every one that
 * does not is a sound track (the plan's kind; the full decode reads only the
 * picture and the sound) that is excused: the same track of the original,
 * decoded alone to its end the same way, fails the same way (the same
 * signature, or nothing but timestamps that do not increase, no more often
 * than in the original); its packets are as many as the original's, with
 * the same sizes and CRCs in order, and each one's timestamps (relative to
 * the track's first packet) and duration within one tick of the coarser of
 * the two clocks (at most AXIS_VERIFY_TICK_MAX_NS) of the original's, with
 * none known in one file and not in the other; and their data is the
 * original's bit for bit (the same SHA-256 in both files, which check 7
 * compares again).  And the full decode's own words are tied to them: its
 * signature (axis_verify_decode_signature()) equals that of one excused
 * track decoded alone as the full decode decodes it, which ended the same
 * way, so that nothing the full decode said is left unexplained.  Anything
 * else fails, with the sentence axis_verify_judge_whole() says and why the
 * second look does not excuse it.  @plan (the conversion's) names the
 * tracks.  On a pass by the second look, *@damaged (nullable) is the note
 * of the tracks for the conversion's page ("Sound track 2 (E-AC-3) has the
 * same decode errors in the original; it was copied unchanged."); otherwise
 * it is %NULL.
 */
gboolean
axis_verify_judge_whole_copied(
	const AxisVerifyEvidence  *evidence,
	const AxisVerifyPlan      *checks,
	const AxisConvertPlan     *plan,
	gchar                    **detail,
	gchar                    **damaged
);

/* Check 6's packets: both counted, equal and not none.  On success
 * *@packets is the count; on failure *@detail is the check's sentence. */
gboolean
axis_verify_judge_packets(
	const AxisVerifyEvidence  *evidence,
	guint64                   *packets,
	gchar                    **detail
);

/*
 * Check 6's tracks, from @evidence's spans (@spanned; the caller judges
 * check 6 as before without them): every stream the conversion keeps, copied
 * or made anew (@plan's: pictures, sound, copied subtitles; not a subtitle
 * made anew, an attachment, an attached picture or data), starts against the
 * picture where its source starts against the original's picture, and lasts
 * as long, by its own packets:
 *
 *  - its start, from the picture's (@checks' picture in each file), within
 *    two ticks of the coarsest of the four clocks (the stream's and the
 *    picture's, in both files), plus a frame of the original's picture when
 *    the picture is made anew (the encoder puts its first frame on its own
 *    grid, up to half a frame from where it was: a whole frame leaves as
 *    much room again), plus the largest packet of the converted track when
 *    the track is made anew (the encoders' priming differs), at most
 *    AXIS_VERIFY_SPAN_MAX_NS; the picture's own start is the reference;
 *  - its length, from its first packet's time to its last one's end (a
 *    subtitle's, to its last one's time: a subtitle's duration may be the
 *    container's), within two ticks, plus, for a track made anew, two of its
 *    largest packets, at most AXIS_VERIFY_SPAN_MAX_NS; for the picture, two
 *    ticks plus a frame of the original's picture when it is made anew; a
 *    copied track whose last packet lasts in the converted file the duration
 *    most of its packets have there, and less in the original (a muxer that
 *    keeps a short last packet's duration, copied by one that writes the
 *    frame's), is measured with the original's last duration.
 *
 * A frame of the original's picture is the duration most of its packets
 * have, or, where they carry none, the mean step between its first and its
 * latest start: never the converted file's, which cannot widen its own
 * tolerance so.  The file's own start (where its first picture packet is)
 * is not compared: an honest conversion moves every track by the original's
 * start (an MPEG-TS clock at 1.48 s or 101.4 s starts at 0 in Matroska), and
 * the starts against the picture show that every track moved alike.
 *
 * A stream with no timed packet in either file is not measured; one with
 * timed packets in one file only fails, and so does the picture or a stream
 * measured whose figures do not lie as a listing gives them (within a tick of
 * its clock: each figure is rounded to the nanosecond on its own).  @plan is
 * the conversion's, for the kinds and how each stream is made.  On success
 * *@detail is the clause the check's sentence adds (the largest
 * differences); on failure the check's sentence.
 */
gboolean
axis_verify_judge_spans(
	const AxisVerifyEvidence  *evidence,
	const AxisVerifyPlan      *checks,
	const AxisConvertPlan     *plan,
	gchar                    **detail
);

/* Check 7's tracks: every copied track's hash in the converted file equal
 * to the original's.  @plan is the conversion's, for the sentence (which
 * track, of which kind).  On failure *@detail is the check's sentence. */
gboolean
axis_verify_judge_tracks(
	const AxisVerifyEvidence  *evidence,
	const AxisConvertPlan     *plan,
	gchar                    **detail
);

/* Check 8: every point measured, its lowest similarity at least @floor_value.
 * *@detail is the check's sentence (with every point's figure). */
gboolean
axis_verify_judge_picture(
	const AxisVerifyEvidence  *evidence,
	guint                      n_points,
	gdouble                    floor_value,
	gchar                    **detail
);

/* Whether point @k's figures fail check 8: the daemon, measuring itself,
 * measures no further point after one that does. */
gboolean
axis_verify_point_fails(
	const AxisVerifyEvidence *evidence,
	guint                     k,
	gdouble                   floor_value
);

/* "ok", "exited", "signalled", "timeout", "too-much", "cancelled",
 * "spawn-failed", "unkillable", and back. */
const gchar *
axis_verify_status_to_string(AxisProbeRunStatus status);

gboolean
axis_verify_status_from_string(
	const gchar        *text,
	AxisProbeRunStatus *status
);

G_END_DECLS

#endif /* AXIS_VERIFY_H */
