/*
 * axis-music-names.h - the names Axis gives an album's folder and its
 * files, by the naming choice
 * SPDX-License-Identifier: AGPL-3.0-or-later
 *
 * (add-music-module, stage 1c; design.md section 7, "How each part is
 * written" and "Safe names".)  Pure: no I/O.  Every part comes from
 * MusicBrainz, which anyone may edit, and is untrusted: each is made a safe
 * name for the file systems a library may be on, FAT32 and exFAT among
 * them, before it is joined with "/".  A part can never be "", ".", ".." or
 * hold a "/": a name made here never leaves the folder it is put in.  Where
 * an album goes on disk (an artist's folder that exists, a name that is
 * taken) is the import's, which joins these names under the volume write
 * layer.
 */

#ifndef AXIS_MUSIC_NAMES_H
#define AXIS_MUSIC_NAMES_H

#include <glib.h>

#include "modules/music/axis-music.h"

G_BEGIN_DECLS

/* The longest part of a name, in bytes (a file's with its extension). */
#define AXIS_MUSIC_NAME_PART_BYTES 180

/* The name of a part that is left with nothing. */
#define AXIS_MUSIC_NAME_UNTITLED "Untitled"

/**
 * axis_music_name_safe:
 * @text: (nullable): a part as MusicBrainz writes it
 * @extension: (nullable): a file's extension without its dot, kept whole
 *   and in lower case after the part, or %NULL for a folder's name
 *
 * The part made safe: in Unicode's composed form (NFC); "< > \" / \\ | ? *"
 * and control characters a space, a colon " -"; bidirectional and other
 * format characters removed; runs of spaces one; leading and trailing dots
 * and spaces trimmed (a name that starts with a dot is hidden from media
 * servers and players); %AXIS_MUSIC_NAME_UNTITLED when nothing is left or
 * only dots; a name Windows keeps for a device (CON, PRN, AUX, NUL, COM0 to
 * COM9, LPT0 to LPT9, in any case, before the first dot) with "_" after
 * it, for a library shared over SMB; at most %AXIS_MUSIC_NAME_PART_BYTES with the
 * extension, cut at a character's boundary.  Text that is not valid UTF-8
 * is %AXIS_MUSIC_NAME_UNTITLED.  An extension that is not one to five
 * letters and digits is left out.
 *
 * Returns: (transfer full): the part, never %NULL
 */
gchar *
axis_music_name_safe(
	const gchar *text,
	const gchar *extension
);

/**
 * axis_music_name_artist:
 * @credit: (nullable): the album's credit as MusicBrainz writes it ("Bo
 *   Sample & The Placeholders")
 * @various: the album is a compilation of Various Artists
 *
 * The artist's folder: the credit, or "Various Artists".
 */
gchar *
axis_music_name_artist(
	const gchar *credit,
	gboolean     various
);

/**
 * axis_music_name_album:
 * @artist: (nullable): the album's artist as its folder is named, for the
 *   choice that writes it into the album's folder
 * @year: the year of the album's first release, or 0 when it has no date
 *
 * The album's folder inside its artist's, by @naming: "Copperfen Nights
 * (2019)", "Bo Sample -2019- Copperfen Nights", "2019 - Copperfen Nights"
 * or "Copperfen Nights".  An album with no date drops the year and its
 * marks: "Copperfen Nights", and "Bo Sample - Copperfen Nights" for the
 * second choice.
 */
gchar *
axis_music_name_album(
	AxisMusicNaming  naming,
	const gchar     *artist,
	gint             year,
	const gchar     *album
);

/**
 * axis_music_name_track:
 * @n_media: the release's number of media
 * @medium: the track's medium, from 1
 * @position: its position on the medium, from 1
 * @medium_tracks: the medium's number of tracks
 * @title: (nullable): the track's title as MusicBrainz writes it
 * @extension: (nullable): the file's own extension
 *
 * The file's path inside the album's folder: "03 - Example Light.flac", and
 * on an album of several media "Disc 2/03 - Example Light.flac".  The
 * number is two digits, or three on a medium of 100 tracks or more.
 */
gchar *
axis_music_name_track(
	guint        n_media,
	gint         medium,
	gint         position,
	gint         medium_tracks,
	const gchar *title,
	const gchar *extension
);

/**
 * axis_music_name_read_album:
 * @name: an album's folder's name as a person wrote it, valid UTF-8
 * @artist: (nullable): the name of the folder it is in
 * @year: (out): the year the name gives, or 0
 *
 * The other way (recognition, stage 4): what "Bo Sample -2019- Copperfen
 * Nights", "Copperfen Nights (2019)", "[2019] Copperfen Nights", "2019 -
 * Copperfen Nights" and "Bo Sample - Copperfen Nights" say: the title
 * without the artist and the year.  A part in brackets that tells of the
 * files or the kind of release alone is left out first, wherever it is
 * ("(320kbps)", "[FLAC]", "[16-44]", "[Split]", "[Compilation Album]"; not
 * "[EP]", which MusicBrainz's titles may have), and the artist's name before the title also when a year or such
 * a part was before it: "(1986)(320kbps) Bo Sample - Copperfen Nights".
 *
 * Returns: (transfer full): the title, "" when nothing is left
 */
gchar *
axis_music_name_read_album(
	const gchar *name,
	const gchar *artist,
	gint        *year
);

G_END_DECLS

#endif /* AXIS_MUSIC_NAMES_H */
