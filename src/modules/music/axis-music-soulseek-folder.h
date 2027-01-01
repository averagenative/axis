/*
 * axis-music-soulseek-folder.h - what the people on Soulseek offer, read as
 * releases of one album: their files grouped into folders, what a folder is
 * refused for, its format by the size of its files, how well it fits the album,
 * which of two comes first, and how it is stored and asked for
 * SPDX-License-Identifier: AGPL-3.0-or-later
 *
 * (add-music-module, stage 8; design.md section 15, "From answers to
 * releases".)  Every name, size and claim here is a stranger's.  So:
 *
 *  - The files of one person are grouped by their folder.  Folders that differ
 *    only in a last name that reads as a disc ("CD1") are one release.  Only
 *    audio files count, by the import's own list of extensions.
 *  - A folder is taken whole or not at all.  One with a file whose name fails
 *    the rules, a locked, empty or far too large one, two that would land on
 *    one name, two formats, or more songs than any release of the album has, is
 *    refused.
 *  - Its songs are fitted to the album's releases by the import's own
 *    assignment (axis-music-assign.h), on their names, the lengths their peer
 *    states and their disc's folder: there are no tags to read.
 *  - Its format is what its sizes give.  A stated bitrate may lower the class of
 *    an MP3 folder by what tags and covers add to a file, and never raises it.
 *
 * A folder whose answer lists fewer songs than the album lacks is kept as not
 * whole: the peer's own listing of it is read before it is asked for.
 *
 * Pure: no I/O and no clock but what it is given; read by
 * tests/fuzz/fuzz-music-soulseek.c.
 */

#ifndef AXIS_MUSIC_SOULSEEK_FOLDER_H
#define AXIS_MUSIC_SOULSEEK_FOLDER_H

#include <glib.h>

#include "download/axis-download-slskd-parse.h"
#include "modules/music/axis-music-assign.h"
#include "modules/music/axis-music-format.h"

G_BEGIN_DECLS

/* A peer with a queue this long or longer is asked for nothing. */
#define AXIS_MUSIC_SOULSEEK_QUEUE_MOST    50

/* What the tags and a cover may add to an MP3 file's rate, in kbit/s. */
#define AXIS_MUSIC_SOULSEEK_TAGS_KBPS     40

/* CD audio before compression, in kbit/s: a FLAC above it is no 16-bit one. */
#define AXIS_MUSIC_SOULSEEK_CD_KBPS       1411

/* What is kept of one search. */
#define AXIS_MUSIC_SOULSEEK_MAX_FOLDERS   10
#define AXIS_MUSIC_SOULSEEK_MAX_TEXT      (128 * 1024)	/* bytes, of all of them */

/* A release's name as it is shown, in characters. */
#define AXIS_MUSIC_SOULSEEK_NAME_CHARS    300

/**
 * AxisMusicSoulseekRelease:
 * @facts: one of the album's releases, as the import reads it
 * @had: (nullable) (array length=facts.n_tracks): the songs the album has
 */
typedef struct
{
	AxisMusicReleaseFacts  facts;
	const gboolean        *had;
} AxisMusicSoulseekRelease;

/* The @format that a folder's files were, and the rate of lossy ones in kbit/s,
 * 0 when it is not known. */
typedef struct
{
	AxisMusicFormat format;
	gint            kbps;
} AxisMusicSoulseekFound;

/**
 * AxisMusicSoulseekWanted:
 * @releases: (array length=n_releases): the releases a download of the album
 *   is matched to at its import
 * @artist: (nullable): the album's artist, left out of a file's name
 * @found: (nullable) (element-type utf8 AxisMusicSoulseekFound): by a folder's
 *   key, what its files were when it was fetched before, and were less than it
 *   was offered as
 */
typedef struct
{
	const AxisMusicSoulseekRelease *releases;
	guint                           n_releases;
	const gchar                    *artist;
	GHashTable                     *found;
} AxisMusicSoulseekWanted;

/**
 * AxisMusicSoulseekFile:
 * @name: the file's own name, the last of the peer's full name of it
 * @part: the folder it is in, an index of the folder's @parts
 * @track: the track of the release that it was fitted to, counted from 1; 0
 *   before the fit
 *
 * The rest as the peer claims it (AxisSlskdFile).
 */
