/*
 * axis-import.h - the import pipeline: a completed download (or a folder an
 * administrator names) taken into the library for the title it is for
 * SPDX-License-Identifier: AGPL-3.0-or-later
 *
 * This is the first code that writes into a library.  Its promises:
 *
 *  - Nothing is written while "storage.read_only" is on (the default), or
 *    while the destination volume is read-only or offline: not a folder, not
 *    a temporary file.  The import waits, and says which of these is in the
 *    way.
 *  - Every path is reached through a volume guard (axis-volume-guard.h), and
 *    every change through axis-volume-write.h, the whole of the write
 *    surface.  A symbolic link in a download is never followed, and a
 *    download whose location is not beneath a known volume is refused.
 *  - A file is placed under a temporary dot-name in its destination folder
 *    (".axis-partial-<n>", which both media servers ignore), and then gets its
 *    final name by a rename that never replaces one.  With import.take_files
 *    "move" (the default) a download's file is moved there: by one rename
 *    when the download is on the destination's volume, else by a copy that
 *    is fsynced and read back, its size and SHA-256 compared, the download's
 *    file being deleted once the import is recorded; a torrent's only after
 *    its client has let go of it.  A torrent left seeding, a manual import of
 *    a folder, and every import with import.take_files "hardlink" leave the
 *    download's files where they are: a hardlink on the same volume (the
 *    file untouched, so a torrent keeps seeding), else the verified copy.
 *    How each file was placed, and why, is recorded.  A setting forbids the
 *    copy.
 *  - A failure at any step removes the temporary file (and a folder made for
 *    it, when empty) and leaves the library as it was.
 *  - An upgrade places the new file and verifies it first; only then is the
 *    old file, with its subtitles, renamed into the recycle folder at the
 *    top of its own volume.  When the new file has the old one's name, the
 *    old one is first hardlinked into the recycle folder and the two names
 *    are swapped atomically.  If retiring the old file fails, both stay and
 *    that is recorded.  Recycled files are removed only by the cleanup job,
 *    after import.recycle_retention, and only the ones its table records.
 *  - Whose download it is comes from the grab; the file's name and the
 *    probe only confirm it or block the import.  Every file found gets its
 *    decision with every reason, and an import that cannot go on is blocked
 *    with its reasons and the actions that resolve it (administrators only,
 *    each recorded with the user).  "Import anyway" can override what the
 *    name, the runtime and the quality say, never a volume that is offline
 *    or read-only, a failed verification, or a path outside a volume.
 *  - A job killed at any point and run again completes once and records
 *    once: what is on disk and what import_file recorded tell it where it
 *    was.  A job told to stop (the daemon stopping) while it places a file
 *    is not a failure: a copy half made is removed, nothing is counted
 *    against the import, and the job is given back to run again.
 *
 * The core knows nothing of films: a module registers itself as an owner
 * (AxisImportOwnerInfo) and answers for its titles (who a download is for,
 * what they are called, linking the file).  An owner that answers match()
 * (the series) has every video file of a download imported for itself,
 * each with the same discipline; one that fails leaves the others in place,
 * and the import ends "partial" (partly imported) with the reason on that
 * file and "retry" to take it up again.
 *
 * Threads: everything that touches the database or a filesystem blocks:
 * call it from a worker thread.  Create, register and free on the main
 * thread.
 */

#ifndef AXIS_IMPORT_H
#define AXIS_IMPORT_H

#include <glib.h>
#include <sys/stat.h>

#include "core/axis-setting.h"
#include "core/axis-settings.h"
#include "db/axis-db-pool.h"
#include "download/axis-download.h"
#include "import/axis-book-file.h"
#include "import/axis-import-name.h"
#include "jobs/axis-job-context.h"
#include "probe/axis-probe.h"
#include "quality/axis-quality.h"
#include "release/axis-release.h"
#include "storage/axis-storage.h"

G_BEGIN_DECLS

#define AXIS_IMPORT_MODULE_ID           "import"

/* One job per import (de-duplicated by AXIS_IMPORT_KEY_PREFIX and its id),
 * on the downloads queue; the cleanup of the recycle folders and of
 * temporary files left behind, every hour, on the maintenance queue. */
#define AXIS_IMPORT_KIND                "import.run"
#define AXIS_IMPORT_KEY_PREFIX          "import:"
#define AXIS_IMPORT_CLEANUP_KIND        "import.cleanup"
/* A DVD title assembled on this server (dvd-disc-folders), on the
 * conversions' queue; payload {"disc_title": row}. */
#define AXIS_IMPORT_DISC_KIND           "import.disc"
/* A DVD title assembled on a worker, checked by this server (its file bound
 * to the worker's digests, and measured here), on the conversions' queue;
 * payload {"disc_title": row}. */
#define AXIS_IMPORT_DISC_CHECK_KIND     "import.disc.check"
/* The most DVD folders of one download that are read; a download with more
 * is blocked ("too many disc folders"), and none of their VOBs is a film of
 * its own. */
#define AXIS_IMPORT_DISC_CAP            16
#define AXIS_IMPORT_CLEANUP_SCHEDULE    "import.cleanup"
#define AXIS_IMPORT_CLEANUP_INTERVAL_S  3600

#define AXIS_IMPORT_SETTING_RENAME      "import.rename"
#define AXIS_IMPORT_SETTING_LAYOUT      "import.layout"
#define AXIS_IMPORT_SETTING_FORMAT      "import.file_format"
#define AXIS_IMPORT_SETTING_HARDLINK    "import.hardlink_policy"
#define AXIS_IMPORT_SETTING_RETENTION   "import.recycle_retention"
#define AXIS_IMPORT_SETTING_DIR_MODE    "import.directory_mode"
#define AXIS_IMPORT_SETTING_FREE_FLOOR  "import.free_space_floor"
#define AXIS_IMPORT_SETTING_SUBTITLES   "import.subtitles"
#define AXIS_IMPORT_SETTING_EXTRAS      "import.extras"
#define AXIS_IMPORT_SETTING_RUNTIME     "import.runtime_tolerance"
#define AXIS_IMPORT_SETTING_TORRENTS    "import.torrents_after"
#define AXIS_IMPORT_SETTING_TAKE        "import.take_files"

/* The runtime check (import.runtime_tolerance).  A file further from the
 * runtime than the setting's percent, and than 10 minutes, blocks its
 * import, with one exception: an episode's file that runs longer is blocked
 * only when it also runs more than AXIS_IMPORT_EPISODE_LONG_TIMES times as
 * long (a special, a finale or an extended cut runs long; another
 * episode's runtime is rarely 3 times as long).  A shorter episode's file,
 * and a movie's file either way, is held to the setting alone. */
#define AXIS_IMPORT_RUNTIME_SLACK_MINUTES 10
#define AXIS_IMPORT_EPISODE_LONG_TIMES    3

typedef enum
{
	AXIS_IMPORT_RUNTIME_FITS,	/* within the setting, or a length not known */
	AXIS_IMPORT_RUNTIME_OFF,	/* blocks the import */
	AXIS_IMPORT_RUNTIME_LONG	/* an episode's file longer than the setting
					 * allows, at most 3 times as long: imported */
} AxisImportRuntime;

/**
 * axis_import_runtime_judge:
 * @tolerance_percent: import.runtime_tolerance
 * @duration_ms: what the file runs (0 or less: not known)
 * @runtime_minutes: what the title or the episodes run (0 or less: not
 *   known; a file of several episodes, their sum)
 * @episode: whether the file is an episode's
 *
 * The runtime check of an import, by the rule above.
 */
AxisImportRuntime
axis_import_runtime_judge(
	gint     tolerance_percent,
	gint64   duration_ms,
	gint     runtime_minutes,
	gboolean episode
);

/* What happens to a torrent once every wanted file of it is in the library:
 * "remove" (the default; its client lets go of it, and its files are moved
 * into the library, or, with import.take_files "hardlink", its client removes
 * it with its downloaded files) or "seed" (nothing is asked of the client,
 * and its files are hardlinked). */
#define AXIS_IMPORT_TORRENTS_REMOVE     "remove"
#define AXIS_IMPORT_TORRENTS_SEED       "seed"

/* How a download's files get into the library: "move" (the default: a Usenet
 * download's files are moved, a torrent's too once its client has let go of
 * it, unless torrents are left seeding) or "hardlink" (every file hardlinked,
 * or copied across volumes, and left where the client put it, as before). */
#define AXIS_IMPORT_TAKE_MOVE           "move"
#define AXIS_IMPORT_TAKE_HARDLINK       "hardlink"

/* Said where it is chosen: the import settings, the Download clients page and
 * the setup guide's download-client step. */
#define AXIS_IMPORT_TORRENTS_HELP \
	"Axis is not a seedbox, so by default a torrent is removed from its client as soon as every wanted file of " \
	"it is in the library: its client is asked to let go of it (without its files), and its files are then " \
	"moved into the library, so nothing of it is left in the client's folder. A private tracker that requires " \
	"a ratio needs the torrent left seeding: set \"After a torrent is imported\" in Settings, under Imports, to " \
	"seed (its files then stay in the client's folder and the library gets hardlinks of them, which take no " \
	"extra space)."

/* The walk of a download: how deep, and how many entries in all. */
#define AXIS_IMPORT_WALK_DEPTH          4
#define AXIS_IMPORT_WALK_ENTRIES        2000
/* At most this many files are kept with their decisions, and probed. */
#define AXIS_IMPORT_MAX_FILES           200
#define AXIS_IMPORT_MAX_PROBES          20

/* A probe that fails is tried again this many times, then a person asks. */
#define AXIS_IMPORT_PROBE_ATTEMPTS      3
/* A placement that fails is tried again this many times (then blocked). */
#define AXIS_IMPORT_PLACE_ATTEMPTS      3

#define AXIS_IMPORT_ERROR (axis_import_error_quark())

/**
 * AxisImportError:
 * @AXIS_IMPORT_ERROR_NOT_FOUND: no such import (or file of it, or title)
 * @AXIS_IMPORT_ERROR_INVALID: the request cannot be made (the message says
 *   why)
 * @AXIS_IMPORT_ERROR_REFUSED: the action is not allowed for this import (an
 *   objection "import anyway" cannot override, an import that is not
 *   blocked)
 * @AXIS_IMPORT_ERROR_BUSY: another import of the download or the title is
 *   open
 * @AXIS_IMPORT_ERROR_IN_HAND: nothing new to do: what was asked for is
 *   queued already (Look again on an import waiting for its turn); nothing
 *   was written
 * @AXIS_IMPORT_ERROR_CHANGED: what a confirmation showed is not so any more
 *   ("Delete this download": the import, the download or its place changed
 *   since the page was made); nothing was written
 */
typedef enum
{
	AXIS_IMPORT_ERROR_NOT_FOUND,
	AXIS_IMPORT_ERROR_INVALID,
	AXIS_IMPORT_ERROR_REFUSED,
	AXIS_IMPORT_ERROR_BUSY,
	AXIS_IMPORT_ERROR_IN_HAND,
	AXIS_IMPORT_ERROR_CHANGED
} AxisImportError;

GQuark
axis_import_error_quark(void);

/* ── What an owner answers ──────────────────────────────────────── */

/* One episode, by its season and its number in the season (a series'). */
typedef struct
{
	gint season;
	gint number;
} AxisImportEpisodeRef;

/**
 * AxisImportExisting:
 *
 * A file of the library the title has now (an upgrade replaces it).
 * @root_path is its root's directory on the volume (storage form) and
 * @rel_path its path in the root (stored form).  @resolution: for a file of
 * unknown quality found in the library, the resolution known for it (an
 * unknown source at that resolution: see axis_quality_unknown_source_label()).
 */
typedef struct
{
	gint64                 library_file_id;
	gint64                 root_id;
	gint64                 volume_id;
	gchar                 *root_path;
	gchar                 *rel_path;
	gint64                 inode;
	gint64                 size;
	AxisQuality            quality;
	gchar                 *release_name;
	AxisReleaseResolution  resolution;
	gboolean               kept;	/* kept by hand: replaced only by a person's own grab */
	/* (nullable) (static) With @kept: it is kept because it was brought over
	 * from another app, by no person's choice: that app's name ("Radarr"). */
	const gchar           *kept_from;
	/* (nullable) A series' file that also holds episodes outside the unit it
	 * is listed in: those, in words ("S01E02"), and (element-type
	 * AxisImportEpisodeRef) each by its numbers.  An import retires such a
	 * file only once it has placed a file for every one of them too (else
	 * it would take those episodes' file with it): until then it stays, and
	 * the import says so, in the words the Duplicates page offers it with. */
	gchar                 *also;
	GArray                *also_episodes;
} AxisImportExisting;

void
axis_import_existing_free(AxisImportExisting *existing);

/**
 * AxisImportSeasonFolder:
 * @season: the season's number (0: specials)
 * @stored: the stored form of one name, a folder directly in the title's own
 *   folder on disk (#AxisImportTarget's @folder) that holds that season's
 *   files ("Season 2", "S02")
 *
 * Where an adopted folder keeps a season (series-existing-folder).
 */
typedef struct
{
	gint   season;
	gchar *stored;
} AxisImportSeasonFolder;

void
axis_import_season_folder_free(AxisImportSeasonFolder *folder);

/**
 * AxisImportFolderFrom:
 * @AXIS_IMPORT_FOLDER_FROM_FILES: the folder holds the title's present files
 *   (a series', and a film's that has a file on disk)
 * @AXIS_IMPORT_FOLDER_FROM_RECYCLED: a film with no file on disk: the folder
 *   held its last file, which went into the recycle folder (replaced, or
 *   deleted by a person)
 * @AXIS_IMPORT_FOLDER_FROM_MISSING: a film with no file on disk: the folder
 *   held its last file, which a scan found missing
 * @AXIS_IMPORT_FOLDER_FROM_IDENTIFIED: a film with no file on disk:
 *   identification linked the folder to it
 *
 * What says that a folder is the title's own (series-existing-folder,
 * movies-existing-folder), for the sentences of the import.
 */
typedef enum
{
	AXIS_IMPORT_FOLDER_FROM_FILES = 0,
	AXIS_IMPORT_FOLDER_FROM_RECYCLED,
	AXIS_IMPORT_FOLDER_FROM_MISSING,
	AXIS_IMPORT_FOLDER_FROM_IDENTIFIED
} AxisImportFolderFrom;

/**
 * AxisImportTarget:
 * @owner_id: the owner's record of the title (a film)
 * @grab_id: the grab the download came from, 0 for none
 * @title_id: its metadata title, 0 for none
 * @label: "Hearth (1995)"
 * @title, @original_title, @year: for its names and the checks
 * @tmdb_id, @imdb_id: (nullable): for its folder's name
 * @runtime_minutes: 0 when not known
 * @grab_release: (nullable): the release name that was grabbed
 * @grab_set_aside: a person set the profile aside for this grab (Grab this
 *   one, Grab it anyway on a rejected release): its objections (qualities,
 *   sizes, rules, whether it upgrades and its cutoff) are set aside, for a
 *   film's file and for an episode file whose episodes the grab claimed
 *   (the unit's @by_hand)
 * @grab_ticked: (element-type gint64) (nullable): the library files the
 *   person ticked replacing although the release is not better than them:
 *   "not better than the file on disk" is set aside against these alone
 * @grab_numbering_ok: the person ticked taking a release numbered otherwise
 *   than the data (the owner's match() reads it)
 * @grab_bound: the grab was made by force and is bound to this title (the
 *   grab's "bound"): the title in the file's name is not judged again
 *   (name_matches() is not asked, "wrong_name" is never raised), and a file
 *   in the library is replaced only when it is in @grab_ticked, whether or
 *   not the new file is better.  Every other check stands (a readable
 *   video, the runtime, samples, archives, the volume guards).
 * @grab_by: (nullable): who made the grab, for the link of a bound grab
 *   (marked as made by that person, by force)
 * @root_id: where it goes (0: it has no root)
 * @profile: its quality profile, when @profile_ok
 * @languages: (nullable): the languages wanted, for the profile
 * @original_language: (nullable): the title's original language as its
 *   details provider gives it (TMDb's two-letter code), for the audio check
 *   (add-region-rule; axis_import_target_read_language())
 * @existing: (element-type AxisImportExisting): its files in the library
 * @owner_data: (nullable): the owner's own, for its callbacks
 * @owner_free: (nullable): frees @owner_data
 */
typedef struct
{
	gint64              owner_id;
	gint64              grab_id;
	gint64              title_id;
	gchar              *label;
	gchar              *title;
	gchar              *original_title;
	gint                year;
	gchar              *tmdb_id;
	gchar              *imdb_id;
	gchar              *tvdb_id;	/* (nullable) a series': its folder's */
	gint                runtime_minutes;
	gchar              *grab_release;
	gboolean            grab_set_aside;
	GArray             *grab_ticked;
	gboolean            grab_numbering_ok;
	gboolean            grab_bound;
	gchar              *grab_by;
	/* For match() of a bound grab, set by the core while it decides file by
	 * file: how many video files of the download are candidates (samples and
	 * what is no video left out).  A bound grab's one video file is what the
	 * person named, whatever its name says; several are read by their own
	 * names. */
	guint               grab_videos;
	/* Also set by the core: (element-type utf8) (nullable) the names of the
	 * candidate video files, for a match() that must read what the other
	 * files of the download state.  Not owned. */
	const GPtrArray    *grab_names;
	/* (nullable) Why the download is held for a person although the title is
	 * known (a series: it was grabbed under another numbering than the series
	 * follows now).  The import is blocked with it, unless a person assigned
	 * its files by hand: they then named the episodes as they are now. */
	gchar              *hold;
	/* (nullable) What a review of an assignment by hand must also find
	 * unchanged when it is applied (a series: the numbering it follows). */
	gchar              *stamp;
	/* Set by the core for a file a person assigned by hand (never by an
	 * owner): it is taken as a bound grab's file is (@grab_bound,
	 * @grab_set_aside, @grab_ticked the files ticked on the review), and a
	 * library file that was not ticked is never replaced, whatever was
	 * overridden for the import. */
	gboolean            assigned;
	gint64              root_id;
	/* A title's own folder on disk (series-existing-folder,
	 * movies-existing-folder), set by an owner whose title keeps its files
	 * in a folder of its own: a series' folder that holds most of its present
	 * files, a film's that holds its present file or held its last one
	 * (@folder_from says which), directly in the library folder
	 * @folder_root_id (one for the title's media), by the stored form of its
	 * name (@folder: one name, never rebuilt from the title), with the
	 * title's present files in it (@folder_files) and elsewhere
	 * (@folder_others, in @folder_places other folders or directly in a
	 * library folder), and (element-type AxisImportSeasonFolder) (nullable)
	 * the folders in it that hold a season (@folder_seasons; a series' only).
	 * The core places the files there (a series' in the season's folder)
	 * instead of in the folder Axis names, when its checks allow it
	 * (choose_place() in axis-import-run.c), and says which it used and why.
	 * @folder_refused: (nullable) when the title has a folder on disk that
	 * cannot be used, why, as the end of a sentence ("its files lie directly
	 * in the library folder"); when that is because that folder is shared
	 * with another title, that folder (@folder_shared, its stored name, in
	 * @folder_shared_root_id), so that the core can tell when it is the very
	 * folder Axis names.  @folder_capped: the title has more files than the
	 * owner reads, and the counts are of those it read (the real ones are at
	 * least these). */
	gint64              folder_root_id;
	gchar              *folder;
	AxisImportFolderFrom folder_from;
	guint               folder_files;
	guint               folder_others;
	guint               folder_places;
	gboolean            folder_capped;
	GPtrArray          *folder_seasons;
	gchar              *folder_refused;
	gint64              folder_shared_root_id;
	gchar              *folder_shared;
	AxisQualityProfile  profile;
	gboolean            profile_ok;
	gchar             **languages;
	gchar              *original_language;
	GPtrArray          *existing;
	gpointer            owner_data;
	GDestroyNotify      owner_free;
	/* A book's (an owner with book_judge(); add-books-module): the formats
	 * its profile takes, best first, ended by %AXIS_BOOK_FORMAT_NONE; the two
	 * folders it is filed in, each one name made safe (@book_author, then
	 * @book_title in it); its file's name without the extension
	 * (@book_stem).  The run of a book takes one file of these formats and
	 * places it at "<book_author>/<book_title>/<book_stem>.<ext>". */
	AxisBookFormat      book_formats[AXIS_BOOK_N_FORMATS + 1];
	gchar              *book_author;
	gchar              *book_title;
	gchar              *book_stem;
	/* (nullable) A book's (stage 2): a hand-over of it to an ingest folder
	 * by another import, that waits to be taken or was taken, in a sentence
	 * that says where and when; @book_handed_taken: it was taken.  The run
	 * of a book places nothing while one waits, nor, unless a person imports
	 * anyway, once one was taken (the library application's default makes a
	 * second record of a book handed over twice). */
	gchar              *book_handed;
	gboolean            book_handed_taken;
	/* (nullable) An album's (an owner with album_decide(); add-music-module):
	 * the front cover of the release it is matched to, a JPEG, which the run
	 * writes as cover.jpg into the album's folder once its songs are filed,
	 * when that folder has no file of that name; never over one. */
	GBytes             *album_cover;
	/* (nullable) An album's: the inodes (guint64) of the files that are the
	 * album's own songs in the library.  Before the run files anything into
	 * the album's folder it reads that folder on disk, and holds the import
	 * ("music_folder_songs") when the folder or a folder in it holds an
	 * audio file of another inode, a person's own, unless a person said to
	 * file beside them: whether the library's index has seen it or not. */
	GArray             *album_own_inodes;
	/* (nullable) An album's (stage 4): the folders of a person's that hold
	 * songs of the album (bytes, "Rock/Bo Sample/Copperfen Nights"), and the
	 * inodes (guint64) of the audio files in them that the owner counted,
	 * as the library's index has them.  The run reads the album's folder on
	 * disk, and for a unit filed beside a person's songs (@album_beside)
	 * each of these folders too, before it files anything: an audio file of
	 * another inode, which the owner did not count (one the index has not
	 * seen), holds the import ("music_folder_unread") whatever a person
	 * said, so that no second copy of a song Axis has not read is filed. */
	GPtrArray          *album_person_dirs;
	GArray             *album_person_inodes;
	/* An album's (task 8.15 of add-music-module): a person confirmed, on the
	 * page that said what it does, that this download's files take the place
	 * of the album's files.  Each unit then names the files it replaces (its
	 * @existing), and the run replaces all of them or none: every new file is
	 * written under a temporary name before the first old one goes, and a run
	 * that was cut off after that goes on until every one is replaced.
	 * @album_replace_kept_s: how long that page said that the files which go
	 * to the recycle folder are kept there; they are kept no shorter. */
	gboolean            album_replace;
	gint64              album_replace_kept_s;
} AxisImportTarget;

