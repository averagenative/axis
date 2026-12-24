/*
 * axis-disc.h - disc folders and disc images in a download or a library
 * folder: what they are, and a DVD's titles
 * SPDX-License-Identifier: AGPL-3.0-or-later
 *
 * A download that is a DVD disc folder (VIDEO_TS) holds one film or a few
 * episodes as titles spread over a title set's VOB files, which are not
 * films each: a VOB's own timestamps do not start at zero, and a title's
 * part is a gigabyte of it.  This reads such a folder as one thing: its
 * titles, each with its real playing time (from the information files, not
 * from the VOBs), the sectors it plays, its chapters, and its audio and
 * subtitle streams with their languages.  It also tells a Blu-ray folder
 * (BDMV/index.bdmv) and a disc image (.iso, .img) by their names, which
 * Axis cannot assemble.
 *
 * Whether a title can be assembled into one file without the disc's
 * navigation is said here (AxisDiscTitle.refusal): not one with several
 * angles, one that is several program chains, or one whose cells are
 * interleaved with another's (seamless branching).  A disc whose VOBs are
 * scrambled (CSS) is said to be so: Axis does not decrypt.
 *
 * In libaxis-core.a (axisd and axis-worker): GLib and descriptors only.
 * axis_disc_read() blocks on the filesystem; the rest is pure.
 */

#ifndef AXIS_DISC_H
#define AXIS_DISC_H

#include <glib.h>

#include "disc/axis-disc-ifo.h"

G_BEGIN_DECLS

/* How many title VOB parts a title set may have (VTS_nn_1 to _9), and the
 * size above which a part is not a DVD's (1 GiB and a little). */
#define AXIS_DISC_MAX_PARTS            9
#define AXIS_DISC_MAX_PART_BYTES       (G_GUINT64_CONSTANT(1) << 31)
/* The most entries of one disc folder looked at. */
#define AXIS_DISC_MAX_ENTRIES          512

typedef enum
{
	AXIS_DISC_KIND_NONE,
	AXIS_DISC_KIND_DVD,	/* a DVD-Video folder: VIDEO_TS.IFO and title sets */
	AXIS_DISC_KIND_BLURAY,	/* a Blu-ray folder: BDMV/index.bdmv */
	AXIS_DISC_KIND_IMAGE	/* a disc image file: .iso or .img */
} AxisDiscKind;

/* "DVD disc folder", "Blu-ray disc folder", "disc image". */
const gchar *
axis_disc_kind_label(AxisDiscKind kind);

/* The honest sentence for a disc Axis cannot assemble (a Blu-ray folder or
 * an image), %NULL for a DVD. */
const gchar *
axis_disc_kind_refusal(AxisDiscKind kind);

/* ── Names ──────────────────────────────────────────────────────── */

/**
 * AxisDiscFileName:
 * @AXIS_DISC_FILE_NONE: not a file of a DVD's folder
 * @AXIS_DISC_FILE_VMG_IFO, _VMG_BUP, _VMG_VOB: VIDEO_TS.IFO, .BUP, .VOB
 * @AXIS_DISC_FILE_VTS_IFO, _VTS_BUP: VTS_nn_0.IFO, .BUP
 * @AXIS_DISC_FILE_VTS_MENU: VTS_nn_0.VOB, the set's menus
 * @AXIS_DISC_FILE_VTS_PART: VTS_nn_m.VOB, m from 1 to 9: the set's titles
 */
typedef enum
{
	AXIS_DISC_FILE_NONE,
	AXIS_DISC_FILE_VMG_IFO,
	AXIS_DISC_FILE_VMG_BUP,
	AXIS_DISC_FILE_VMG_VOB,
	AXIS_DISC_FILE_VTS_IFO,
	AXIS_DISC_FILE_VTS_BUP,
	AXIS_DISC_FILE_VTS_MENU,
	AXIS_DISC_FILE_VTS_PART
} AxisDiscFileName;

/* What @name (bytes, any case) is in a DVD's folder; @set and @part are the
 * title set (1 to 99) and the part (0 to 9) where the name has them. */
AxisDiscFileName
axis_disc_file_name(
	const gchar *name,
	guint       *set,
	guint       *part
);

/* Whether @name is "VIDEO_TS" (any case). */
gboolean
axis_disc_dvd_folder_name(const gchar *name);

/* Whether @name is a disc image by its extension (.iso, .img). */
gboolean
axis_disc_image_name(const gchar *name);

/* Whether @name in the folder @dir (its last component) is a Blu-ray
 * folder's index: index.bdmv in a folder named BDMV (any case). */
gboolean
axis_disc_bluray_index(
	const gchar *dir,
	const gchar *name
);

/* ── Languages ──────────────────────────────────────────────────── */

