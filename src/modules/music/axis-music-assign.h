/*
 * axis-music-assign.h - which file of a download is which track of a
 * release, and how far the files are from the release
 * SPDX-License-Identifier: AGPL-3.0-or-later
 *
 * (add-music-module, stage 1c; design.md section 6, "The order of
 * evidence", steps 4 and 5.)  Pure: no I/O.  For one candidate release, a
 * cost for each pair of a file and a track (the track's distance, below),
 * the assignment of least total cost by the Hungarian algorithm (an
 * implementation of Axis's own), then the album's distance.  The weights
 * are Lidarr's, described in its own words, and no code of it is ported:
 *
 *   recording id 10, release id 5, artist 3, album 3, track title 3, each
 *   matched track's distance 2, track length 2, track artist 2, number of
 *   media 1, year 1, track index 1, each file left without a track 0.9,
 *   each track left without a file 0.6.
 *
 * A distance is the weighted penalties over the weights of the evidence
 * there is, from 0 (the same) to 1.  What a file or its folder does not say
 * is no evidence and costs nothing: a file without a recording id is not
 * held to have another; but a track's title is always weighed (a file with
 * no title of its own costs the whole title's penalty).  A track's length
 * costs nothing within the grace and the whole penalty at
 * %AXIS_MUSIC_LENGTH_FULL_MS; the grace is %AXIS_MUSIC_GRACE_MS for a CD, a
 * web source and a source that is not stated, %AXIS_MUSIC_GRACE_LONG_MS for
 * vinyl and the live sources.  (Stage 4.)  A pair whose title and number
 * are the track's is also told whether its length is within
 * %AXIS_MUSIC_GRACE_LONG_MS (AxisMusicPair.length_fits_anchored), which
 * recognition holds a pair to; its distance is the same either way.
 * And a recording id that is not the track's is left out of such a pair's
 * distance when its length is within that grace too, or not known, as if
 * the file had none: the title, the place and the length say it is this
 * track, and an id alone that disagrees is more often a stale tag than
 * another song (AxisMusicPair.recording_differs).  The same id always
 * counts, and another id on any other pair weighs as before.  And a title
 * that is not the track's is taken as the track's
 * (AxisMusicPair.title_fits_anchored) when it is close to it
 * (axis_music_titles_near()) and the number and the length within the plain
 * grace name the track; its soft distance is the same.
 *
 * Every text is taken from outside (tags, names, MusicBrainz) and bounded
 * by axis-music-words.h; a title compared by its letters is cut to
 * %AXIS_MUSIC_TITLE_COMPARE_BYTES of its folded form, and compared by a
 * bit-parallel edit distance: one candidate of the largest case (200 files
 * and 200 tracks) takes about a tenth of a second in a debug build with the
 * sanitizers.
 */

#ifndef AXIS_MUSIC_ASSIGN_H
#define AXIS_MUSIC_ASSIGN_H

#include <glib.h>

#include "release/axis-release-music.h"

G_BEGIN_DECLS

/* The most files and tracks Axis matches by itself (design.md section 6):
 * a larger release is held, "too many tracks for Axis to match by
 * itself". */
#define AXIS_MUSIC_ASSIGN_MAX_FILES      200
#define AXIS_MUSIC_ASSIGN_MAX_TRACKS     200

/* The most candidate releases weighed for one download. */
#define AXIS_MUSIC_ASSIGN_MAX_CANDIDATES 50

/* Below these, a download is taken (with the decision's other rules): the
 * album's distance and the worst track's. */
#define AXIS_MUSIC_ALBUM_DISTANCE_MAX    0.20
#define AXIS_MUSIC_TRACK_DISTANCE_MAX    0.40

/* The grace of a track's length, and where it costs the whole penalty. */
#define AXIS_MUSIC_GRACE_MS              G_GINT64_CONSTANT(3000)
#define AXIS_MUSIC_GRACE_LONG_MS         G_GINT64_CONSTANT(10000)
#define AXIS_MUSIC_LENGTH_FULL_MS        G_GINT64_CONSTANT(40000)

/* The bytes of a folded title that its edit distance reads. */
#define AXIS_MUSIC_TITLE_COMPARE_BYTES   64

/* (Stage 4, rule 4.)  Two titles whose folded forms' edit distance over the
 * longer's length is at most this are close (axis_music_titles_near()): one
 * letter of 5, two of 10.  "Saltglass" and "Saltgrass" are 1 of 9, 0.11;
 * "Intro" and "Outro" 2 of 5, 0.4. */