/**
 * axis_import_target_read_language:
 *
 * Into @target's @original_language, on @conn, the original language of its
 * title (@title_id; nothing for none).  An owner calls it from resolve().
 *
 * Returns: %TRUE on success
 */
gboolean
axis_import_target_read_language(
	AxisDbConn        *conn,
	AxisImportTarget  *target,
	GError           **error
);

AxisImportTarget *
axis_import_target_new(void);

/* The library file ids of "12,40" (others left out), for @grab_ticked; an
 * empty array for %NULL. */
GArray *
axis_import_file_ids(const gchar *list);

void
axis_import_target_free(AxisImportTarget *target);

G_DEFINE_AUTOPTR_CLEANUP_FUNC(AxisImportTarget, axis_import_target_free)

/**
 * AxisImportLinked:
 *
 * What the owner records when its title's file is in the library, inside
 * the import's own transaction.
 */
/**
 * AxisImportUnit:
 *
 * What one video file of a download holds, as an owner that imports file
 * by file (match()) reads it: one episode of a series, or several (a double
 * episode).  The core names and places the file from it, decides its
 * quality against @existing, and hands it back to link().
 *
 * @season: the season's number (0: specials)
 * @episodes: the episodes' numbers in the season, @n_episodes of them
 * @label: "S01E02", "S01E02-E03": for the pages and the history
 * @episode_title: (nullable): the first episode's title, for the name
 * @air_date: (nullable): "YYYY-MM-DD", for the name's airdate token
 * @runtime_minutes: what the file should run (their sum), 0 not known
 * @existing: (element-type AxisImportExisting): the files of these
 *   episodes in the library now (an upgrade replaces them)
 * @by_hand: every episode it holds is one a grab with the profile set aside
 *   claimed (the target's @grab_set_aside): only then is the profile set
 *   aside for this file
 * @note: (nullable): what its record says besides ("its name also says
 *   S01E06, which the series' data does not have")
 * @beside: (nullable): its episodes whose files stay beside the new file,
 *   in words ("S01E63"): a one-click grab of a release that also holds an
 *   episode with no file recorded files that stay, and such a grab replaces
 *   nothing at all (grab-fills-missing-episode).  The owner leaves every
 *   file of the unit's episodes out of @existing, so that nothing decides
 *   against it, retires it or records it as replaced; once the file is
 *   placed, the import says that each of these episodes has two files now,
 *   and that the Duplicates page lists them
 * @owner_data: (nullable): the owner's own (its episodes' ids)
 * @owner_free: (nullable): frees @owner_data
 */
typedef struct
{
	gint            season;
	gint            episodes[AXIS_IMPORT_EPISODES_MAX];
	guint           n_episodes;
	gchar          *label;
	gchar          *episode_title;
	gchar          *air_date;
	gint            runtime_minutes;
	GPtrArray      *existing;
	gboolean        by_hand;
	gchar          *note;
	gchar          *beside;
	gpointer        owner_data;
	GDestroyNotify  owner_free;
	/* An album's track (an owner with album_decide(); add-music-module): the
	 * folders it is filed in, each one name the owner made safe from the
	 * album's metadata, never from the download (@album_artist in the
	 * album's Music folder, @album_folder in it, and (nullable) @album_disc
	 * in that), and its file's name with its extension (@album_file).
	 * @album_artist may be a path of names ("Rock/Bo Sample", a person's
	 * own folder of the album, stage 4), each checked as one name.  The
	 * core places the file at exactly these names, never over a file.
	 * @album_beside (stage 4): the folder of @album_artist and @album_folder
	 * is a person's own, which a person said to file beside: the run opens
	 * it as it is and never makes it (nor a folder on the way), and holds
	 * the import when it is not there, holds none of the songs the owner
	 * counted in it, or a folder of the target's @album_person_dirs is not
	 * there or holds an audio file the owner did not count. */
	gchar          *album_artist;
	gchar          *album_folder;
	gchar          *album_disc;
	gchar          *album_file;
	gboolean        album_beside;
	/* The owner writes this track's tags as it is placed (its album_tag();
	 * add-music-module, stage 1c's tags): the file placed is then the one
	 * album_tag() wrote, a copy, when it says yes, and the download's file as
	 * it came when it says no. */
	gboolean        album_tags;
} AxisImportUnit;

AxisImportUnit *
axis_import_unit_new(void);

void
axis_import_unit_free(AxisImportUnit *unit);

/* Whether two units hold an episode in common. */
gboolean
axis_import_unit_overlaps(
	const AxisImportUnit *a,
	const AxisImportUnit *b
);

/**
 * AxisImportLinked:
 * @unit: (nullable): for an owner that imports file by file, what this file
 *   holds (%NULL for a film)
 */
typedef struct
{
	gint64                import_id;
	gint64                library_file_id;
	AxisQuality           quality;
	const gchar          *quality_text;
	const gchar          *release_name;
	const gchar          *mode;
	gboolean              upgrade;
	const gchar          *user;
	const AxisImportUnit *unit;
	/* (nullable) "assigned": a person assigned this file by hand, @hand_by:
	 * the link is theirs (hand_how, hand_by, hand_at) and kept by hand. */
	const gchar          *hand_how;
	const gchar          *hand_by;
	/* (nullable) A link put back as it was (by-hand): when the hand made it
	 * (a timestamp as the database prints it; %NULL: now), and its kept_how
	 * ("brought" for a link brought over; %NULL otherwise). */
	const gchar          *hand_at;
	const gchar          *kept_how;
	/* A book's file (add-books-module): (nullable) what it said of itself
	 * when its run read it (%NULL for a run taken up after the file was
	 * given its name), its format, and (nullable) the SHA-256 of the file
	 * that was read, in hex. */
	const AxisBookFile   *book;
	AxisBookFormat        book_format;
	const gchar          *book_sha256;
	/* A book handed to an ingest folder (add-books-module, stage 2; then
	 * @library_file_id is 0, and @book is %NULL): (nullable) the name it was
	 * given at the top of the library folder @handed_root_id (bytes), its
	 * inode and size, the folder's volume and its place there and name as
	 * they are now (@handed_volume_id, @handed_folder, @handed_folder_name),
	 * and @book_sha256 that of the copy handed over.  %NULL for a file filed
	 * in a folder Axis keeps. */
	const gchar          *handed_name;
	gint64                handed_root_id;
	gint64                handed_volume_id;
	const gchar          *handed_folder;
	const gchar          *handed_folder_name;
	guint64               handed_inode;
	guint64               handed_size;
	/* An album's track whose tags its unit asked for (@unit's album_tags):
	 * whether the file placed is the one album_tag() wrote (@tagged), else
	 * (nullable) why the download's file was placed as it came (@untagged,
	 * a sentence). */
	gboolean              tagged;
	const gchar          *untagged;
} AxisImportLinked;

/**
 * AxisImportAlbumFile:
 * @position: its place among the download's files, as the import's rows
 *   number them
 * @kind: %AXIS_IMPORT_FILE_AUDIO for an audio file; the others as the walk
 *   gives them (an archive, a cue sheet among OTHER)
 * @dir, @name: (not nullable): the folder it is in (relative to the
 *   download, "" for its top) and its name, as text for reading only: the
 *   owner never builds a path or a name from them
 * @size: its size in bytes
 * @probed, @probe_ok, @probe_text: an audio file's probe: whether it was
 *   asked (at most %AXIS_IMPORT_MAX_FILES of them are), whether it read the
 *   file, and the probe's error when it did not
 * @media: (nullable): what the probe read of it, its tags among it
 *
 * One file of a download as the run of an album shows it to its owner's
 * album_decide(): borrowed, for the call only.
 */
typedef struct
{
	gint                  position;
	AxisImportFileKind    kind;
	const gchar          *dir;
	const gchar          *name;
	guint64               size;
	gboolean              probed;
	gboolean              probe_ok;
	const gchar          *probe_text;
	const AxisMediaInfo  *media;
} AxisImportAlbumFile;

/**
 * AxisImportAlbumOutcome:
 * @AXIS_IMPORT_ALBUM_TAKE: the files of the verdict's @tracks are filed
 * @AXIS_IMPORT_ALBUM_HOLD: a person decides: the import is blocked with the
 *   verdict's @code, which "Import anyway" overrides (the owner is asked
 *   again with it among the overrides), and its @text
 * @AXIS_IMPORT_ALBUM_REFUSE: nothing is filed, and the import ends
 *   dismissed with the reason "refused" and the verdict's @text; the
 *   acquisition layer's follow-up puts the grab's release on the album's
 *   blocklist, closes the grab and looks for the next best
 *   (axis-acquire-follow.c, handle_refused())
 * @AXIS_IMPORT_ALBUM_BLOCK: nothing can be filed, and nothing can be
 *   imported anyway: blocked with @code and @text for a person to dismiss
 */
typedef enum
{
	AXIS_IMPORT_ALBUM_TAKE,
	AXIS_IMPORT_ALBUM_HOLD,
	AXIS_IMPORT_ALBUM_REFUSE,
	AXIS_IMPORT_ALBUM_BLOCK
} AxisImportAlbumOutcome;

/* One file to file: the file's @position, and (owned) what it is: its label
 * ("03 Example Light"), its names (the unit's album_* members), and the
 * owner's own (its track) for link(); (nullable) its format in words
 * ("FLAC"), the import's quality text. */
typedef struct
{
	gint            position;
	AxisImportUnit *unit;
	gchar          *quality_text;
} AxisImportAlbumTrack;

void
axis_import_album_track_free(AxisImportAlbumTrack *track);

/**
 * AxisImportAlbumVerdict:
 * @outcome: what becomes of the download
 * @code: (nullable): static: the block's code (a hold's is overridable)
 * @text: (nullable): what the import says, in sentences
 * @record: (nullable): with %AXIS_IMPORT_ALBUM_TAKE, what the match was,
 *   in one sentence for the import's record ("Matched to the release of
 *   2019 on CD (12 tracks) ...")
 * @tracks: (element-type AxisImportAlbumTrack): with
 *   %AXIS_IMPORT_ALBUM_TAKE, the files to file, at least one
 * @left: audio files left in the download (songs the album has already)
 * @no_block: with %AXIS_IMPORT_ALBUM_REFUSE: the follow-up does not put the
 *   release on the blocklist (own_refusal()), which the import then says
 */
typedef struct
{
	AxisImportAlbumOutcome  outcome;
	const gchar            *code;
	gchar                  *text;
	gchar                  *record;
	GPtrArray              *tracks;
	guint                   left;
	gboolean                no_block;
} AxisImportAlbumVerdict;

/**
 * AxisImportReplaceOffer:
 * @label: what the button says
 * @href: (nullable): the page that says what replacing does, and asks; %NULL
 *   when it cannot be done
 * @text: what it does in a sentence, or why it cannot be done
 *
 * What an ended import's page says of replacing the title's files with the
 * download's (the owner's replace_offer()).
 */
typedef struct
{
	gchar *label;
	gchar *href;
	gchar *text;
} AxisImportReplaceOffer;

void
axis_import_replace_offer_free(AxisImportReplaceOffer *offer);

G_DEFINE_AUTOPTR_CLEANUP_FUNC(AxisImportReplaceOffer, axis_import_replace_offer_free)

void
axis_import_album_verdict_init(AxisImportAlbumVerdict *verdict);

void
axis_import_album_verdict_clear(AxisImportAlbumVerdict *verdict);

/* The facts axis_import_album_media_json() kept, as a probe's answer
 * (status "ok"), or %NULL when @json is not such an object. */
AxisMediaInfo *
axis_import_album_media_read(const gchar *json);

/* One title a person can choose, for a manual import or "assign to another". */
typedef struct
{
	gint64  owner_id;
	gchar  *label;
} AxisImportChoice;

void
axis_import_choice_free(AxisImportChoice *choice);

/**
 * AxisImportOwnerInfo:
 * @module: the module's id ("movies"), as import.module stores it
 * @noun: what its titles are ("film")
 * @resolve: who the import is for: by the grab of @download_id when
 *   @owner_id is 0, or the title @owner_id a person chose (then
 *   @download_id may be 0).  %TRUE with *@target %NULL and *@problem when
 *   there is no such title or grab; %FALSE only for a database error.
 * @name_matches: whether a name the release parser read is the title
 *   (%FALSE with *@reason when it reads as another)
 * @link: in the import's transaction: the file is the title's now (and
 *   the grab, if any, is closed)
 * @note: in the caller's transaction: the title's history gains an event
 *   ("imported", "upgraded", "import_blocked", "import_waiting",
 *   "import_action")
 * @dismissed: in the caller's transaction: a person dismissed the import;
 *   the grab, if any, is closed
 * @list: the titles a person can choose
 * @match: (nullable) an owner whose downloads hold several files, each its
 *   own (a series' episodes): what the video file @file_name, its name read
 *   as @parsed, holds.  *@unit when it is to be imported; else *@reason (it
 *   names another series, an episode the series' data does not have, one
 *   that is not wanted).  Pure: no database, no file.  With it, every video
 *   file of a download is imported for itself (see "Imports file by file"
 *   in axis-import-run.c).
 * @finished: (nullable) in the import's last transaction, for an owner with
 *   @match: @complete when every file it was to import is in the library
 *   (the grab is done with); %FALSE when it ended partly imported
 * @stuck: (nullable) on @conn, when the import was just blocked because no
 *   file in the download can be taken ("nothing_wanted", "no_video",
 *   "archive": @code, @text) and nothing can be imported anyway: an owner
 *   whose grab a person chose by hand lets go of what it claimed, and says
 *   so in the title's history
 * @assign_read: (nullable) for an owner with @match: what a person wrote
 *   that a file holds ("S01E03 S01E04"), as the owner's ids of it (its
 *   episodes'), in *@ids (gint64).  %FALSE with *@problem when it cannot be
 *   read or the title has no such thing.  Pure.
 * @assigned: (nullable) for an owner with @match: the unit of the ids a
 *   person assigned to a file (its @by_hand set), instead of match().
 *   %FALSE with *@reason when they are not the title's any more.  Pure.
 * @assign_lock: (nullable) in the transaction that records an assignment by
 *   hand, before the title is read: the title @owner_id is locked
 * @assign_claimed: (nullable) in that transaction: *@problem when a grab
 *   other than the import's own is open for what was assigned (@ids: every
 *   assigned file's; empty for a title that is one file)
 * @dup_list: (nullable) on @conn: the owner's titles that hold more than
 *   one linked video file that is present, each as an AxisImportDupGroup
 *   appended to @groups (a movie; an episode, never one the numbering
 *   lacks), for the title @owner_id or, with 0, for all of them.  The owner
 *   fills what it knows (the title, its profile, each file and how it was
 *   linked, and a file it would never let go: AxisImportDupFile.held); the
 *   core fills the rest (see "Duplicates" below).
 * @dup_guard: (nullable) in the caller's transaction, before a group's
 *   files are judged or removed: the title @owner_id is locked, and
 *   *@refusal says why nothing of its group @item_id (0 for a movie, an
 *   episode's id) may be removed now (a grab of it is open).  With @remove
 *   (library file ids, nullable) and @others: the rows that link the files
 *   of @remove and the files that would stay are locked (FOR UPDATE), so
 *   that none is linked elsewhere, or unlinked, between the look and the
 *   removal (the retirement deletes the links of @remove's files on this
 *   very connection, which does not wait on its own lock), and *@refusal
 *   says so when a file of @remove is no longer linked to the group, read
 *   under that lock: it may be another title's file by now.  Then one
 *   AxisImportDupGroup is appended to @others for the movie, or for each
 *   episode that a file of @remove holds, the group's own among them (its
 *   @label: "the movie", "S01E02"), with the present video files that would
 *   still be linked to it, read under that lock (their place, inode, size
 *   and probe; none when it would be left with nothing).  The layer decides
 *   whether one of them is a file that can stay: the owner never judges that
 *   from the index alone.
 */
typedef struct _AxisImportDupGroup AxisImportDupGroup;

/**
 * AxisImportFileLink:
 * @items: (element-type gint64): what of the title the file holds: the ids
 *   of its episodes, in the order of the data; empty for a movie
 * @quality: its quality as the link records it (%AXIS_QUALITY_UNKNOWN for
 *   none)
 * @release_name: (nullable): the release name the link records
 * @hand_how: (nullable): how a person made the link ("linked", "assigned",
 *   "forced", "brought"); %NULL for an import's or identification's
 * @hand_by: (nullable): who
 * @hand_at: (nullable): when, as the database prints it
 * @kept: the link is kept (kept by hand, or brought over)
 * @kept_how: (nullable): "brought" when it is kept because it was brought over
 *
 * How one file is linked to one title (the owner's file_link(), by-hand).
 */
typedef struct
{
	GArray      *items;
	AxisQuality  quality;
	gchar       *release_name;
	gchar       *hand_how;
	gchar       *hand_by;
	gchar       *hand_at;
	gboolean     kept;
	gchar       *kept_how;
} AxisImportFileLink;

AxisImportFileLink *
axis_import_file_link_new(void);

void
axis_import_file_link_free(AxisImportFileLink *link);

G_DEFINE_AUTOPTR_CLEANUP_FUNC(AxisImportFileLink, axis_import_file_link_free)

/**
 * AxisImportFileTitle:
 * @owner_id: the title the library file is a file of (a movie, a series); 0
 *   when the owner has no link to the file (the rest is then unset)
 * @item_id: what the owner's dup_guard() is asked with: 0 for a movie, an
 *   episode the file holds for a series; -1 when the file holds nothing the
 *   owner can lock (a series' file linked to no episode): nothing of it is
 *   then deleted
 * @title_id: its metadata title, 0 for none
 * @title_label: "Hearth (1995)", "Harbour Lights (2024)"
 * @label: what the file is a file of: "Hearth (1995)", "Harbour Lights (2024)
 *   S01E02-E03"
 * @href: (nullable): the title's page
 * @items: (element-type gint64): the episodes it holds that the series still
 *   has, in the order of the data; empty for a movie
 * @search_why: (nullable): why a person's Search now cannot be asked for it
 *   now, in one sentence; %NULL when it can
 * @stays: (nullable): for an owner whose title keeps another file, which
 *   one stays and what comes of the deletion, in one or two sentences (the
 *   review says it in place of a search to come); %NULL to say nothing
 * @kept_why: (nullable): why the owner never lets this file go from its
 *   page (the title's last file), in one sentence; %NULL when it may
 *
 * What one library file is a file of, for its page (file-delete-and-replace):
 * the owner's file_title() fills it.
 */
typedef struct
{
	gint64   owner_id;
	gint64   item_id;
	gint64   title_id;
	gchar   *title_label;
	gchar   *label;
	gchar   *href;
	GArray  *items;
	gchar   *search_why;
	gchar   *stays;
	gchar   *kept_why;
} AxisImportFileTitle;

AxisImportFileTitle *
axis_import_file_title_new(void);

void
axis_import_file_title_free(AxisImportFileTitle *title);

G_DEFINE_AUTOPTR_CLEANUP_FUNC(AxisImportFileTitle, axis_import_file_title_free)

/**
 * AxisImportBlockState:
 * @has_grab: a grab of Axis's brought the download (a release that could be
 *   blocked); without one the other members are not set
 * @blocked: the grab's release is on the title's blocklist now
 * @reason: (nullable): why it is ("blocked": a person; "given_up"; "fake";
 *   other: a failed download)
 * @by: (nullable): who put it there
 * @since_us: when
 *
 * Whether the release of an import's grab is on the title's blocklist.
 */