typedef struct
{
	gchar  *name;
	guint   part;
	gint64  size;
	gint    bit_rate;
	gint    bit_depth;
	gint    sample_rate;
	gint    length_s;
	gint    variable;
	gint    track;
} AxisMusicSoulseekFile;

/* One folder of the peer's: a disc's (@disc, from 1), or the only one (0). */
typedef struct
{
	gint   disc;
	gchar *folder;
	gchar  separator;	/* between it and a file's own name */
} AxisMusicSoulseekPart;

/**
 * AxisMusicSoulseekFolder:
 * @id: its row, 0 for none
 * @folder: the peer's name of it, that of the discs' parent folder
 * @key: "soulseek:" and the SHA-256 of the user name, a NUL and the folder
 * @parts: (element-type AxisMusicSoulseekPart)
 * @files: (element-type AxisMusicSoulseekFile): its audio files
 * @free_slot, @queue_length, @speed: the peer's claims of itself
 * @code: (nullable): why it is no release of the album (a static word), and
 *   @refused the same in words, a clause; %NULL for one that is
 * @format: what its sizes give, and @depth 24 when that is a 24-bit one
 * @rate_size: 8 times its size over the length of its songs, in kbit/s, 0 when
 *   a song has no length; @rate_stated the mean its peer states, 0 when it does
 *   not for every file; @rate the one that holds
 * @found: @format and the rates are what its files were when it was fetched
 *   before, and not what its sizes give
 * @claims: every file states its length, and what is stated agrees with the size
 * @fit: the album's distance (axis_music_assign())
 * @whole: no song that the album lacks is missing from it
 * @size: of its files, in bytes
 */
typedef struct
{
	gint64           id;
	gchar           *user;
	gchar           *folder;
	gchar           *key;
	GPtrArray       *parts;
	GPtrArray       *files;
	gboolean         free_slot;
	gint64           queue_length;
	gint64           speed;
	const gchar     *code;
	gchar           *refused;
	AxisMusicFormat  format;
	gint             depth;
	gdouble          rate_size;
	gdouble          rate_stated;
	gdouble          rate;
	gboolean         found;
	gboolean         claims;
	gdouble          fit;
	gboolean         whole;
	gint64           size;
} AxisMusicSoulseekFolder;

void
axis_music_soulseek_folder_free(AxisMusicSoulseekFolder *folder);

G_DEFINE_AUTOPTR_CLEANUP_FUNC(AxisMusicSoulseekFolder, axis_music_soulseek_folder_free)

/* The key of @user's @folder. */
gchar *
axis_music_soulseek_folder_key(
	const gchar *user,
	const gchar *folder
);

/* "<user>:<folder>", cut at its front to %AXIS_MUSIC_SOULSEEK_NAME_CHARS
 * characters: how the release is called. */
gchar *
axis_music_soulseek_folder_name(const AxisMusicSoulseekFolder *folder);

/* The last name of @folder (or of a release's name): the release's own, without
 * the folders above it and without the user's.  Within @folder. */
const gchar *
axis_music_soulseek_own_name(const gchar *folder);

/* The folders of @peer that hold audio (element-type AxisMusicSoulseekFolder),
 * each with its @code when its files alone refuse it. */
GPtrArray *
axis_music_soulseek_folders(const AxisSlskdPeer *peer);

/* Fits @folder, which has no @code, to the album: its tracks, @fit, @whole, the
 * rates and the format; or its @code when it fits none. */
void
axis_music_soulseek_folder_fit(
	AxisMusicSoulseekFolder       *folder,
	const AxisMusicSoulseekWanted *wanted
);

/* @folder is what @found says, when that is less than its sizes give: never
 * more. */
void
axis_music_soulseek_folder_found(
	AxisMusicSoulseekFolder      *folder,
	const AxisMusicSoulseekFound *found
);

/**
 * axis_music_soulseek_folder_judge:
 * @judge: the profile's @rules, the album's @length_ms and @discs, and the wait;
 *   the rest is the folder's and is not read
 *
 * The profile's rules for a folder that was fitted (axis_music_judge()): its
 * format, its size for the album's length when it is whole, the refused words
 * in its own name alone, and a lossy one's rate against the least that its
 * import takes.
 */