#define AXIS_MUSIC_TITLE_NEAR_MAX        0.20

/* The weights. */
#define AXIS_MUSIC_WEIGHT_RECORDING      10.0
#define AXIS_MUSIC_WEIGHT_RELEASE        5.0
#define AXIS_MUSIC_WEIGHT_ARTIST         3.0
#define AXIS_MUSIC_WEIGHT_ALBUM          3.0
#define AXIS_MUSIC_WEIGHT_TRACK_TITLE    3.0
#define AXIS_MUSIC_WEIGHT_TRACKS         2.0
#define AXIS_MUSIC_WEIGHT_TRACK_LENGTH   2.0
#define AXIS_MUSIC_WEIGHT_TRACK_ARTIST   2.0
#define AXIS_MUSIC_WEIGHT_MEDIA          1.0
#define AXIS_MUSIC_WEIGHT_YEAR           1.0
#define AXIS_MUSIC_WEIGHT_TRACK_INDEX    1.0
#define AXIS_MUSIC_WEIGHT_UNMATCHED      0.9
#define AXIS_MUSIC_WEIGHT_MISSING        0.6
/* (Stage 4.)  The files' "track 3 of 12" against the release's count, where
 * the folder says it (AxisMusicFolderFacts.track_total). */
#define AXIS_MUSIC_WEIGHT_TRACK_TOTAL    2.0

/* (Stage 4.)  A folder of at least this many files may have outliers, and
 * at most one file in this many of it (design.md section 11). */
#define AXIS_MUSIC_OUTLIERS_FROM         4
#define AXIS_MUSIC_OUTLIERS_PER          10

/* The grace of a release's source (AxisMusicSource of its name). */
gint64
axis_music_grace_ms(AxisMusicSource source);

/**
 * axis_music_outliers_allowed:
 * @n_files: the files of a folder, every one a track of the release by its
 *   title and by its disc and number
 *
 * (Stage 4.)  How many of them recognition takes although their length is
 * farther from their track's than %AXIS_MUSIC_GRACE_LONG_MS: none below
 * %AXIS_MUSIC_OUTLIERS_FROM files, then one, then one in
 * %AXIS_MUSIC_OUTLIERS_PER (2 of 27, 20 of 200).
 */
guint
axis_music_outliers_allowed(guint n_files);

/**
 * AxisMusicFileFacts:
 * @length_ms: its length, or -1
 * @number: its track number on its disc (from its tags, else its name), or
 *   -1
 * @disc: its disc's number (from its tags, else its disc folder), or -1
 * @title, @artist, @recording_id: (nullable): from its tags, the title
 *   from its name when its tags have none
 *
 * What one audio file says of itself.
 */
typedef struct
{
	gint64       length_ms;
	gint         number;
	gint         disc;
	const gchar *title;
	const gchar *artist;
	const gchar *recording_id;
} AxisMusicFileFacts;

/**
 * AxisMusicTrackFacts:
 * @medium: its medium's position, from 1
 * @position: its position on the medium, from 1
 * @index: its position on the release, from 1
 * @length_ms: its length, or -1
 * @title: its title
 * @artist, @recording_id: (nullable): its credit as a line, its
 *   recording's id
 *
 * One track of a candidate release.
 */
typedef struct
{
	gint         medium;
	gint         position;
	gint         index;
	gint64       length_ms;
	const gchar *title;
	const gchar *artist;
	const gchar *recording_id;
} AxisMusicTrackFacts;

/**
 * AxisMusicFolderFacts:
 * @artist, @album, @release_id: (nullable): what the files' tags say of
 *   their album (the album artist, else the artist), as most of them say
 *   it, or what the release's name said when the tags say nothing
 * @year: the year the files give, or -1
 * @media: the discs the folder has (disc folders, or the disc totals of the
 *   tags), or -1
 * @various: the files say Various Artists
 * @track_total: (stage 4) the number of tracks the files' tags say their
 *   album has ("3 of 12"), as most of them say it, or 0: weighed against
 *   the release's count, or its medium's
 * @present_only: (stage 4) a track without a file costs nothing: the
 *   files a person keeps of an album are judged by how well they fit, not
 *   by how many of its tracks are not there (recognition, never an
 *   import)
 */