typedef struct
{
	gboolean  has_grab;
	gboolean  blocked;
	gchar    *reason;
	gchar    *by;
	gint64    since_us;
} AxisImportBlockState;

void
axis_import_block_state_clear(AxisImportBlockState *state);

typedef struct
{
	const gchar *module;
	const gchar *noun;
	gboolean   (*resolve)(gpointer data, AxisDbConn *conn, gint64 download_id, gint64 owner_id,
	                      AxisImportTarget **target, gchar **problem, GError **error);
	gboolean   (*name_matches)(gpointer data, const AxisImportTarget *target, const AxisRelease *parsed,
	                           gchar **reason);
	gboolean   (*link)(gpointer data, AxisDbConn *conn, const AxisImportTarget *target, const AxisImportLinked *linked,
	                   GError **error);
	gboolean   (*note)(gpointer data, AxisDbConn *conn, const AxisImportTarget *target, const gchar *kind,
	                   const gchar *text, const gchar *user, GError **error);
	gboolean   (*dismissed)(gpointer data, AxisDbConn *conn, const AxisImportTarget *target, const gchar *user,
	                        GError **error);
	gboolean   (*list)(gpointer data, AxisDbConn *conn, GPtrArray **choices, GError **error);
	gboolean   (*match)(gpointer data, const AxisImportTarget *target, const AxisRelease *parsed,
	                    const gchar *file_name, AxisImportUnit **unit, gchar **reason);
	gboolean   (*finished)(gpointer data, AxisDbConn *conn, const AxisImportTarget *target, gboolean complete,
	                       GError **error);
	gboolean   (*stuck)(gpointer data, AxisDbConn *conn, const AxisImportTarget *target, const gchar *code,
	                    const gchar *text, GError **error);
	gboolean   (*assign_read)(gpointer data, const AxisImportTarget *target, const gchar *said, GArray **ids,
	                          gchar **problem);
	gboolean   (*assigned)(gpointer data, const AxisImportTarget *target, const GArray *ids, AxisImportUnit **unit,
	                       gchar **reason);
	gboolean   (*assign_lock)(gpointer data, AxisDbConn *conn, gint64 owner_id, GError **error);
	gboolean   (*assign_claimed)(gpointer data, AxisDbConn *conn, const AxisImportTarget *target, const GArray *ids,
	                             gchar **problem, GError **error);
	gboolean   (*dup_list)(gpointer data, AxisDbConn *conn, gint64 owner_id, GPtrArray *groups, GError **error);
	gboolean   (*dup_guard)(gpointer data, AxisDbConn *conn, gint64 owner_id, gint64 item_id, const GArray *remove,
	                        GPtrArray *others, gchar **refusal, GError **error);
	/* (nullable; the last member, so that an owner that does not name it has
	 * none) In the caller's transaction: a person asked for the import's
	 * download to be deleted ("Delete this download").  The grab, if any, is
	 * closed with the reason "deleted" and no removal of its own (the import
	 * module asks the client, after judging the place), the title's history
	 * says who deleted it, and with @block the release is on the title's
	 * blocklist as blocked by that person, and the next best is searched for
	 * (a search is queued only with @block).  An owner
	 * without it is told dismissed(). */
	gboolean   (*download_deleted)(gpointer data, AxisDbConn *conn, const AxisImportTarget *target, const gchar *user,
	                               gboolean block, GError **error);
	/* (nullable; after download_deleted, so that an owner that names neither
	 * has none) On @conn: how the library file @file_id is linked to the
	 * title @owner_id (by-hand): *@link, or %NULL when it is not linked to
	 * it.  What a file renamed to match its link is named after, and what a
	 * duplicate removed by hand is linked to again when it is put back. */
	gboolean   (*file_link)(gpointer data, AxisDbConn *conn, gint64 owner_id, gint64 file_id,
	                        AxisImportFileLink **link, GError **error);
	/* (nullable; after file_link, so that an owner that names none of these
	 * has none; file-delete-and-replace) On @conn: what the library file
	 * @file_id is a file of, into @title (its @owner_id stays 0 when it is not
	 * the owner's), with whether a person's Search now can be asked for it
	 * now.  Reads only. */
	gboolean   (*file_title)(gpointer data, AxisDbConn *conn, gint64 file_id, AxisImportFileTitle *title,
	                         GError **error);
	/* (nullable) A person's Search now for the title @owner_id (@items: the
	 * episodes, none for a movie), by the very path the title's page takes:
	 * nothing new while such a search is in hand or ended a moment ago.
	 * *@said: what came of it, in one sentence.  Blocks on the database; call
	 * it with no transaction of the title open. */
	gboolean   (*search_now)(gpointer data, gint64 owner_id, const GArray *items, const gchar *user, gchar **said,
	                         GError **error);
	/* (nullable; the last member, so that an owner that does not name it has
	 * none; series-existing-folder, movies-existing-folder) On @conn, by an
	 * import's run only, after resolve() and once the run holds the title (no
	 * other import of it runs): the title's own folder on disk, into
	 * @target's @folder_root_id, @folder, @folder_from, @folder_files,
	 * @folder_others, @folder_places, @folder_capped, @folder_seasons,
	 * @folder_refused and @folder_shared (see #AxisImportTarget).  When
	 * @folder is set on entry (an import whose earlier runs placed files
	 * already: the folder they used, in @folder_root_id), that folder is kept
	 * whatever the files say, and only its counts and the folders in it that
	 * hold a season are given.  An owner without it imports into the folder
	 * Axis names, as before.  Reads only. */
	gboolean   (*own_folder)(gpointer data, AxisDbConn *conn, AxisImportTarget *target, GError **error);
	/* (nullable; the last member, so that an owner that does not name it has
	 * none; add-books-module) An owner whose titles are books: its imports
	 * are runs of a book (axis-import-book.c).  Each takes one file of the
	 * download, of the first format of the target's @book_formats that it
	 * holds, reads it from inside (import/axis-book-file.h) and places it at
	 * the target's names, never over another file and never when the book
	 * has a file already (its @existing, which resolve() gives again once
	 * the run holds the book; the owner's link() refuses a second file as a
	 * last line); no probe, runtime or sample rule.  Into an ingest folder
	 * (a root of %AXIS_ROOT_MODE_HANDOVER, stage 2) it is handed over
	 * instead: a verified copy in the work area of the folder's volume,
	 * renamed into the folder's top in one step, linked with the
	 * AxisImportLinked's @handed_name, never while the target's
	 * @book_handed is set (unless a person imported anyway a book whose
	 * hand-over was taken).  A placed file that its
	 * link() refuses is never left running: the import waits a few times for
	 * what may pass, then is blocked for a person with where the file is,
	 * nothing deleted.  This says whether what the file says of itself
	 * (@said, read) is the book: %TRUE
	 * when it may be; %FALSE with *@contradiction, what the file says and
	 * what the book is, in sentences, when it is another book (a person may
	 * import it anyway).  Reads the store only (whose an ISBN is), on a
	 * connection of its own. */
	gboolean   (*book_judge)(gpointer data, const AxisImportTarget *target, const AxisBookFile *said,
	                         gchar **contradiction);
	/* (nullable; the last member, so that an owner that does not name it has
	 * none; import-block-delete-clear) On @conn: whether the release of the
	 * target's grab is on the title's blocklist, into @state (its
	 * @has_grab is set by the caller).  Reads only. */
	gboolean   (*block_state)(gpointer data, AxisDbConn *conn, const AxisImportTarget *target,
	                          AxisImportBlockState *state, GError **error);
	/* (nullable; the last member, so that an owner that does not name it has
	 * none; add-music-module) An owner whose titles are albums: its imports
	 * are runs of an album (axis-import-album.c).  The run walks the download
	 * as every run does, without following links or unpacking archives,
	 * probes its audio files (at most %AXIS_IMPORT_MAX_FILES), and asks this
	 * what becomes of them, the whole download at once: @files, @n_files of
	 * them, and @overrides, the codes a person overrode (nullable).  The
	 * files it takes are placed file by file as a series' are, each in its
	 * folders at its names (#AxisImportUnit), through the volume write layer
	 * and never over another file, and handed to link() one by one;
	 * finished() ends it.  Pure: no database, no file. */
	void       (*album_decide)(gpointer data, const AxisImportTarget *target, const AxisImportAlbumFile *files,
	                           guint n_files, gchar **overrides, AxisImportAlbumVerdict *verdict);
	/* (nullable; the last member; add-music-module, stage 1c's tags) For a
	 * unit whose @album_tags is set: writes its track anew with the owner's
	 * tags, reading @source (the download's file, open for reading, at its
	 * start) and writing @out (the track's temporary file in its folder in the
	 * library, new and empty, open for reading and writing), and proves what
	 * it wrote.  %TRUE: @out is the file to place, *@proven fstat() of it
	 * as it was proven, and *@proven_sum the SHA-256 (hexadecimal) of the
	 * bytes it proved, which the volume layer's reading back must find.
	 * %FALSE with *@why (a sentence): the download's file is placed as it
	 * came, and @why is told to link().  @cancellable (nullable): the
	 * import's, cancelled when the job is stopped (Axis shutting down): the
	 * write stops then.  Never writes anything but @out, never the
	 * database.  Blocks: called on the import's own thread. */
	gboolean   (*album_tag)(gpointer data, const AxisImportTarget *target, const AxisImportUnit *unit, gint source,
	                        gint out, GCancellable *cancellable, struct stat *proven, gchar **proven_sum,
	                        gchar **why);
	/* (nullable; the last member, so that an owner that does not name it has
	 * none; add-music-module, stage 6) On @conn, in a transaction of the
	 * run's, once the run holds the title (its state "running" is committed)
	 * and before it reads or changes anything on a disk: whether other work
	 * of the owner's on the title's files goes on, which the import waits
	 * for.  *@code (transfer none, a constant) and *@text say what, and the
	 * import is looked at again after *@after_s seconds, the wait not counted
	 * as a try; *@code %NULL: it goes on.  The owner takes the row lock under
	 * which that other work begins, and that work looks for a running import
	 * under it: so one of the two sees the other.  The lock ends with the
	 * call.  A lock that is not had in time (%AXIS_DB_ERROR_LOCK_TIMEOUT) is a
	 * wait of a minute, "title_in_use", also not counted. */
	gboolean   (*wait_first)(gpointer data, AxisDbConn *conn, const AxisImportTarget *target, const gchar **code,
	                         gchar **text, gint64 *after_s, GError **error);
	/* (nullable; the last member, so that an owner that does not name it has
	 * none; add-music-module, task 8.15) For the page of the ended import
	 * @import_id: whether its files may take the place of the title's own
	 * (*@offer, transfer full; %NULL: nothing to say of it).  Reads only, on
	 * connections of its own, and looks at the files on their disk. */
	gboolean   (*replace_offer)(gpointer data, gint64 import_id, AxisImportReplaceOffer **offer, GError **error);
} AxisImportOwnerInfo;

/* ── The layer ──────────────────────────────────────────────────── */

typedef struct _AxisImport AxisImport;

/**
 * axis_import_block_state:
 * @import_id: the import
 * @state: (out caller-allocates): cleared by the caller
 *
 * Reads only: whether the import came from a grab, and whether that grab's
 * release is on the title's blocklist (by the match a search makes).  An
 * import with no grab (a folder a person chose) has no @has_grab.  Fails
 * with %AXIS_IMPORT_ERROR_NOT_FOUND for no such import.
 */
gboolean
axis_import_block_state(
	AxisImport            *self,
	gint64                 import_id,
	AxisImportBlockState  *state,
	GError               **error
);

/**
 * axis_import_new:
 * @pool: the database, which must outlive the layer
 * @settings: (nullable): the settings store (%NULL: the defaults, and storage
 *   read-only, as without a store)
 * @storage, @downloads, @probe: the layers it joins
 *
 * Returns: (transfer full): the layer, reference counted
 */
AxisImport *
axis_import_new(
	AxisDbPool    *pool,
	AxisSettings  *settings,
	AxisStorage   *storage,
	AxisDownloads *downloads,
	AxisProbe     *probe
);

AxisImport *
axis_import_ref(AxisImport *self);

void
axis_import_unref(AxisImport *self);

G_DEFINE_AUTOPTR_CLEANUP_FUNC(AxisImport, axis_import_unref)

/* The module's settings, ended by an entry whose key is %NULL. */
const AxisSettingInfo *
axis_import_get_setting_table(void);

/* Main thread, before the layer is used; @info and @data must outlive it. */
void
axis_import_add_owner(
	AxisImport                *self,
	const AxisImportOwnerInfo *info,
	gpointer                   data
);

/* Whether an owner of @module ("tv") was added: its titles can be imported. */
gboolean
axis_import_has_owner(
	AxisImport  *self,
	const gchar *module
);

AxisStorage *
axis_import_get_storage(AxisImport *self);

AxisDbPool *
axis_import_get_pool(AxisImport *self);

/* ── Asking for imports ─────────────────────────────────────────── */

/**
 * axis_import_request:
 * @conn: a connection (in the caller's transaction or not)
 * @module: the owner of the download (download.module)
 * @download_id: a completed download
 * @import_id: (out) (optional): its open import
 * @created: (out) (optional): whether the import is new
 *
 * Opens an import for a completed download unless one is open (or it was
 * imported or dismissed already), and queues its job when it is waiting and
 * due.  What the movies module's follow-up calls for each completed grab,
 * every minute: an import that waits (storage read-only, a volume offline, a
 * probe to retry) is looked at again this way.
 */
gboolean
axis_import_request(
	AxisImport   *self,
	AxisDbConn   *conn,
	const gchar  *module,
	gint64        download_id,
	gint64       *import_id,
	gboolean     *created,
	GError      **error
);

/**
 * axis_import_requeue_due:
 * @queued: (out) (optional): how many imports were looked at
 *
 * Queues the job of every import that waits and is due (a manual import,
 * or one whose grab is closed, has no follow-up of its own to look at it
 * again), and of every import left 'running' for ten minutes (a job that
 * gave up; the next run carries on from what is on disk).  A job that is
 * queued or running already is not queued twice.  What the movies module's
 * follow-up calls every minute.
 */
gboolean
axis_import_requeue_due(
	AxisImport  *self,
	AxisDbConn  *conn,
	guint       *queued,
	GError     **error
);

/**
 * AxisImportReport:
 * @state: the import's state afterwards ("waiting", "blocked", "imported",
 *   ...), static
 * @reason: (nullable): its reason code, static
 * @placed: files placed by this run
 * @recycled: files retired into a recycle folder by this run
 */
typedef struct
{
	const gchar *state;
	const gchar *reason;
	guint        placed;
	guint        recycled;
} AxisImportReport;

/**
 * axis_import_run:
 * @context: (nullable): the job, for cancellation
 *
 * The job's work for one import (see the promises above).  Fails only for
 * a database error or cancellation, and when a step it was at cannot be
 * known (the job is tried again); everything else is the import's state.
 */
gboolean
axis_import_run(
	AxisImport        *self,
	gint64             import_id,
	AxisJobContext    *context,
	AxisImportReport  *report,
	GError           **error
);

/**
 * AxisImportCleanupReport:
 * @removed: recycled files removed after their retention
 * @gone: recorded files no longer there
 * @changed: places where something else is now (left alone)
 * @temporaries: temporary files left by a job that died, removed
 * @kept: temporary files kept (the only copy of something), recorded
 * @removals: downloads removed from their clients
 * @folders: leftover folders of downloads removed after their import
 * @moved: download files deleted after a move across volumes copied them
 * @files_gone: downloads whose files something else deleted before their
 *   import (the import ended so), or after it while they seeded (recorded)
 * @recovered: recycle rows with no import that were left "moving" (a
 *   duplicate removed by hand whose record was cut short), finished or
 *   forgotten; and (by-hand) the records of a rename to match a link and of
 *   a duplicate put back that were cut short, finished or forgotten
 */
typedef struct
{
	guint removed;
	guint gone;
	guint changed;
	guint temporaries;
	guint kept;
	guint removals;
	guint folders;
	guint moved;
	guint files_gone;
	guint recovered;
} AxisImportCleanupReport;

/* ── Leftovers in the clients' folders for Axis ─────────────────── */

/* At most this many entries of one client's folder are shown, at most this
 * many counted, and a folder's size is added up over at most this many
 * names. */
#define AXIS_IMPORT_LEFTOVERS_SHOWN      200
#define AXIS_IMPORT_LEFTOVERS_COUNTED    10000
#define AXIS_IMPORT_LEFTOVER_SIZE_NAMES  2000
/* The entries after the first %AXIS_IMPORT_LEFTOVERS_SHOWN are looked into
 * over at most this many names in all, for the totals of the actions on
 * every leftover (a folder past it is counted with its size not known). */
#define AXIS_IMPORT_LEFTOVERS_SIZE_BUDGET 100000

/**
 * AxisImportLeftover:
 * @name: its name, for the page (text)
 * @stored: its name in the stored form, what a deletion posts
 * @folder: a folder (else a file)
 * @inode: its inode (a deletion must find this very one)
 * @size_bytes: what it holds (a folder's over at most
 *   %AXIS_IMPORT_LEFTOVER_SIZE_NAMES names; @size_partial then)
 * @modified_us: its modification time
 * @deletable: Axis's rules let a person delete it now
 * @why: (nullable) when not, why
 * @empty: a folder with nothing in it at all, not even an empty folder
 *   (looked at when listed with detail)
 *
 * One entry of a client's folder for Axis that no download Axis follows and
 * no import still open accounts for.
 */
typedef struct
{
	gchar    *name;
	gchar    *stored;
	gboolean  folder;
	guint64   inode;
	guint64   size_bytes;
	gboolean  size_partial;
	gint64    modified_us;
	gboolean  deletable;
	gchar    *why;
	gboolean  empty;
} AxisImportLeftover;

void
axis_import_leftover_free(AxisImportLeftover *entry);

/**
 * AxisImportLeftoverFolder:
 * @client_id, @client_name: the client
 * @folder: (nullable) its folder for Axis, as it names it
 * @volume_name: (nullable) the volume that folder is on
 * @problem: (nullable) why it cannot be looked in (no folder of Axis's own,
 *   not mapped, inside the library, the volume offline, ...)
 * @entries: (element-type AxisImportLeftover) by name, at most
 *   %AXIS_IMPORT_LEFTOVERS_SHOWN
 * @n_total: the entries not accounted for that a person can act on (what
 *   Axis would let go, storage allowing), counted up to
 *   %AXIS_IMPORT_LEFTOVERS_COUNTED with @n_kept (@more: there are more); the
 *   count the Downloads page and the dashboard show
 * @n_kept: the entries not accounted for that are not offered: in use at the
 *   client or not to be told from what it has, or not Axis's to delete (a
 *   link, another filesystem, a library root)
 * @caution: (nullable) why nothing at all is offered for this client now
 *   (its list could not be had, was not whole, or held what Axis could not
 *   read)
 * @n_deletable: (with detail) of every entry counted, not only those in
 *   @entries, those Axis's rules let a person delete now (each looked at as
 *   an entry of @entries is)
 * @n_empty: of those, the empty folders (see #AxisImportLeftover)
 * @bytes_deletable: what those hold (@bytes_partial: at least that much: a
 *   folder was added up only in part, or not at all past
 *   %AXIS_IMPORT_LEFTOVERS_SIZE_BUDGET)
 * @volume_id, @rel_path: (when it could be looked in) the client's folder
 *   for Axis on its volume, what a review is bound to
 * @write_problem: (nullable) why nothing can be deleted now (read-only
 *   storage, a volume away or mounted read-only)
 * @reviewed_ns: (axis_import_leftovers_review() only) when the review began,
 *   on the clock the filesystem stamps with, in nanoseconds since the epoch:
 *   what a deletion of the review compares change times with
 */
typedef struct
{
	gint64     client_id;
	gchar     *client_name;
	gchar     *folder;
	gchar     *volume_name;
	gchar     *problem;
	GPtrArray *entries;
	guint      n_total;
	gboolean   more;
	guint      n_kept;
	gchar     *caution;
	guint      n_deletable;
	guint      n_empty;
	guint64    bytes_deletable;
	gboolean   bytes_partial;
	gint64     volume_id;
	gchar     *rel_path;
	gchar     *write_problem;
	gint64     reviewed_ns;
} AxisImportLeftoverFolder;

void
axis_import_leftover_folder_free(AxisImportLeftoverFolder *folder);

/**
 * axis_import_leftovers:
 * @client_id: one client, or 0 for every one
 * @detail: each entry looked at (its size, whether it may go); without, only
 *   counted
 * @folders: (out) (element-type AxisImportLeftoverFolder)
 *
 * What is in each client's folder for Axis that no download Axis follows and
 * no import still open accounts for (see axis-import-leftovers.c: only a
 * folder of Axis's own, through the client's mapping, never in the library,
 * through a read guard, never following a link, bounded).  Asks each client
 * where its folder for Axis is.  Records the count for the Downloads page and
 * the dashboard.  Nothing is deleted.
 */