void
axis_music_soulseek_folder_judge(
	const AxisMusicSoulseekFolder *folder,
	const AxisMusicJudge          *judge,
	AxisQualityVerdict            *verdict,
	AxisMusicJudged               *judged
);

/* What puts one folder before another of its format. */
typedef enum
{
	AXIS_MUSIC_SOULSEEK_BY_NOTHING,
	AXIS_MUSIC_SOULSEEK_BY_WHOLE,
	AXIS_MUSIC_SOULSEEK_BY_FIT,
	AXIS_MUSIC_SOULSEEK_BY_CLAIMS,
	AXIS_MUSIC_SOULSEEK_BY_SLOT,
	AXIS_MUSIC_SOULSEEK_BY_QUEUE,
	AXIS_MUSIC_SOULSEEK_BY_SPEED
} AxisMusicSoulseekBy;

/* Less than 0 when @a comes before @b, both of one format: a whole answer
 * first, then the better fit, claims that agree, a free slot, the shorter
 * queue, the faster peer; then by their keys, so that the order is one. */
gint
axis_music_soulseek_folder_compare(
	const AxisMusicSoulseekFolder *a,
	const AxisMusicSoulseekFolder *b,
	AxisMusicSoulseekBy           *by
);

/**
 * axis_music_soulseek_folders_choose:
 * @judge: as axis_music_soulseek_folder_judge()
 * @counts: (nullable) (element-type utf8 guint): how many folders each code
 *   refused
 *
 * The releases of a search's @answers: every folder read, fitted and judged,
 * the best of each person, and of those the %AXIS_MUSIC_SOULSEEK_MAX_FOLDERS
 * best within %AXIS_MUSIC_SOULSEEK_MAX_TEXT bytes, best first.  One that only
 * the profile refuses is among them, after those it takes.
 *
 * Returns: (transfer full) (element-type AxisMusicSoulseekFolder)
 */
GPtrArray *
axis_music_soulseek_folders_choose(
	const AxisSlskdAnswers        *answers,
	const AxisMusicSoulseekWanted *wanted,
	const AxisMusicJudge          *judge,
	GHashTable                    *counts
);

/**
 * axis_music_soulseek_folder_listed:
 * @listings: (element-type AxisSlskdListing): of each of @folder's parts in
 *   turn, what its peer lists
 *
 * @folder again, with the files of the peer's own listings in place of the
 * answer's, every rule gone through and fitted again.  It has a @code when it
 * is refused, as one is that still lacks songs, or that lists another folder
 * than was asked for.
 */
AxisMusicSoulseekFolder *
axis_music_soulseek_folder_listed(
	const AxisMusicSoulseekFolder *folder,
	const GPtrArray               *listings,
	const AxisMusicSoulseekWanted *wanted
);

/* ── Stored and sent ────────────────────────────────────────────── */

/* The parts and the files as they are stored. */
gchar *
axis_music_soulseek_parts_json(const AxisMusicSoulseekFolder *folder);

gchar *
axis_music_soulseek_files_json(const AxisMusicSoulseekFolder *folder);

/* A stored folder's parts and files, every rule of a name gone through again;
 * %NULL when they do not hold to them. */
AxisMusicSoulseekFolder *
axis_music_soulseek_folder_read(
	const gchar *user,
	const gchar *folder,
	const gchar *parts,
	const gchar *files
);

/* What @folder's peer claims, read again from its files for one that was stored:
 * @rate_stated, weighted by the lengths that the peer states, and @claims.  Its
 * @format and @rate_size are set before. */
void
axis_music_soulseek_folder_claims(AxisMusicSoulseekFolder *folder);

/* What the slskd kind is given (AxisSlskdDescription): the folder's files, in a
 * batch for each part with an id made here. */
GBytes *
axis_music_soulseek_folder_description(
	const AxisMusicSoulseekFolder *folder,
	const gchar                   *search
);

G_END_DECLS

#endif /* AXIS_MUSIC_SOULSEEK_FOLDER_H */