typedef struct
{
	const gchar *artist;
	const gchar *album;
	const gchar *release_id;
	gint         year;
	gint         media;
	gboolean     various;
	gint         track_total;
	gboolean     present_only;
} AxisMusicFolderFacts;

/**
 * AxisMusicReleaseFacts:
 * @release_id: its MusicBrainz id
 * @artist: its credit as a line
 * @various: credited to Various Artists
 * @title, @group_title: its own title and its album's
 * @year, @first_year: its year, and its album's first; -1 when unknown
 * @media: its number of media
 * @tracks: (array length=n_tracks): every track, in order
 */
typedef struct
{
	const gchar               *release_id;
	const gchar               *artist;
	gboolean                   various;
	const gchar               *title;
	const gchar               *group_title;
	gint                       year;
	gint                       first_year;
	gint                       media;
	const AxisMusicTrackFacts *tracks;
	guint                      n_tracks;
} AxisMusicReleaseFacts;

/**
 * AxisMusicPair:
 * @track: the track's index in the release's @tracks, or -1 when the file
 *   has none
 * @distance: the pair's distance (0 for none)
 * @title_fits: its title is the track's (axis_music_titles_same())
 * @length_fits: its length is within the grace of the track's, or one of
 *   the two is not known
 * @length_near: within twice the grace
 * @number_fits: (stage 4) the file states a number, and it is the track's:
 *   its position on its medium (on the file's disc, when the file states
 *   one), or its position on the release when the file states no disc
 * @length_known: (stage 4) both lengths are known
 * @longer_ms: (stage 4) how much longer the file is than the track (less
 *   than 0: shorter), 0 when @length_known is not
 * @length_fits_anchored: (stage 4) @length_fits, or the title and the
 *   number are the track's (@title_fits, @number_fits) and the length is
 *   within %AXIS_MUSIC_GRACE_LONG_MS of the track's, whatever the grace: a
 *   length entered by hand in whole seconds, or a ripper's gap, is no
 *   reason to doubt a track that its title and number name.  What
 *   recognition holds a pair to (design.md section 11); an import reads
 *   @length_fits.
 * @recording_differs: (stage 4) the file states a recording id, the track
 *   has one, and they are not the same.  On a pair that its title, its
 *   number and its length name (@title_fits_anchored, @number_fits,
 *   @length_fits_anchored) the id is left out of @distance, as a stale tag;
 *   on any other pair it weighs %AXIS_MUSIC_WEIGHT_RECORDING.  Kept for
 *   later stages (Fix tags), which may write the track's id.
 * @title_fits_anchored: (stage 4, rule 4) @title_fits, or the title is
 *   close to the track's (axis_music_titles_near()), the number is the
 *   track's (@number_fits) and both lengths are known and within the plain
 *   grace (@length_known, @length_fits; not the long grace of
 *   @length_fits_anchored, so that a close title and a long length never
 *   vouch for each other): a title tag typed a little otherwise, not another
 *   song.  What recognition holds a pair to; an import reads @title_fits,
 *   and so does whoever needs the exact fact (Fix tags corrects such a
 *   title).
 */
typedef struct
{
	gint     track;
	gdouble  distance;
	gboolean title_fits;
	gboolean title_fits_anchored;
	gboolean length_fits;
	gboolean length_near;
	gboolean number_fits;
	gboolean length_known;
	gint64   longer_ms;
	gboolean length_fits_anchored;
	gboolean recording_differs;
} AxisMusicPair;

/**
 * AxisMusicAssignment:
 * @pairs: (array length=n_files): each file's track
 * @file_of: (array length=n_tracks): each track's file, or -1
 * @distance: the album's distance
 * @worst: the worst matched track's distance, and @worst_file its file
 *   (-1 with nothing matched)
 * @matched, @unmatched, @missing: files with a track, files without one,
 *   tracks without a file
 * @total_fits: 1 when the folder's @track_total is the release's number of
 *   tracks or that of a medium its files are on, 0 when it is not, -1 when
 *   the folder says none
 */
typedef struct
{
	AxisMusicPair *pairs;
	gint          *file_of;
	guint          n_files;
	guint          n_tracks;
	gdouble        distance;
	gdouble        worst;
	gint           worst_file;
	guint          matched;
	guint          unmatched;
	guint          missing;
	gint           total_fits;
} AxisMusicAssignment;