gboolean
axis_import_leftovers(
	AxisImport  *self,
	gint64       client_id,
	gboolean     detail,
	GPtrArray  **folders,
	GError     **error
);

typedef enum
{
	AXIS_IMPORT_LEFTOVER_DELETED,
	AXIS_IMPORT_LEFTOVER_GONE,	/* it was not there any more */
	AXIS_IMPORT_LEFTOVER_CHANGED,	/* something else has its name now */
	AXIS_IMPORT_LEFTOVER_REFUSED	/* a rule, or the volume, refused */
} AxisImportLeftoverOutcome;

/**
 * AxisImportLeftoverWhy:
 * @AXIS_IMPORT_LEFTOVER_WHY_NONE: deleted, or gone
 * @AXIS_IMPORT_LEFTOVER_WHY_FOLDER: nothing in the client's folder may be
 *   deleted now: it cannot be looked in (it is not its own, not mapped, ...),
 *   the client cannot be asked or lists what Axis cannot read, a download is
 *   loose in it or has no place known yet, or it is not the folder a review
 *   was of
 * @AXIS_IMPORT_LEFTOVER_WHY_STORAGE: the volume cannot be written now
 *   (storage read-only, the volume offline or mounted read-only)
 * @AXIS_IMPORT_LEFTOVER_WHY_IN_USE: a download Axis follows or an import
 *   still open is in it or around it now
 * @AXIS_IMPORT_LEFTOVER_WHY_CLIENT: it may be what the client has now: a
 *   name the client gives a download it has not finished, or one that
 *   differs from a download's only by case or by how its letters are written
 * @AXIS_IMPORT_LEFTOVER_WHY_NOT_AXIS: not Axis's to delete: a symbolic link,
 *   another filesystem, not a file or a folder, a library root, or a folder
 *   too large or too deep for the removal
 * @AXIS_IMPORT_LEFTOVER_WHY_NOT_EMPTY: (empty folders only) not an empty
 *   folder now
 * @AXIS_IMPORT_LEFTOVER_WHY_CHANGED: something else has its name now, or it
 *   changed while Axis looked at it
 * @AXIS_IMPORT_LEFTOVER_WHY_FAILED: the system refused (it cannot be looked
 *   at, opened or removed), or a folder was deleted only in part
 * @AXIS_IMPORT_LEFTOVER_WHY_N: the number of the above
 *
 * Why an entry was not deleted, by kind, for a page that groups them.
 */
typedef enum
{
	AXIS_IMPORT_LEFTOVER_WHY_NONE,
	AXIS_IMPORT_LEFTOVER_WHY_FOLDER,
	AXIS_IMPORT_LEFTOVER_WHY_STORAGE,
	AXIS_IMPORT_LEFTOVER_WHY_IN_USE,
	AXIS_IMPORT_LEFTOVER_WHY_CLIENT,
	AXIS_IMPORT_LEFTOVER_WHY_NOT_AXIS,
	AXIS_IMPORT_LEFTOVER_WHY_NOT_EMPTY,
	AXIS_IMPORT_LEFTOVER_WHY_CHANGED,
	AXIS_IMPORT_LEFTOVER_WHY_FAILED,
	AXIS_IMPORT_LEFTOVER_WHY_N
} AxisImportLeftoverWhy;

/**
 * axis_import_leftover_delete:
 * @stored: the entry's name in the stored form, as the list gave it
 * @inode: its inode, as the list gave it
 * @outcome: (out): what happened
 * @text: (out) (transfer full): the page's words for it
 *
 * The one deletion a person asks for on the Leftovers page: every rule of
 * the listing asked again, through a write guard (never while storage is
 * read-only or the volume is offline or mounted read-only), the entry being
 * the very inode listed, one name directly in the client's folder for Axis,
 * not a link, holding no library root; then the write layer's own removal of
 * a file or a whole folder.  Fails only for the database.  As
 * axis_import_leftover_delete_full() with a file or a whole folder, and any
 * folder of the client's.
 */
gboolean
axis_import_leftover_delete(
	AxisImport                  *self,
	gint64                       client_id,
	const gchar                 *stored,
	guint64                      inode,
	AxisImportLeftoverOutcome   *outcome,
	gchar                      **text,
	GError                     **error
);

/**
 * axis_import_leftover_delete_full:
 * @reviewed: the entry is one a person reviewed (a deletion of many); with
 *   it, @modified_us is the entry's modification time as the review saw it
 *   (0, the epoch, is a time too, and checked), and an entry changed since
 *   (a file written, a name added to or removed from a folder) is left,
 *   %AXIS_IMPORT_LEFTOVER_WHY_CHANGED
 * @reviewed_ns: when @reviewed, the time the review began; a file, or a
 *   folder or anything in it, with a change time at or after it is left
 *   (axis_volume_write_remove_folder_since())
 * @empty_only: delete the entry only when it is an empty folder, by the
 *   write layer's removal of an empty folder (one rmdir, which the system
 *   refuses for a folder that holds anything); else a file, or a folder with
 *   everything in it
 * @volume_id: with @rel_path, the client's folder for Axis a review was of:
 *   nothing is deleted when the client's folder is another one now; 0 and
 *   %NULL for any
 * @why: (out) (optional): when it was not deleted, why, by kind
 *
 * The one deletion of an entry, for the page's Delete and for each entry of
 * a deletion of many (axis_import_leftovers_delete_reviewed()): the client
 * and every other client whose mappings reach its folder asked again what
 * they have now, the folder's own blocks first (%AXIS_IMPORT_LEFTOVER_WHY_FOLDER),
 * then the entry's.
 */
gboolean
axis_import_leftover_delete_full(
	AxisImport                  *self,
	gint64                       client_id,
	const gchar                 *stored,
	guint64                      inode,
	gboolean                     reviewed,
	gint64                       modified_us,
	gint64                       reviewed_ns,
	gboolean                     empty_only,
	gint64                       volume_id,
	const gchar                 *rel_path,
	AxisImportLeftoverOutcome   *outcome,
	AxisImportLeftoverWhy       *why,
	gchar                      **text,
	GError                     **error
);

/**
 * axis_import_leftovers_review:
 * @empty_only: the empty folders only; else every entry that can be deleted
 * @folder: (out) (nullable): the client's folder as the list sees it now
 *   (its problem, its caution, its counts), with @entries every entry that a
 *   deletion of many would be asked to delete, by name, at most
 *   %AXIS_IMPORT_LEFTOVERS_COUNTED; %NULL when there is no such client
 *
 * What "Delete the empty folders" or "Delete every leftover that can be
 * deleted" would delete at @client_id now: the entries the list says may be
 * deleted (and, with @empty_only, are empty folders).  Deletes nothing and
 * records nothing.
 */
gboolean
axis_import_leftovers_review(
	AxisImport                 *self,
	gint64                      client_id,
	gboolean                    empty_only,
	AxisImportLeftoverFolder  **folder,
	GError                    **error
);

/* At most this many failures are kept by name in a report. */
#define AXIS_IMPORT_LEFTOVERS_FAILURES_KEPT 20

/**
 * AxisImportLeftoversReport:
 * @deleted: entries deleted
 * @deleted_bytes: what they held, as the review saw them (@deleted_partial:
 *   at least)
 * @gone: entries that were not there any more
 * @skipped: by #AxisImportLeftoverWhy, entries left
 * @skipped_first: by #AxisImportLeftoverWhy, (nullable) the words for the
 *   first entry left so
 * @failures: (element-type utf8) the first failures' words, at most
 *   %AXIS_IMPORT_LEFTOVERS_FAILURES_KEPT (all of them are counted in
 *   @skipped[%AXIS_IMPORT_LEFTOVER_WHY_FAILED])
 * @not_reached: entries reviewed that were not looked at: the run stopped
 *   (@stopped says why)
 * @stopped: (nullable) why the run stopped before its end: the folder's
 *   blocks, the volume, the time a run may take, the database
 * @stopped_why: the kind of @stopped (%AXIS_IMPORT_LEFTOVER_WHY_NONE for the
 *   time, Axis stopping, or the database)
 * @out_of_time: the run stopped at its deadline
 *
 * The words of @skipped_first and @stopped are the deletion's, without its
 * "Nothing was deleted: ".
 */
typedef struct
{
	guint                  deleted;
	guint64                deleted_bytes;
	gboolean               deleted_partial;
	guint                  gone;
	guint                  skipped[AXIS_IMPORT_LEFTOVER_WHY_N];
	gchar                 *skipped_first[AXIS_IMPORT_LEFTOVER_WHY_N];
	GPtrArray             *failures;
	guint                  not_reached;
	gchar                 *stopped;
	AxisImportLeftoverWhy  stopped_why;
	gboolean               out_of_time;
} AxisImportLeftoversReport;

void
axis_import_leftovers_report_clear(AxisImportLeftoversReport *report);

/**
 * axis_import_leftovers_delete_reviewed:
 * @reviewed: what axis_import_leftovers_review() gave for the review a
 *   person confirmed
 * @empty_only: as the review was made
 * @deadline_us: (monotonic) no entry is begun after it; 0 for none
 * @cancellable: (nullable): no entry is begun once it is cancelled
 * @report: (out caller-allocates): what happened (clear it with
 *   axis_import_leftovers_report_clear())
 *
 * Deletes the entries of @reviewed, and nothing else, one after another in
 * the order of the review, each through axis_import_leftover_delete_full()
 * (every rule asked again for that entry, the client asked again, the folder
 * bound to the one reviewed), with no transaction or lock held between them.
 * An entry a rule refuses is left and counted by why; the first refusal of
 * the folder's or the volume's stops the run there, and so do @deadline_us
 * and @cancellable.  Fails for nothing: a database error stops the run and is
 * said in @report.
 */
void
axis_import_leftovers_delete_reviewed(
	AxisImport                      *self,
	const AxisImportLeftoverFolder  *reviewed,
	gboolean                         empty_only,
	gint64                           deadline_us,
	GCancellable                    *cancellable,
	AxisImportLeftoversReport       *report
);

/* For tests: how long the cleanup's transaction for a file may be idle; 0: as it
 * is, an hour. */
void
axis_import_cleanup_test_idle_ms(guint ms);

/* The cleanup job's work (import.cleanup); @import_id 0 for everything due,
 * else only that import's recycled files that are due. */
gboolean
axis_import_run_cleanup(
	AxisImport               *self,
	gint64                    import_id,
	AxisImportCleanupReport  *report,
	GError                  **error
);

/* ── Acting (administrators) ────────────────────────────────────── */

/**
 * AxisImportAction:
 * @AXIS_IMPORT_ACT_ANYWAY: override the objections that can be overridden
 *   (name, runtime, quality, an unreadable file) and import
 * @AXIS_IMPORT_ACT_CHOOSE: the file at @position is the title's
 * @AXIS_IMPORT_ACT_ASSIGN: the download is another title's (@owner_id):
 *   this import is dismissed and a manual one opened for that title
 * @AXIS_IMPORT_ACT_DISMISS: give up on this import; the download stays
 *   where it is, at its client
 * @AXIS_IMPORT_ACT_RETRY: look again (after a failed placement, or once
 *   what blocked it was put right)
 */
typedef enum
{
	AXIS_IMPORT_ACT_ANYWAY,
	AXIS_IMPORT_ACT_CHOOSE,
	AXIS_IMPORT_ACT_ASSIGN,
	AXIS_IMPORT_ACT_DISMISS,
	AXIS_IMPORT_ACT_RETRY
} AxisImportAction;

/* "import_anyway", "choose_file", "assign", "dismiss", "retry" (posted,
 * stored). */
const gchar *
axis_import_action_name(AxisImportAction action);

gboolean
axis_import_action_from_name(
	const gchar      *name,
	AxisImportAction *action
);

/**
 * axis_import_act:
 * @user: who (recorded)
 * @new_import: (out) (optional): for assign, the import opened
 *
 * Refused with %AXIS_IMPORT_ERROR_REFUSED for an import that is not blocked
 * (dismiss and retry also take a waiting one), for "import anyway" when an
 * objection that cannot be overridden stands, and for a position that is
 * not a video of the import's.  The action is recorded, the title's history
 * gains it, and the import's job is queued.
 */
gboolean
axis_import_act(
	AxisImport        *self,
	gint64             import_id,
	AxisImportAction   action,
	gint               position,
	gint64             owner_id,
	const gchar       *user,
	gint64            *new_import,
	GError           **error
);

/* (Stage 4.)  The token axis_import_question_token() gives for the
 * question that an owner's block of @reason and @text becomes once the
 * import has stored it (its text made valid and cut as a block's is): so
 * that an owner can tell, when it decides again, whether what a person
 * answered is what it would ask now. */
gchar *
axis_import_held_token(
	const gchar *reason,
	const gchar *text
);

/* (add-music-module, stage 1c.)  The token of an import's question, its
 * reason and its words as a page shows them: what a confirmation posts back
 * to axis_import_act_on_question().  32 hexadecimal digits. */
gchar *
axis_import_question_token(
	const gchar *reason,
	const gchar *reason_text
);

/**
 * axis_import_act_on_question:
 * @question: the token of the question the person saw
 *   (axis_import_question_token())
 *
 * axis_import_act() of @action (without a position or an owner), only while
 * the import's reason and words are still those of @question, which is
 * looked at under the row's lock: otherwise nothing is written and the call
 * fails with %AXIS_IMPORT_ERROR_CHANGED.  A person's yes to one question
 * never answers another that came since.
 */
gboolean
axis_import_act_on_question(
	AxisImport        *self,
	gint64             import_id,
	AxisImportAction   action,
	const gchar       *question,
	const gchar       *user,
	GError           **error
);

/* ── Delete this download ───────────────────────────────────────── */

/**
 * AxisImportDeleteBy:
 * @AXIS_IMPORT_DELETE_BY_CLIENT: a torrent its client still has: the client
 *   deletes its files when Axis asks it to remove the torrent
 * @AXIS_IMPORT_DELETE_BY_AXIS_KEPT: a Usenet job: the client removes the job
 *   and keeps its folder, and Axis deletes the folder
 * @AXIS_IMPORT_DELETE_BY_AXIS_GONE: the client no longer has the download:
 *   Axis deletes what it left
 */
typedef enum
{
	AXIS_IMPORT_DELETE_BY_CLIENT,
	AXIS_IMPORT_DELETE_BY_AXIS_KEPT,
	AXIS_IMPORT_DELETE_BY_AXIS_GONE
} AxisImportDeleteBy;

/**
 * AxisImportDeletePreview:
 * @import_id, @title_label, @release_name, @module: the import
 * @state: its state now ("blocked", "waiting", "partial")
 * @allowed: every rule allows the deletion now
 * @refusal: (nullable): when not @allowed, the rule in words (a sentence)
 * @waits: the refusal is one that passes by itself (the client does not
 *   answer, the disk is offline or cannot be written, storage is read-only),
 *   not a rule that refuses for good
 * @gone: nothing is at the download's place any more (it is @allowed: the
 *   import is closed and the client asked, and nothing is left to delete)
 * @volume_name, @path: what would go: the place on its volume (@path shown
 *   as text, not the stored form)
 * @client_path: the place as the client names it
 * @file: it is one file, not a folder
 * @n_files, @bytes: the files in it and their total size
 * @by: who deletes them
 * @placed: (element-type utf8): the library places of the files this import
 *   already placed, which stay
 * @n_linked: how many of those are other names of files of the download
 *   (hard links): the names and their content stay
 * @has_grab: the download came from a grab (a release that can be blocked)
 * @block: with @has_grab, the state of the release on the blocklist now
 * @digest: what the confirmation showed, for the post to compare
 *
 * What "Delete this download" would do, for its confirmation page.
 */
typedef struct
{
	gint64              import_id;
	gchar              *title_label;
	gchar              *release_name;
	gchar              *module;
	gchar              *state;
	gboolean            allowed;
	gchar              *refusal;
	gboolean            waits;
	gboolean            gone;
	gchar              *volume_name;
	gchar              *path;
	gchar              *client_path;
	gboolean            file;
	guint               n_files;
	guint64             bytes;
	AxisImportDeleteBy  by;
	GPtrArray          *placed;
	guint               n_linked;
	gboolean            has_grab;
	AxisImportBlockState block;
	gchar              *digest;
} AxisImportDeletePreview;

void
axis_import_delete_preview_free(AxisImportDeletePreview *preview);

G_DEFINE_AUTOPTR_CLEANUP_FUNC(AxisImportDeletePreview, axis_import_delete_preview_free)

/**
 * axis_import_delete_preview:
 *
 * What deleting the download of import @import_id would do.  Nothing is
 * written, and nothing is asked of a client but what it has and where.  The
 * decision is the one the deletion makes (the first half of the removal of
 * a download's leftover, axis-import-folder.c).  Fails with
 * %AXIS_IMPORT_ERROR_NOT_FOUND for no such import, and with
 * %AXIS_IMPORT_ERROR_REFUSED for an import that is not blocked, waiting or
 * partly imported, one a job is placing, or one no download of Axis's
 * brought (a manual import of a folder: the Leftovers page is where that
 * can be deleted).
 */
gboolean
axis_import_delete_preview(
	AxisImport                *self,
	gint64                     import_id,
	AxisImportDeletePreview  **preview,
	GError                   **error
);

/**
 * AxisImportDeleteOutcome:
 * @AXIS_IMPORT_DELETE_DELETED: the download's files are deleted (by the
 *   client, or by Axis)
 * @AXIS_IMPORT_DELETE_GONE: nothing was left to delete
 * @AXIS_IMPORT_DELETE_LEFT: a rule left the files where they are; the
 *   import's page says which and where
 * @AXIS_IMPORT_DELETE_WAITING: it could not be finished now (the client did
 *   not answer, the disk could not be written); the hourly cleanup finishes
 *   it, and the import's page says what is still to be done
 */
typedef enum
{
	AXIS_IMPORT_DELETE_DELETED,
	AXIS_IMPORT_DELETE_GONE,
	AXIS_IMPORT_DELETE_LEFT,
	AXIS_IMPORT_DELETE_WAITING
} AxisImportDeleteOutcome;

/**
 * axis_import_delete_download:
 * @digest: the digest of the confirmation the person saw
 * @block: also put the release on the title's blocklist, as blocked by @user
 * @user: who (recorded)
 * @outcome: (out): what became of the download's files
 *
 * Deletes the download of an import that is blocked, waiting or partly
 * imported.  The decision is made again; when it refuses, or is not what the
 * confirmation showed (@digest), nothing is written and the call fails with
 * %AXIS_IMPORT_ERROR_CHANGED.  Then, in order: the import is closed as
 * dismissed with the reason download_deleted and @user's name, its grab
 * closed and the request recorded, in one transaction; the client is asked
 * to remove the download with its data (a torrent's only after its place was
 * judged, and only when the client says it is at the recorded place); and
 * what the client kept, or left when it no longer had the download, is
 * deleted by the removal of a download's leftover, under that removal's
 * rules.  Nothing in a library folder is ever deleted, and a search is
 * queued only with @block.  What could not be finished is finished by the hourly cleanup.
 */
gboolean
axis_import_delete_download(
	AxisImport               *self,
	gint64                    import_id,
	const gchar              *digest,
	gboolean                  block,
	const gchar              *user,
	AxisImportDeleteOutcome  *outcome,
	GError                  **error
);

/**
 * AxisImportManualSpec:
 * @module: the owner's module ("movies")
 * @owner_id: the title chosen
 * @download_id: a completed download, or 0
 * @root_id: with no download, a downloads root
 * @path: with no download, a folder or file in that root (storage form,
 *   relative to the root)
 * @position: the file chosen (-1: let the import decide)
 * @user: who
 * @assign: the import is opened to be assigned by hand: its run reads the
 *   files and then waits for the assignment (blocked, with the reason
 *   "assign"), instead of deciding by the names
 * @folder: (add-music-module, stage 4) what a person put into an import
 *   folder: @root_id is that folder (a library folder of the kind Import),
 *   @path a name in it, and the import is of the kind "folder", whose files
 *   are moved into the library as a download's are (putting them there is
 *   the person's leave to)
 * @overrides: (nullable) with @folder, the codes of the owner's objections
 *   that the person's putting the files there answers already, as an array
 *   of PostgreSQL ("{music_part}": an album of which they have only some
 *   songs)
 */
typedef struct
{
	const gchar *module;
	gint64       owner_id;
	gint64       download_id;
	gint64       root_id;
	const gchar *path;
	gint         position;
	const gchar *user;
	gboolean     assign;
	gboolean     folder;
	const gchar *overrides;
} AxisImportManualSpec;

/* Opens a manual import and queues its job.  Fails with
 * %AXIS_IMPORT_ERROR_INVALID (no such title, root or download, a path that
 * is not valid or not beneath the root) and %AXIS_IMPORT_ERROR_BUSY. */
gboolean
axis_import_manual(
	AxisImport                 *self,
	const AxisImportManualSpec *spec,
	gint64                     *import_id,
	GError                    **error
);

/* axis_import_manual() inside the caller's transaction on @conn: so that a
 * module records what the import is for in the same commit. */
gboolean
axis_import_manual_on(
	AxisImport                 *self,
	AxisDbConn                 *conn,
	const AxisImportManualSpec *spec,
	gint64                     *import_id,
	GError                    **error
);

