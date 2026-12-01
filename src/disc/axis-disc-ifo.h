/*
 * axis-disc-ifo.h - the information files of a DVD-Video disc folder,
 * read strictly from bytes
 * SPDX-License-Identifier: AGPL-3.0-or-later
 *
 * A DVD disc folder (VIDEO_TS) comes with a download, from anyone: its
 * information files are outside input.  VIDEO_TS.IFO (the video manager)
 * lists the disc's titles and the title set each lives in; VTS_nn_0.IFO (a
 * video title set) holds that set's audio and subpicture streams and its
 * program chains, which give each title's playing time, its cells (the
 * sectors of the title set's VOB files it plays, in order) and its chapters.
 * The layout is the one libdvdread reads (ifo_types.h); the offsets are
 * named below.
 *
 * Nothing here trusts a length or a pointer of the file: every table is
 * looked for inside the bytes given, every count is bounded by the room its
 * entries take there and by the limits below, and a value that does not fit
 * makes the part it belongs to unreadable (a title, a program chain), never
 * a read outside the buffer.  Pure: GLib only, no I/O.
 * tests/fuzz/fuzz-disc-ifo.c reads arbitrary bytes through every function.
 */

#ifndef AXIS_DISC_IFO_H
#define AXIS_DISC_IFO_H

#include <glib.h>

G_BEGIN_DECLS

/* A DVD sector, the unit of every address in the files. */
#define AXIS_DISC_SECTOR               2048

/* The largest information file read; a larger one is not a DVD's. */
#define AXIS_DISC_IFO_MAX_BYTES        (8 * 1024 * 1024)

/* What the format allows, and what is read at most. */
#define AXIS_DISC_MAX_TITLES           99
#define AXIS_DISC_MAX_TITLE_SETS       99
#define AXIS_DISC_MAX_PGCS             999
#define AXIS_DISC_MAX_CELLS            255
#define AXIS_DISC_MAX_PROGRAMS         255
#define AXIS_DISC_MAX_CHAPTERS         999
#define AXIS_DISC_MAX_AUDIO            8
#define AXIS_DISC_MAX_SUBPICTURES      32

/* A cell's flags (its playback information's first byte). */
#define AXIS_DISC_CELL_BLOCK_MODE      0xC0	/* first, inside or last of a block */
#define AXIS_DISC_CELL_ANGLE_BLOCK     0x10	/* block type 1: an angle block */
#define AXIS_DISC_CELL_BLOCK_TYPE      0x30
#define AXIS_DISC_CELL_SEAMLESS        0x08
#define AXIS_DISC_CELL_INTERLEAVED     0x04
#define AXIS_DISC_CELL_STC_BREAK       0x02
#define AXIS_DISC_CELL_SEAMLESS_ANGLE  0x01

/* An audio stream's coding (the attributes' top three bits). */
typedef enum
{
	AXIS_DISC_AUDIO_AC3 = 0,
	AXIS_DISC_AUDIO_MPEG1 = 2,
	AXIS_DISC_AUDIO_MPEG2 = 3,
	AXIS_DISC_AUDIO_LPCM = 4,
	AXIS_DISC_AUDIO_DTS = 6
} AxisDiscAudioCoding;

/**
 * AxisDiscVmgTitle:
 * @angles: how many angles it has (1 for most)
 * @chapters: its parts of title
 * @title_set: the title set it is in (VTS_nn)
 * @vts_title: its number within that set
 * @several_pgcs: the manager says it is not one sequential program chain
 *   (several chains, or random or shuffle play)
 */
typedef struct
{
	guint    angles;
	guint    chapters;
	guint    title_set;
	guint    vts_title;
	gboolean several_pgcs;
} AxisDiscVmgTitle;

/**
 * AxisDiscVmg:
 * What VIDEO_TS.IFO says: how many title sets, and the titles in order (the
 * disc's title 1 is @titles[0]).
 */
typedef struct
{
	guint            title_sets;
	guint            n_titles;
	AxisDiscVmgTitle titles[AXIS_DISC_MAX_TITLES];
} AxisDiscVmg;

/* Reads @data (VIDEO_TS.IFO or VIDEO_TS.BUP).  %FALSE with *@problem (a
 * sentence that does not quote the file) when it is not one, or has no
 * title that can be read. */
gboolean
axis_disc_vmg_parse(
	const guint8  *data,
	gsize          length,
	AxisDiscVmg   *vmg,
	gchar        **problem
);

/**
 * AxisDiscAudioAttr:
 * @coding: an #AxisDiscAudioCoding, or another value the format reserves
 * @channels: 1 to 8
 * @language: the ISO 639-1 code the disc gives ("en"), or "" for none
 * @purpose: the code extension (1 normal, 2 for the visually impaired, 3 and
 *   4 director's comments)
 */