void
axis_music_assignment_clear(AxisMusicAssignment *assignment);

/**
 * axis_music_hungarian:
 * @cost: (array): @rows x @cols costs, row by row, each finite and >= 0
 * @row_to_col: (out caller-allocates) (array length=rows): each row's
 *   column, or -1 when it has none (more rows than columns)
 *
 * The assignment of least total cost of rows to columns, each column to at
 * most one row and each row to one column while there are columns for it:
 * the Hungarian algorithm with potentials, in its rectangular form, O(n^2
 * m) for n the smaller and m the larger of @rows and @cols (the matrix is
 * turned when there are more rows).
 */
void
axis_music_hungarian(
	const gdouble *cost,
	guint          rows,
	guint          cols,
	gint          *row_to_col
);

/**
 * axis_music_title_distance:
 *
 * From 0, when the two are one title (axis_music_titles_same()), to 1: the
 * edit distance of their folded, cleaned forms (at most
 * %AXIS_MUSIC_TITLE_COMPARE_BYTES of each) over the longer's length.  1
 * when either is %NULL or no title.
 */
gdouble
axis_music_title_distance(
	const gchar *a,
	const gchar *b
);

/**
 * axis_music_titles_near:
 *
 * (Stage 4, rule 4.)  Whether two song titles are one
 * (axis_music_titles_same()) or close: each has a folded form (a title of
 * signs alone is only ever the same), they hold the same numbers (each run
 * of digits), roman numerals, numbers in words and words that name another
 * recording or part ("live", "remix", "reprise", "intro", "outro" and the
 * like) in the same order, and their folded forms are the same once their
 * spaces are removed ("Saltmere 214" and "Saltmere214", "Wadin'In" and "Wadin'
 * In") or their edit distance over the longer's length is at most
 * %AXIS_MUSIC_TITLE_NEAR_MAX ("Saltglass" and "Saltgrass").  "Part 1" is not
 * "Part 2", "Intro" not "Outro", and "Example Light (Live)" not "Example
 * Light".  A pair's title is taken by this only when its number and its
 * length name the track too (AxisMusicPair.title_fits_anchored).
 */
gboolean
axis_music_titles_near(
	const gchar *a,
	const gchar *b
);

/**
 * axis_music_titles_likeness:
 *
 * (Recognition's rule 6, its last try.)  How alike two titles of albums are,
 * from 0 to 1, to choose among an artist's albums: 1 when they are one
 * (axis_music_titles_same()) or are once their spaces are removed; else twice
 * the words that both have over all their words, a word that differs by a
 * letter of five counted ("light" and "lights"), and as much, times 0.9, for
 * the part of either before a ": "; 0 when they share less than half of the
 * words that say something ("the", "of", "vol" and single letters do not).
 * It only chooses and orders the candidates of a question: "Riverton" is
 * like "Riverton II", and nothing is recognized by it.
 */
gdouble
axis_music_titles_likeness(
	const gchar *a,
	const gchar *b
);

/**
 * axis_music_artist_distance:
 *
 * As axis_music_title_distance(), 0 when the two credits are one
 * (axis_music_artists_same()), else by the edit distance of their keys
 * (axis_music_artist_key()).
 */
gdouble
axis_music_artist_distance(
	const gchar *a,
	const gchar *b
);

/* The edit distance of @a and @b (bytes; each at most 64 of them are
 * read), by the bit-parallel algorithm.  For the tests. */
guint
axis_music_edit_distance(
	const gchar *a,
	gsize        a_length,
	const gchar *b,
	gsize        b_length
);

/**
 * axis_music_track_distance:
 * @pair: (out) (optional): the pair's facts
 *
 * The distance of one file from one track: its title (always), its length,
 * its number, its artist and its recording id (when the file says them; a
 * recording id that is not the track's is left out on a pair that its
 * title, number and length name: AxisMusicPair.recording_differs).
 */
gdouble
axis_music_track_distance(
	const AxisMusicFileFacts  *file,
	const AxisMusicTrackFacts *track,
	gint64                     grace_ms,
	AxisMusicPair             *pair
);

/**
 * axis_music_assign:
 * @files: (array length=n_files)
 * @assignment: (out caller-allocates): filled; clear it after
 *
 * Assigns @files to @release's tracks and works out the album's distance.
 * %FALSE, and @assignment empty, when there are more than
 * %AXIS_MUSIC_ASSIGN_MAX_FILES files or %AXIS_MUSIC_ASSIGN_MAX_TRACKS
 * tracks, or none of either.
 */