/* ── Assigning a download's files by hand ───────────────────────── */

/**
 * AxisImportAssignAsk:
 * @positions: (element-type gint): the files a person chose
 * @said: (element-type utf8): for each, what they said it holds, as they
 *   wrote it ("S01E03 S01E04"); ignored for a title that is one file (a
 *   movie), where being chosen is the whole choice
 * @runtime_ok: (element-type gint): the positions ticked "assign it all the
 *   same" for a runtime far from the expected one
 * @replace: (element-type gint64): the library files ticked to be replaced
 *
 * What the form and the confirmation of "Assign by hand" post.
 */
typedef struct
{
	GArray    *positions;
	GPtrArray *said;
	GArray    *runtime_ok;
	GArray    *replace;
} AxisImportAssignAsk;

AxisImportAssignAsk *
axis_import_assign_ask_new(void);

void
axis_import_assign_ask_free(AxisImportAssignAsk *ask);

G_DEFINE_AUTOPTR_CLEANUP_FUNC(AxisImportAssignAsk, axis_import_assign_ask_free)

/**
 * AxisImportAssignReplace:
 * @file_id: a library file the chosen file would replace
 * @path: where it is (the root's name and its path, for the page)
 * @quality: its quality, as a person reads it
 * @compare: the new file against it: 1 better, 0 the same quality, -1 worse
 * @kept: it is kept by hand
 * @ticked: the person ticked replacing it
 */
typedef struct
{
	gint64    file_id;
	gchar    *path;
	gchar    *quality;
	gint      compare;
	gboolean  kept;
	gboolean  ticked;
} AxisImportAssignReplace;

/**
 * AxisImportAssignFile:
 * @position, @path, @size, @duration_ms: a video file of the import, as its
 *   last run recorded it (@path the stored form; "" when the download is
 *   that one file)
 * @imported: an earlier run of this import placed it already: no choice
 * @read: (nullable): what Axis reads from its name, in the form a person
 *   writes ("S01E03 S01E04"); %NULL for a movie's file or when nothing is
 *   read
 * @chosen, @said: the person's choice
 * @label: (nullable): what it becomes ("S01E03", "Hearth (1995)")
 * @name: (nullable): the name it gets in the library
 * @quality: (nullable): its quality as the import will record it
 * @expected_ms: what it should run, 0 when not known
 * @runtime_off: its runtime is further off than the settings allow: it needs
 *   its tick (@runtime_ok: given)
 * @replaces: (element-type AxisImportAssignReplace)
 * @problem: (nullable): why this choice cannot be made as it stands
 */
typedef struct
{
	gint       position;
	gchar     *path;
	gint64     size;
	gint64     duration_ms;
	gboolean   imported;
	gchar     *read;
	gboolean   chosen;
	gchar     *said;
	gchar     *label;
	gchar     *name;
	gchar     *quality;
	gint64     expected_ms;
	gboolean   runtime_off;
	gboolean   runtime_ok;
	GPtrArray *replaces;
	gchar     *problem;
} AxisImportAssignFile;

/**
 * AxisImportAssignment:
 * @by_file: every file is something of its own (a series' episodes); else
 *   one file is the title (a movie)
 * @files: (element-type AxisImportAssignFile): the import's video files
 * @n_chosen, @n_left: how many were chosen, and how many are left alone
 * @refused: (nullable): why nothing can be assigned at all (the import is
 *   not waiting for a person, its title is gone, no file was read yet)
 * @missing: (nullable): the ticks still missing, in words
 * @ready: something is chosen, no choice has a problem and no tick is
 *   missing: it can be applied
 * @digest: what the review showed, for the post that applies it
 */
typedef struct
{
	gint64     import_id;
	gchar     *module;
	gchar     *title_label;
	gchar     *state;
	gboolean   by_file;
	GPtrArray *files;
	guint      n_chosen;
	guint      n_left;
	gchar     *refused;
	gchar     *missing;
	gboolean   ready;
	gchar     *digest;
} AxisImportAssignment;

void
axis_import_assignment_free(AxisImportAssignment *assignment);

G_DEFINE_AUTOPTR_CLEANUP_FUNC(AxisImportAssignment, axis_import_assignment_free)

/**
 * axis_import_assign_preview:
 * @ask: (nullable): the choices posted; %NULL for the form as it opens (what
 *   Axis reads from each name is then what a person starts from, and nothing
 *   is chosen)
 *
 * What assigning the files of an import by hand would do: each video file,
 * what it becomes and is named, what it replaces, its runtime beside the
 * expected one, the ticks it needs.  It is decided by the import's own rules
 * (the decision a run makes, on the files as the last run recorded them), so
 * the review and the import cannot disagree.  Writes nothing.  Fails with
 * %AXIS_IMPORT_ERROR_NOT_FOUND.
 */
gboolean
axis_import_assign_preview(
	AxisImport                 *self,
	gint64                      import_id,
	const AxisImportAssignAsk  *ask,
	AxisImportAssignment      **assignment,
	GError                    **error
);

/**
 * axis_import_assign:
 * @digest: the review's, as posted
 * @applied: (out): whether the assignment was recorded
 * @changed: (out): not applied because what the review showed is out of date
 * @assignment: (out) (optional): the review as it is now (to show again when
 *   not applied)
 *
 * Records the assignment and queues the import's job, in one transaction
 * with the import's row and the title locked: the import must be blocked or
 * partly imported and not being placed, no other grab may be open for what
 * was assigned, the review must be unchanged (@digest) and every tick it
 * needs given.  The import's earlier assignment, if any, is replaced.  The
 * action and the title's history are recorded with @user.  %TRUE with
 * *@applied %FALSE when it is refused (the review says why); %FALSE only for
 * the database and %AXIS_IMPORT_ERROR_NOT_FOUND.
 */
gboolean
axis_import_assign(
	AxisImport                 *self,
	gint64                      import_id,
	const AxisImportAssignAsk  *ask,
	const gchar                *digest,
	const gchar                *user,
	gboolean                   *applied,
	gboolean                   *changed,
	AxisImportAssignment      **assignment,
	GError                    **error
);

/* ── Reading ────────────────────────────────────────────────────── */

/**
 * AxisImportReason:
 * @code: a stable identifier ("several", "runtime", ...)
 * @text: the sentence
 * @overridable: "import anyway" can override it
 */
typedef struct
{
	gchar    *code;
	gchar    *text;
	gboolean  overridable;
} AxisImportReason;

void
axis_import_reason_free(AxisImportReason *reason);

/**
 * AxisImportFileInfo:
 *
 * One file an import found, as stored.  @path is the stored form, relative
 * to the import's source ("" when the source is that one file).
 */
typedef struct
{
	gint64     id;
	gint       position;
	gchar     *path;
	gchar     *kind;
	gint64     size;
	gchar     *role;
	gboolean   accepted;
	GPtrArray *reasons;	/* AxisImportReason */
	gint64     duration_ms;
	gint       width;
	gint       height;
	gchar     *video_codec;
	gchar     *probe_text;
	gchar     *dest_dir;
	gchar     *dest_name;
	gchar     *step;
	gchar     *mode;
	gchar     *checksum;
	gchar     *note;
	gboolean   placed;	/* a run of the import placed it, or is placing it */
} AxisImportFileInfo;

void
axis_import_file_info_free(AxisImportFileInfo *info);

/**
 * AxisImportInfo:
 *
 * One import, as stored, with what pages show.  Times are microseconds
 * since 1970, 0 for none.
 */
typedef struct
{
	gint64     id;
	gchar     *module;
	gint64     owner_id;
	gint64     grab_id;
	gint64     title_id;
	gchar     *title_label;
	gint64     download_id;
	gint64     source_volume_id;
	gchar     *source_volume;
	gchar     *source_path;
	gchar     *release_name;
	gchar     *protocol;
	gchar     *kind;
	gchar     *state;
	gchar     *reason;
	gchar     *reason_text;
	gint64     root_id;
	gchar     *root_name;
	gint64     dest_volume_id;
	gchar     *dest_volume;
	gchar     *dest_dir;
	gchar     *dest_file;
	gchar     *mode;
	gchar     *mode_text;
	gchar     *quality;
	gchar     *quality_text;
	gboolean   upgrade;
	gint       chosen_position;
	gchar    **override_codes;
	gchar     *override_by;
	gchar     *client_removal;
	gchar     *client_removal_text;
	gchar     *folder_removal;	/* a Usenet download's leftover folder: pending, waiting, done, gone, left */
	gchar     *folder_removal_text;
	/* (by-hand) The files it left are where they were, by its records: no
	 * removal of the download was asked and no deletion of its folder is due
	 * or done, or a rule left its folder. */
	gboolean   files_left;
	gint       attempts;
	gint64     retry_after_us;
	gchar     *requested_by;
	gint64     created_us;
	gint64     updated_us;
	gint64     finished_us;
	guint      n_recycled;
	GPtrArray *files;	/* AxisImportFileInfo, by position; %NULL in lists */
	GPtrArray *actions;	/* AxisImportActionInfo; %NULL in lists */
	GPtrArray *recycled;	/* AxisImportRecycledInfo; %NULL in lists */
	/* What blocks it, as the import recorded it (AxisImportReason; empty
	 * when nothing does): what "Import anyway" is judged by, for a movie and
	 * for a series alike. */
	GPtrArray *blockers;
	/* (dvd-disc-folders) What the last run read of the download's disc
	 * folders (import.discs, JSON; %NULL for none), and its DVD titles to
	 * assemble (AxisImportDiscTitleInfo; %NULL in lists). */
	gchar     *discs;
	GPtrArray *disc_titles;
} AxisImportInfo;

/**
 * AxisImportDiscTitleInfo:
 * A DVD title of an import to assemble, for its page: the disc folder (as
 * import.discs names it), the title, how far it got (wanted, queued,
 * assembled, placed, failed), where, why it failed, its checks (JSON:
 * [{"n": number, "ok": passed, "t": sentence}]), its name in the download
 * once placed, and who chose it (%NULL: the import, by the runtime).
 * @equal_dts: how many times its decode said that a frame has the
 * timestamp of the one before it, or one step earlier (its check 3 allowed
 * them), 0 for none: a file with such frames is not converted
 * (library_file.equal_dts).
 */
typedef struct
{
	gchar   *folder;
	guint    title;
	gchar   *state;
	gchar   *where_run;
	gchar   *worker;
	gchar   *reason;
	gchar   *checks;
	gchar   *placed_name;
	gchar   *chosen_by;
	gboolean here;
	guint    equal_dts;
} AxisImportDiscTitleInfo;

void
axis_import_disc_title_info_free(AxisImportDiscTitleInfo *info);

void
axis_import_info_free(AxisImportInfo *info);

G_DEFINE_AUTOPTR_CLEANUP_FUNC(AxisImportInfo, axis_import_info_free)

/* ── Playing a file of a download ───────────────────────────────── */

/**
 * AxisImportPlayStatus:
 * @AXIS_IMPORT_PLAY_OK: the file is there as the import read it
 * @AXIS_IMPORT_PLAY_NO_SUCH: no such import, or no such file of it
 * @AXIS_IMPORT_PLAY_STATE: the import is in a state in which its files are
 *   not left where it recorded them (running, or ended with them taken)
 * @AXIS_IMPORT_PLAY_NOT_PLAYABLE: not one video file that plays alone (a
 *   subtitle, an archive, a part of a disc)
 * @AXIS_IMPORT_PLAY_GONE: nothing is at the recorded place any more
 * @AXIS_IMPORT_PLAY_CHANGED: a file is there, not the one the import read
 *   (its size or modification time differ)
 * @AXIS_IMPORT_PLAY_NOT_CONTAINED: a symbolic link, another filesystem, or
 *   something that is not a regular file is in the way
 * @AXIS_IMPORT_PLAY_AWAY: the disk is offline or does not answer
 */
typedef enum
{
	AXIS_IMPORT_PLAY_OK,
	AXIS_IMPORT_PLAY_NO_SUCH,
	AXIS_IMPORT_PLAY_STATE,
	AXIS_IMPORT_PLAY_NOT_PLAYABLE,
	AXIS_IMPORT_PLAY_GONE,
	AXIS_IMPORT_PLAY_CHANGED,
	AXIS_IMPORT_PLAY_NOT_CONTAINED,
	AXIS_IMPORT_PLAY_AWAY
} AxisImportPlayStatus;

/**
 * AxisImportPlayInfo:
 * @status: what opening the file found
 * @message: (nullable): a sentence for a person when @status is not OK
 * @title_label, @module, @state, @release_name: the import's
 * @position, @path, @size, @duration_ms, @width, @height, @video_codec: the
 *   file as the import read it (@path: its stored form, "" when the download
 *   is the one file; @name: the stored form of its last part, which is the
 *   download's own when it is the one file)
 * @unit_label: (nullable): for a series' file, the episodes Axis reads from
 *   its name ("S11E14")
 * @expected_ms: what those episodes should run, 0 when not known
 */
typedef struct
{
	AxisImportPlayStatus  status;
	gchar                *message;
	gint64                import_id;
	gchar                *title_label;
	gchar                *module;
	gchar                *state;
	gchar                *release_name;
	gint                  position;
	gchar                *path;
	gchar                *name;
	gint64                size;
	gint64                duration_ms;
	gint                  width;
	gint                  height;
	gchar                *video_codec;
	gchar                *unit_label;
	gint64                expected_ms;
} AxisImportPlayInfo;

void
axis_import_play_info_free(AxisImportPlayInfo *info);

G_DEFINE_AUTOPTR_CLEANUP_FUNC(AxisImportPlayInfo, axis_import_play_info_free)

/* Whether the files of an import in @state are still where it recorded
 * them, to be played: blocked, waiting, partly imported and dismissed, and
 * imported only with @files_left. */
gboolean
axis_import_play_state_allows(
	const gchar *state,
	gboolean     files_left
);

/* Whether a file of kind @kind (as stored) at @path (stored form, relative
 * to the source) is one video file that plays alone: not a part of a disc
 * (a ".vob" or a file inside a "VIDEO_TS" or "BDMV" folder) or an image of
 * one.  %FALSE with *@why (static) when it is not. */
gboolean
axis_import_play_file_ok(
	const gchar  *kind,
	const gchar  *path,
	const gchar **why
);

/**
 * axis_import_play_open:
 * @import_id, @position: the import and the file, as stored: nothing of a
 *   path comes from a request
 * @want_fd: open the file and keep it
 * @info: (out) (transfer full) (nullable): what is known of the file; set
 *   whenever the import and the file exist
 * @fd: (out) (optional): the file, open read-only, with @want_fd and a
 *   status of %AXIS_IMPORT_PLAY_OK; else -1
 * @st: (out) (optional): its status
 *
 * Opens a file the import lists, the way the import does: its volume
 * through a read guard, the source and each folder beneath it with
 * O_NOFOLLOW (no symbolic link is followed, nothing on another filesystem
 * is entered), the file with O_RDONLY | O_NOFOLLOW | O_CLOEXEC and checked
 * to be the regular file the import read (inode and size, and the
 * modification time when the import recorded one).  Nothing is locked,
 * written or changed.  Blocks on the database and the disk.
 *
 * Returns: %FALSE only for an error of the database or the system
 */
gboolean
axis_import_play_open(
	AxisImport           *self,
	gint64                import_id,
	gint                  position,
	gboolean              want_fd,
	AxisImportPlayInfo  **info,
	gint                 *fd,
	struct stat          *st,
	GError              **error
);

/* Whether the import's page offers "Assign by hand": an import that is
 * blocked or partly imported, once a video file of it was read; and
 * (by-hand) one that ended imported with a video file it did not place, of
 * an owner that places file by file, while the files it left are where they
 * were (@files_left).  The review says why, when it is not. */
gboolean
axis_import_assign_offered(
	AxisImport            *self,
	const AxisImportInfo  *info
);

typedef struct
{
	gchar  *action;
	gchar  *by_user;
	gchar  *text;
	gint64  created_us;
} AxisImportActionInfo;

void
axis_import_action_info_free(AxisImportActionInfo *info);

typedef struct
{
	gchar  *original_path;
	gchar  *recycle_path;
	gchar  *how;
	gchar  *state;
	gint64  size;
	gint64  retired_us;
	gint64  remove_after_us;
	gchar  *note;
	/* For a duplicate a person removed (axis_import_duplicates_recycled()). */
	gchar  *label;
	gchar  *by_user;
	gchar  *volume_name;
	gint64  volume_id;
	gint64  removed_us;
	/* (by-hand) Its row, who put it back and when (state "restored"), and
	 * whether it can be put back now (in the recycle folder, its time not
	 * yet up). */
	gint64    id;
	gchar    *restored_by;
	gint64    restored_us;
	gboolean  restorable;
} AxisImportRecycledInfo;

void
axis_import_recycled_info_free(AxisImportRecycledInfo *info);

/**
 * AxisImportList:
 * @AXIS_IMPORT_LIST_WAITING: waiting or running, oldest first
 * @AXIS_IMPORT_LIST_BLOCKED: blocked, oldest first
 * @AXIS_IMPORT_LIST_RECENT: imported or dismissed, the latest first
 */
typedef enum
{
	AXIS_IMPORT_LIST_WAITING,
	AXIS_IMPORT_LIST_BLOCKED,
	AXIS_IMPORT_LIST_RECENT
} AxisImportList;

gboolean
axis_import_list(
	AxisImport      *self,
	AxisImportList   which,
	guint            limit,
	GPtrArray      **imports,
	GError         **error
);

/* One import with its files, actions and recycled files.  Fails with
 * %AXIS_IMPORT_ERROR_NOT_FOUND. */
gboolean
axis_import_get(
	AxisImport      *self,
	gint64           import_id,
	AxisImportInfo **info,
	GError         **error
);

/* The titles of @module a person can choose. */
gboolean
axis_import_list_choices(
	AxisImport   *self,
	const gchar  *module,
	GPtrArray   **choices,
	GError      **error
);

/* How many imports are waiting and blocked (the dashboard). */
gboolean
axis_import_count(
	AxisImport  *self,
	guint       *waiting,
	guint       *blocked,
	GError     **error
);

/**
 * AxisImportVolumeRoot:
 *
 * A library folder of one media type, and the disk it is on.
 */
typedef struct
{
	gchar *name;
	gchar *volume;
} AxisImportVolumeRoot;

/**
 * AxisImportVolumeWarning:
 *
 * One download client's mapped folder, and the Movies library folders on
 * other disks than it (@roots: every import into them is a copy).
 * @usenet: the client never seeds.  @seeding: "After a torrent is imported"
 * is "Leave it seeding".  Only a torrent client that seeds makes the copy
 * cost space; every other case costs the time of the copy and is information.
 */
typedef struct
{
	gint64      client_id;
	gchar      *client_name;
	gchar      *client_prefix;
	gint64      download_volume_id;
	gchar      *download_volume;
	gboolean    usenet;
	gboolean    seeding;
	GPtrArray  *roots;	/* of AxisImportVolumeRoot */
} AxisImportVolumeWarning;

void
axis_import_volume_warning_free(AxisImportVolumeWarning *warning);

/* One per download client folder with Movies folders on other disks, for
 * the Download clients and Storage pages (the database only: no volume is
 * touched). */
gboolean
axis_import_volume_warnings(
	AxisDbPool  *pool,
	GPtrArray  **warnings,
	GError     **error
);

/* %TRUE when the copy costs space (a torrent left seeding): a warning;
 * %FALSE when it costs only time: information. */
gboolean
axis_import_volume_warning_is_costly(const AxisImportVolumeWarning *warning);

/* What a page shows for a warning, in the words of its case. */
gchar *
axis_import_volume_warning_text(const AxisImportVolumeWarning *warning);

/* ── Manual import ──────────────────────────────────────────────── */

/**
 * AxisImportSource:
 * @download_id: a completed download, or 0
 * @root_id: else a downloads root
 * @path: in the root (storage form), or the download's place
 * @label: what it is ("Hearth (1995)", a folder's name)
 * @where: "Volume: path"
 * @when_us: when it completed (downloads), 0 for a folder
 */
typedef struct
{
	gint64  download_id;
	gint64  root_id;
	gchar  *path;
	gchar  *label;
	gchar  *where;
	gint64  when_us;
} AxisImportSource;

void
axis_import_source_free(AxisImportSource *source);

/* The completed downloads not imported, and what is at the top of every
 * downloads root (through a read guard; nothing is written). */
gboolean
axis_import_list_sources(
	AxisImport  *self,
	GPtrArray  **sources,
	GError     **error
);

/**
 * AxisImportPeek:
 *
 * One entry of a source as the walk and the probe read it, for the manual
 * import page; @path is the stored form relative to the source.
 */
typedef struct
{
	gint    position;
	gchar  *path;
	gchar  *kind;
	gint64  size;
	gint64  duration_ms;
	gint    width;
	gint    height;
	gchar  *note;
} AxisImportPeek;

void
axis_import_peek_free(AxisImportPeek *peek);

/* What Axis reads from a source (@download_id, or @root_id and @path):
 * the walk and the probe, through guards, writing nothing.  %TRUE with
 * @problem when it cannot be read. */