typedef struct
{
	guint  coding;
	guint  channels;
	gchar  language[3];
	guint  purpose;
} AxisDiscAudioAttr;

/**
 * AxisDiscSubpAttr:
 * @language: as for audio
 * @purpose: the code extension (1 normal, 2 large, 3 for children, 5 to 7
 *   captions, 9 forced, 13 to 15 director's comments)
 */
typedef struct
{
	gchar  language[3];
	guint  purpose;
} AxisDiscSubpAttr;

/**
 * AxisDiscCell:
 * @flags: AXIS_DISC_CELL_*
 * @duration_ms: its playing time
 * @first_sector, @last_sector: what it plays of the title set's VOB files
 *   (VTS_nn_1.VOB onwards as one run of sectors), both included
 * @vob_id, @cell_id: its place
 */
typedef struct
{
	guint   flags;
	gint64  duration_ms;
	guint32 first_sector;
	guint32 last_sector;
	guint   vob_id;
	guint   cell_id;
} AxisDiscCell;

/**
 * AxisDiscPgc:
 * One program chain of a title set.
 * @title: the title (within the set) its category names, 0 for none
 * @entry: it is the entry chain of that title
 * @duration_ms: its playing time, -1 when the file's is not a valid time
 * @cells: (element-type AxisDiscCell)
 * @programs: (element-type guint8): each program's entry cell, 1-based
 * @audio_control: per logical audio stream: bit 15 "present", bits 8 to 10
 *   the stream's number in the VOBs
 * @subp_control: per logical subpicture stream: bit 31 "present", then the
 *   stream's number for 4:3, for wide screen, letterbox and pan-scan
 * @palette: the subpictures' 16 colours (0, Y, Cr, Cb)
 */
typedef struct
{
	guint    title;
	gboolean entry;
	gint64   duration_ms;
	GArray  *cells;
	GArray  *programs;
	guint16  audio_control[AXIS_DISC_MAX_AUDIO];
	guint32  subp_control[AXIS_DISC_MAX_SUBPICTURES];
	guint32  palette[16];
} AxisDiscPgc;

/**
 * AxisDiscPtt:
 * A part of title (a chapter): the program @program of the chain @pgc,
 * both 1-based.
 */
typedef struct
{
	guint pgc;
	guint program;
} AxisDiscPtt;

/**
 * AxisDiscVts:
 * What VTS_nn_0.IFO says.
 * @mpeg: 1 or 2
 * @pal: 625 lines (else 525)
 * @wide: 16:9 (else 4:3)
 * @aspect: the display aspect ratio as written (0 4:3, 3 16:9; 1 and 2 are
 *   reserved, and ffmpeg's DVD reader takes anything but 0 for 16:9)
 * @permitted_df: the display formats a 16:9 picture permits (0 pan-and-scan
 *   and letterbox, 1 pan-and-scan, 2 letterbox, 3 neither)
 * @width, @height: the picture's size by the attributes
 * @n_audio, @audio, @n_subp, @subp: the set's streams' attributes
 * @pgcs: (element-type AxisDiscPgc*): the set's program chains, in order (the
 *   chain numbered 1 is @pgcs[0]); a chain that could not be read is %NULL
 * @ptts: (element-type GArray*): for each title of the set, in order, its
 *   parts (an array of AxisDiscPtt)
 * @ptt_open_end: the parts' table gave no end (its last byte 0, as some
 *   releases leave it): it was read to the end of the file, so its last
 *   title's parts are counted by the disc's list of titles
 */
typedef struct
{
	guint             mpeg;
	gboolean          pal;
	gboolean          wide;
	guint             aspect;
	guint             permitted_df;
	guint             width;
	guint             height;
	guint             n_audio;
	AxisDiscAudioAttr audio[AXIS_DISC_MAX_AUDIO];
	guint             n_subp;
	AxisDiscSubpAttr  subp[AXIS_DISC_MAX_SUBPICTURES];
	GPtrArray        *pgcs;
	GPtrArray        *ptts;
	gboolean          ptt_open_end;
} AxisDiscVts;

void
axis_disc_vts_free(AxisDiscVts *vts);

G_DEFINE_AUTOPTR_CLEANUP_FUNC(AxisDiscVts, axis_disc_vts_free)

/* Reads @data (VTS_nn_0.IFO or its .BUP).  %NULL with *@problem when it is
 * not one, or has neither parts of titles nor program chains that can be
 * read. */
AxisDiscVts *
axis_disc_vts_parse(
	const guint8  *data,
	gsize          length,
	gchar        **problem
);

/* A playing time of the files (BCD hours, minutes, seconds, and a frame
 * byte whose top two bits are the rate): milliseconds, or -1 when it is not
 * a valid time. */
gint64
axis_disc_time_ms(const guint8 bytes[4]);

G_END_DECLS

#endif /* AXIS_DISC_IFO_H */