gboolean
axis_music_assign(
	const AxisMusicFolderFacts  *folder,
	const AxisMusicFileFacts    *files,
	guint                        n_files,
	const AxisMusicReleaseFacts *release,
	gint64                       grace_ms,
	AxisMusicAssignment         *assignment
);

/**
 * AxisMusicPlaceSong:
 * @file: what its file says
 * @known: (nullable): the id of the recording that Axis has it as, from the
 *   track it is matched to on another release (or on this one, when another
 *   release of the album has the recording as well)
 * @on: the index of the track of this release that it is on now, or -1
 * @untagged: its file has no title in its tags, as far as Axis has read them:
 *   the title of @file, if any, is from the file's name
 *
 * A song of an album, for axis_music_place_songs().
 */
typedef struct
{
	AxisMusicFileFacts  file;
	const gchar        *known;
	gint                on;
	gboolean            untagged;
} AxisMusicPlaceSong;

/* On what evidence a song is on a track of a release. */
typedef enum
{
	AXIS_MUSIC_PLACED_NOT,		/* on none */
	AXIS_MUSIC_PLACED_RECORDING,	/* its file names the track's recording */
	AXIS_MUSIC_PLACED_TITLE,	/* its title is the track's, and its length fits */
	AXIS_MUSIC_PLACED_EARLIER,	/* Axis has it as the track's recording by an earlier match */
	AXIS_MUSIC_PLACED_STAYS		/* it was there, and its title is the track's, or it has none */
} AxisMusicPlacedBy;

/**
 * AxisMusicPlace:
 * @track: the track's index, or -1
 * @by: the evidence
 * @rival: -1, or, of a song on none, the index of the song that is on the
 *   track that the evidence names: another file of that song, or one whose
 *   tags say that it is
 * @titled: -1, or, of a song on none, the index of the track that its title
 *   names, while its number, its disc or its earlier match names @against
 * @against: -1, or, of a song on none, the index of the track that its earlier
 *   match says and its title does not; with @titled, that other track
 * @pair: the song and the track, when @track is not -1; its title fits only
 *   when no other track of the release has the file's exact title
 */
typedef struct
{
	gint              track;
	AxisMusicPlacedBy by;
	gint              rival;
	gint              titled;
	gint              against;
	AxisMusicPair     pair;
} AxisMusicPlace;

/**
 * axis_music_place_songs:
 * @places: (out caller-allocates) (array length=n_songs)
 *
 * (R10 of design.md section 13.)  Which track of a release that a person
 * chose each song is, on positive evidence only, since the track decides what
 * is written into a file later.  Stricter than recognition, which has a whole
 * folder that fits.  First, for each song by itself:
 *
 *  A. The recording that its file names.  Where one track has it, that one.
 *     Where several have it, C and D decide between them.  Not when its title,
 *     its number and its length (within the plain grace) all name a track of
 *     another recording and its title is not that of this one (recognition's
 *     rule 3: a stale id).
 *  B. Else the tracks that it may be by its title, notes and credits left out
 *     (axis_music_title_forms_alike()); where no track has its exact title, also
 *     another version whose title is all of the file's and more.  Where that is
 *     one track, that one, if the titles are the same
 *     (axis_music_title_forms_same()).
 *  C. Where it is several, the one with its exact title
 *     (axis_music_title_forms_exact()): on none where no track has that.
 *  D. Where several have its exact title, the one that the file's own disc and
 *     number name.  Only where it has no number, the one that an earlier match
 *     (@known, @on) has it as.
 *
 * No track that a title names (A to C) when the file's own disc and number
 * name another, whose title is all of the file's, notes and credits left out,
 * and more: the file may lack the note, or have a harmless one instead.  Nor
 * when an earlier match names such a one, unless the file's number is that of
 * the title's track and not of the other.  And a title that is only the file's
 * name (@untagged) never goes against either.  Then the song is on none, with
 * both tracks (@titled, @against).
 *
 * Of B to D the lengths must fit too: both known, and within the plain grace, or
 * within %AXIS_MUSIC_GRACE_LONG_MS when the number is the track's as well.  A
 * length never decides between two tracks.
 *
 * An earlier match alone puts a song on a track only where the file's length is
 * not known and B to D name that track, or where the file has no title in its
 * tags (@untagged) and its name is no track's title, nor another version of this
 * one's; and in either case only where the file's disc, its number and its
 * length, as far as it has them, are not another's.
 *
 * Then each track goes to one song: first to one that has it by A, then by the
 * exact title, then by a title that a note or a credit tells from it, then by an
 * earlier match.  Of several alike, to the one that has its number too; of files
 * that say the same (title, disc, number and recording, with lengths within half
 * a second), to one of them; and otherwise to none, nor to one with less.
 *
 * Any other song is on no track.  %FALSE, and nothing in @places, with more
 * songs or tracks than axis_music_assign() takes, or none.
 */