gboolean
axis_import_peek(
	AxisImport   *self,
	gint64        download_id,
	gint64        root_id,
	const gchar  *path,
	GPtrArray   **files,
	gchar       **problem,
	GError      **error
);

/* ── The Naming page ────────────────────────────────────────────── */

/**
 * AxisImportPreview:
 * @label: the sample film ("Hearth (1995)")
 * @release: the release name it is shown for
 * @folder, @file: what an import would name it now
 */
typedef struct
{
	gchar *label;
	gchar *release;
	gchar *folder;
	gchar *file;
} AxisImportPreview;

void
axis_import_preview_free(AxisImportPreview *preview);

/**
 * axis_import_preview:
 * @rename: as import.rename
 * @layout: as import.layout
 * @format: as import.file_format
 * @previews: (out) (transfer full) (element-type AxisImportPreview): three
 *   sample films, named as an import names them (axis_import_names_for())
 *
 * Pure.  Returns: %FALSE with @problem when the format is not valid
 */
gboolean
axis_import_preview(
	gboolean      rename,
	const gchar  *layout,
	const gchar  *format,
	GPtrArray   **previews,
	gchar       **problem
);

/**
 * AxisImportNaming:
 *
 * What the names of a title's file are made from: the settings, the title,
 * and what the release name, the file's own name and the probe say.  Pure:
 * the preview and the import both use axis_import_names_for().
 */
typedef struct
{
	gboolean             rename;
	AxisImportLayout     layout;
	const gchar         *format;
	const gchar         *title;
	gint                 year;
	const gchar         *tmdb_id;
	const gchar         *imdb_id;
	const AxisRelease   *release;	/* the grab's (nullable) */
	const AxisRelease   *file;	/* the file's own name (nullable) */
	const gchar         *file_name;	/* the file's own name, for renaming off */
	const gchar         *extension;
	AxisQuality          quality;
	gboolean             proper;
	const gchar         *video_codec;	/* the probe's (nullable): "hevc" */
	const gchar         *hdr;	/* the probe's (nullable): "HDR10" */
	const gchar         *audio_codec;	/* the probe's (nullable): "dts" */
	const gchar         *audio_profile;	/* the probe's (nullable): "DTS-HD MA" */
	gint                 audio_channels;	/* the probe's, 0 when not known */
	/* An episode's file (axis-import-name.h, EPISODES). */
	gboolean             episode;
	const gchar         *tvdb_id;
	gint                 season;
	const gint          *episodes;
	guint                n_episodes;
	const gchar         *episode_title;
	const gchar         *air_date;
} AxisImportNaming;

gboolean
axis_import_names_for(
	const AxisImportNaming  *naming,
	AxisImportName          *name,
	const gchar            **problem
);

/**
 * axis_import_series_folder_name:
 * @target: the series (its title, year and identifiers)
 * @layout: the folder's form
 *
 * The name Axis gives a series' folder under @layout, as an import of one
 * of its episodes builds it (series-existing-folder: to tell a folder in
 * Axis's own form from a person's).
 *
 * Returns: (transfer full) (nullable): the name (bytes, UTF-8); %NULL when
 *   none can be built
 */
gchar *
axis_import_series_folder_name(
	const AxisImportTarget *target,
	AxisImportLayout        layout
);

/**
 * axis_import_film_folder_name:
 * @target: the film (its title, year and identifiers)
 * @layout: the folder's form
 *
 * The name Axis gives a film's folder under @layout, as an import of its
 * file builds it (movies-existing-folder: to tell a folder in Axis's own
 * form from a person's).
 *
 * Returns: (transfer full) (nullable): the name (bytes, UTF-8); %NULL when
 *   none can be built
 */
gchar *
axis_import_film_folder_name(
	const AxisImportTarget *target,
	AxisImportLayout        layout
);

/**
 * axis_import_folder_name_problem:
 * @stored: (nullable): the stored form of one folder's name, as the library
 *   index recorded it
 * @bytes: (out) (optional) (transfer full): its bytes, when it can be used
 *
 * Whether Axis can write a folder's name exactly as it is on disk, to place
 * a file in it (series-existing-folder).
 *
 * Returns: %NULL when it can; else why not, as the end of a sentence about
 *   the name ("is not valid UTF-8")
 */
const gchar *
axis_import_folder_name_problem(
	const gchar  *stored,
	gchar       **bytes
);

/* ── Duplicates (axis-import-duplicates.c) ──────────────────────── */

/*
 * A movie or an episode that holds more than one linked video file (slice D
 * of add-force-grab-and-assign).  The owners list them (dup_list); the layer
 * adds what the disks say, recommends which file to keep, and removes the
 * files a person ticked, by the one way a library file ever leaves the
 * library: retired into the recycle folder of its own disk, as an upgrade's
 * old file is (axis_import_retire_duplicate()).
 */

/**
 * AxisImportDupAdvice:
 * @AXIS_IMPORT_DUP_NONE: Axis cannot tell which file is better: nothing is
 *   recommended for it
 * @AXIS_IMPORT_DUP_KEEP: the file to keep
 * @AXIS_IMPORT_DUP_REMOVE: recommended for removal (ticked on the review)
 * @AXIS_IMPORT_DUP_REMOVE_HAND: Axis would remove it, but a person keeps it
 *   or linked it by hand: said so, and never ticked for the person
 * @AXIS_IMPORT_DUP_STAYS: never offered for removal (AxisImportDupFile.fixed)
 */
typedef enum
{
	AXIS_IMPORT_DUP_NONE,
	AXIS_IMPORT_DUP_KEEP,
	AXIS_IMPORT_DUP_REMOVE,
	AXIS_IMPORT_DUP_REMOVE_HAND,
	AXIS_IMPORT_DUP_STAYS
} AxisImportDupAdvice;

/**
 * AxisImportDupFile:
 * @file: the library file (its quality, size, place, kept by hand)
 * @hand_how: (nullable): "forced", "assigned", "linked": a person made its
 *   link; @hand_by: (nullable) who
 * @by_import: an import of Axis linked it
 * @pinned_links: it has another name on its disk (a hard link)
 * @pinned_downloads: its download still holds it (it seeds)
 * @held: (nullable): the owner's reason never to let it go ("it is the only
 *   file of S01E04")
 * @also: (nullable): what else the owner says of it ("It also holds S01E04.")
 * @probe: (nullable): what the analysis recorded of the file as it is now:
 *   "ok", "failed", "timeout"; %NULL when it was never analysed, or was
 *   analysed before it last changed (media_info's inode and size are not the
 *   file's)
 * @duration_ms: its running time by that analysis; 0 when not known
 *
 * The rest is the layer's:
 * @ranked: @revision and @score are known (the title's profile is usable)
 * @revision, @score: as an upgrade reads them from the name the file came in
 *   with (a file with no such name: the original, score 0)
 * @volume_name: (nullable): its disk
 * @unseen: its disk is offline or mismatched, or not known: the file cannot
 *   be looked at now
 * @fixed: (nullable): why it is never offered for removal (@held, pinned,
 *   a disk that cannot be written)
 * @advice, @advice_text: the recommendation, and its words
 * @ticked: on a review, its tick as it starts; after a post, as posted
 * @removed: a removal retired it; @failure: (nullable) why it could not
 * @recycle_path: (nullable): after a removal, where it is in the recycle
 *   folder of its disk (stored form); @recycle_row: its import_recycle row
 * @unrecorded: it was moved into the recycle folder, but the records could
 *   not be updated (the database was lost twice): it is still listed and
 *   linked until the cleanup job finishes the record; @failure says so
 */
typedef struct
{
	AxisImportExisting   *file;
	gchar                *hand_how;
	gchar                *hand_by;
	gboolean              by_import;
	gboolean              pinned_links;
	gboolean              pinned_downloads;
	gchar                *held;
	gchar                *also;
	gchar                *probe;
	gint64                duration_ms;
	gboolean              ranked;
	gint                  revision;
	gint                  score;
	gchar                *recycle_path;
	gint64                recycle_row;
	gboolean              unrecorded;
	gchar                *volume_name;
	gboolean              unseen;
	gchar                *fixed;
	AxisImportDupAdvice   advice;
	gchar                *advice_text;
	gboolean              ticked;
	gboolean              removed;
	gchar                *failure;
} AxisImportDupFile;

AxisImportDupFile *
axis_import_dup_file_new(void);

void
axis_import_dup_file_free(AxisImportDupFile *file);

/**
 * axis_import_dup_file_set_probe:
 * @status: (nullable): media_info.status of the file, %NULL when it has no
 *   row
 * @duration_ms: media_info.duration_ms, 0 when it is not known
 * @current: the row is of the file as it is now (media_info's inode and
 *   size are library_file's)
 *
 * For the owners: sets @probe and @duration_ms.  An analysis of the file as
 * it was before it changed says nothing of the file there now, and counts as
 * none.
 */
void
axis_import_dup_file_set_probe(
	AxisImportDupFile *file,
	const gchar       *status,
	gint64             duration_ms,
	gboolean           current
);

/**
 * AxisImportDupGroup:
 * @module, @noun: the owner's (set by the layer)
 * @owner_id: the owner's title (a movie, a series)
 * @item_id: what of it holds the files: 0 for a movie, the episode's id
 * @title_id: its metadata title, 0 for none
 * @title_label: "Hearth (1995)", "Harbour Lights (2024)"
 * @label: what the group is: "Hearth (1995)", "Harbour Lights (2024) S01E03"
 * @href: (nullable): the title's page
 * @profile: its quality profile, when @profile_ok
 * @files: (element-type AxisImportDupFile): two or more, by library file id
 *
 * The layer's:
 * @keep: the index of the file to keep, -1 when Axis cannot tell
 * @summary: the recommendation in a sentence
 * @busy: (nullable): why nothing of it can be removed now (an import or a
 *   grab of the title is open)
 * @retention_s: import.recycle_retention; 0: a removed file is deleted for
 *   good at the next cleanup
 * @digest: what a removal must find unchanged
 * @history_lost: after a removal: the files went, but the title's history
 *   could not be written (the database was lost twice); the log has the event
 *
 * Only for the file page's "Delete this file" (file-delete-and-replace,
 * axis_import_file_delete_review()), a group of that one file:
 * @single: set; the file need not leave the title another, and the history
 *   says it was deleted from its page
 * @module: %NULL when the file is no title's (then @owner_id is 0 and
 *   @label names no title)
 * @state: (nullable): the file's state in the index ("present",
 *   "suspected", "missing")
 * @items: (element-type gint64) (nullable): the episodes it holds
 * @search_why: (nullable): why no search can be asked for its title now, in
 *   one sentence; %NULL when one can
 * @searched: (nullable): after a deletion with a search: what came of the
 *   search, in one sentence
 * @searched_bad: @searched says that the search was not asked for
 * @hand: (nullable): how a person or another program linked or keeps the
 *   file, in a clause ("a person assigned it by hand"); %NULL when neither
 * @stays: (nullable): the owner's AxisImportFileTitle.stays
 * @kept_why: (nullable): the owner's AxisImportFileTitle.kept_why
 */
struct _AxisImportDupGroup
{
	const gchar         *module;
	const gchar         *noun;
	gint64               owner_id;
	gint64               item_id;
	gint64               title_id;
	gchar               *title_label;
	gchar               *label;
	gchar               *href;
	AxisQualityProfile   profile;
	gboolean             profile_ok;
	GPtrArray           *files;
	gint                 keep;
	gchar               *summary;
	gchar               *busy;
	gint64               retention_s;
	gchar               *digest;
	gboolean             history_lost;
	gboolean             single;
	gchar               *state;
	GArray              *items;
	gchar               *search_why;
	gchar               *searched;
	gboolean             searched_bad;
	gchar               *hand;
	gchar               *stays;
	gchar               *kept_why;
};

/* At most this many files are removed by one request: the title stays locked
 * while they move. */
#define AXIS_IMPORT_DUP_MAX_REMOVE 20

/* Two running times further apart than this share of the shorter one are not
 * taken for copies of one thing. */
#define AXIS_IMPORT_DUP_DURATION_PERCENT 5

AxisImportDupGroup *
axis_import_dup_group_new(void);

void
axis_import_dup_group_free(AxisImportDupGroup *group);

G_DEFINE_AUTOPTR_CLEANUP_FUNC(AxisImportDupGroup, axis_import_dup_group_free)

/**
 * axis_import_dup_recommend:
 * @group: a group whose files have their facts (the owner's, and @unseen
 *   and @fixed)
 *
 * Which file to keep, and what to say of each: fills @keep, @summary and
 * every file's @advice, @advice_text and @ticked (only a file recommended
 * for removal that no person keeps or linked).  Pure.
 *
 * Nothing is recommended, and nothing ticked, unless the files are known to
 * be copies of one thing as far as Axis can tell: every file has a readable
 * analysis of the file as it is now (@probe "ok", a running time, a size
 * above 0), no two running times are further apart than
 * %AXIS_IMPORT_DUP_DURATION_PERCENT, and no name states a part of a set
 * ("CD1", "Part 2").  The summary says which of these held it back.
 *
 * Then two files are told apart as an upgrade tells them (check_upgrade() in
 * src/quality/axis-quality-decide.c): the profile's order when it lists both
 * qualities, else the standard ladder (an unknown source at a known
 * resolution has a place on it); within one quality the later revision (a
 * proper or repack), then the higher score, then the larger size, then the
 * one kept or linked by hand.  When the revision and the score are not known
 * (@ranked) and the sizes differ, Axis cannot tell.  The file to keep wins
 * against every other; when there is none, or it cannot be seen on its disk,
 * nothing is recommended.
 */
void
axis_import_dup_recommend(AxisImportDupGroup *group);

/**
 * axis_import_duplicates_list:
 * @groups: (out) (transfer full) (element-type AxisImportDupGroup): every
 *   group of every owner, with its recommendation
 *
 * Reads only.  Blocks on the database.
 */
gboolean
axis_import_duplicates_list(
	AxisImport  *self,
	GPtrArray  **groups,
	GError     **error
);

/**
 * axis_import_duplicates_review:
 * @group: (out) (transfer full) (nullable): the group as it stands, with its
 *   digest and @busy; %NULL when the title has no such duplicate now
 *
 * What a removal would do.  Writes nothing (the title is locked for the
 * moment of the look, in a transaction that is rolled back).
 */
gboolean
axis_import_duplicates_review(
	AxisImport          *self,
	const gchar         *module,
	gint64               owner_id,
	gint64               item_id,
	AxisImportDupGroup **group,
	GError             **error
);

/**
 * AxisImportDupOutcome:
 * @AXIS_IMPORT_DUP_DONE: the ticked files were retired (each file's @removed
 *   or @failure says how it went)
 * @AXIS_IMPORT_DUP_REFUSED: nothing was done; *@refusal says why
 * @AXIS_IMPORT_DUP_CHANGED: nothing was done: the group is not as the review
 *   showed it (the digest differs)
 * @AXIS_IMPORT_DUP_GONE: nothing was done: there is no such duplicate now
 */
typedef enum
{
	AXIS_IMPORT_DUP_DONE,
	AXIS_IMPORT_DUP_REFUSED,
	AXIS_IMPORT_DUP_CHANGED,
	AXIS_IMPORT_DUP_GONE
} AxisImportDupOutcome;

/**
 * axis_import_duplicates_remove:
 * @remove: (element-type gint64): the library files ticked
 * @digest: the review's
 * @user: who asks
 * @outcome: (out): what happened
 * @refusal: (out) (transfer full) (nullable): for REFUSED
 * @group: (out) (transfer full) (nullable): the group as it was judged
 *
 * Removes the ticked files of one group, and nothing else.  In one
 * transaction with the title locked: refused while an import or a grab of
 * the title is open, when the digest differs, when a ticked file is not of
 * the group or is not offered for removal (pinned, a disk that cannot be
 * written, the only file of another episode), when nothing is ticked, when
 * more than %AXIS_IMPORT_DUP_MAX_REMOVE files are ticked, when every file is
 * ticked, and when no file that stays is one that can stay.  A file that can
 * stay is on a disk that is online, is on that disk now as the library
 * records it (a regular file, its inode and size), is not empty, and has a
 * readable analysis of the file as it is now.  The same holds for every
 * other episode a ticked file holds: each must keep such a file.
 * Then each ticked file is retired into the recycle folder of its disk
 * (axis_import_retire_duplicate()); one that cannot be stays as it was.
 * The title's history gets one event with @user, what went (where it is now,
 * and when it is deleted from there) and what stays; when the connection was
 * lost meanwhile it is written on another, and when that fails too the
 * group's @history_lost says so (the files went all the same, and the
 * outcome is DONE).
 */
gboolean
axis_import_duplicates_remove(
	AxisImport            *self,
	const gchar           *module,
	gint64                 owner_id,
	gint64                 item_id,
	const GArray          *remove,
	const gchar           *digest,
	const gchar           *user,
	AxisImportDupOutcome  *outcome,
	gchar                **refusal,
	AxisImportDupGroup   **group,
	GError               **error
);

/* ── One file deleted from its page (file-delete-and-replace) ──── */

/* Whether the module @module is switched on now; callable from any thread. */
typedef gboolean (*AxisImportModuleOn)(
	const gchar *module,
	gpointer     data
);

/**
 * axis_import_file_title:
 * @file_id: a library file
 * @on: (nullable): whether a module is switched on (%NULL: every module is)
 * @group: (out) (transfer full) (nullable): the file as a group of one
 *   (@single): its facts from the index, its disk's name and why it is
 *   never offered for removal (its file's @fixed), the title it is a file of
 *   (@module %NULL when none), its @state, whether a search can be asked for
 *   its title (@search_why) and @retention_s; @busy when it is linked to
 *   more than one title.  %NULL when there is no such file.
 *
 * What the file's page says of it.  Locks nothing and does not look at the
 * disk; the other refusals are the review's.  Blocks on the database.
 */
gboolean
axis_import_file_title(
	AxisImport           *self,
	gint64                file_id,
	AxisImportModuleOn    on,
	gpointer              on_data,
	AxisImportDupGroup  **group,
	GError              **error
);

/**
 * axis_import_file_delete_review:
 * @group: (out) (transfer full) (nullable): as axis_import_file_title()'s,
 *   with @busy (why it cannot be deleted now, or %NULL) and @digest; %NULL
 *   when there is no such file
 *
 * What "Delete this file" would do.  Writes nothing: the title (or, for a
 * file that is no title's, its index row) is locked for the moment of the
 * look, in a transaction that is rolled back, and the file is looked at on
 * its disk through a read guard.
 */
gboolean
axis_import_file_delete_review(
	AxisImport           *self,
	gint64                file_id,
	AxisImportModuleOn    on,
	gpointer              on_data,
	AxisImportDupGroup  **group,
	GError              **error
);

/**
 * axis_import_file_delete:
 * @digest: the review's
 * @search: then ask a person's Search now for its title (the owner's
 *   search_now()), as "Delete and search for a replacement"
 * @user: who asks
 * @outcome: (out): what happened
 * @refusal: (out) (transfer full) (nullable): for REFUSED
 * @group: (out) (transfer full) (nullable): the file as it was judged; after
 *   DONE its file's @removed (or @unrecorded) and @recycle_path, and with
 *   @search the group's @searched
 *
 * Deletes one library file as a removed duplicate is removed, and nothing
 * else: in one transaction with its title locked by the owner's dup_guard()
 * (its links locked, the file still linked to it), or with its index row
 * locked when it is no title's.  Refused, with nothing done, when the digest
 * differs, when the file is not present, when it is linked to more than one
 * title, while a grab or an import of its title is open, while an import
 * that placed it is open, when it is pinned, when its disk cannot be written
 * (read-only storage, a disk offline, mismatched or mounted read-only), while
 * a conversion of it is queued, encoded, checked or placed, when it is not on
 * its disk as recorded (a regular file, its inode and size), with @search
 * when no search can be asked for its title, and when it cannot be moved
 * into the recycle folder (that refusal says why).  Unlike a duplicate's
 * removal, the title need not keep another file.  Then it is retired into the
 * recycle folder of its disk (axis_import_retire_duplicate()), its index row
 * and link dropped, and its recycle row labelled with what it was a file of,
 * so that Recycled duplicates lists it and a person can put it back.  The
 * title's history says who deleted it, where it is and until when.  Never
 * searches unless @search asks.
 */
gboolean
axis_import_file_delete(
	AxisImport            *self,
	gint64                 file_id,
	const gchar           *digest,
	gboolean               search,
	const gchar           *user,
	AxisImportModuleOn     on,
	gpointer               on_data,
	AxisImportDupOutcome  *outcome,
	gchar                **refusal,
	AxisImportDupGroup   **group,
	GError               **error
);

/**
 * axis_import_file_search:
 * @said: (out) (transfer full) (nullable): what came of the search, in one
 *   sentence
 * @refusal: (out) (transfer full) (nullable): why none was asked for
 *
 * "Search for a replacement" for a missing file: a person's Search now for
 * the movie or the episodes it was a file of (the owner's search_now()).
 * Refused when the file is not marked missing, is no title's, or no search
 * can be asked for its title now.  Changes nothing of the file.
 */