/* The ISO 639-2 (bibliographic) code of a two-letter ISO 639-1 code a disc
 * gives ("en" to "eng"; the old "iw", "ji" and "in" too), %NULL for one that
 * is not a language. */
const gchar *
axis_disc_language_code(const gchar *two);

/* The language's English name ("English"), from a two- or three-letter
 * code; %NULL when not known. */
const gchar *
axis_disc_language_name(const gchar *code);

/* The two-letter ISO 639-1 code (static) of a two- or three-letter code,
 * either form of ISO 639-2 ("ger" and "deu" are "de"); %NULL for a code
 * that is not a language of the table ("und", "qaa"). */
const gchar *
axis_disc_language_two(const gchar *code);

/* The ISO 639-2 terminological code of a two-letter code ("de" to "deu",
 * "en" to "eng"), %NULL for one that is not a language. */
const gchar *
axis_disc_language_terminological(const gchar *two);

/* The ISO 639-1 codes of the languages Axis names, without the three that
 * the standard withdrew, in the table's order, ended by %NULL (static). */
const gchar *const *
axis_disc_language_codes(void);

/* Whether two three-letter codes name the same language (a bibliographic
 * and a terminological code are the same: "ger" and "deu"); an empty or
 * "und" code is the same only as another of those. */
gboolean
axis_disc_language_same(
	const gchar *a,
	const gchar *b
);

/* ── A DVD's titles ─────────────────────────────────────────────── */

/**
 * AxisDiscStream:
 * @ps_id: its stream id in the VOBs as ffmpeg's MPEG-PS reader numbers them
 *   (AC-3 0x80 + n, DTS 0x88 + n, LPCM 0xA0 + n, MPEG audio 0x1C0 + n,
 *   subpictures 0x20 + n)
 * @coding: an audio stream's AxisDiscAudioCoding (0 for a subtitle)
 * @channels: an audio stream's channels
 * @language: its ISO 639-2 code ("eng"), "" when the disc gives none
 * @purpose: the disc's code extension (see axis-disc-ifo.h)
 */
typedef struct
{
	guint  ps_id;
	guint  coding;
	guint  channels;
	gchar  language[4];
	guint  purpose;
} AxisDiscStream;

/* A run of sectors of a title set's VOB parts, both ends included. */
typedef struct
{
	guint32 first;
	guint32 last;
} AxisDiscRange;

/**
 * AxisDiscPart:
 * One title VOB of a set, as the folder had it.
 * @number: 1 to 9 (VTS_nn_<number>.VOB)
 * @name: its name in the folder, as it is (bytes)
 * @first_sector: where it starts in the set's run of sectors
 */
typedef struct
{
	guint    number;
	gchar   *name;
	guint64  size;
	guint64  inode;
	gint64   mtime_sec;
	gint     mtime_nsec;
	guint64  first_sector;
} AxisDiscPart;

/**
 * AxisDiscIfo:
 * An information file as Axis read it: the name it has in the folder (bytes;
 * the .BUP when that is what could be read), the bytes read, and their
 * SHA-256 (hexadecimal).  ffmpeg's DVD reader is given exactly these bytes.
 */
typedef struct
{
	gchar   *name;
	guint64  size;
	gchar    digest[65];
} AxisDiscIfo;

AxisDiscIfo *
axis_disc_ifo_copy(const AxisDiscIfo *ifo);

void
axis_disc_ifo_free(AxisDiscIfo *ifo);

/**
 * AxisDiscTitle:
 * @number: the disc's title number (1 to 99)
 * @title_set, @vts_title: where it is
 * @duration_ms: its playing time by the information files
 * @angles: how many angles
 * @chapters: (element-type gint64): where each chapter starts, from 0
 * @ranges: (element-type AxisDiscRange): its cells' sectors, in the order
 *   they play
 * @audio, @subtitles: (element-type AxisDiscStream): the streams the title
 *   plays, in the disc's order (its logical stream numbers)
 * @bytes: what its cells take of the VOBs
 * @first_part, @last_part: the VOB parts its sectors are in; 0 when the
 *   folder's parts do not hold them all
 * @mpeg, @pal, @wide, @width, @height: the picture, by the attributes
 * @palette: the subpictures' colours (0, Y, Cr, Cb each)
 * @stc_breaks: cells after the first whose clock starts again
 * @dvd_subtitles: (element-type AxisDiscStream): the subtitle streams
 *   ffmpeg's DVD reader makes of the title (libavformat/dvdvideodec.c 7.1):
 *   for a 16:9 picture each stream's wide-screen presentation and, as the
 *   display formats permit, its letterbox and pan-and-scan ones, each id
 *   once; for 4:3 the one presentation
 * @dvd_chapters: the chapters ffmpeg's DVD reader gives the title: one for
 *   each part of title whose cells add playing time, counted as libdvdnav's
 *   dvdnav_describe_title_chapters() counts them (the last program only by
 *   its first cell), none when there is only one part
 * @refusal: (nullable): why it is not assembled, a fixed sentence
 */
