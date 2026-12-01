/*
 * axis-test-dvd.h - test support: tiny, made-up DVD disc folders
 * SPDX-License-Identifier: AGPL-3.0-or-later
 *
 * Writes a VIDEO_TS folder that a DVD player's software would take: the
 * video manager (VIDEO_TS.IFO, .BUP and a one-pack .VOB), one title set
 * (VTS_01_0.IFO, .BUP, a one-pack menu VOB) and its title VOBs (VTS_01_1.VOB
 * onwards).  The title VOBs are a few seconds of MPEG-2 video at 720x576 and
 * 25 frames a second, a group of pictures every 12 frames (so a VOBU every
 * 0.48 seconds), with one or two AC-3 streams, made by ffmpeg's DVD muxer at
 * test time and split at sector boundaries.  The information files are
 * written here, from the spec: titles of cells that are runs of whole VOBUs,
 * one chapter per cell, the streams' languages.  Variants: several angles,
 * a title of several program chains, interleaved cells, scrambling bits set
 * on every video and audio pack (as an encrypted disc has them), a time the
 * information file claims that the VOBs do not have.
 *
 * Nothing in it comes from a real disc.  Without ffmpeg (or without its
 * MPEG-2, AC-3 or DVD muxer) axis_test_dvd_available() says no and a test
 * skips; the information files alone need no ffmpeg.
 */

#ifndef AXIS_TEST_DVD_H
#define AXIS_TEST_DVD_H

#include <glib.h>

G_BEGIN_DECLS

#define AXIS_TEST_DVD_GOP_FRAMES  12
#define AXIS_TEST_DVD_FPS         25

typedef struct
{
	guint first_vobu;
	guint last_vobu;
} AxisTestDvdCell;

/**
 * AxisTestDvdTitle:
 * @cells: the title's cells, each a run of VOBUs, in the order they play
 * @claimed_ms: the time the information file gives the title; 0: the time
 *   its cells really take
 * @angles: 0 or 1 for one angle
 * @several_pgcs: its second chapter is in another program chain
 * @interleaved: its cells are marked interleaved
 */
typedef struct
{
	guint            n_cells;
	AxisTestDvdCell  cells[4];
	gint64           claimed_ms;
	guint            angles;
	gboolean         several_pgcs;
	gboolean         interleaved;
} AxisTestDvdTitle;

/**
 * AxisTestDvdSpec:
 * @titles: the disc's titles, all in title set 1
 * @n_audio: AC-3 streams (1 or 2), with @languages ("en", "fr"; %NULL for
 *   none)
 * @n_subp_declared: subpicture streams the title set lists (none plays)
 * @seconds: the content's length
 * @parts: how many title VOBs it is split into (1 to 3)
 * @scrambled: every video and audio pack of the title VOBs is marked
 *   scrambled
 */
typedef struct
{
	guint             n_titles;
	AxisTestDvdTitle  titles[6];
	guint             n_audio;
	const gchar      *languages[2];
	guint             n_subp_declared;
	guint             seconds;
	guint             parts;
	gboolean          scrambled;
} AxisTestDvdSpec;

/* One title over the whole content, two cells (chapters), two parts, English
 * and French AC-3, six seconds. */
void
axis_test_dvd_spec_one(AxisTestDvdSpec *spec);

/* Whether ffmpeg can make the VOBs (it is tried once per program). */
gboolean
axis_test_dvd_available(void);

/* How many VOBUs the content of @seconds has. */
guint
axis_test_dvd_vobus(guint seconds);

/* The playing time of VOBUs @first to @last of content of @seconds. */
gint64
axis_test_dvd_vobus_ms(
	guint seconds,
	guint first,
	guint last
);

/**
 * axis_test_dvd_write:
 * @dir: an existing folder
 *
 * Writes @dir/VIDEO_TS from @spec (ffmpeg must be available).
 *
 * Returns: (transfer full): the VIDEO_TS folder's path
 */
gchar *
axis_test_dvd_write(
	const gchar           *dir,
	const AxisTestDvdSpec *spec
);

/* The video manager's bytes for @spec (no ffmpeg needed). */
GBytes *
axis_test_dvd_vmg_bytes(const AxisTestDvdSpec *spec);

/* The title set's bytes for @spec, its VOBUs starting at @vobus (in the
 * title VOBs' run of sectors), the title VOBs @title_sectors long. */
GBytes *
axis_test_dvd_vts_bytes(
	const AxisTestDvdSpec *spec,
	const guint32         *vobus,
	guint                  n_vobus,
	guint32                title_sectors
);

G_END_DECLS

#endif /* AXIS_TEST_DVD_H */