gboolean
axis_import_file_search(
	AxisImport           *self,
	gint64                file_id,
	const gchar          *user,
	AxisImportModuleOn    on,
	gpointer              on_data,
	gchar               **said,
	gchar               **refusal,
	GError              **error
);

/* What "Take it back" found (axis_import_take_back_handed()). */
typedef enum
{
	/* Nothing at the name is the file handed over: the library application
	 * took it (another file at that name, if any, was left as it is). */
	AXIS_IMPORT_TAKEN_BACK_GONE,
	/* Moved into the recycle folder now. */
	AXIS_IMPORT_TAKEN_BACK_MOVED,
	/* Moved into the recycle folder by an earlier "Take it back" whose
	 * record was cut short: recorded now. */
	AXIS_IMPORT_TAKEN_BACK_EARLIER
} AxisImportTakenBack;

/**
 * axis_import_handed_recycled:
 * @conn: the caller's transaction, which holds the hand-over's own row
 * @volume_id, @folder, @name, @inode: the file handed over, as
 *   axis_import_take_back_handed() takes them
 * @recycle_path: (out) (transfer full) (nullable): where the file is in the
 *   recycle folder (stored form), when an earlier "Take it back" moved it
 *   there and its record was cut short
 *
 * Settles the recycle row such a "Take it back" left 'moving' (the file is
 * then no longer at its name, and must not be taken for taken by the
 * application): found in the recycle folder, the row is marked kept on
 * @conn, its retention counted from now; proven not there, the row goes.
 * With no such row, nothing is done.  %FALSE when the recycle folder could
 * not be looked at now: nothing is known, and nothing is changed.
 *
 * Returns: %TRUE when settled, or nothing was to settle
 */
gboolean
axis_import_handed_recycled(
	AxisImport   *self,
	AxisDbConn   *conn,
	gint64        volume_id,
	const gchar  *folder,
	const gchar  *name,
	gint64        inode,
	gchar       **recycle_path,
	GError      **error
);

/**
 * axis_import_take_back_handed:
 * @conn: the caller's transaction, which holds the hand-over's own row
 *   (SELECT ... FOR UPDATE) from before this call until its change of state
 *   is committed: the recycle row is marked kept on it
 * @import_id: the import that handed the book over (its recycle row's)
 * @volume_id: the ingest folder's volume
 * @folder: the folder's place on it, as it was when the book was handed over
 * @name: the name the file was given at the folder's top (stored form)
 * @inode, @size, @sha256: the file handed over
 * @outcome: (out): what was found and done
 * @recycle_path: (out) (transfer full) (nullable): where the file is in the
 *   recycle folder (stored form) once it was moved there, set even when this
 *   fails after the move
 *
 * "Take it back" for a book handed to an ingest folder (add-books-module,
 * stage 2).  An earlier one whose record was cut short is settled first
 * (axis_import_handed_recycled()).  Then the file, when it is still at @name
 * with @inode, @size and @sha256 (read on a descriptor held open until it is
 * moved), is moved into the recycle folder of its volume by the import's own
 * step for a replaced file (a recycle row first, committed on its own, then
 * a rename that never replaces a name and never leaves the volume, through a
 * write guard; then the row marked kept on @conn, with its retention counted
 * from now).  Nothing at @name, another inode, or the same inode with other
 * content is %AXIS_IMPORT_TAKEN_BACK_GONE, and is not touched.  A file at
 * @name with @inode whose size changed is refused (the application may be
 * reading it), changing nothing; nothing else in the folder is looked at.
 * Refused too by the guard (read-only storage, a volume offline or
 * read-only), and when the folder cannot be opened.  When the move was made
 * and its record on @conn failed, *@recycle_path says where the file is; its
 * recycle row stays 'moving', and the next look settles it.
 *
 * Returns: %TRUE when the file was moved (now or before), or is not there
 */
gboolean
axis_import_take_back_handed(
	AxisImport          *self,
	AxisDbConn          *conn,
	gint64               import_id,
	gint64               volume_id,
	const gchar         *folder,
	const gchar         *name,
	gint64               inode,
	gint64               size,
	const gchar         *sha256,
	AxisImportTakenBack *outcome,
	gchar              **recycle_path,
	GError             **error
);

/**
 * axis_import_retire_duplicate:
 * @file: a file of the library (its id, volume, root, paths, inode, size)
 *
 * Retires @file into the recycle folder of its own volume by the import's
 * own step for a replaced file (a recycle row first, a rename that never
 * replaces a name and never leaves the volume, through a write guard; then
 * the row marked kept, with its retention counted from now, and the file's
 * row dropped from the index, its link with it).  Refused, changing nothing,
 * when the file on disk is not the regular file recorded or has another name
 * (a hard link), and by the guard (read-only storage, a volume that is
 * offline or read-only).  Nothing at its name, or a folder on its way not
 * there, is %G_IO_ERROR_NOT_FOUND (nothing moved), so that a caller can tell
 * a file that is not where the library has it (deleted, or it or its folder
 * renamed or moved since the last scan) from one that is not the file
 * recorded.  Its subtitles are left.
 *
 * @conn: the transaction that holds the title and the links of the files,
 *   locked.  The record after the move (the recycle row kept, the index row
 *   deleted) is made on it, under a savepoint, and is committed with it:
 *   only that connection can delete a link it has locked without waiting on
 *   the lock.  The recycle row before the move is written on a connection of
 *   its own and committed at once, so that a crash leaves a row that says
 *   where the file may be.
 * @label: (nullable): what it was a file of, for the list of recycled
 *   duplicates; @user: (nullable): who removes it
 * @module, @owner_id, @link: (nullable): the title it is a file of, and how
 *   (the owner's file_link()), recorded on its recycle row so that it is
 *   linked to that again when a person puts it back (by-hand)
 * @recycle_row: (out) (optional): its import_recycle row, whenever it was
 *   moved
 * @recycle_path: (out) (optional) (transfer full) (nullable): where the file
 *   is in the recycle folder (stored form), whenever it was moved
 * @moved: (out) (optional): the file is in the recycle folder.  %TRUE with a
 *   %FALSE return: it was moved, but the records could not be updated, though
 *   tried twice (its recycle row is still "moving", its index row and link
 *   remain); the cleanup job finishes the record
 *   (axis_import_recover_duplicates()).
 */
gboolean
axis_import_retire_duplicate(
	AxisImport                *self,
	AxisDbConn                *conn,
	const AxisImportExisting  *file,
	const gchar               *label,
	const gchar               *user,
	const gchar               *module,
	gint64                     owner_id,
	const AxisImportFileLink  *link,
	gint64                    *recycle_row,
	gchar                    **recycle_path,
	gboolean                  *moved,
	GError                   **error
);

/**
 * axis_import_replace_offer:
 *
 * What the import's owner says of replacing its title's files with the
 * download's (*@offer, transfer full; %NULL when it says nothing).
 */
gboolean
axis_import_replace_offer(
	AxisImport              *self,
	const gchar             *module,
	gint64                   import_id,
	AxisImportReplaceOffer **offer,
	GError                 **error
);

/**
 * axis_import_reopen:
 * @conn: a transaction of the caller's, which ends it
 *
 * An import that ended with nothing filed (dismissed, "nothing_wanted") waits
 * for its turn again, as a person's Retry has a partly done one wait; @action
 * is what its page lists, @text what that did.  *@reopened %FALSE when it did
 * not end so, or files of it are in the library.  Another open import of the
 * title is %AXIS_IMPORT_ERROR_BUSY.
 */
gboolean
axis_import_reopen(
	AxisImport   *self,
	AxisDbConn   *conn,
	gint64        import_id,
	const gchar  *action,
	const gchar  *user,
	const gchar  *text,
	gboolean     *reopened,
	GError      **error
);

/**
 * axis_import_look_duplicate:
 *
 * Whether axis_import_retire_duplicate() could move @file now, as far as a
 * look tells: the same checks through the same write guard, with the same
 * errors.  Changes nothing.  For a caller that moves several files and
 * wants to know of one that is not there before it moves the first.
 */
gboolean
axis_import_look_duplicate(
	AxisImport                *self,
	const AxisImportExisting  *file,
	GError                   **error
);

/**
 * axis_import_look_library_file:
 * @mtime_sec, @mtime_nsec: the modification time the library records of @file
 *
 * Whether @file is on its disk now, whole and as the library records it: a
 * regular file of that inode, size and modification time, not empty, that
 * can be read.  Looked at through a read guard, without following a link;
 * changes nothing.  For a file that only has to be there, since others are
 * deleted in its favor: so whatever keeps Axis from seeing it (its disk not
 * mounted, no permission, a read that fails) is an error too.  Fails with
 * %G_IO_ERROR_NOT_FOUND when nothing is at its name, or a folder on its way
 * is not there.
 */
gboolean
axis_import_look_library_file(
	AxisImport                *self,
	const AxisImportExisting  *file,
	gint64                     mtime_sec,
	gint64                     mtime_nsec,
	GError                   **error
);

/**
 * axis_import_record_duplicate:
 * @conn: (nullable): the title's transaction (see
 *   axis_import_retire_duplicate()); %NULL when that transaction is over
 *   (lost, or rolled back): the record is then made on a connection of its
 *   own and committed at once
 * @recycle_row, @recycle_path: as axis_import_retire_duplicate() gave them
 *
 * The record of a duplicate that was moved, once: its recycle row marked
 * kept at @recycle_path with its retention counted from now, and its row
 * dropped from the index.  A recycle row that is gone by then is written
 * again, so that the file stays listed and is deleted in time.  May be
 * repeated.
 */
gboolean
axis_import_record_duplicate(
	AxisImport                *self,
	AxisDbConn                *conn,
	gint64                     recycle_row,
	const gchar               *recycle_path,
	const AxisImportExisting  *file,
	const gchar               *label,
	const gchar               *user,
	GError                   **error
);

/**
 * axis_import_recover_duplicates:
 * @older_than_s: only rows retired at least this long ago (a removal that is
 *   under way has such a row for a moment)
 * @report: (nullable): its @recovered is raised for each row settled
 *
 * The recycle rows with no import that are still "moving": a duplicate
 * removed by hand whose record was cut short (the daemon died, or lost the
 * database, between the row, the move and the mark).  As recover_recycled()
 * does for an import: when the recorded file is in the recycle folder (its
 * inode, with no other name), the record is finished (the row kept, its
 * retention counted from now, the file's row dropped from the index); when
 * it is still at its place, the row is forgotten.  Anything else (a volume
 * that cannot be read now, a file in neither place) is left for the next
 * time.  Moves nothing.
 */
gboolean
axis_import_recover_duplicates(
	AxisImport               *self,
	gint64                    older_than_s,
	AxisImportCleanupReport  *report,
	GError                  **error
);

/**
 * axis_import_duplicates_recycled:
 * @items: (out) (transfer full) (element-type AxisImportRecycledInfo): the
 *   duplicates removed by hand, the latest first (at most 500): where each
 *   was and is, what it was a file of, who removed it and when, and when it
 *   is, or was, deleted from the recycle folder
 *
 * Reads only.
 */
gboolean
axis_import_duplicates_recycled(
	AxisImport  *self,
	GPtrArray  **items,
	GError     **error
);

/* ── Putting a recycled duplicate back (by-hand) ─────────────────── */

/*
 * A duplicate removed on the Duplicates page is in the recycle folder of its
 * disk until import.recycle_retention has passed.  Until then a person can
 * put it back: the file goes back to the place it had, by one rename on its
 * own disk that never replaces a name, and is linked again to what it was a
 * file of (the movie, or every episode it held), as a link made by hand by
 * that person (kept by hand, as "Link to a movie or episode by hand" makes
 * one).  The title then holds two files again.  A file whose title is not
 * managed any more, or whose row does not say what it was a file of (it was
 * removed by an older version of Axis), goes back unlinked, and the review
 * says so.
 *
 * The steps: the record of intent (the row "restoring", made only while it
 * is "kept" and its time is more than AXIS_IMPORT_RESTORE_MARGIN_S away, so
 * that the cleanup, which deletes only a row that is "kept" and due, never
 * deletes it meanwhile); the rename; the record (the file in the index at
 * its place, linked, the row "restored", in one transaction, with
 * axis_db_pool_record()).  A rename that fails puts the row back to "kept".
 * A record cut short (the daemon died, or lost the database) is finished by
 * the cleanup by where the file is (axis_import_recover_restores()).
 */

/* A put back is not begun when the file is deleted from the recycle folder
 * within this many seconds: the cleanup may be about to. */
#define AXIS_IMPORT_RESTORE_MARGIN_S 120

/**
 * AxisImportRestore:
 * @row: its import_recycle row
 * @label: what it was a file of ("Hearth (1995)", "Harbour Lights (2024)
 *   S01E03")
 * @volume_name: (nullable): its disk
 * @recycle_path: where it is now (stored form, from the disk's top)
 * @original_path: where it goes back to (the same)
 * @size: its size
 * @remove_after_us: when the cleanup deletes it
 * @link_label: (nullable): what it is linked to again ("Hearth (1995)",
 *   "Harbour Lights (2024) S01E03 S01E04"); %NULL: it goes back unlinked,
 *   and @unlinked_why says why
 * @link_standing: (nullable): with @link_label, in words how it is linked: "as it was when it was
 *   removed: an ordinary link, not kept by hand", a link brought over, a link made by hand
 *   by whom, or (its standing was not recorded) an ordinary link
 * @unlinked_why: (nullable)
 * @refused: (nullable): why it cannot be put back now (its place is taken,
 *   its folder is gone, it is not in the recycle folder as recorded, its time
 *   is up, an import of the title is open, the disk cannot be written)
 * @digest: what the review showed, for the post
 */
typedef struct
{
	gint64   row;
	gchar   *label;
	gchar   *volume_name;
	gchar   *recycle_path;
	gchar   *original_path;
	gint64   size;
	gint64   remove_after_us;
	gchar   *link_label;
	gchar   *link_standing;
	gchar   *unlinked_why;
	gchar   *refused;
	gchar   *digest;
} AxisImportRestore;

void
axis_import_restore_free(AxisImportRestore *restore);

G_DEFINE_AUTOPTR_CLEANUP_FUNC(AxisImportRestore, axis_import_restore_free)

/**
 * axis_import_restore_preview:
 *
 * What putting the recycled duplicate of row @row back would do: where it
 * goes, what it is linked to, or why it cannot.  Looks at the disk through a
 * read guard; writes nothing.  Fails with %AXIS_IMPORT_ERROR_NOT_FOUND for a
 * row that is not a duplicate removed by hand.
 */
gboolean
axis_import_restore_preview(
	AxisImport          *self,
	gint64               row,
	AxisImportRestore  **restore,
	GError             **error
);

/**
 * AxisImportRestoreOutcome:
 * @AXIS_IMPORT_RESTORE_DONE: it is at its place, in the index and linked
 *   (or unlinked, as the review said)
 * @AXIS_IMPORT_RESTORE_REFUSED: nothing was moved; the review says why
 * @AXIS_IMPORT_RESTORE_CHANGED: nothing was moved: what the review showed is
 *   out of date
 * @AXIS_IMPORT_RESTORE_UNRECORDED: it is at its place, but its record could
 *   not be made: the cleanup job finishes it within the hour
 */
typedef enum
{
	AXIS_IMPORT_RESTORE_DONE,
	AXIS_IMPORT_RESTORE_REFUSED,
	AXIS_IMPORT_RESTORE_CHANGED,
	AXIS_IMPORT_RESTORE_UNRECORDED
} AxisImportRestoreOutcome;

/**
 * axis_import_restore:
 * @digest: the review's, as posted
 * @user: who asks (recorded, and the link is theirs)
 * @outcome: (out)
 * @restore: (out) (optional) (transfer full): the review as it stood when it
 *   was judged again, with its refusal when refused
 *
 * Puts the recycled duplicate of row @row back, after judging it again, in
 * the steps above.  The title's history says who put it back, and from
 * where.  %FALSE only for the database before anything was moved, and for
 * %AXIS_IMPORT_ERROR_NOT_FOUND.
 */
gboolean
axis_import_restore(
	AxisImport                *self,
	gint64                     row,
	const gchar               *digest,
	const gchar               *user,
	AxisImportRestoreOutcome  *outcome,
	AxisImportRestore        **restore,
	GError                   **error
);

/**
 * axis_import_recover_restores:
 * @older_than_s: only rows that have been "restoring" at least this long
 * @report: (nullable): its @recovered is raised for each row settled
 *
 * A put back whose record was cut short (a row left "restoring"), by where
 * the recorded inode is now: at its place (a regular file, that inode and
 * size), the record is made as the put back would have made it; in the
 * recycle folder at its recorded place, the row is "kept" again, its time
 * as it was.  Anything else (a disk that cannot be read now, a file in
 * neither place) is left for the next time.  Moves nothing.
 */
gboolean
axis_import_recover_restores(
	AxisImport               *self,
	gint64                    older_than_s,
	AxisImportCleanupReport  *report,
	GError                  **error
);

/* ── Renaming a file to match its link made by hand (by-hand) ───── */

/*
 * A file linked to a movie or to episodes by hand, on the links pages, keeps
 * the name it had.  A person can give it the name an import would give it
 * now (the import's naming, from the title, what it holds, the quality and
 * release name its link records, and what the analysis read of it), in the
 * folder it is in: only its name changes, never its folder or its disk.  The
 * subtitles beside it whose names begin with its name are renamed with it,
 * as an import names a film's subtitles.  A name that is taken in that
 * folder is never replaced: the review says so, and nothing is renamed.
 *
 * The steps: the record of intent (one library_rename row for each name,
 * committed), the renames, each one that never replaces a name; the record
 * (each renamed index row's new path, the intent rows deleted, the title's
 * history, in one transaction, with axis_db_pool_record()).  A rename that
 * fails stops the others; those done are recorded.  A record cut short is
 * finished by the cleanup by where each inode is
 * (axis_import_recover_renames()); a scan would also find the move by the
 * inode.
 */

/**
 * AxisImportRenameName:
 * @from: its name now (stored form)
 * @to: the name it gets (stored form)
 * @file_id: its index row, 0 for a subtitle that is not indexed
 * @inode: its inode, as looked at for the review
 * @subtitle: a subtitle of the video file
 * @problem: (nullable): why it cannot be renamed (the name is taken)
 * @renamed: after a rename: it has its new name
 */
typedef struct
{
	gchar    *from;
	gchar    *to;
	gint64    file_id;
	gint64    inode;
	gboolean  subtitle;
	gchar    *problem;
	gboolean  renamed;
} AxisImportRenameName;

/**
 * AxisImportRename:
 * @module, @owner_id, @file_id: what was asked
 * @label: what the file is linked to ("Hearth (1995)", "Harbour Lights
 *   (2024) S01E03")
 * @volume_name: (nullable): its disk; @root_name: its library folder
 * @folder: the folder it is in, in the library folder (stored form; "" for
 *   its top)
 * @names: (element-type AxisImportRenameName): the video file first, then
 *   its subtitles
 * @same: its name is the one an import would give it already: nothing to do
 * @refused: (nullable): why nothing can be renamed (not linked by hand, a
 *   pinned file, renaming off, an import of the title open, a conversion of
 *   the file under way, a disk that cannot be written)
 * @ready: something is to be renamed and nothing refuses it
 * @digest: what the review showed, for the post
 */
typedef struct
{
	gchar     *module;
	gint64     owner_id;
	gint64     file_id;
	gchar     *label;
	gchar     *volume_name;
	gchar     *root_name;
	gchar     *folder;
	GPtrArray *names;
	gboolean   same;
	gchar     *refused;
	gboolean   ready;
	gchar     *digest;
} AxisImportRename;

void
axis_import_rename_free(AxisImportRename *rename);

G_DEFINE_AUTOPTR_CLEANUP_FUNC(AxisImportRename, axis_import_rename_free)

/**
 * axis_import_rename_preview:
 *
 * What renaming the library file @file_id, linked by hand to the title
 * @owner_id of @module, would do.  Looks at its folder through a read guard;
 * writes nothing.  Fails with %AXIS_IMPORT_ERROR_NOT_FOUND for no such file.
 */
gboolean
axis_import_rename_preview(
	AxisImport         *self,
	const gchar        *module,
	gint64              owner_id,
	gint64              file_id,
	AxisImportRename  **rename,
	GError            **error
);

/**
 * AxisImportRenameOutcome:
 * @AXIS_IMPORT_RENAME_DONE: renamed and recorded
 * @AXIS_IMPORT_RENAME_REFUSED: nothing was renamed; the review says why
 * @AXIS_IMPORT_RENAME_CHANGED: nothing was renamed: the review is out of date
 * @AXIS_IMPORT_RENAME_UNRECORDED: renamed (all or some: each name says), but
 *   the record could not be made: the cleanup job finishes it within the
 *   hour
 * @AXIS_IMPORT_RENAME_STOPPED: a rename failed part way: the names renamed
 *   before it are recorded, the one that failed says why, and the rest keep
 *   their names
 */