gboolean
axis_music_place_songs(
	const AxisMusicPlaceSong    *songs,
	guint                        n_songs,
	const AxisMusicReleaseFacts *release,
	AxisMusicPlace              *places
);

/* The same of each song by itself, as if there were no other: several may be on
 * one track. */
gboolean
axis_music_place_each(
	const AxisMusicPlaceSong    *songs,
	guint                        n_songs,
	const AxisMusicReleaseFacts *release,
	AxisMusicPlace              *places
);

/* The most that the lengths of two copies of one song differ. */
#define AXIS_MUSIC_COPY_LENGTH_MS 1000

/**
 * axis_music_files_one_song:
 *
 * Whether two files are copies of one song, so that one may be deleted for the
 * other: both name one recording; or neither names any, both have title and
 * artist in their tags, those are the same (the titles exactly,
 * axis_music_title_forms_exact(): a note or a credit makes another), and their
 * lengths are known and at most %AXIS_MUSIC_COPY_LENGTH_MS apart.  The title
 * must be that of the tags, %NULL where they have none.
 */
gboolean
axis_music_files_one_song(
	const AxisMusicFileFacts *a,
	const AxisMusicFileFacts *b
);

/**
 * axis_music_pair_copies:
 * @song_of: (out caller-allocates) (array length=n_files): the index of the
 *   song that each file is a copy of, or -1
 *
 * Which of @songs each of @files is a copy of (axis_music_files_one_song()),
 * each song of one file at most, those of the nearest lengths first.  Each
 * title is read once, and only files that have title and artist, or the
 * recording, in common are weighed: at most 100,000 pairs, and any beyond are
 * no copies, so that hundreds of songs take milliseconds.
 */
void
axis_music_pair_copies(
	const AxisMusicFileFacts *songs,
	guint                     n_songs,
	const AxisMusicFileFacts *files,
	guint                     n_files,
	gint                     *song_of
);

/**
 * axis_music_titles_other_version:
 *
 * Whether two titles are of one song in two versions, or of two parts of
 * one: their whole forms are the same but for what is in brackets or after a
 * dash (axis_music_title_forms_other_note()); or they differ in what
 * axis_music_titles_near() counts whole (numbers, "live", "remix", "demo" and the like), and are the same without it, or one
 * begins with the other ("Example Light" and "Example Light (Live at the
 * Hall)", "Part 1" and "Part 2").
 */
gboolean
axis_music_titles_other_version(
	const gchar *a,
	const gchar *b
);

/**
 * axis_music_name_facts:
 * @name: a file's name, its extension with it ("03 - Example Light.flac",
 *   "1-03 Example Light.mp3", "Bo Sample - 03 - Example Light.ogg",
 *   "A1. Example Light.flac", "Track 03.mp3" and "track03.flac", which give
 *   a number and no title)
 * @number: (out): its track number, or -1
 * @disc: (out): its disc, when the name says it ("1-03", "103" is not
 *   read as a disc), or -1
 * @title: (out) (transfer full) (nullable): the rest of the name, without
 *   an artist that @artist names, as the title, or %NULL
 *
 * What a file's name says when its tags say nothing.  At most 255 bytes of
 * valid UTF-8 are read.
 */
void
axis_music_name_facts(
	const gchar  *name,
	const gchar  *artist,
	gint         *number,
	gint         *disc,
	gchar       **title
);

/* A disc's number in the last name of the folder @dir ("CD2", "Disc 2",
 * "disk 02"), or 0. */
gint
axis_music_disc_of_dir(const gchar *dir);

G_END_DECLS

#endif /* AXIS_MUSIC_ASSIGN_H */