typedef struct
{
	guint    number;
	guint    title_set;
	guint    vts_title;
	gint64   duration_ms;
	guint    angles;
	GArray  *chapters;
	GArray  *ranges;
	GArray  *audio;
	GArray  *subtitles;
	guint64  bytes;
	guint    first_part;
	guint    last_part;
	guint    mpeg;
	gboolean pal;
	gboolean wide;
	guint    width;
	guint    height;
	guint32  palette[16];
	guint    stc_breaks;
	GArray  *dvd_subtitles;
	guint    dvd_chapters;
	const gchar *refusal;
} AxisDiscTitle;

void
axis_disc_title_free(AxisDiscTitle *title);

/**
 * AxisDiscSet:
 * @number: 1 to 99
 * @parts: (element-type AxisDiscPart): its title VOBs in order, as long as
 *   they follow each other from 1 (a gap ends the list)
 * @problem: (nullable): why its information file could not be read
 * @ifo: (nullable): its information file as it was read
 */
typedef struct
{
	guint        number;
	GPtrArray   *parts;
	gchar       *problem;
	AxisDiscIfo *ifo;
} AxisDiscSet;

/**
 * AxisDisc:
 * One disc folder (or image).
 * @kind: what it is
 * @titles: (element-type AxisDiscTitle): a DVD's titles, by number; those
 *   that could not be read are left out
 * @sets: (element-type AxisDiscSet): its title sets, by number
 * @scrambled: packs of its title VOBs are marked scrambled (CSS)
 * @problem: (nullable): why it could not be read as a DVD at all
 * @vmg: (nullable): its video manager (VIDEO_TS.IFO) as it was read
 */
typedef struct
{
	AxisDiscKind  kind;
	GPtrArray    *titles;
	GPtrArray    *sets;
	gboolean      scrambled;
	gchar        *problem;
	AxisDiscIfo  *vmg;
} AxisDisc;

AxisDisc *
axis_disc_new(AxisDiscKind kind);

void
axis_disc_free(AxisDisc *disc);

G_DEFINE_AUTOPTR_CLEANUP_FUNC(AxisDisc, axis_disc_free)

/**
 * axis_disc_build:
 * @vmg: the video manager
 * @vts: (array length=n_vts): each title set's information, by number
 *   (@vts[0] is VTS_01), %NULL where it could not be read
 * @sets: (element-type AxisDiscSet) (nullable): the folder's title sets
 *   with their parts, for where each title's sectors are
 *
 * The disc's titles from what its files say.  Pure.  A title whose set is
 * missing or whose chain cannot be read is left out.
 */
AxisDisc *
axis_disc_build(
	const AxisDiscVmg   *vmg,
	AxisDiscVts *const  *vts,
	guint                n_vts,
	GPtrArray           *sets
);

/**
 * axis_disc_read:
 * @dir: the folder that holds VIDEO_TS.IFO, open (not consumed)
 *
 * Reads a DVD's folder through @dir: its entries (at most
 * AXIS_DISC_MAX_ENTRIES; a link or anything but a regular file is not
 * used), its information files (each at most AXIS_DISC_IFO_MAX_BYTES, the
 * backup when the file cannot be read), its title VOBs' sizes, and samples
 * of their packs for scrambling.  Never fails: what could not be read is in
 * the result's @problem, a set's @problem or the titles left out.
 */
AxisDisc *
axis_disc_read(gint dir);

/**
 * axis_disc_packs_scrambled:
 * @data, @length: whole 2048-byte packs of a VOB
 * @scrambled, @packets: (inout): counts of the video and audio packets seen,
 *   and of those whose PES scrambling bits are set
 *
 * Counts what @data holds (packs that are not MPEG-2 program stream packs
 * are passed over).  Pure.
 */
void
axis_disc_packs_scrambled(
	const guint8 *data,
	gsize         length,
	guint        *scrambled,
	guint        *packets
);

/* The title's streams in words: "English AC-3 5.1, French AC-3 2.0; subtitles
 * English, French". */
gchar *
axis_disc_title_streams_text(const AxisDiscTitle *title);

/* One line for a title: "Title 2: 1 h 5 min in 4 parts, 12 chapters,
 * English AC-3 5.1; subtitles English". */
gchar *
axis_disc_title_text(const AxisDiscTitle *title);

/* A duration as pages show it ("1 h 05 min", "4 min", "12 seconds"). */
gchar *
axis_disc_duration_text(gint64 ms);

G_END_DECLS

#endif /* AXIS_DISC_H */