typedef enum
{
	AXIS_IMPORT_RENAME_DONE,
	AXIS_IMPORT_RENAME_REFUSED,
	AXIS_IMPORT_RENAME_CHANGED,
	AXIS_IMPORT_RENAME_UNRECORDED,
	AXIS_IMPORT_RENAME_STOPPED
} AxisImportRenameOutcome;

/**
 * axis_import_rename:
 * @digest: the review's, as posted
 * @user: who asks (recorded)
 * @outcome: (out)
 * @rename: (out) (optional) (transfer full): the review as it stood when it
 *   was judged again, each name saying whether it was renamed
 *
 * Renames the file and its subtitles as the review said, after judging it
 * again with the title locked, in the steps above.  %FALSE only for the
 * database before anything was renamed, and for
 * %AXIS_IMPORT_ERROR_NOT_FOUND.
 */
gboolean
axis_import_rename(
	AxisImport               *self,
	const gchar              *module,
	gint64                    owner_id,
	gint64                    file_id,
	const gchar              *digest,
	const gchar              *user,
	AxisImportRenameOutcome  *outcome,
	AxisImportRename        **rename,
	GError                  **error
);

/**
 * axis_import_recover_renames:
 * @older_than_s: only records of intent at least this old
 * @report: (nullable): its @recovered is raised for each record settled
 *
 * Renames whose record was cut short (library_rename rows left), by where
 * each inode is now: at the new name, the index row takes it and the row
 * goes; at the old name with nothing of it at the new one, the row goes;
 * anything else is left for the next time.  Renames nothing.
 */
gboolean
axis_import_recover_renames(
	AxisImport               *self,
	gint64                    older_than_s,
	AxisImportCleanupReport  *report,
	GError                  **error
);

/* ── For tests ──────────────────────────────────────────────────── */

/**
 * AxisImportHookVerdict:
 * @AXIS_IMPORT_HOOK_GO: carry on
 * @AXIS_IMPORT_HOOK_FAIL: the step fails here, as an I/O error would: the
 *   import takes its failure path (and removes what it made)
 * @AXIS_IMPORT_HOOK_CRASH: stop at once, cleaning nothing and recording
 *   nothing more, as a daemon that died here would; the run fails
 */
typedef enum
{
	AXIS_IMPORT_HOOK_GO,
	AXIS_IMPORT_HOOK_FAIL,
	AXIS_IMPORT_HOOK_CRASH
} AxisImportHookVerdict;

/**
 * AxisImportHook:
 * @step: "decided", "folder", "temp", "copying", "copied", "published",
 *   "linked", "retired", "recorded"; "tagging" and "tagged" before and after
 *   the owner writes a file's tags into its temporary copy (album units
 *   with @album_tags); "fake_release" once the files of a download that
 *   holds a program are recorded, before the import ends
 * @import_id: the import
 * @file_id: the import_file being placed, 0 for none
 *
 * Called on the job's thread at each step of a run.
 *
 * And, with @import_id 0, by a removal on the Duplicates page: "duplicate_moved"
 * before each try to record a file that was moved into the recycle folder
 * (@file_id: its library file), and "duplicate_history" before each try to
 * write the title's history.  Anything but GO fails that try as a lost
 * database would.  And "duplicate_checked", once the ticks are accepted and
 * before the owner locks the files' links: its verdict is ignored (a test
 * changes a link there, as another session might).
 *
 * And, with @import_id 0 (by-hand): "restore_moved" once a recycled
 * duplicate is back at its place (@file_id: its import_recycle row), and
 * "rename_moved" once a file and its subtitles have their new names
 * (@file_id: the library file), before each one's record: anything but GO
 * leaves the record unmade, as a lost database or a daemon that stopped
 * there would, for the cleanup to finish.
 *
 * And, with @import_id 0, by the deletion of a leftover
 * (axis_import_leftover_delete_full()): "leftover_checked" once every rule
 * let it go and right before its removal (@file_id: its inode); the verdict
 * is ignored (a test changes the disk there, as another program might).
 *
 * And by the removal of what an album's import left at its client:
 * "album_surveyed" (with the import) once everything in the download's folder
 * is accounted for and right before its removal; the verdict is ignored (a test
 * changes the folder there, as another program might).
 *
 * And by "Take it back" of a book handed over
 * (axis_import_take_back_handed()), with the import that handed it over:
 * "take_back_moved" once the file is in the recycle folder and before that
 * is recorded on the caller's transaction (@file_id: its import_recycle
 * row); anything but GO leaves the record unmade, as a lost database or a
 * daemon that stopped there would.  The hand-over's row is held meanwhile.
 */
typedef AxisImportHookVerdict (*AxisImportHook)(
	const gchar *step,
	gint64       import_id,
	gint64       file_id,
	gpointer     data
);

void
axis_import_set_hook(
	AxisImport     *self,
	AxisImportHook  hook,
	gpointer        data
);

/* For tests only: when @on, the check of a book's file makes no SHA-256 of
 * it, as when the file could not be read whole. */
void
axis_import_test_book_no_checksum(gboolean on);

/**
 * AxisImportImported:
 * @import_id: the import whose files were placed and recorded
 *
 * Called on the job's thread once an import that placed files is recorded
 * (imported, or partly imported), after its transaction: the standing
 * conversion runs look for new files then (standing-conversion-runs).  It
 * must not block.
 */
typedef void (*AxisImportImported)(
	gint64   import_id,
	gpointer data
);

void
axis_import_set_on_imported(
	AxisImport         *self,
	AxisImportImported  func,
	gpointer            data
);

/* ── A title's files deleted (axis-import-title-files.c) ─────────── */

/*
 * delete-with-files: a person removes a movie or a series from Axis with its
 * files, or deletes the files of one season of a series.  The owner (the
 * module) locks the title in its own transaction and names the video files
 * linked to what is deleted, each with what it holds and why it stays when
 * the owner leaves it (an episode outside the season).  The layer judges the
 * rest from the index, in that transaction (axis_import_title_files_judge()):
 * each video's subtitles (axis_import_subtitle_of(), the companions an import
 * and a rename by hand take), what stays and why (a link to another title, a
 * second name on the disk, a file the last scan did not find), what else is
 * in the folders, and what is in the way of the whole deletion (an import of
 * the title open, another deletion of its files under way, a disk that is
 * away or read-only, read-only storage, a conversion under way).  The owner
 * makes its own change (the title removed, or the season not monitored) and
 * queues the job in the same transaction (axis_import_title_files_enqueue()).
 *
 * The job (axis_import_title_files_run()) takes the files one at a time,
 * each in a transaction that locks its index row: it is still the file the
 * review showed (its inode and size), linked to nothing else, not being
 * converted, with no import of the title open; then it is retired into the
 * recycle folder of its own disk as a duplicate removed by hand is
 * (axis_import_retire_duplicate(): a recycle row first, a rename that never
 * replaces a name, never follows a link and never leaves the disk; then its
 * index row and links dropped at once).  A file with another name (a hard
 * link) is never taken.  A subtitle goes only when its video went.  Then each
 * folder that held a file goes when it is empty, by one rmdir, and only the
 * ones the owner allowed (axis_import_title_files_judge()'s @folders), never a
 * library folder; what is still in a folder that stays is counted and a few
 * of its names said.  The title's history says what went, where it is, until
 * when, and what stays.  The recycle cleanup deletes the files after
 * import.recycle_retention, as any retired file; until then Recycled
 * duplicates lists each one, to be put back by hand.
 *
 * The job stops, with what it did recorded and what remains said, when a
 * disk cannot be written any more, when an import of the title opens, or
 * when it is cancelled; it can be retried, and a retry takes only what
 * remains (what went is no longer in the index).
 */

/* The job; one deletion of a title's files at a time (de-duplicated by
 * AXIS_IMPORT_TITLE_FILES_KEY_PREFIX, the module and the owner's id), on the
 * maintenance queue. */
#define AXIS_IMPORT_TITLE_FILES_KIND        "import.title_files"
#define AXIS_IMPORT_TITLE_FILES_KEY_PREFIX  "import.title_files:"
/* At most this many files (videos and subtitles) in one deletion. */
#define AXIS_IMPORT_TITLE_FILES_MAX         5000
/* At most this many names of what stays in a folder are said. */
#define AXIS_IMPORT_TITLE_FILES_NAMED       5

/**
 * AxisImportTitleVideo:
 * @library_file_id: a video file linked to what is deleted
 * @label: (nullable): what it holds, for a sentence ("S01E03"); %NULL for a
 *   movie
 * @items: (element-type gint64): the owner's ids of what it holds (its
 *   episodes); empty for a movie
 * @left: (nullable): why the owner leaves it ("it also holds S03E01, which is
 *   not in season 2")
 * @folders: how many of the folders above the file may be removed once they
 *   are empty: 0 none, 1 its own folder, 2 that one and the one above (a
 *   series' folder above a season folder).  Never a library folder.
 * @no_item: it holds no item of the owner's (a series' file that is on no
 *   episode), for the page to list apart
 * @tied_title_id: identification alone ties the file to this metadata title
 *   (nothing links it to the owner): the job takes it only while
 *   identification still does; 0 otherwise
 *
 * What an owner names for axis_import_title_files_judge().
 */
typedef struct
{
	gint64   library_file_id;
	gchar   *label;
	GArray  *items;
	gchar   *left;
	guint    folders;
	gboolean no_item;
	gint64   tied_title_id;
} AxisImportTitleVideo;

AxisImportTitleVideo *
axis_import_title_video_new(void);

void
axis_import_title_video_free(AxisImportTitleVideo *video);

/**
 * AxisImportTitleFile:
 * @library_file_id, @root_id, @volume_id, @root_path, @rel_path, @inode,
 *   @size: the file as the index records it (@root_path: its library
 *   folder's place on the disk, storage form; @rel_path: its place in it,
 *   stored form)
 * @video_id: for a subtitle, the video it goes with; 0 for a video
 * @label, @items, @folders, @no_item, @tied_title_id: as the owner named
 *   them (a subtitle: its video's)
 * @volume_name: (nullable): its disk
 * @root_name: (nullable): its library folder's name
 * @left: (nullable): why it stays
 */
typedef struct
{
	gint64   library_file_id;
	gint64   root_id;
	gint64   volume_id;
	gchar   *root_path;
	gchar   *rel_path;
	gint64   inode;
	gint64   size;
	gint64   video_id;
	gchar   *label;
	GArray  *items;
	guint    folders;
	gchar   *volume_name;
	gchar   *root_name;
	gchar   *left;
	gboolean no_item;
	gint64   tied_title_id;
} AxisImportTitleFile;

void
axis_import_title_file_free(AxisImportTitleFile *file);

/* The files of a plan on one disk. */
typedef struct
{
	gchar   *name;
	guint    files;
	guint64  bytes;
} AxisImportTitleDisk;

/**
 * AxisImportTitleFiles:
 * @module, @owner_id: the owner's (a movie, a series)
 * @season: the season whose files are deleted; -1 for the whole title
 * @title_id: its metadata title, 0 for none
 * @title_label: "Harbour Lights (2024)"
 * @label: what is deleted, in words: "Harbour Lights (2024)", "season 2 of
 *   Harbour Lights (2024)", "the specials of Harbour Lights (2024)"
 * @href: (nullable): the title's page
 *
 * The owner sets the above (axis_import_title_files_new()); the layer the
 * rest (axis_import_title_files_judge()):
 * @take: (element-type AxisImportTitleFile): what goes, each video and then
 *   its subtitles
 * @left: (element-type AxisImportTitleFile): the linked videos, and the
 *   subtitles of the videos that go, that stay, each with why
 * @n_videos: the videos of @take; @bytes: the size of @take
 * @disks: (element-type AxisImportTitleDisk): @take by disk
 * @folders: (element-type utf8): the folders @take is in, as shown, at most
 *   20 ("Harbour Lights (2024)/Season 02 in TV")
 * @n_folders: how many there are
 * @n_others: the other files the index has in those folders, which stay;
 *   @others: (element-type utf8) a few of their names, as shown
 * @busy: (nullable): why nothing can be deleted now, in a sentence
 * @job_id: a deletion of the title's files is queued or running: its job
 * @import_id: an import of the title is open, which is why (@busy): the
 *   import, for a link to it
 * @retention_s: import.recycle_retention
 * @digest: what a deletion must find unchanged
 */
typedef struct
{
	const gchar  *module;
	gint64        owner_id;
	gint          season;
	gint64        title_id;
	gchar        *title_label;
	gchar        *label;
	gchar        *href;
	GPtrArray    *take;
	GPtrArray    *left;
	guint         n_videos;
	guint64       bytes;
	GPtrArray    *disks;
	GPtrArray    *folders;
	guint         n_folders;
	guint         n_others;
	GPtrArray    *others;
	gchar        *busy;
	gint64        job_id;
	gint64        import_id;
	gint64        retention_s;
	gchar        *digest;
} AxisImportTitleFiles;

AxisImportTitleFiles *
axis_import_title_files_new(
	const gchar *module,
	gint64       owner_id,
	gint         season
);

void
axis_import_title_files_free(AxisImportTitleFiles *plan);

G_DEFINE_AUTOPTR_CLEANUP_FUNC(AxisImportTitleFiles, axis_import_title_files_free)

/**
 * axis_import_title_files_judge:
 * @conn: the owner's transaction, which holds the title locked
 * @plan: the owner's part set
 * @videos: (element-type AxisImportTitleVideo): what the owner named
 *
 * Fills the rest of @plan from the index, the disks' states and the
 * settings (see above).  Looks at no disk and writes nothing.  Blocks on the
 * database.
 */
gboolean
axis_import_title_files_judge(
	AxisImport            *self,
	AxisDbConn            *conn,
	AxisImportTitleFiles  *plan,
	const GPtrArray       *videos,
	GError               **error
);

/**
 * axis_import_title_files_enqueue:
 * @conn: the owner's transaction (the job is queued in it)
 * @plan: a plan judged in that transaction, with nothing in the way (no
 *   @busy) and something to take
 * @user: who asks
 * @removed: the owner removes the title in that transaction: nothing is
 *   linked to it again when a file is put back
 *
 * Queues the job of @plan, and sets its @job_id.
 */
gboolean
axis_import_title_files_enqueue(
	AxisImport            *self,
	AxisDbConn            *conn,
	AxisImportTitleFiles  *plan,
	const gchar           *user,
	gboolean               removed,
	GError               **error
);

/**
 * AxisImportTitleFilesReport:
 * @moved: files moved into a recycle folder (@unrecorded of them with their
 *   record left to the cleanup); @bytes: their size
 * @gone: files no longer in the index (an earlier run took them)
 * @left: files left during the run, each said in @text
 * @remaining: files not looked at, because the run stopped
 * @folders_removed: empty folders removed
 * @stopped: the run stopped before the end (@text says why and what remains)
 * @cancelled: it stopped because its job was cancelled
 * @text: what was done, in sentences (the history's event)
 * @summary: the same in one line of at most 200 characters (the job's last
 *   progress message)
 */
typedef struct
{
	guint     moved;
	guint     unrecorded;
	guint64   bytes;
	guint     gone;
	guint     left;
	guint     remaining;
	guint     folders_removed;
	gboolean  stopped;
	gboolean  cancelled;
	gchar    *text;
	gchar    *summary;
} AxisImportTitleFilesReport;

void
axis_import_title_files_report_clear(AxisImportTitleFilesReport *report);

/**
 * axis_import_title_files_run:
 * @payload: the job's
 * @context: (nullable): the job's (progress, cancellation)
 * @report: (out caller-allocates): what was done
 *
 * The job (see above).  %FALSE only for a payload that names nothing and an
 * error of the database before anything was done; a run that stops says so in
 * @report.  Blocks on the database and the disks.
 */
gboolean
axis_import_title_files_run(
	AxisImport                  *self,
	JsonObject                  *payload,
	AxisJobContext              *context,
	AxisImportTitleFilesReport  *report,
	GError                     **error
);

/**
 * AxisImportTitleFilesJob:
 * @id: the job
 * @state: "queued", "running", "succeeded", "failed", "cancelled"
 * @season: the season whose files it deletes; -1 for the whole title
 * @label: what it deletes, in words (the plan's @label)
 * @progress, @message: how far it is, while it runs
 * @last_error: (nullable): why it stopped
 * @n_files: the files it was asked to take; @bytes: their size
 * @retention_s: how long the recycle folder keeps them
 * @removed: the title was removed with them
 */
typedef struct
{
	gint64   id;
	gchar   *state;
	gint     season;
	gchar   *label;
	gdouble  progress;
	gchar   *message;
	gchar   *last_error;
	guint    n_files;
	guint64  bytes;
	gint64   retention_s;
	gboolean removed;
} AxisImportTitleFilesJob;

void
axis_import_title_files_job_free(AxisImportTitleFilesJob *job);

/* When a file in a recycle folder is deleted for good, by the retention
 * import.recycle_retention: "after 2 days", "at the next clean-up" (0). */
gchar *
axis_import_retention_words(gint64 seconds);

G_DEFINE_AUTOPTR_CLEANUP_FUNC(AxisImportTitleFilesJob, axis_import_title_files_job_free)

/**
 * axis_import_title_files_job:
 * @job: (out) (transfer full) (nullable): the deletion of the title's files
 *   that is queued or running, or else the latest that ended in the last
 *   hour; %NULL for none
 *
 * For the title's page.  Reads only.
 */
gboolean
axis_import_title_files_job(
	AxisImport                *self,
	const gchar               *module,
	gint64                     owner_id,
	AxisImportTitleFilesJob  **job,
	GError                   **error
);

/**
 * axis_import_title_files_job_get:
 * @job_id: a job named by an address
 * @module: the owner's module the job must be of
 * @job: (out) (transfer full) (nullable): the deletion of a title's files of
 *   @module that is the job @job_id, or %NULL when there is no such job
 *
 * For the page a removal with files comes back to.  Reads only.
 */
gboolean
axis_import_title_files_job_get(
	AxisImport                *self,
	gint64                     job_id,
	const gchar               *module,
	AxisImportTitleFilesJob  **job,
	GError                   **error
);

/* At most this many files are named in a job's outcome, and on its page. */
#define AXIS_IMPORT_TITLE_FILES_SHOWN  50

/**
 * AxisImportTitleFilesDescription:
 *
 * A deletion of a title's files, for its job's page, in what was asked (the
 * payload) and what was done (the outcome its run wrote into the payload).
 *
 * What was asked: @module, @owner_id (0 for a series on disk that Axis does
 * not manage), @season (-1: the whole title), @title_id, @title_label,
 * @label ("season 1 of Harbour Lights (2024)"), @user (nullable: who asked),
 * @removed (the title was removed with it), @retention_s; @n_files of them,
 * @n_videos videos (the rest subtitles), @n_no_item on no episode, @bytes in
 * all; @asked: the first %AXIS_IMPORT_TITLE_FILES_SHOWN files as a person
 * reads their paths; @n_review_left the files the review left, @review_left
 * the first of them, "name (why)".
 *
 * The job: @state ("queued", "running", "succeeded", "failed",
 * "cancelled"), @finished_us (0 while it has not ended).
 *
 * What was done, when @has_outcome (the last run that ended): @moved files
 * (@moved_bytes) into the recycle folder of @disks (names), @gone already,
 * @left (each in @left_files, the first named, "name (why)"),
 * @remaining not looked at because it @stopped (@stop says why;
 * @cancelled), @folders_removed, @kept: the folders that stay with what
 * they still hold; @moved_files: the first files moved; @ended_us: when the
 * run ended.
 */
typedef struct
{
	gchar      *module;
	gint64      owner_id;
	gint        season;
	gint64      title_id;
	gchar      *title_label;
	gchar      *label;
	gchar      *user;
	gboolean    removed;
	gint64      retention_s;
	guint       n_files;
	guint       n_videos;
	guint       n_no_item;
	guint64     bytes;
	GPtrArray  *asked;
	guint       n_review_left;
	GPtrArray  *review_left;
	gchar      *state;
	gint64      finished_us;
	gboolean    has_outcome;
	guint       moved;
	guint64     moved_bytes;
	guint       gone;
	guint       left;
	guint       remaining;
	guint       folders_removed;
	gboolean    stopped;
	gboolean    cancelled;
	gchar      *stop;
	GPtrArray  *disks;
	GPtrArray  *left_files;
	GPtrArray  *kept;
	GPtrArray  *moved_files;
	gint64      ended_us;
} AxisImportTitleFilesDescription;

void
axis_import_title_files_description_free(AxisImportTitleFilesDescription *self);

G_DEFINE_AUTOPTR_CLEANUP_FUNC(AxisImportTitleFilesDescription, axis_import_title_files_description_free)

/**
 * axis_import_title_files_describe:
 * @job_id: a job
 * @out: (out) (transfer full) (nullable): what the deletion of a title's
 *   files that is the job @job_id was asked and did; %NULL when the job is
 *   not one
 *
 * For the job's page.  Reads only.
 */
gboolean
axis_import_title_files_describe(
	AxisImport                        *self,
	gint64                             job_id,
	AxisImportTitleFilesDescription  **out,
	GError                           **error
);

G_END_DECLS

#endif /* AXIS_IMPORT_H */
