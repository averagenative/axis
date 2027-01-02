/*
 * axis-import-run.c - the import job: from a completed download to a file
 * in the library, step by step, recorded so that a run that dies is carried
 * on by the next
 * SPDX-License-Identifier: AGPL-3.0-or-later
 *
 * The steps, and what is on disk and in import_file after each:
 *
 *   gate      storage writable, the title's root known, both volumes there;
 *             nothing written yet (else the import waits, saying why)
 *   decide    the walk, the probe, every file's decision (import_file rows
 *             replaced); a blocked import stops here, having written nothing
 *   folder    the title's folder exists (made now, or already)
 *   temp      import_file: dest_dir, dest_name, temp_name, temp_inode and
 *             step 'temp' are recorded BEFORE the temporary name is made;
 *             then it is linked or copied (and verified)
 *   publish   the final name, never replacing one (an upgrade to the same
 *             name: the old file is linked into the recycle folder first,
 *             then the names are swapped); step 'published' after
 *   link      one transaction: the file in the library index, the title's
 *             link to it, the import's mode and quality
 *   sidecars  subtitles and extras, the same way (a failure there is noted,
 *             never undoes the film)
 *   retire    an upgrade: the old files and their subtitles renamed into the
 *             recycle folder of their volume (import_recycle row 'moving'
 *             before, 'kept' after, in the transaction that drops the old
 *             file from the index)
 *   finish    one transaction: imported, the download imported, the recycled
 *             files' retention started, the title's history
 *   after     a Usenet download removed from its client (retried by the
 *             cleanup when it fails)
 *
 * A run that finds steps recorded looks at the disk first (recover()): a
 * temporary name whose final name already leads to its inode was published;
 * a temporary name left behind is removed (when another name of its file
 * exists, or it is a copy whose source is still there); a recycle row left
 * 'moving' is settled by where its inode is.  Then it carries on.
 *
 * A failure before publishing removes the temporary name and the folder
 * made for it (when empty): the library is as it was.
 */

#ifndef _GNU_SOURCE
#define _GNU_SOURCE
#endif

#include "import/axis-import-private.h"
#include "import/axis-import-disc.h"
#include "plugin/axis-plugin-manager.h"

#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/statvfs.h>
#include <unistd.h>

#include "compat/axis-compat-notify.h"
#include "library/axis-library-kind.h"
#include "library/axis-library-name.h"
#include "storage/axis-storage-error.h"
#include "storage/axis-storage-path.h"
#include "storage/axis-volume-write.h"

/* Retries of a failed placement are this far apart. */
#define PLACE_RETRY_S   60
/* A failed probe is tried again after this many seconds times the attempt. */
#define PROBE_RETRY_S   300

typedef struct
{
	gint     parent;	/* a dup, owned */
	gchar   *name;
	guint64  ino;
} MadeDir;

typedef struct
{
	AxisImport            *self;
	AxisJobContext        *context;
	AxisImportReport      *report;
	gint64                 import_id;
	AxisImportSettings     settings;
	gboolean               crashed;

	/* The import's row. */
	gchar                 *module;
	gchar                 *state;
	gchar                 *kind;
	gint64                 download_id;
	gint64                 owner_id;
	gint64                 source_volume_id;
	gchar                 *source_path;
	gchar                 *release_name;
	AxisDownloadProtocol   protocol;
	gboolean               protocol_known;
	gint                   chosen;
	gchar                **overrides;
	gchar                 *override_by;
	gchar                 *requested_by;
	gint                   attempts;
	gboolean               was_blocked;
	/* Assigned by hand (add-force-grab-and-assign, slice B): what a person
	 * said the files are (AxisImportAssigned; NULL: nothing was assigned),
	 * who said it, and whether the import was opened to wait for that. */
	GPtrArray             *assigned;
	gchar                 *assigned_by;
	gboolean               assign_first;

	/* What it is for and where it goes. */
	const AxisImportOwner *owner;
	AxisImportTarget      *target;
	AxisRootInfo          *root;
	AxisVolumeGuard       *dest;
	AxisVolumeGuard       *source;	/* == dest on one volume */
	gboolean               same_volume;

	/* What was found and decided. */
	GPtrArray             *found;
	AxisImportVerdict      verdict;
	AxisRelease           *grab;
	gchar                 *mode;	/* "hardlink", "copy" */
	gchar                 *mode_text;
	/* (An album on one disk) why its songs are not written with their
	 * tags: the disk has no room for the copies tagging makes (tag_room()). */
	gchar                 *untag_why;

	/* Placing. */
	gint                   root_fd;
	gint                   film_fd;	/* the title's folder */
	gchar                 *folder;	/* its name (bytes, UTF-8) */
	gchar                 *dest_dir;	/* its stored form, relative to the root */
	gchar                 *stem;	/* the film's file without its extension */
	GArray                *made;	/* MadeDir */
	gint64                 film_row;	/* import_file.id of the film */
	gchar                 *film_name;	/* its final name */
	guint64                film_inode;
	gboolean               film_upgrade;	/* recorded by an earlier run */
	/* (nullable) A film placed by an earlier run: the library files its
	 * decision replaces (import_file.replaces); NULL when not recorded (an
	 * import decided before 0094_import_replaces.sql). */
	GArray                *film_replaces;
	gint64                 film_library_id;
	GString               *notes;	/* what went wrong but did not stop it */
	guint                  recycled;

	/* File by file (an owner with match()). */
	AxisImportUnitsVerdict units;
	GHashTable            *kept;	/* paths an earlier run took */
	/* The episodes this import has placed a file for, by this run or an
	 * earlier one ("<season>:<number>"), and the old files that also hold
	 * episodes outside the unit they were met in, every one of which this
	 * import places (AxisImportExisting, borrowed from the units): retired
	 * at the end of the run once all of those are placed
	 * (retire_deferred()), and left otherwise. */
	GHashTable            *placed_episodes;
	GPtrArray             *deferred;
	gboolean               retiring_deferred;
	/* The episodes whose files stay beside a file this import placed, its
	 * grab replacing nothing (AxisImportUnit.beside, grab-fills-missing-
	 * episode): each has two files now, and the import says so once, at the
	 * end.  The first BESIDE_NAMED by name, and how many in all. */
	GPtrArray             *beside;
	guint                  n_beside;
	GHashTable            *placed_beside;

	/* A move (import.take_files): a torrent's client has let go of it, as
	 * recorded in client_removal ("done" or "gone"; NULL: not asked). */
	gchar                 *released;
	/* An earlier run asked the client to let go of the torrent (recorded
	 * before it asked: import.release_asked_at). */
	gboolean               asked_before;
	/* Which client and which torrent Axis asked (import.release_client_id,
	 * release_ref): asked about again by its hash when the download's own
	 * record can no longer be used. */
	gint64                 release_client_id;
	gchar                 *release_ref;
	/* A file of the import may be in one place only, and that place is not
	 * where the import can take it on from (a temporary name that may be
	 * the file's only one, a folder replaced, a published file no longer
	 * at its name): it is noted, its row keeps it recorded, and the import
	 * stops for a person, with @stranded_code (NULL: "moved_file_kept"). */
	gboolean               stranded;
	const gchar           *stranded_code;
	/* An album whose files are replaced: a new file that waits under its
	 * temporary name while the download's is gone gets no other name (recover()),
	 * as the old one would stay beside it.  @ready_kept of them stay there;
	 * @none_replaced: and no song has its new file yet. */
	gboolean               ready_only;
	gboolean               none_replaced;
	guint                  ready_kept;
	/* A strand that time will not clear (every one but a folder or a name
	 * that cannot be read now, which the import looks at again a few times
	 * before a person is asked). */
	gboolean               strand_lasting;
	/* A folder this run made could not be flushed to the disk in its
	 * parent: a move across volumes keeps the download's files. */
	gboolean               folders_unsynced;
	/* The torrent's client has it in another category or label than Axis's
	 * (a person moved it there): it is left at its client, and its files are
	 * hardlinked or copied, never moved (client_removal "kept"). */
	gboolean               not_ours;
	/* No import: a duplicate a person removes (axis_import_retire_duplicate()).
	 * What it was a file of and who removes it, for its recycle row. */
	const gchar           *dup_label;
	const gchar           *dup_user;
	/* (by-hand) And the title it is a file of, and how, so that a person
	 * who puts it back has it linked to that again. */
	const gchar           *dup_module;
	gint64                 dup_owner;
	const AxisImportFileLink *dup_link;
	/* Files an earlier run moved into the recycle folder and whose record
	 * recover_recycled() finished ("<volume>:<inode>"): retired already, so
	 * that retire_list() does not try them again. */
	GHashTable            *retired;
	GHashTable            *let_go; /* scopes plugins let be replaced in this run (replace:FILE:INODE) */
	/* The download's disc folders, and its DVD titles to assemble
	 * (dvd-disc-folders). */
	GPtrArray             *discs;
	GPtrArray             *disc_rows;
	/* What is asked about again before the file gets its name (borrowed),
	 * and what a plugin said then. */
	GPtrArray       *asking;
	AxisPluginGuard  refused;
	gchar           *refused_scope;
	gchar           *refused_who;
	gchar           *refused_reason;
	/* Where a title's files go (series-existing-folder,
	 * movies-existing-folder, choose_place()): the title's library folder as
	 * its owner gave it (@series_root_id, a film's too); the folder used in
	 * the run's root, by its name (bytes; %NULL: the folder Axis names), and
	 * whether the target's season folders are of it (a series').
	 * @anchored: earlier runs of the import placed or recorded files, and the
	 * run keeps their library folder and folder (@anchor_top: its stored
	 * name), with the season folder each season got then (@season_dirs:
	 * season (GINT_TO_POINTER(season + 1)) -> stored name).  @elsewhere: the
	 * folder is the title's own on another disk than its library folder's,
	 * adopted by the checks, so that a copy there that finds no room goes to
	 * the folder Axis names instead (@elsewhere_from: its library folder, and
	 * @elsewhere_shown: its name, for the sentence).  @place_note: what was
	 * chosen and why, one sentence for the import's text (nullable). */
	gint64           series_root_id;
	gchar           *adopted;
	gboolean         adopted_seasons;
	gboolean         anchored;
	gchar           *anchor_top;
	GHashTable      *season_dirs;
	gboolean         elsewhere;
	gchar           *elsewhere_from;
	gchar           *elsewhere_shown;
	gchar           *place_note;
	/* The run of a book (an owner with book_judge(), axis-import-book.c):
	 * one file, placed in two folders of the target's names, never over
	 * anything, with no probe.  Taken up after the file was given its name,
	 * what that file says, read again (@book_reread, and its SHA-256). */
	gboolean         book;
	/* The run of an album (an owner with album_decide(), axis-import-
	 * album.c): its audio files probed, the owner's decision on them all,
	 * and the files it takes placed file by file, as a series' are. */
	gboolean         album;
	/* (The same, task 8.15 of add-music-module) The album's files give way
	 * to the download's, as a person confirmed (the target's @album_replace):
	 * all of them, or none (replace_stage()). */
	gboolean         replacing;
	AxisBookFile    *book_reread;
	gchar           *book_reread_sha;
	/* A book handed to an ingest folder (stage 2, hand_over()): its
	 * import_handover row as read or written (@ho_step %NULL: none).  The
	 * names are bytes (@ho_dest_name the one the book gets at the folder's
	 * top), @ho_source_path the stored form of the download's file in the
	 * download. */
	gchar           *ho_step;
	gint64           ho_root_id;
	gint64           ho_volume_id;
	gchar           *ho_folder;
	gchar           *ho_source_path;
	gint64           ho_source_inode;
	gchar           *ho_work_name;
	guint64          ho_work_inode;
	gchar           *ho_dest_name;
	guint64          ho_dest_inode;
	guint64          ho_size;
	gchar           *ho_sha256;
	/* The folder the hand-over began in is no longer a library folder
	 * (removed before Axis refused that): the run finishes it there, by the
	 * place recorded, and records it with no folder. */
	gboolean         ho_root_gone;
	/* A book's run: an earlier run of the import began to file its file
	 * (has_begun()), and it goes on as it began. */
	gboolean         book_begun;
} Run;

static gboolean ask_again(Run *run, GError **error);
static gboolean place_holds(AxisVolumeGuard *guard, gchar **parts, guint n, gint64 inode, gboolean *unknown);

/* The role of a run's one main file: a film's, or a book's (the run of a
 * book, add-books-module).  A film's run never gives "book". */
static gboolean
main_role(const gchar *role)
{
	return g_strcmp0(role, "film") == 0 || g_strcmp0(role, "book") == 0;
}
static AxisPluginGuard ask_replace(Run *run, const AxisImportExisting *e, gchar **scope, gchar **who, gchar **reason);

/* The block of a run stranded (Run.stranded). */
#define STRANDED_CODE(run) ((run)->stranded_code != NULL ? (run)->stranded_code : "moved_file_kept")

/* Whether @mode moves the download's file (it is not left where it was). */
static gboolean
mode_moves(const gchar *mode)
{
	return g_strcmp0(mode, "move") == 0 || g_strcmp0(mode, "move_copy") == 0;
}

/* Whether @mode writes a copy (the download's file being read, not
 * renamed or linked). */
static gboolean
mode_copies(const gchar *mode)
{
	return g_strcmp0(mode, "copy") == 0 || g_strcmp0(mode, "move_copy") == 0;
}

static void
made_dir_clear(gpointer data)
{
	MadeDir *dir = data;

	if (dir->parent >= 0)
		close(dir->parent);
	g_free(dir->name);
}

static void
run_clear(Run *run)
{
	g_free(run->module);
	g_free(run->state);
	g_free(run->kind);
	g_free(run->source_path);
	g_free(run->release_name);
	g_strfreev(run->overrides);
	g_free(run->refused_scope);
	g_free(run->refused_who);
	g_free(run->refused_reason);
	g_free(run->override_by);
	g_free(run->requested_by);
	g_clear_pointer(&run->assigned, g_ptr_array_unref);
	g_free(run->assigned_by);
	axis_import_target_free(run->target);
	axis_root_info_free(run->root);
	if (run->source != NULL && run->source != run->dest)
		axis_volume_guard_release(run->source);
	axis_volume_guard_release(run->dest);
	g_clear_pointer(&run->found, g_ptr_array_unref);
	g_clear_pointer(&run->discs, g_ptr_array_unref);
	g_clear_pointer(&run->disc_rows, g_ptr_array_unref);
	axis_import_verdict_clear(&run->verdict);
	axis_release_free(run->grab);
	g_free(run->mode);
	g_free(run->mode_text);
	g_free(run->untag_why);
	if (run->root_fd >= 0)
		close(run->root_fd);
	if (run->film_fd >= 0)
		close(run->film_fd);
	g_free(run->folder);
	g_free(run->dest_dir);
	g_free(run->stem);
	if (run->made != NULL)
		g_array_unref(run->made);
	g_free(run->film_name);
	g_clear_pointer(&run->film_replaces, g_array_unref);
	if (run->notes != NULL)
		g_string_free(run->notes, TRUE);
	axis_import_units_verdict_clear(&run->units);
	g_clear_pointer(&run->kept, g_hash_table_unref);
	g_clear_pointer(&run->placed_episodes, g_hash_table_unref);
	g_clear_pointer(&run->deferred, g_ptr_array_unref);
	g_clear_pointer(&run->beside, g_ptr_array_unref);
	g_clear_pointer(&run->placed_beside, g_hash_table_unref);
	g_clear_pointer(&run->retired, g_hash_table_unref);
	g_clear_pointer(&run->let_go, g_hash_table_unref);
	g_free(run->released);
	g_free(run->release_ref);
	g_free(run->adopted);
	g_free(run->anchor_top);
	g_clear_pointer(&run->season_dirs, g_hash_table_unref);
	g_free(run->elsewhere_from);
	g_free(run->elsewhere_shown);
	g_free(run->place_note);
	g_clear_pointer(&run->book_reread, axis_book_file_free);
	g_free(run->book_reread_sha);
	g_free(run->ho_step);
	g_free(run->ho_folder);
	g_free(run->ho_source_path);
	g_free(run->ho_work_name);
	g_free(run->ho_dest_name);
	g_free(run->ho_sha256);
	axis_import_settings_clear(&run->settings);
}

static void
note(
	Run         *run,
	const gchar *format,
	...
) G_GNUC_PRINTF(2, 3);

static void
note(
	Run         *run,
	const gchar *format,
	...
){
	va_list ap;

	if (run->notes->len > 0)
		g_string_append_c(run->notes, ' ');
	va_start(ap, format);
	g_string_append_vprintf(run->notes, format, ap);
	va_end(ap);
}

/* The run is stranded (Run.stranded), for @code (NULL: the default block);
 * @transient: by an error that time may clear (a folder that cannot be read
 * now), so that the import may look again a few times before a person is
 * asked. */
static void
strand(
	Run         *run,
	const gchar *code,
	gboolean     transient
){
	run->stranded = TRUE;
	if (run->stranded_code == NULL && code != NULL)
		run->stranded_code = code;
	if (!transient)
		run->strand_lasting = TRUE;
}

/* Errors of a folder or a name that may well be gone in a minute: an I/O
 * error, no file descriptor left, access refused (a person fixing the
 * permissions, a mount coming back). */
static gboolean
errno_transient(gint err)
{
	return err == EIO || err == EMFILE || err == ENFILE || err == EACCES || err == EBUSY || err == ENOMEM;
}

static gboolean
error_transient(const GError *error)
{
	return error != NULL && error->domain == G_IO_ERROR && (error->code == G_IO_ERROR_PERMISSION_DENIED ||
		error->code == G_IO_ERROR_TOO_MANY_OPEN_FILES || error->code == G_IO_ERROR_BUSY ||
		error->code == G_IO_ERROR_FAILED);
}

/* The hook at @step; %TRUE to carry on.  A crash stops everything. */
static gboolean
step(
	Run          *run,
	const gchar  *name,
	gint64        file_id,
	GError      **error
){
	switch (axis_import_hook(run->self, name, run->import_id, file_id)) {
	case AXIS_IMPORT_HOOK_FAIL:
		g_set_error(error, G_IO_ERROR, G_IO_ERROR_FAILED, "A failure was injected at the step \"%s\".", name);
		return FALSE;
	case AXIS_IMPORT_HOOK_CRASH:
		run->crashed = TRUE;
		g_set_error(error, G_IO_ERROR, G_IO_ERROR_CANCELLED, "The run was stopped at the step \"%s\", as a daemon "
			"that died there would be.", name);
		return FALSE;
	default:
		return TRUE;
	}
}

static gboolean
cancelled(
	Run     *run,
	GError **error
){
	if (run->context != NULL && axis_job_context_is_cancelled(run->context)) {
		g_set_error_literal(error, G_IO_ERROR, G_IO_ERROR_CANCELLED, "stopped");
		return TRUE;
	}
	return FALSE;
}

/* Whether placing a file failed because the job was told to stop (the
 * daemon stopping, the job cancelled): not a failure of the placement, so
 * nothing is counted against the import; the run ends there, and the job
 * is given back. */
static gboolean
stopped_by_job(
	Run          *run,
	const GError *failure
){
	return g_error_matches(failure, G_IO_ERROR, G_IO_ERROR_CANCELLED) && run->context != NULL &&
		axis_job_context_is_cancelled(run->context);
}

/* ── Reading the row ────────────────────────────────────────────── */

static gchar **
codes_from_array(const gchar *text)
{
	g_autofree gchar *inner = NULL;
	gsize n = text != NULL ? strlen(text) : 0;

	if (n < 2 || text[0] != '{' || text[n - 1] != '}')
		return g_new0(gchar *, 1);
	inner = g_strndup(text + 1, n - 2);
	if (inner[0] == '\0')
		return g_new0(gchar *, 1);
	return g_strsplit(inner, ",", 32);
}

static gboolean
load(
	Run     *run,
	GError **error
){
	g_autoptr(AxisDbResult) row = NULL;
	g_autofree gchar *id = axis_import_int_text(run->import_id);
	const gchar *params[1];
	const gchar *text;

	params[0] = id;
	if (!axis_db_pool_exec(run->self->pool, "SELECT module, state, kind, download_id, owner_id, source_volume_id,"
	        " source_path, release_name, protocol, chosen_position, override_codes::text, override_by, requested_by,"
	        " attempts, CASE WHEN client_removal IN ('done', 'gone') THEN client_removal END,"
	        " release_asked_at IS NOT NULL, release_client_id, release_ref, assign_first FROM import"
	        " WHERE id = $1::bigint", 1, params, &row, error))
		return FALSE;
	if (axis_db_result_get_n_rows(row) == 0) {
		g_set_error_literal(error, AXIS_IMPORT_ERROR, AXIS_IMPORT_ERROR_NOT_FOUND, "There is no such import.");
		return FALSE;
	}
	run->module = g_strdup(axis_db_result_get_text(row, 0, 0));
	run->state = g_strdup(axis_db_result_get_text(row, 0, 1));
	run->kind = g_strdup(axis_db_result_get_text(row, 0, 2));
	axis_db_result_get_int64(row, 0, 3, &run->download_id);
	axis_db_result_get_int64(row, 0, 4, &run->owner_id);
	axis_db_result_get_int64(row, 0, 5, &run->source_volume_id);
	run->source_path = g_strdup(axis_db_result_get_text(row, 0, 6));
	run->release_name = g_strdup(axis_db_result_get_text(row, 0, 7));
	text = axis_db_result_get_text(row, 0, 8);
	run->protocol_known = text != NULL && axis_download_protocol_from_string(text, &run->protocol);
	run->chosen = -1;
	if (!axis_db_result_is_null(row, 0, 9)) {
		gint64 chosen = -1;

		axis_db_result_get_int64(row, 0, 9, &chosen);
		run->chosen = (gint)chosen;
	}
	run->overrides = codes_from_array(axis_db_result_get_text(row, 0, 10));
	run->override_by = g_strdup(axis_db_result_get_text(row, 0, 11));
	run->requested_by = g_strdup(axis_db_result_get_text(row, 0, 12));
	{
		gint64 attempts = 0;

		axis_db_result_get_int64(row, 0, 13, &attempts);
		run->attempts = (gint)attempts;
	}
	/* A torrent's client let go of it before its files were moved (an
	 * earlier run of this import asked). */
	run->released = g_strdup(axis_db_result_get_text(row, 0, 14));
	/* An earlier run asked the client to let go of it. */
	run->asked_before = g_strcmp0(axis_db_result_get_text(row, 0, 15), "t") == 0;
	axis_db_result_get_int64(row, 0, 16, &run->release_client_id);
	run->release_ref = g_strdup(axis_db_result_get_text(row, 0, 17));
	axis_db_result_get_boolean(row, 0, 18, &run->assign_first);
	/* What a person assigned by hand, if they did. */
	return axis_import_assigned_load(run->self, NULL, run->import_id, &run->assigned, &run->assigned_by, error);
}

/* Nothing is assigned by hand yet, and the import was opened to be assigned
 * by hand, or its owner holds it although the title is known (a series whose
 * numbering changed since the grab: its files' names would be read against
 * the wrong one).  Its files are read and recorded, so that a person can
 * say what each is, and nothing is imported by the names. */
static gboolean
waits_for_assignment(const Run *run)
{
	return (run->assign_first || (run->target != NULL && run->target->hold != NULL)) && run->assigned == NULL;
}

static const gchar assign_first_text[] = "This import was opened to be assigned by hand: Axis read the files and "
	"imported nothing. Select \"Assign by hand\" to say what each file is.";

static gboolean block_one(Run *run, const gchar *code, gboolean overridable, const gchar *text, GError **error);

/* The block of an import that waits_for_assignment(). */
static gboolean
block_waiting(
	Run     *run,
	GError **error
){
	if (run->target != NULL && run->target->hold != NULL)
		return block_one(run, "no_title", FALSE, run->target->hold, error);
	return block_one(run, "assign", FALSE, assign_first_text, error);
}

/* Whether the download's other files are left where they are once the
 * import ends: always when its files were assigned by hand.  The person
 * chose some files and left the rest alone, so nothing of the rest is
 * deleted by the import: the download is not removed from its client with
 * its files, and its folder is not deleted.  (They clear it themselves, on
 * the Leftovers page.) */
static gboolean
leaves_files(const Run *run)
{
	return run->assigned != NULL;
}

/* Whether the import's source is a folder that a built-in download client
 * left a download in for its import (a YouTube video fetched for an episode,
 * a direct source's file): a folder of its own in the kind's folder of
 * Axis's own, by the kind's own word (AxisDownloadKindInfo.own_folder).  Read
 * from the paths alone; the walk reaches it through the volume guard like
 * any download, following no link. */
static gboolean
builtin_place(const Run *run)
{
	if (run->download_id <= 0 || !run->protocol_known || run->root == NULL || run->source_path == NULL)
		return FALSE;
	return axis_downloads_own_place(run->self->downloads, run->protocol, run->source_volume_id == run->root->volume_id ?
		run->root->rel_path : NULL, run->source_path);
}

/* Whether the import's download is a built-in client's: Axis's own, which
 * keeps nothing to remove and is not asked to let go of anything. */
static gboolean
builtin_download(const Run *run)
{
	return run->download_id > 0 && run->protocol_known && axis_download_protocol_is_builtin(run->protocol);
}

/* Nothing of what was read is taken (the import waits for the assignment):
 * its rows say so. */
static void
nothing_accepted(Run *run)
{
	guint i;

	for (i = 0; i < run->found->len; i++) {
		AxisImportFound *f = g_ptr_array_index(run->found, i);
		guint k;

		if (!f->accepted)
			continue;
		f->accepted = FALSE;
		if (!main_role(f->role))
			f->role = NULL;
		/* (What it would have been imported as is not said: it was not.) */
		for (k = f->reasons != NULL ? f->reasons->len : 0; k > 0; k--) {
			if (g_strcmp0(((const AxisImportReason *)g_ptr_array_index(f->reasons, k - 1))->code, "episode") == 0)
				g_ptr_array_remove_index(f->reasons, k - 1);
		}
		axis_import_found_reason(f, "waits", FALSE, "Read, and not imported: the import waits for a person to say "
			"what its files are.");
	}
}

/* ── States ─────────────────────────────────────────────────────── */

/* A note in the title's history, in its own transaction. */
static void
history(
	Run         *run,
	const gchar *kind,
	const gchar *text
){
	g_autoptr(GError) error = NULL;
	AxisDbConn *conn;

	if (run->owner == NULL || run->target == NULL || run->owner->info->note == NULL)
		return;
	conn = axis_db_pool_acquire(run->self->pool, &error);
	if (conn == NULL ||
	    !run->owner->info->note(run->owner->data, conn, run->target, kind, text, NULL, &error))
		g_warning("import %" G_GINT64_FORMAT ": its history could not be written: %s", run->import_id,
			error != NULL ? error->message : "no connection");
	if (conn != NULL)
		axis_db_pool_release(run->self->pool, conn);
}

/* The import waits, for @code, and is looked at again after @after_s.  With
 * @note its title's history says so, once for each kind of wait. */
static gboolean
set_waiting(
	Run          *run,
	const gchar  *code,
	const gchar  *text,
	gint64        after_s,
	gboolean      count_attempt,
	gboolean      note,
	GError      **error
){
	g_autoptr(AxisDbResult) result = NULL;
	g_autofree gchar *id = axis_import_int_text(run->import_id);
	g_autofree gchar *after = axis_import_int_text(MAX(after_s, 0));
	g_autofree gchar *cut = axis_import_text_cut(text, 2000);
	const gchar *params[5];

	params[0] = id;
	params[1] = code;
	params[2] = cut;
	params[3] = after;
	params[4] = count_attempt ? "true" : "false";
	if (!axis_db_pool_exec(run->self->pool, "UPDATE import SET state = 'waiting', reason = $2, reason_text = $3,"
	        " blockers = '[]', retry_after = now() + $4::integer * interval '1 second',"
	        " attempts = attempts + CASE WHEN $5::boolean THEN 1 ELSE 0 END, updated_at = now()"
	        " WHERE id = $1::bigint RETURNING (SELECT i.reason FROM import i WHERE i.id = $1::bigint)", 5, params,
	        &result, error))
		return FALSE;
	/* Its history learns of the first wait of each kind. */
	if (note && axis_db_result_get_n_rows(result) > 0 && g_strcmp0(axis_db_result_get_text(result, 0, 0), code) != 0)
		history(run, "import_waiting", text);
	if (run->report != NULL) {
		run->report->state = "waiting";
		run->report->reason = g_intern_string(code);
	}
	return TRUE;
}

static gboolean
wait_for(
	Run          *run,
	const gchar  *code,
	const gchar  *text,
	gint64        after_s,
	gboolean      count_attempt,
	GError      **error
){
	return set_waiting(run, code, text, after_s, count_attempt, TRUE, error);
}

/* The import is blocked, with every reason. */
static gboolean
block_with(
	Run              *run,
	const gchar      *code,
	const gchar      *summary,
	const GPtrArray  *blockers,
	GError          **error
){
	g_autoptr(AxisDbResult) result = NULL;
	g_autofree gchar *id = axis_import_int_text(run->import_id);
	g_autofree gchar *cut = axis_import_text_cut(summary, 2000);
	g_autofree gchar *json = axis_import_reasons_to_json(blockers);
	const gchar *params[4];

	params[0] = id;
	params[1] = code;
	params[2] = cut;
	params[3] = json;
	if (!axis_db_pool_exec(run->self->pool, "UPDATE import SET state = 'blocked', reason = $2, reason_text = $3,"
	        " blockers = $4::jsonb, retry_after = NULL, updated_at = now() WHERE id = $1::bigint"
	        " RETURNING (SELECT i.state FROM import i WHERE i.id = $1::bigint)", 4, params, &result, error))
		return FALSE;
	if (axis_db_result_get_n_rows(result) > 0 && g_strcmp0(axis_db_result_get_text(result, 0, 0), "blocked") != 0) {
		g_autofree gchar *text = g_strdup_printf("Its import is blocked: %s", cut);
		gboolean anyway = FALSE;
		guint i;

		history(run, "import_blocked", text);
		/* No file in the download it can take, and nothing a person can
		 * import anyway: an owner's grab by hand lets go of what it claimed.
		 * What a person can put right (a volume, a root, a name) keeps it.
		 * A book's file locked by DRM: its owner puts the release on the
		 * book's blocklist and searches again. */
		for (i = 0; blockers != NULL && i < blockers->len; i++)
			anyway = anyway || ((const AxisImportReason *)g_ptr_array_index(blockers, i))->overridable;
		if (!anyway && (g_strcmp0(code, "nothing_wanted") == 0 || g_strcmp0(code, "no_video") == 0 ||
		        g_strcmp0(code, "archive") == 0 || g_strcmp0(code, "no_book") == 0 ||
		        g_strcmp0(code, "book_locked") == 0) &&
		    run->owner != NULL && run->target != NULL && run->owner->info->stuck != NULL) {
			g_autoptr(GError) local = NULL;
			AxisDbConn *conn = axis_db_pool_acquire(run->self->pool, &local);

			if (conn == NULL || !run->owner->info->stuck(run->owner->data, conn, run->target, code, cut, &local))
				g_warning("import %" G_GINT64_FORMAT ": its grab could not be let go: %s", run->import_id,
					local != NULL ? local->message : "no connection");
			if (conn != NULL)
				axis_db_pool_release(run->self->pool, conn);
		}
	}
	if (run->report != NULL) {
		run->report->state = "blocked";
		run->report->reason = g_intern_string(code);
	}
	return TRUE;
}

/* Blocked for one reason. */
static gboolean
block_one(
	Run          *run,
	const gchar  *code,
	gboolean      overridable,
	const gchar  *text,
	GError      **error
){
	g_autoptr(GPtrArray) blockers = g_ptr_array_new_with_free_func((GDestroyNotify)axis_import_reason_free);

	g_ptr_array_add(blockers, axis_import_reason_new(code, text, overridable));
	return block_with(run, code, text, blockers, error);
}

/* ── Recording what was found ───────────────────────────────────── */

static const gchar *
kind_name(const AxisImportFound *f)
{
	switch (f->type) {
	case AXIS_IMPORT_FOUND_LINK:
		return "link";
	case AXIS_IMPORT_FOUND_SPECIAL:
	case AXIS_IMPORT_FOUND_FOLDER:
		return "special";
	default:
		break;
	}
	switch (f->kind) {
	case AXIS_IMPORT_FILE_VIDEO:
		return "video";
	case AXIS_IMPORT_FILE_SUBTITLE:
		return "subtitle";
	case AXIS_IMPORT_FILE_ARCHIVE:
		return "archive";
	case AXIS_IMPORT_FILE_BOOK:
		return "book";
	case AXIS_IMPORT_FILE_AUDIO:
		return "audio";
	default:
		return "other";
	}
}

/* The decisions replace what an earlier run recorded (recover() made sure
 * no temporary name of those is left). */
static gboolean
store_found(
	Run     *run,
	GError **error
){
	g_autofree gchar *id = axis_import_int_text(run->import_id);
	AxisDbConn *conn = axis_db_pool_acquire(run->self->pool, error);
	const gchar *params[13];
	gboolean ok;
	guint i;

	if (conn == NULL)
		return FALSE;
	params[0] = id;
	ok = axis_db_conn_begin(conn, error) &&
		axis_db_conn_exec(conn, "DELETE FROM import_file WHERE import_id = $1::bigint", 1, params, NULL, error);
	for (i = 0; ok && i < run->found->len; i++) {
		AxisImportFound *f = g_ptr_array_index(run->found, i);
		g_autoptr(AxisDbResult) inserted = NULL;
		g_autofree gchar *position = axis_import_int_text(f->position);
		g_autofree gchar *size = f->type == AXIS_IMPORT_FOUND_FILE ? axis_import_int_text((gint64)f->size) : NULL;
		g_autofree gchar *inode = f->type == AXIS_IMPORT_FOUND_FILE ? axis_import_int_text((gint64)f->inode) : NULL;
		g_autofree gchar *reasons = axis_import_reasons_to_json(f->reasons);
		g_autofree gchar *duration = f->probe_ok ? axis_import_int_text(f->duration_ms) : NULL;
		g_autofree gchar *width = f->probe_ok ? axis_import_int_text(f->width) : NULL;
		g_autofree gchar *height = f->probe_ok ? axis_import_int_text(f->height) : NULL;
		g_autofree gchar *codec = axis_import_text_cut(f->video_codec, 60);
		g_autofree gchar *probe = axis_import_text_cut(f->probe_text, 1000);

		params[1] = position;
		params[2] = f->path;
		params[3] = kind_name(f);
		params[4] = size;
		params[5] = inode;
		params[6] = f->role;
		params[7] = f->accepted ? "true" : "false";
		params[8] = reasons;
		params[9] = duration;
		params[10] = width;
		params[11] = height;
		params[12] = codec;
		ok = axis_db_conn_exec(conn, "INSERT INTO import_file (import_id, position, path, kind, size, inode, role,"
			" accepted, reasons, duration_ms, width, height, video_codec) VALUES ($1::bigint, $2::integer, $3, $4,"
			" $5::bigint, $6::bigint, $7, $8::boolean, $9::jsonb, $10::bigint, $11::integer, $12::integer, $13)"
			" RETURNING id", 13, params, &inserted, error);
		if (ok && probe != NULL) {
			const gchar *more[2];

			more[0] = axis_db_result_get_text(inserted, 0, 0);
			more[1] = probe;
			ok = axis_db_conn_exec(conn, "UPDATE import_file SET probe_text = $2 WHERE id = $1::bigint", 2, more, NULL,
				error);
		}
		/* An album's song: what the probe read of it, for a run taken up
		 * after it was moved out of the download (align_found()). */
		if (ok && run->album && f->kind == AXIS_IMPORT_FILE_AUDIO && f->media != NULL) {
			g_autofree gchar *audio = axis_import_album_media_json(f->media);
			const gchar *more[2];

			more[0] = axis_db_result_get_text(inserted, 0, 0);
			more[1] = audio;
			ok = audio == NULL || axis_db_conn_exec(conn, "UPDATE import_file SET audio = $2::jsonb WHERE id = $1::bigint",
				2, more, NULL, error);
		}
		/* The row's id names the file's temporary name. */
		if (ok)
			axis_db_result_get_int64(inserted, 0, 0, &f->row_id);
		if (ok && f == run->verdict.film)
			run->film_row = f->row_id;
	}
	ok = ok && axis_db_conn_commit(conn, error);
	axis_db_conn_rollback(conn, NULL);
	axis_db_pool_release(run->self->pool, conn);
	return ok;
}

/* ── Opening folders of a volume ────────────────────────────────── */

/* The bytes of a stored path's parts. */
static gchar **
stored_parts(const gchar *stored)
{
	g_autoptr(GString) bytes = NULL;

	if (stored == NULL || stored[0] == '\0')
		return g_new0(gchar *, 1);
	if (!axis_library_name_decode(stored, &bytes) || memchr(bytes->str, '\0', bytes->len) != NULL)
		return NULL;
	return g_strsplit(bytes->str, "/", AXIS_LIBRARY_DEPTH_MAX + 1);
}

gchar **
axis_import_stored_parts(const gchar *stored)
{
	return stored_parts(stored);
}

/* The folder @parts below @top (not consumed), no link, the same device.
 * Fails with %G_IO_ERROR_NOT_FOUND only when a folder on the way is not
 * there (ENOENT); with %AXIS_STORAGE_ERROR_NOT_CONTAINED for a link or
 * another filesystem or something that is not a folder on the way; and with
 * the system's error otherwise (it cannot be opened now: EACCES, EIO,
 * EMFILE), which tells nothing of what is there. */
static gint
open_below(
	gint                top,
	gchar             **parts,
	guint               n,
	guint64             dev,
	GError            **error
){
	gint current = openat(top, ".", O_RDONLY | O_DIRECTORY | O_NOCTTY | O_CLOEXEC);
	guint i;

	if (current < 0) {
		g_set_error(error, G_IO_ERROR, g_io_error_from_errno(errno), "Cannot open a folder: %s", g_strerror(errno));
		return -1;
	}
	for (i = 0; i < n && parts[i] != NULL; i++) {
		struct stat st;
		gint next = openat(current, parts[i], O_RDONLY | O_DIRECTORY | O_NOFOLLOW | O_NOCTTY | O_CLOEXEC);

		close(current);
		if (next < 0 || fstat(next, &st) != 0 || (guint64)st.st_dev != dev) {
			gint err = next < 0 ? errno : EXDEV;

			if (next >= 0)
				close(next);
			if (err == ENOENT)
				g_set_error(error, G_IO_ERROR, G_IO_ERROR_NOT_FOUND, "A folder on the way is not there (%s).",
					g_strerror(err));
			else if (err == ELOOP || err == ENOTDIR || err == EXDEV)
				g_set_error(error, AXIS_STORAGE_ERROR, AXIS_STORAGE_ERROR_NOT_CONTAINED,
					"A folder on the way is not there as it was (%s).", g_strerror(err));
			else
				g_set_error(error, G_IO_ERROR, g_io_error_from_errno(err), "A folder on the way cannot be opened now "
					"(%s).", g_strerror(err));
			return -1;
		}
		current = next;
	}
	return current;
}

gint
axis_import_open_below(
	gint      top,
	gchar   **parts,
	guint     n,
	guint64   dev,
	GError  **error
){
	return open_below(top, parts, n, dev, error);
}

/* ── Recovering from a run that died ────────────────────────────── */

typedef struct
{
	gint64   id;
	gchar   *role;
	gchar   *path;
	gchar   *dest_dir;
	gchar   *dest_name;
	gchar   *temp_name;
	gint64   temp_inode;
	gchar   *step;
	gchar   *mode;
	gint64   dest_inode;
	gint64   replaced_inode;
	gint64   source_inode;
	gint64   library_file_id;
	gint64   dest_dir_inode;	/* the folder's, when the temporary name was made; 0: not recorded */
	gboolean verified;		/* a copy, read back and found the same (its checksum recorded) */
	/* (nullable) The library files its decision replaces (import_file.replaces,
	 * recorded before it was placed); NULL: not recorded (decided before
	 * 0094_import_replaces.sql). */
	GArray  *replaces;
} Placed;

static void
placed_free(gpointer data)
{
	Placed *p = data;

	g_free(p->role);
	g_free(p->path);
	g_free(p->dest_dir);
	g_free(p->dest_name);
	g_free(p->temp_name);
	g_free(p->step);
	g_free(p->mode);
	g_clear_pointer(&p->replaces, g_array_unref);
	g_free(p);
}

static GPtrArray *
load_placed(
	Run     *run,
	GError **error
){
	g_autoptr(AxisDbResult) rows = NULL;
	g_autofree gchar *id = axis_import_int_text(run->import_id);
	GPtrArray *placed;
	const gchar *params[1];
	guint i;

	params[0] = id;
	if (!axis_db_pool_exec(run->self->pool, "SELECT id, role, path, dest_dir, dest_name, temp_name, temp_inode, step,"
	        " mode, dest_inode, replaced_inode, inode, library_file_id, dest_dir_inode, checksum IS NOT NULL,"
	        " array_to_string(replaces, ',')"
	        " FROM import_file WHERE import_id = $1::bigint AND role IS NOT NULL ORDER BY role NOT IN ('film', 'book'), position", 1,
	        params, &rows, error))
		return NULL;
	placed = g_ptr_array_new_with_free_func(placed_free);
	for (i = 0; i < axis_db_result_get_n_rows(rows); i++) {
		Placed *p = g_new0(Placed, 1);

		axis_db_result_get_int64(rows, i, 0, &p->id);
		p->role = g_strdup(axis_db_result_get_text(rows, i, 1));
		p->path = g_strdup(axis_db_result_get_text(rows, i, 2));
		p->dest_dir = g_strdup(axis_db_result_get_text(rows, i, 3));
		p->dest_name = g_strdup(axis_db_result_get_text(rows, i, 4));
		p->temp_name = g_strdup(axis_db_result_get_text(rows, i, 5));
		axis_db_result_get_int64(rows, i, 6, &p->temp_inode);
		p->step = g_strdup(axis_db_result_get_text(rows, i, 7));
		p->mode = g_strdup(axis_db_result_get_text(rows, i, 8));
		axis_db_result_get_int64(rows, i, 9, &p->dest_inode);
		axis_db_result_get_int64(rows, i, 10, &p->replaced_inode);
		axis_db_result_get_int64(rows, i, 11, &p->source_inode);
		axis_db_result_get_int64(rows, i, 12, &p->library_file_id);
		axis_db_result_get_int64(rows, i, 13, &p->dest_dir_inode);
		p->verified = g_strcmp0(axis_db_result_get_text(rows, i, 14), "t") == 0;
		if (!axis_db_result_is_null(rows, i, 15))
			p->replaces = axis_import_file_ids(axis_db_result_get_text(rows, i, 15));
		g_ptr_array_add(placed, p);
	}
	return placed;
}

static gboolean
set_step(
	Run          *run,
	gint64        row,
	const gchar  *step_name,
	gint64        dest_inode,
	GError      **error
){
	g_autofree gchar *id = axis_import_int_text(row);
	g_autofree gchar *inode = dest_inode > 0 ? axis_import_int_text(dest_inode) : NULL;
	const gchar *params[3];

	params[0] = id;
	params[1] = step_name;
	params[2] = inode;
	if (step_name == NULL)
		return axis_db_pool_exec(run->self->pool, "UPDATE import_file SET step = NULL, temp_inode = NULL,"
			" replaced_inode = NULL WHERE id = $1::bigint", 1, params, NULL, error);
	/* A moved file is out of the download once it has its final name (a
	 * copy that moves is, once the download's file is deleted). */
	return axis_db_pool_exec(run->self->pool, "UPDATE import_file SET step = $2, dest_inode = coalesce($3::bigint,"
		" dest_inode), source_state = CASE WHEN $2 = 'temp' THEN source_state WHEN mode = 'move' THEN 'moved'"
		" WHEN mode = 'move_copy' THEN coalesce(source_state, 'pending') ELSE source_state END"
		" WHERE id = $1::bigint", 3, params, NULL, error);
}

/* The folder of the download a row's file was in, reached through the
 * source's guard without a link, and the file's name there (raw bytes); -1
 * when that folder cannot be reached now. */
static gint
open_source_of(
	Run          *run,
	const gchar  *path,
	gchar       **name
){
	g_autoptr(GString) bytes = NULL;
	g_autofree gchar *parent = NULL;
	g_autofree gchar *last = NULL;
	g_auto(GStrv) parts = NULL;
	const gchar *work_name = NULL;
	const gchar *slash;
	gint top;
	gint dir;
	guint n;

	*name = NULL;
	/* A checked DVD title taken from the work area of the download's disk
	 * (disc-download-is-the-disc): its folder is that work area. */
	if (run->source != NULL && axis_import_disc_work_path(path, &work_name)) {
		dir = axis_import_disc_open_work(run->source, NULL);
		if (dir >= 0)
			*name = g_strdup(work_name);
		return dir;
	}
	if (path == NULL || run->source == NULL || run->source_path == NULL || run->source_path[0] == '\0' ||
	    !axis_library_name_decode(path, &bytes) || memchr(bytes->str, '\0', bytes->len) != NULL)
		return -1;
	slash = strrchr(run->source_path, '/');
	parent = slash != NULL ? g_strndup(run->source_path, (gsize)(slash - run->source_path)) : g_strdup("");
	last = g_strdup(slash != NULL ? slash + 1 : run->source_path);
	if (bytes->len == 0) {
		/* The download was that one file. */
		dir = axis_volume_guard_open_dir(run->source, parent, NULL);
		if (dir >= 0)
			*name = g_steal_pointer(&last);
		return dir;
	}
	parts = g_strsplit(bytes->str, "/", AXIS_LIBRARY_DEPTH_MAX + 1);
	n = g_strv_length(parts);
	if (n == 0 || parts[n - 1][0] == '\0')
		return -1;
	top = axis_volume_guard_open_dir(run->source, run->source_path, NULL);
	if (top < 0)
		return -1;
	dir = open_below(top, parts, n - 1, axis_volume_guard_get_dev(run->source), NULL);
	close(top);
	if (dir >= 0)
		*name = g_strdup(parts[n - 1]);
	return dir;
}

static gboolean
storage_gone(const GError *error)
{
	return error != NULL && error->domain == AXIS_STORAGE_ERROR && (error->code == AXIS_STORAGE_ERROR_UNAVAILABLE ||
		error->code == AXIS_STORAGE_ERROR_READ_ONLY);
}

/*
 * A file an earlier run placed under its temporary name (@p's temp_inode) in
 * @dir and did not publish, given its final name now, never replacing one;
 * for an upgrade to the same name (the old file has its name in the recycle
 * folder already) the two names change places.  *@published; else *@why
 * says why not (a volume gone or read-only is an error).
 */
static gboolean
publish_forward(
	Run       *run,
	Placed    *p,
	gint       dir,
	gboolean  *published,
	gchar    **why,
	GError   **error
){
	g_autoptr(GString) final = NULL;
	guint64 ino = (guint64)p->temp_inode;
	GError *local = NULL;
	gboolean forward;
	guint i;

	*published = FALSE;
	*why = NULL;
	if (!axis_library_name_decode(p->dest_name, &final) || memchr(final->str, '\0', final->len) != NULL) {
		*why = g_strdup("its recorded name in the library is not valid");
		return TRUE;
	}
	/* The file it would take the name of, as the title has it now. */
	for (i = 0; p->replaced_inode > 0 && run->target->existing != NULL && i < run->target->existing->len; i++) {
		const AxisImportExisting *e = g_ptr_array_index(run->target->existing, i);
		g_autofree gchar *scope = NULL;
		g_autofree gchar *who = NULL;
		g_autofree gchar *reason = NULL;

		if (e->inode != p->replaced_inode || e->volume_id != run->root->volume_id ||
		    ask_replace(run, e, &scope, &who, &reason) == AXIS_PLUGIN_GUARD_PASS)
			continue;
		*why = g_steal_pointer(&reason);
		return TRUE;
	}
	if (p->replaced_inode > 0) {
		forward = axis_volume_write_swap(run->dest, dir, p->temp_name, ino, final->str, (guint64)p->replaced_inode,
			&local);
		if (forward) {
			GError *undo = NULL;

			if (!set_step(run, p->id, "swapped", (gint64)ino, error))
				return FALSE;
			if (!axis_volume_write_unlink_temp(run->dest, dir, p->temp_name, (guint64)p->replaced_inode, FALSE, NULL,
			        &undo)) {
				note(run, "The old file's temporary name stays beside the new one: %s", undo->message);
				g_error_free(undo);
			}
		}
	} else {
		forward = axis_volume_write_publish(run->dest, dir, p->temp_name, ino, final->str, &local);
	}
	if (forward) {
		*published = TRUE;
		return TRUE;
	}
	if (storage_gone(local)) {
		g_propagate_error(error, local);
		return FALSE;
	}
	*why = g_strdup(local->message);
	g_error_free(local);
	return TRUE;
}

/*
 * A file an earlier run moved out of the download (renamed to its temporary
 * name in the library) and did not publish: the run died between the two
 * renames, or could not undo the first.  It goes back to its download name
 * when it can (the import then goes on as if the move had not been made);
 * else forward to its final name, never replacing one (the move is
 * completed; *@published); else it is kept under its temporary name, noted,
 * and the import stops for a person (run->stranded).  Nothing is lost
 * either way: the file has one of its names at every moment.  *@kept: it
 * stays under its temporary name, which its row has to go on naming.  (Of
 * this very file: run->stranded may be another one's.)
 */
static gboolean
settle_moved(
	Run       *run,
	Placed    *p,
	gint       dir,
	gboolean  *published,
	gboolean  *kept,
	GError   **error
){
	g_autofree gchar *name = NULL;
	g_autofree gchar *why = NULL;
	g_autofree gchar *not_named = NULL;
	guint64 ino = (guint64)p->temp_inode;
	GError *local = NULL;
	gboolean forward = FALSE;
	gint src;

	*published = FALSE;
	*kept = FALSE;
	src = open_source_of(run, p->path, &name);
	if (src >= 0) {
		gboolean back = axis_volume_write_move_back(run->dest, dir, p->temp_name, ino, src, name, &local);

		close(src);
		if (back)
			return TRUE;
		if (storage_gone(local)) {
			g_propagate_error(error, local);
			return FALSE;
		}
		why = g_strdup_printf("it could not be put back in the download (%s)", local->message);
		g_clear_error(&local);
	} else {
		why = g_strdup("its folder in the download is not there any more");
	}
	if (run->ready_only) {
		run->ready_kept++;
		*kept = TRUE;
		return TRUE;
	}
	if (!publish_forward(run, p, dir, &forward, &not_named, error))
		return FALSE;
	if (forward) {
		*published = TRUE;
		return TRUE;
	}
	note(run, "A file this import moved out of the download is kept in the library's folder under the temporary "
		"name %s: %s, nor given its name in the library (%s). Nothing of it was lost; put it where it belongs by hand, "
		"or make room for its name and retry the import.", p->temp_name, why, not_named);
	strand(run, NULL, FALSE);
	*kept = TRUE;
	return TRUE;
}

/* Whether the source of a copy is still there (so its temporary copy can
 * go without losing anything). */
static gboolean
source_still_there(
	Run         *run,
	const gchar *path,
	gint64       inode
){
	AxisImportFound probe;
	g_autoptr(GString) bytes = NULL;
	gint dir = -1;
	const gchar *slash;
	gboolean there;

	if (path == NULL || run->source == NULL || !axis_library_name_decode(path, &bytes))
		return FALSE;
	memset(&probe, 0, sizeof(probe));
	slash = strrchr(bytes->str, '/');
	probe.path = (gchar *)path;
	probe.dir = slash != NULL ? g_strndup(bytes->str, (gsize)(slash - bytes->str)) : g_strdup("");
	probe.name = g_strdup(slash != NULL ? slash + 1 : bytes->str);
	if (path[0] == '\0') {
		g_autofree gchar *last = g_path_get_basename(run->source_path);

		g_free(probe.name);
		probe.name = g_strdup(last);
	}
	probe.inode = (guint64)inode;
	there = axis_import_open_found(run->source, run->source_path, &probe, &dir, NULL, NULL);
	if (dir >= 0)
		close(dir);
	g_free(probe.dir);
	g_free(probe.name);
	return there;
}

/* The folder a placed row's file is in, opened from the root. */
static gint
open_dest_dir(
	Run          *run,
	const gchar  *dest_dir,
	GError      **error
){
	g_auto(GStrv) parts = stored_parts(dest_dir);

	if (parts == NULL) {
		g_set_error_literal(error, AXIS_IMPORT_ERROR, AXIS_IMPORT_ERROR_INVALID, "A recorded folder is not valid.");
		return -1;
	}
	return open_below(run->root_fd, parts, g_strv_length(parts), axis_volume_guard_get_dev(run->dest), error);
}

/* Settles the recycle rows an earlier run left 'moving'. */
static gboolean recover_recycled(Run *run, GError **error);

/* Whether the download's own name of row @p's file leads, looked at now, to
 * the very file the row moved (its inode recorded before the move): the move
 * was never made, or the file is back. */
static gboolean
source_holds(
	Run          *run,
	const Placed *p
){
	g_autofree gchar *name = NULL;
	struct stat st;
	gboolean held;
	gint dir;

	if (p->temp_inode <= 0)
		return FALSE;
	dir = open_source_of(run, p->path, &name);
	if (dir < 0)
		return FALSE;
	held = fstatat(dir, name, &st, AT_SYMLINK_NOFOLLOW) == 0 && S_ISREG(st.st_mode) &&
		(gint64)st.st_ino == p->temp_inode;
	close(dir);
	return held;
}

/* A file an earlier run moved out of the download that cannot be found now
 * where it must be (its folder in the library cannot be opened, or its
 * temporary name is not there and the download's name does not lead to it):
 * its row keeps it recorded, and the import stops for a person, saying where
 * it should be (run->stranded); @transient: by an error time may clear, so
 * that it looks again a few times first. */
static void
lost_track(
	Run          *run,
	const Placed *p,
	const gchar  *why,
	gboolean      transient
){
	g_autofree gchar *shown = axis_library_name_display(p->dest_dir);

	note(run, "A file this import %s should be in %s's folder %s, under the temporary name %s, but %s. Axis keeps the "
		"record of it and looks for it again when the import is retried: put the folder back if it was moved, or put "
		"the file where it belongs by hand.", g_strcmp0(p->mode, "move") == 0 ? "moved out of the download" :
		mode_copies(p->mode) ? "copied, whose download's file is not in the download any more," :
		"linked, whose download's name no longer leads to it,", run->root->name, shown,
		p->temp_name != NULL ? p->temp_name : "(none)", why);
	strand(run, NULL, transient);
}

/* Whether the download still has row @p's file under its own name, looked
 * at now: for a move or a link, its name leads to the very file; for a copy,
 * to the file copied.  When it does not, what the row placed under its
 * temporary name may be the file's only copy. */
static gboolean
download_holds(
	Run          *run,
	const Placed *p
){
	if (mode_copies(p->mode))
		return source_still_there(run, p->path, p->source_inode);
	return source_holds(run, p);
}

/* The row forgets its step: nothing of it is where it was placed (or what
 * is there is not its only copy), in the row and in what recover() looks at
 * afterwards. */
static gboolean
forget_step(
	Run     *run,
	Placed  *p,
	GError **error
){
	if (!set_step(run, p->id, NULL, 0, error))
		return FALSE;
	g_clear_pointer(&p->step, g_free);
	return TRUE;
}

/* A file under its temporary name that may be its only copy, and could not
 * be given its name: kept, its row keeps it recorded, and the import stops
 * for a person (run->stranded); a retry gives it its name. */
static void
kept_temp(
	Run          *run,
	const Placed *p,
	const gchar  *why
){
	g_autofree gchar *shown = axis_library_name_display(p->dest_dir);

	note(run, "A file of this import is kept in %s's folder %s under the temporary name %s, and may be its only copy: "
		"%s. Nothing of it was lost; make room for its name (or put it where it belongs by hand) and retry the import.",
		run->root->name, shown, p->temp_name, why);
	strand(run, NULL, FALSE);
}

/* The folder at row @p's recorded place is not the folder the file was put
 * in (another inode: renamed or moved away, and another made with its name):
 * the file, under @name, is in that other folder; the import stops for a
 * person. */
static void
folder_replaced(
	Run          *run,
	const Placed *p,
	const gchar  *name
){
	g_autofree gchar *shown = axis_library_name_display(p->dest_dir);

	note(run, "%s's folder %s is not the folder an earlier run of this import put a file in: that folder was renamed or "
		"moved away, and another was made with its name since. The file is in that other folder, under the name %s. "
		"Axis keeps the record of it: put that folder back, or put the file where it belongs by hand, then retry the "
		"import.", run->root->name, shown, name);
	strand(run, "folder_replaced", FALSE);
}

/* The film's file, given its name by an earlier run, is not under that name
 * now (@found says what is): the import stops for a person, naming it. */
static void
film_not_at_name(
	Run          *run,
	const Placed *p,
	const gchar  *found
){
	g_autofree gchar *shown = axis_library_name_display(p->dest_dir);
	g_autofree gchar *name = axis_library_name_display(p->dest_name);

	note(run, "An earlier run of this import gave the movie's file its name %s in %s's folder %s, and %s. Axis keeps the "
		"record of it: put the file back under that name and retry the import, or dismiss the import (what is in the "
		"library stays).", name, run->root->name, shown, found);
	strand(run, "film_file_changed", FALSE);
}

/* The temporary name of a file the import moved, removed only beside
 * another name of the very file, looked at now: its final name when it was
 * given it (@published), else the download's own name.  A link count is not
 * taken for one (axis_volume_write_unlink_temp_beside()). */
static gboolean
unlink_moved_temp(
	Run           *run,
	const Placed  *p,
	gint           dir,
	gboolean       published,
	guint64        expected,
	GError       **error
){
	g_autoptr(GString) final = NULL;
	g_autofree gchar *name = NULL;
	gboolean ok;
	gint src;

	if (published && axis_library_name_decode(p->dest_name, &final) && memchr(final->str, '\0', final->len) == NULL)
		return axis_volume_write_unlink_temp_beside(run->dest, dir, p->temp_name, expected, dir, final->str, NULL,
			error);
	src = open_source_of(run, p->path, &name);
	if (src < 0) {
		g_set_error_literal(error, AXIS_STORAGE_ERROR, AXIS_STORAGE_ERROR_NOT_CONTAINED, "It may be the one name of "
			"a file moved out of the download: no other name of it is known to lead to it.");
		return FALSE;
	}
	ok = axis_volume_write_unlink_temp_beside(run->dest, dir, p->temp_name, expected, src, name, NULL, error);
	close(src);
	return ok;
}

/* The download's file of a move across volumes is kept, with @why: it is
 * never deleted (axis_import_moved_sources() only deletes a pending one); or a
 * copied song's, whose folder then stays (album_read() in
 * axis-import-folder.c). */
static gboolean
keep_source(
	Run          *run,
	gint64        row,
	const gchar  *why,
	GError      **error
){
	g_autofree gchar *id = axis_import_int_text(row);
	const gchar *params[2];

	params[0] = id;
	params[1] = why;
	return axis_db_pool_exec(run->self->pool, "UPDATE import_file SET source_state = 'kept', note = left($2, 1000)"
		" WHERE id = $1::bigint AND mode IN ('move_copy', 'copy') AND coalesce(source_state, 'pending') = 'pending'", 2, params,
		NULL, error);
}

#define NOT_FLUSHED "The download's file was kept: the library's folder could not be flushed to the disk after the " \
	"verified copy got its name there, so the copy is not known to be on the disk, and the download's file may be " \
	"the one copy that is."
#define FOLDER_NOT_FLUSHED "The download's file was kept: a folder that holds the verified copy in the library could " \
	"not be flushed to the disk, so the copy is not known to be on the disk, and the download's file may be the one " \
	"copy that is."
/* (Of a copy that leaves the download's file: whether that stays is its
 * client's and the folder rules' to say.) */
#define COPY_NOT_FLUSHED "The song is not counted as filed when Axis decides about the download's folder: a folder that " \
	"holds its copy in the library could not be flushed to the disk, so the copy is not known to be on the disk, and " \
	"the download's file may be the one copy that is."

/* Whether the download's file of a row of @mode may go only once its copy is
 * known to be on the disk: one that moves; and any copy of an album's song,
 * whose download's folder goes by what the library has. */
static gboolean
copy_proven(
	const Run   *run,
	const gchar *mode
){
	return g_strcmp0(mode, "move_copy") == 0 || (run->album && g_strcmp0(mode, "copy") == 0);
}

/* The folders that hold @dest_dir's folder in the library, from the root
 * down, flushed to the disk, so that its own entry is on it (the folder
 * itself is flushed when a file gets its name in it).  %FALSE when one could
 * not be, or cannot be opened. */
static gboolean
ancestors_flushed(
	Run         *run,
	const gchar *dest_dir
){
	g_auto(GStrv) parts = stored_parts(dest_dir);
	gboolean ok = TRUE;
	gint current;
	guint n;
	guint i;

	if (parts == NULL)
		return FALSE;
	n = g_strv_length(parts);
	current = axis_volume_guard_open_dir(run->dest, run->root->rel_path, NULL);
	if (current < 0)
		return FALSE;
	for (i = 0; ok && i < n; i++) {
		gint next;

		ok = axis_volume_write_flush_dir(run->dest, current);
		if (!ok || i + 1 == n)
			break;
		next = open_below(current, &parts[i], 1, axis_volume_guard_get_dev(run->dest), NULL);
		close(current);
		current = next;
		if (current < 0)
			ok = FALSE;
	}
	if (current >= 0)
		close(current);
	return ok;
}

/* Whether none of the new files of an album that @run replaces has its name yet,
 * by the rows and on the disk. */
static gboolean
none_replaced(
	Run             *run,
	const GPtrArray *placed
){
	guint i;

	for (i = 0; i < placed->len; i++) {
		const Placed *p = g_ptr_array_index(placed, i);
		g_autoptr(GString) name = NULL;
		struct stat st;
		gboolean named;
		gint dir;

		if (p->library_file_id > 0 || (p->step != NULL && strcmp(p->step, "temp") != 0))
			return FALSE;
		if (p->step == NULL || p->temp_inode <= 0 || p->dest_dir == NULL || !axis_library_name_decode(p->dest_name, &name))
			continue;
		dir = open_dest_dir(run, p->dest_dir, NULL);
		if (dir < 0)
			continue;
		named = fstatat(dir, name->str, &st, AT_SYMLINK_NOFOLLOW) == 0 && (gint64)st.st_ino == p->temp_inode;
		close(dir);
		if (named)
			return FALSE;
	}
	return TRUE;
}

/* The import stops for a person: the new files of an album that is replaced, or
 * those of its songs that are not yet, stay under their temporary names. */
static void
new_files_kept(Run *run)
{
	const gboolean one = run->ready_kept == 1;

	note(run, "%s Axis had made %u %snew file%s ready, and the download's files are not there any "
		"more, so %s the only cop%s. %s in the album's folder in %s, under %s that begin%s with .axis-partial-. To go on, put "
		"the download's files back and retry the import. If you dismiss the import, the album stays as it is, and %s until you "
		"move or delete %s.", run->none_replaced ? "No file of the album was replaced." :
		"The album is replaced in part: some of its songs have their new file, and the others still have their old one.",
		run->ready_kept, run->none_replaced ? "" : "other ", one ? "" : "s", one ? "it may be" : "they may be", one ? "y" : "ies", one ? "It is" :
		"They are", run->root->name, one ? "a name" : "names", one ? "s" : "", one ? "that file stays there" :
		"those files stay there", one ? "it" : "them");
	strand(run, AXIS_IMPORT_NEW_FILES_KEPT, FALSE);
}

/*
 * What an earlier run left: every placed row is looked at on disk.  Sets
 * *@film_published when the film's file has its final name.
 */
static gboolean
recover(
	Run       *run,
	gboolean  *film_published,
	GError   **error
){
	g_autoptr(GPtrArray) placed = load_placed(run, error);
	guint i;

	*film_published = FALSE;
	if (placed == NULL)
		return FALSE;
	run->ready_only = run->album && run->target != NULL && run->target->album_replace;
	run->none_replaced = run->ready_only && none_replaced(run, placed);
	run->ready_kept = 0;
	for (i = 0; i < placed->len; i++) {
		Placed *p = g_ptr_array_index(placed, i);
		struct stat st;
		gboolean published = FALSE;
		gboolean moved = g_strcmp0(p->mode, "move") == 0;
		gboolean copies = mode_copies(p->mode);
		gboolean at_temp = g_strcmp0(p->step, "temp") == 0;
		gboolean film = main_role(p->role);
		gboolean flushed = TRUE;
		gboolean other_folder = FALSE;
		g_autofree gchar *found = NULL;
		gint64 final_ino = 0;
		gint dir;
		GError *local = NULL;

		if (p->step == NULL || p->dest_name == NULL || p->dest_dir == NULL)
			continue;
		dir = open_dest_dir(run, p->dest_dir, &local);
		if (dir < 0) {
			if (local->domain == AXIS_STORAGE_ERROR && local->code != AXIS_STORAGE_ERROR_NOT_CONTAINED) {
				g_propagate_error(error, local);
				return FALSE;
			}
			/* A moved file already linked (in the library's index) is left as
			 * it is: its folder is the library scan's to look at now, and the
			 * run goes on from what is recorded. */
			if (moved && p->library_file_id > 0) {
				g_error_free(local);
				continue;
			}
			/* A file moved out of the download and not linked yet may be in
			 * that folder under its temporary name: it is forgotten only when
			 * the download's name leads to it again (the move was never
			 * made).  So with a copy or a link made there whose download's
			 * name no longer leads to the file: it may be its only copy. */
			if ((moved && g_strcmp0(p->step, "swapped") != 0 && !source_holds(run, p)) ||
			    (!moved && at_temp && p->temp_inode > 0 && !download_holds(run, p))) {
				g_autofree gchar *why = g_strdup_printf("that folder cannot be opened now (%s)", local->message);
				gboolean transient = error_transient(local);

				g_error_free(local);
				lost_track(run, p, why, transient);
				continue;
			}
			g_error_free(local);
			/* The film given its name keeps its record: the run stops for a
			 * person, saying its folder cannot be opened (film_folder_gone). */
			if (film && !at_temp)
				continue;
			/* No folder: no temporary name in it that is a file's only one
			 * (a link's or a copy's file is still the download's). */
			if (!forget_step(run, p, error))
				return FALSE;
			continue;
		}
		{
			g_autoptr(GString) name = NULL;

			if (!axis_library_name_decode(p->dest_name, &name) || memchr(name->str, '\0', name->len) != NULL) {
				found = g_strdup("that name is not valid any more");
			} else if (fstatat(dir, name->str, &st, AT_SYMLINK_NOFOLLOW) != 0) {
				found = errno == ENOENT ? g_strdup("nothing has that name now") :
					g_strdup_printf("that name cannot be looked at now (%s)", g_strerror(errno));
			} else if (!S_ISREG(st.st_mode)) {
				found = g_strdup("that name is not a file's now");
			} else {
				gint64 expected = at_temp ? p->temp_inode : p->dest_inode;

				published = expected > 0 && (gint64)st.st_ino == expected;
				if (published)
					final_ino = (gint64)st.st_ino;
				else
					found = g_strdup("that name is another file's now");
			}
		}
		/* The very folder the temporary name was made in (its inode,
		 * recorded then): one renamed or moved away, and another made with
		 * its name, is another folder, and what the earlier run put there is
		 * in the first. */
		if (!published && p->dest_dir_inode > 0 && fstat(dir, &st) == 0 && (gint64)st.st_ino != p->dest_dir_inode)
			other_folder = TRUE;
		if (other_folder) {
			close(dir);
			/* Nothing made there yet (a copy not begun), or the download has
			 * the file still: nothing of it is only there. */
			if (at_temp && ((copies && p->temp_inode <= 0) || download_holds(run, p))) {
				if (!moved && !(copies && p->temp_inode <= 0)) {
					g_autofree gchar *shown = axis_library_name_display(p->dest_dir);

					note(run, "A temporary name an earlier run made (%s) may be left in the folder that had the name %s "
						"then (it was renamed or moved away since): it is not a file's only name.", p->temp_name, shown);
				}
				if (!forget_step(run, p, error))
					return FALSE;
				continue;
			}
			{
				g_autofree gchar *shown = axis_library_name_display(p->dest_name);

				folder_replaced(run, p, at_temp && p->temp_name != NULL ? p->temp_name : shown);
			}
			continue;
		}
		/* A file moved out of the download and not published: back, or on
		 * to its name, never lost (settle_moved()). */
		if (!published && moved && g_strcmp0(p->step, "swapped") != 0 && p->temp_name != NULL && p->temp_inode > 0 &&
		    fstatat(dir, p->temp_name, &st, AT_SYMLINK_NOFOLLOW) == 0 && S_ISREG(st.st_mode) &&
		    (gint64)st.st_ino == p->temp_inode) {
			gboolean forward = FALSE;
			gboolean kept = FALSE;

			if (!settle_moved(run, p, dir, &forward, &kept, error)) {
				close(dir);
				return FALSE;
			}
			close(dir);
			/* Kept under its temporary name: its row keeps the step. */
			if (kept)
				continue;
			if (forward) {
				published = TRUE;
				final_ino = p->temp_inode;
			}
			if (published) {
				if (!set_step(run, p->id, "published", final_ino, error))
					return FALSE;
				g_free(p->step);
				p->step = g_strdup("published");
				if (film)
					*film_published = TRUE;
			} else if (!forget_step(run, p, error)) {
				return FALSE;
			}
			continue;
		}
		/* The film given its name by an earlier run is not under it now
		 * (another file has it, or nothing): the import stops for a person,
		 * saying what is there; its row keeps the record. */
		if (!published && film && !at_temp) {
			close(dir);
			film_not_at_name(run, p, found != NULL ? found : "it is not there now");
			continue;
		}
		/* Not given its name, its temporary name not there (or another
		 * file's), and the download's name not leading to it: the run died
		 * before the rename and something else deleted the download's file, or
		 * something deleted the file after it: it is in neither place, and the
		 * step goes (the walk then tells what is there, truthfully).  Only a
		 * temporary name that cannot be looked at now (not "not there") keeps
		 * the record and stops the import; so with a copy or a link made. */
		if (!published && at_temp && (moved || p->temp_inode > 0) && p->temp_name != NULL && !download_holds(run, p) &&
		    fstatat(dir, p->temp_name, &st, AT_SYMLINK_NOFOLLOW) != 0 && errno != ENOENT) {
			gint err = errno;
			g_autofree gchar *why = g_strdup_printf("its temporary name cannot be looked at now (%s)", g_strerror(err));

			close(dir);
			lost_track(run, p, why, errno_transient(err));
			continue;
		}
		/* A copy or a link under its temporary name, not given its name,
		 * whose download's name no longer leads to the file (something
		 * deleted it since): the temporary name may be the file's only one.
		 * A copy read back and found the same (its checksum recorded), or a
		 * link (the very file), is given its name now; else it stays, its
		 * row keeps the step, and the import stops for a person. */
		if (!published && !moved && at_temp && p->temp_name != NULL && p->temp_inode > 0 &&
		    fstatat(dir, p->temp_name, &st, AT_SYMLINK_NOFOLLOW) == 0 && S_ISREG(st.st_mode) &&
		    (gint64)st.st_ino == p->temp_inode && !download_holds(run, p)) {
			g_autofree gchar *why = NULL;
			gboolean forward = FALSE;

			if (run->ready_only) {
				close(dir);
				run->ready_kept++;
				continue;
			}
			if (copies && !p->verified) {
				close(dir);
				kept_temp(run, p, "the copy was not yet read back and found the same as the download's file, and that "
					"file is not in the download any more, so Axis cannot tell that the copy is whole");
				continue;
			}
			if (!publish_forward(run, p, dir, &forward, &why, error)) {
				close(dir);
				return FALSE;
			}
			if (!forward) {
				g_autofree gchar *text = g_strdup_printf("its download's file is not in the download any more, and it "
					"could not be given its name in the library (%s)", why);

				close(dir);
				kept_temp(run, p, text);
				continue;
			}
			published = TRUE;
			final_ino = p->temp_inode;
		}
		/* A temporary name left: removed when nothing is lost by it. */
		if (p->temp_name != NULL && fstatat(dir, p->temp_name, &st, AT_SYMLINK_NOFOLLOW) == 0) {
			gboolean last_ok = FALSE;
			gboolean replaced = g_strcmp0(p->step, "swapped") == 0 || (published && p->replaced_inode > 0);
			guint64 expected = (guint64)MAX(p->temp_inode, 0);
			gboolean ok;

			if (replaced)
				expected = (guint64)p->replaced_inode;
			else if (mode_copies(p->mode))
				last_ok = source_still_there(run, p->path, p->source_inode);
			/* An upgrade's old file has its name in the recycle folder; a moved
			 * file's temporary name goes only beside a name of its own. */
			if (moved && !replaced)
				ok = unlink_moved_temp(run, p, dir, published, expected, &local);
			else
				ok = axis_volume_write_unlink_temp(run->dest, dir, p->temp_name, expected, last_ok, NULL, &local);
			if (!ok) {
				if (g_error_matches(local, AXIS_STORAGE_ERROR, AXIS_STORAGE_ERROR_NOT_CONTAINED)) {
					note(run, "A temporary file an earlier run left (%s) was kept: %s", p->temp_name, local->message);
					g_error_free(local);
				} else {
					close(dir);
					g_propagate_error(error, local);
					return FALSE;
				}
			}
		}
		/* A copy given its name by an earlier run: its folder flushed now,
		 * before the download's file may be deleted. */
		if (published && copy_proven(run, p->mode))
			flushed = axis_volume_write_flush_dir(run->dest, dir);
		close(dir);
		if (published) {
			const gchar *kept = !flushed ? NOT_FLUSHED : copy_proven(run, p->mode) &&
				!ancestors_flushed(run, p->dest_dir) ? FOLDER_NOT_FLUSHED : NULL;

			if (kept != NULL && g_strcmp0(p->mode, "copy") == 0)
				kept = COPY_NOT_FLUSHED;
			if (!set_step(run, p->id, "published", final_ino, error))
				return FALSE;
			g_free(p->step);
			p->step = g_strdup("published");
			if (kept != NULL && !keep_source(run, p->id, kept, error))
				return FALSE;
			if (film)
				*film_published = TRUE;
		} else if (!forget_step(run, p, error)) {
			/* (Its temporary name is gone, or is not its file's: what may be a
			 * file's only name kept its step above.) */
			return FALSE;
		}
	}
	if (run->ready_kept > 0)
		new_files_kept(run);
	/* The film published, then the earlier run died: carry on from there
	 * (the steps as they are now, a step forgotten above being no more). */
	if (!*film_published) {
		for (i = 0; i < placed->len; i++) {
			Placed *p = g_ptr_array_index(placed, i);

			if (main_role(p->role) && (g_strcmp0(p->step, "published") == 0 ||
			    g_strcmp0(p->step, "swapped") == 0))
				*film_published = TRUE;
		}
	}
	return recover_recycled(run, error);
}

/* ── What a run taken up again sees ─────────────────────────────── */

/* The kind of folder a file is in, from the folders of its place in the
 * download, as the walk tells it (a plain folder inside an extras folder is
 * still extras). */
static AxisImportFolder
folder_of_dir(
	const gchar  *dir,
	const gchar **extra
){
	g_auto(GStrv) parts = dir != NULL && dir[0] != '\0' ? g_strsplit(dir, "/", AXIS_LIBRARY_DEPTH_MAX + 1) :
		g_new0(gchar *, 1);
	AxisImportFolder folder = AXIS_IMPORT_FOLDER_PLAIN;
	guint i;

	*extra = NULL;
	for (i = 0; parts[i] != NULL; i++) {
		const gchar *this_extra = NULL;
		AxisImportFolder kind = axis_import_folder_kind(parts[i], strlen(parts[i]), &this_extra);

		if (kind == AXIS_IMPORT_FOLDER_PLAIN && folder != AXIS_IMPORT_FOLDER_PLAIN)
			continue;
		folder = kind;
		*extra = this_extra;
	}
	return folder;
}

static gint
compare_position(
	gconstpointer a,
	gconstpointer b
){
	const AxisImportFound *x = *(const AxisImportFound *const *)a;
	const AxisImportFound *y = *(const AxisImportFound *const *)b;

	return x->position < y->position ? -1 : x->position > y->position;
}

/*
 * A run taken up again, after files of the import were moved out of the
 * download: the walk no longer finds what was moved, so those files are
 * added from their rows, as the walk found them then (place, size, inode,
 * what the probe said), and every file found takes the position and row of
 * its first walk.  The decisions made again on that see the download as it
 * was when the import decided; with @recorded, every file of a row takes the
 * role and decision recorded then, which stand.
 */
static gboolean
align_found(
	Run       *run,
	gboolean   recorded,
	GError   **error
){
	g_autoptr(AxisDbResult) rows = NULL;
	g_autofree gchar *id = axis_import_int_text(run->import_id);
	g_autoptr(GHashTable) by_path = g_hash_table_new(g_str_hash, g_str_equal);
	const gchar *params[1];
	gint next = 0;
	guint i;

	if (run->found == NULL)
		run->found = g_ptr_array_new_with_free_func((GDestroyNotify)axis_import_found_free);
	params[0] = id;
	if (!axis_db_pool_exec(run->self->pool, "SELECT id, position, path, size, inode, duration_ms, width, height,"
	        " video_codec, role, accepted, mode = 'move' AND source_state = 'moved', audio::text FROM import_file"
	        " WHERE import_id = $1::bigint ORDER BY position", 1, params, &rows, error))
		return FALSE;
	for (i = 0; i < axis_db_result_get_n_rows(rows); i++) {
		gint64 position = 0;

		axis_db_result_get_int64(rows, i, 1, &position);
		next = MAX(next, (gint)position + 1);
		if (axis_db_result_get_text(rows, i, 2) != NULL)
			g_hash_table_insert(by_path, (gpointer)axis_db_result_get_text(rows, i, 2), GUINT_TO_POINTER(i + 1));
	}
	/* What the walk found: its first walk's position and row, or a place of
	 * its own after them (it appeared since, and is not taken).  Something
	 * new at the place of a file that was moved is not this import's at
	 * all, and is left out. */
	for (i = run->found->len; i > 0; i--) {
		AxisImportFound *f = g_ptr_array_index(run->found, i - 1);
		guint row = GPOINTER_TO_UINT(g_hash_table_lookup(by_path, f->path));
		gint64 value = 0;

		if (row == 0) {
			f->position = next++;
			f->row_id = 0;
			continue;
		}
		axis_db_result_get_int64(rows, row - 1, 4, &value);
		if (g_strcmp0(axis_db_result_get_text(rows, row - 1, 11), "t") == 0 && (guint64)value != f->inode) {
			g_ptr_array_remove_index(run->found, i - 1);
			continue;
		}
		axis_db_result_get_int64(rows, row - 1, 1, &value);
		f->position = (gint)value;
		axis_db_result_get_int64(rows, row - 1, 0, &f->row_id);
		g_hash_table_replace(by_path, (gpointer)axis_db_result_get_text(rows, row - 1, 2), GUINT_TO_POINTER(0));
	}
	/* What was moved, and is not in the download any more. */
	for (i = 0; i < axis_db_result_get_n_rows(rows); i++) {
		const gchar *path = axis_db_result_get_text(rows, i, 2);
		g_autoptr(GString) bytes = NULL;
		AxisImportFound *f;
		const gchar *slash;
		gint64 value = 0;

		if (path == NULL || GPOINTER_TO_UINT(g_hash_table_lookup(by_path, path)) == 0 ||
		    g_strcmp0(axis_db_result_get_text(rows, i, 11), "t") != 0 || !axis_library_name_decode(path, &bytes) ||
		    memchr(bytes->str, '\0', bytes->len) != NULL)
			continue;
		f = g_new0(AxisImportFound, 1);
		axis_db_result_get_int64(rows, i, 0, &f->row_id);
		axis_db_result_get_int64(rows, i, 1, &value);
		f->position = (gint)value;
		f->type = AXIS_IMPORT_FOUND_FILE;
		f->path = g_strdup(path);
		slash = strrchr(bytes->str, '/');
		f->dir = slash != NULL ? g_strndup(bytes->str, (gsize)(slash - bytes->str)) : g_strdup("");
		if (bytes->len > 0) {
			f->name = g_strdup(slash != NULL ? slash + 1 : bytes->str);
		} else {
			/* The download was that one file. */
			const gchar *last = strrchr(run->source_path, '/');

			f->name = g_strdup(last != NULL ? last + 1 : run->source_path);
		}
		f->kind = axis_import_file_kind(f->name, strlen(f->name));
		f->folder = folder_of_dir(f->dir, &f->extra_folder);
		axis_db_result_get_int64(rows, i, 3, &value);
		f->size = (guint64)MAX(value, 0);
		value = 0;
		axis_db_result_get_int64(rows, i, 4, &value);
		f->inode = (guint64)MAX(value, 0);
		if (run->album) {
			/* An album's song, as the first run's probe read it: the decision
			 * is made on the download as it was (store_found()).  One whose
			 * row keeps nothing is not taken for a song that decodes. */
			if (f->kind == AXIS_IMPORT_FILE_OTHER && axis_import_audio_extension(f->name, strlen(f->name)))
				f->kind = AXIS_IMPORT_FILE_AUDIO;
			if (f->kind == AXIS_IMPORT_FILE_AUDIO) {
				f->media = axis_import_album_media_read(axis_db_result_get_text(rows, i, 12));
				f->probed = f->media != NULL;
				f->probe_ok = f->media != NULL;
				f->duration_ms = f->media != NULL ? f->media->duration_ms : 0;
			}
		} else if (!axis_db_result_is_null(rows, i, 5)) {
			gint64 number = 0;

			f->probed = TRUE;
			f->probe_ok = TRUE;
			axis_db_result_get_int64(rows, i, 5, &f->duration_ms);
			axis_db_result_get_int64(rows, i, 6, &number);
			f->width = (gint)number;
			number = 0;
			axis_db_result_get_int64(rows, i, 7, &number);
			f->height = (gint)number;
			f->video_streams = 1;
			f->video_codec = g_strdup(axis_db_result_get_text(rows, i, 8));
		}
		g_ptr_array_add(run->found, f);
	}
	g_ptr_array_sort(run->found, compare_position);
	if (!recorded)
		return TRUE;
	/* The decisions recorded stand. */
	for (i = 0; i < run->found->len; i++) {
		AxisImportFound *f = g_ptr_array_index(run->found, i);
		guint r;

		if (f->row_id <= 0)
			continue;
		for (r = 0; r < axis_db_result_get_n_rows(rows); r++) {
			gint64 row = 0;

			axis_db_result_get_int64(rows, r, 0, &row);
			if (row != f->row_id)
				continue;
			f->role = g_intern_string(axis_db_result_get_text(rows, r, 9));
			f->accepted = g_strcmp0(axis_db_result_get_text(rows, r, 10), "t") == 0;
			break;
		}
	}
	return TRUE;
}

/* ── Placing one file ───────────────────────────────────────────── */

typedef struct
{
	Run     *run;
	gint64   row;
	guint64  size;
	gboolean recorded;
	gboolean verifying;
} CopyStep;

static gboolean
copy_step(
	gpointer   data,
	guint64    ino,
	guint64    written,
	GError   **error
){
	CopyStep *cs = data;
	Run *run = cs->run;

	if (cs->recorded && !cs->verifying && written == cs->size) {
		/* Written and flushed, about to be read back. */
		cs->verifying = TRUE;
		return step(run, "verifying", cs->row, error);
	}
	if (!cs->recorded) {
		g_autofree gchar *id = axis_import_int_text(cs->row);
		g_autofree gchar *inode = axis_import_int_text((gint64)ino);
		const gchar *params[2];

		params[0] = id;
		params[1] = inode;
		if (!axis_db_pool_exec(run->self->pool, "UPDATE import_file SET temp_inode = $2::bigint WHERE id = $1::bigint",
		        2, params, NULL, error))
			return FALSE;
		cs->recorded = TRUE;
		return step(run, "copying", cs->row, error);
	}
	if (cancelled(run, error))
		return FALSE;
	(void)written;
	return TRUE;
}

/* An album's track written anew with its owner's tags (album_tag()). */
typedef struct
{
	Run                  *run;
	const AxisImportUnit *unit;
} TagWrite;

static gboolean
tag_write(
	gpointer      data,
	gint          source,
	gint          out,
	struct stat  *proven,
	gchar       **proven_sum,
	gchar       **why
){
	TagWrite *tw = data;
	GCancellable *cancellable = tw->run->context != NULL ? axis_job_context_get_cancellable(tw->run->context) : NULL;

	return tw->run->owner->info->album_tag(tw->run->owner->data, tw->run->target, tw->unit, source, out, cancellable,
		proven, proven_sum, why);
}

/* A file of an album whose files are replaced (Run.replacing) that has its
 * temporary name in its folder and waits for its name until every other one
 * of the album has too (replace_stage()). */
typedef struct
{
	gint64                    row;	/* import_file.id */
	gint                      dir;	/* its folder, open; -1: none */
	gchar                    *dest_dir;
	gchar                    *name;
	gchar                    *temp;
	guint64                   ino;
	gchar                    *mode;	/* its row's */
	gchar                    *checksum;	/* nullable */
	const AxisImportExisting *same;	/* (nullable) the old file, which has that very name */
} Staged;

static void
staged_free(gpointer data)
{
	Staged *staged = data;

	if (staged == NULL)
		return;
	if (staged->dir >= 0)
		close(staged->dir);
	g_free(staged->dest_dir);
	g_free(staged->name);
	g_free(staged->temp);
	g_free(staged->mode);
	g_free(staged->checksum);
	g_free(staged);
}

/* The file @temp of @dir (@temp_ino) given @final_name: never over a file,
 * but for @replaced_inode (not 0), the old file of that name, which has its
 * name in the recycle folder already: the two names change places at once,
 * then the temporary name (the old file's second name now) goes.  *@swapped:
 * the new file has its name, whatever is returned. */
static gboolean
give_name(
	Run          *run,
	gint64        row,
	gint          dir,
	const gchar  *temp,
	guint64       temp_ino,
	const gchar  *final_name,
	guint64       replaced_inode,
	gboolean     *synced,
	gboolean     *swapped,
	GError      **error
){
	g_autoptr(GError) local = NULL;

	*swapped = FALSE;
	if (replaced_inode == 0)
		return axis_volume_write_publish_synced(run->dest, dir, temp, temp_ino, final_name, synced, error);
	if (!axis_volume_write_swap_synced(run->dest, dir, temp, temp_ino, final_name, replaced_inode, synced, error))
		return FALSE;
	*swapped = TRUE;
	if (!set_step(run, row, "swapped", (gint64)temp_ino, error))
		return FALSE;
	if (!axis_volume_write_unlink_temp(run->dest, dir, temp, replaced_inode, FALSE, NULL, &local))
		note(run, "The old file's temporary name stays beside the new one: %s", local->message);
	return TRUE;
}

/* The row of a file that has its name now. */
static gboolean
record_named(
	Run          *run,
	gint64        row,
	const gchar  *dest_dir,
	const gchar  *row_mode,
	guint64       ino,
	gboolean      synced,
	const gchar  *checksum,
	GError      **error
){
	g_autofree gchar *id = axis_import_int_text(row);
	g_autofree gchar *ino_text = axis_import_int_text((gint64)ino);
	const gchar *kept = NOT_FLUSHED;
	const gchar *more[5];

	/* A copy that moves: its download's file is deleted later, once the
	 * import is recorded, only if the folder that names the copy is on
	 * the disk, and the folders that hold it (one this run made among
	 * them); else it is kept, saying why.  The same of an album's song that
	 * is copied, whose download's folder goes by what the library has; filed
	 * again by a later run and flushed well, it is not kept any more. */
	if (synced && copy_proven(run, row_mode) &&
	    (run->folders_unsynced || !ancestors_flushed(run, dest_dir))) {
		synced = FALSE;
		kept = FOLDER_NOT_FLUSHED;
	}
	if (g_strcmp0(row_mode, "copy") == 0)
		kept = COPY_NOT_FLUSHED;
	more[0] = id;
	more[1] = ino_text;
	more[2] = synced ? "true" : "false";
	more[3] = kept;
	more[4] = copy_proven(run, row_mode) ? "true" : "false";
	if (!axis_db_pool_exec(run->self->pool, "UPDATE import_file SET step = 'published', dest_inode = $2::bigint,"
	        " temp_inode = $2::bigint, source_state = CASE mode WHEN 'move' THEN 'moved' WHEN 'move_copy' THEN"
	        " CASE WHEN $3::boolean THEN 'pending' ELSE 'kept' END ELSE"
	        " CASE WHEN $5::boolean AND NOT $3::boolean THEN 'kept'"
	        " WHEN $5::boolean AND source_state = 'kept' THEN NULL ELSE source_state END END,"
	        " note = CASE WHEN $5::boolean AND NOT $3::boolean THEN $4 ELSE note END"
	        " WHERE id = $1::bigint", 5, more, NULL, error))
		return FALSE;
	if (checksum != NULL) {
		more[1] = checksum;
		if (!axis_db_pool_exec(run->self->pool, "UPDATE import_file SET checksum = $2 WHERE id = $1::bigint", 2,
		        more, NULL, error))
			return FALSE;
	}
	return TRUE;
}

/*
 * The film's (or a sidecar's) file placed under its temporary name in @dir
 * and given @final_name.  @replaced_inode: for an upgrade to the same name,
 * the old file there (already linked into the recycle folder).  @tag_unit:
 * (nullable) an album's track whose owner writes it anew with its tags
 * (album_tag()): its copy is the file the owner wrote, the row's mode 'copy'
 * (the run's mode leaves the download's file) or 'move_copy' (it moves it:
 * the download's file is deleted after the import, as after a move across
 * disks), and when the owner says no, the file is placed as it came, by the
 * run's own mode, its reason on the row (import_file.untagged).  *@inode: the
 * placed file's.  On failure the temporary name is gone again (unless the
 * run crashed).  With @staged (nullable), a file of an album that is
 * replaced, it stops before the name is given: @staged says what waits
 * under which temporary name, and commit_unit() gives it.
 */
static gboolean
place_one(
	Run                   *run,
	AxisImportFound       *f,
	gint64                 row,
	gint                   dir,
	const gchar           *dest_dir,
	const gchar           *final_name,
	guint64                replaced_inode,
	const AxisImportUnit  *tag_unit,
	Staged                *staged,
	guint64               *inode,
	gchar                **checksum,
	GError               **error
){
	g_autofree gchar *temp = g_strdup_printf(AXIS_VOLUME_TEMP_PREFIX "%" G_GINT64_FORMAT, row);
	g_autofree gchar *id = axis_import_int_text(row);
	g_autofree gchar *stored = NULL;
	g_autofree gchar *src_inode = axis_import_int_text((gint64)f->inode);
	g_autofree gchar *replaced = replaced_inode > 0 ? axis_import_int_text((gint64)replaced_inode) : NULL;
	/* A disk without room for the copy tagging makes (on one disk, where
	 * the song is otherwise moved or linked, taking no room): the song is
	 * filed as it came, saying why (tag_room()). */
	gboolean tag = tag_unit != NULL && run->untag_why == NULL;
	const gchar *row_mode = tag ? (mode_moves(run->mode) ? "move_copy" : "copy") : run->mode;
	gboolean copy = mode_copies(row_mode);
	gboolean move = g_strcmp0(row_mode, "move") == 0;
	g_autofree gchar *untagged = tag_unit != NULL && run->untag_why != NULL ?
		g_strdup(run->untag_why) : NULL;
	gint src_dir = -1;
	gint src_fd = -1;
	guint64 temp_ino = 0;
	gboolean made = FALSE;
	gboolean swapped = FALSE;
	gboolean synced = TRUE;
	AxisVolumeSourceId copied;
	GError *local = NULL;

	*inode = 0;
	*checksum = NULL;
	memset(&copied, 0, sizeof(copied));
again:
	{
		GString *s = g_string_new(NULL);

		axis_library_name_encode(s, final_name, strlen(final_name));
		g_free(stored);
		stored = g_string_free(s, FALSE);
	}
	/* Recorded before anything is made: a run that dies after it knows
	 * what to look for, and in which very folder (its inode). */
	{
		struct stat folder_st;
		g_autofree gchar *folder_ino = fstat(dir, &folder_st) == 0 ? axis_import_int_text((gint64)folder_st.st_ino) :
			NULL;
		const gchar *more[9];

		more[0] = id;
		more[1] = dest_dir;
		more[2] = stored;
		more[3] = temp;
		more[4] = copy ? NULL : src_inode;
		more[5] = row_mode;
		more[6] = replaced;
		more[7] = folder_ino;
		more[8] = untagged;
		/* And nothing of an earlier filing of the song: whether it was
		 * written with its tags, why not, its size then (whether this one
		 * tags or not). */
		if (!axis_db_pool_exec(run->self->pool, "UPDATE import_file SET dest_dir = $2, dest_name = $3, temp_name = $4,"
		        " temp_inode = $5::bigint, mode = $6, replaced_inode = $7::bigint, dest_dir_inode = $8::bigint,"
		        " checksum = NULL, step = 'temp', tagged = false, untagged = left($9, 1000), dest_size = NULL"
		        " WHERE id = $1::bigint", 9, more, NULL, error))
			return FALSE;
	}
	if (!step(run, "temp", row, &local))
		goto fail;
	if (!axis_import_open_found(run->source, run->source_path, f, &src_dir, copy ? &src_fd : NULL, &local))
		goto fail;
	if (tag) {
		CopyStep cs = { run, row, f->size, FALSE, FALSE };
		TagWrite tw = { run, tag_unit };
		g_autofree gchar *refused = NULL;
		guint64 written = 0;

		if (!step(run, "tagging", row, &local))
			goto fail;
		if (!axis_volume_write_written_temp(run->dest, src_fd, src_dir, f->name, f->size, dir, temp, copy_step, &cs,
		        tag_write, &tw, &temp_ino, &written, &copied, checksum, &refused, &local)) {
			const gchar *more[2];

			/* (The function removed its temporary file.) */
			if (refused == NULL || run->crashed)
				goto fail;
			/* Stopped (Axis shutting down stops the writer): not a refusal,
			 * and nothing is filed; the next run files the song. */
			if (cancelled(run, &local))
				goto fail;
			/* Placed as it came, by the run's own mode, saying why. */
			close(src_fd);
			src_fd = -1;
			close(src_dir);
			src_dir = -1;
			temp_ino = 0;
			more[0] = id;
			more[1] = refused;
			if (!axis_db_pool_exec(run->self->pool, "UPDATE import_file SET untagged = left($2, 1000), step = NULL,"
			        " temp_inode = NULL WHERE id = $1::bigint", 2, more, NULL, error))
				return FALSE;
			tag = FALSE;
			row_mode = run->mode;
			copy = mode_copies(row_mode);
			move = g_strcmp0(row_mode, "move") == 0;
			memset(&copied, 0, sizeof(copied));
			g_free(untagged);
			untagged = g_steal_pointer(&refused);
			goto again;
		}
		made = TRUE;
		if (!step(run, "tagged", row, &local))
			goto fail;
		/* As a copy's (below): what the download's file was when it was read,
		 * the written file's checksum, and its size.  The checksum is the one
		 * the volume layer compared: what it read back from the disk is what
		 * the writer proved, so the row is a verified copy's from here on,
		 * and only from here on. */
		{
			g_autofree gchar *mtime = copied.ino == f->inode ? g_strdup_printf("%" G_GINT64_FORMAT, copied.mtime_ns) :
				NULL;
			g_autofree gchar *ctime = mtime != NULL ? g_strdup_printf("%" G_GINT64_FORMAT, copied.ctime_ns) : NULL;
			g_autofree gchar *size = g_strdup_printf("%" G_GUINT64_FORMAT, written);
			const gchar *more[5];

			more[0] = id;
			more[1] = mtime;
			more[2] = ctime;
			more[3] = *checksum;
			more[4] = size;
			if (!axis_db_pool_exec(run->self->pool, "UPDATE import_file SET source_mtime_ns = $2::bigint,"
			        " source_ctime_ns = $3::bigint, checksum = $4, tagged = true, dest_size = $5::bigint"
			        " WHERE id = $1::bigint", 5, more, NULL, &local))
				goto fail;
		}
	} else if (copy) {
		CopyStep cs = { run, row, f->size, FALSE, FALSE };

		if (!axis_volume_write_copy_temp(run->dest, src_fd, src_dir, f->name, f->size, dir, temp, copy_step, &cs,
		        &temp_ino, &copied, checksum, &local))
			goto fail;
		/* The copy is under its temporary name from here on: a failure now
		 * removes it again (made), as any other. */
		made = TRUE;
		/* What the download's file was when it was copied, for its deletion
		 * after a move across volumes: the very file, untouched since.  The
		 * times are those the copy took on the descriptor before its first
		 * byte was read (and found again after its last), never a look now:
		 * a change made while the copy was flushed and read back would be
		 * recorded as what was copied, and the changed file deleted.  The
		 * inode and the size recorded by the walk are the copy's too
		 * (axis_import_open_found() and the copy checked them). */
		/* And that it was verified (its checksum): a run taken up again may
		 * give a verified copy its name when it is the only copy left. */
		{
			g_autofree gchar *mtime = copied.ino == f->inode ? g_strdup_printf("%" G_GINT64_FORMAT, copied.mtime_ns) :
				NULL;
			g_autofree gchar *ctime = mtime != NULL ? g_strdup_printf("%" G_GINT64_FORMAT, copied.ctime_ns) : NULL;
			const gchar *more[4];

			more[0] = id;
			more[1] = mtime;
			more[2] = ctime;
			more[3] = *checksum;
			if (!axis_db_pool_exec(run->self->pool, "UPDATE import_file SET source_mtime_ns = $2::bigint,"
			        " source_ctime_ns = $3::bigint, checksum = $4 WHERE id = $1::bigint", 4, more, NULL, &local))
				goto fail;
		}
	} else if (move) {
		/* One rename: from here on the file is in the library's folder,
		 * under its temporary name, and no longer in the download. */
		if (!axis_volume_write_move_temp(run->dest, src_dir, f->name, f->inode, dir, temp, &local))
			goto fail;
		temp_ino = f->inode;
	} else {
		if (!axis_volume_write_link_temp(run->dest, src_dir, f->name, f->inode, dir, temp, &local))
			goto fail;
		temp_ino = f->inode;
	}
	made = TRUE;
	/* (The file is under its temporary name, however it got there.) */
	if (!step(run, "copied", row, &local))
		goto fail;
	if (!ask_again(run, &local))
		goto fail;
	if (staged != NULL) {
		if (src_fd >= 0)
			close(src_fd);
		if (src_dir >= 0)
			close(src_dir);
		staged->row = row;
		staged->temp = g_steal_pointer(&temp);
		staged->ino = temp_ino;
		staged->mode = g_strdup(row_mode);
		staged->checksum = g_strdup(*checksum);
		*inode = temp_ino;
		return TRUE;
	}
	if (!give_name(run, row, dir, temp, temp_ino, final_name, replaced_inode, &synced, &swapped, &local))
		goto fail;
	if (src_fd >= 0)
		close(src_fd);
	if (src_dir >= 0)
		close(src_dir);
	if (!record_named(run, row, dest_dir, row_mode, temp_ino, synced, *checksum, error))
		return FALSE;
	*inode = temp_ino;
	return step(run, "published", row, error);

fail:
	if (src_fd >= 0)
		close(src_fd);
	/* A crash leaves everything for the next run; so does a failure after
	 * the swap (the new file has its name; the next run finds it). */
	if (run->crashed || swapped) {
		if (src_dir >= 0)
			close(src_dir);
		g_propagate_error(error, local);
		return FALSE;
	}
	/* Undone: the temporary name goes (a link's file keeps the download's
	 * name; a copy's source is still there), or, for a move, the file gets
	 * its download name back; the row forgets the step.  A link or a copy
	 * that failed removed its own temporary name already, and a name it
	 * found taken is not Axis's to remove.  A moved file that cannot be put
	 * back keeps its temporary name and the step, for the next run's
	 * recover() (settle_moved()): it is never left without a name. */
	if (made && move) {
		GError *undo = NULL;

		if (!axis_volume_write_move_back(run->dest, dir, temp, temp_ino, src_dir, f->name, &undo)) {
			g_autofree gchar *shown = axis_library_name_display(dest_dir);

			g_warning("import %" G_GINT64_FORMAT ": a moved file could not be put back in the download, and keeps its "
				"temporary name for the next run: %s", run->import_id, undo->message);
			/* Kept, recorded (the row keeps the step): the import does not
			 * end as if it had not been there (run->stranded). */
			note(run, "%s was moved out of the download and could be neither given its name in the library (%s) nor "
				"put back (%s): it is kept in %s's folder %s under the temporary name %s. Nothing of it was lost; make "
				"room for its name (or put it where it belongs by hand) and retry the import.", f->name,
				local != NULL ? local->message : "?", undo->message, run->root->name, shown, temp);
			strand(run, NULL, FALSE);
			g_error_free(undo);
			if (src_dir >= 0)
				close(src_dir);
			g_free(*checksum);
			*checksum = NULL;
			g_propagate_error(error, local);
			return FALSE;
		}
	} else if (move) {
		/* A move that failed between its link and the removal of the
		 * download's name (a filesystem without RENAME_NOREPLACE) left a
		 * second name: it goes, but only while the download's own name,
		 * looked at now, leads to the file (a link count would count a name
		 * outside as well). */
		GError *undo = NULL;
		struct stat st;

		if (!axis_volume_write_unlink_temp_beside(run->dest, dir, temp, f->inode, src_dir, f->name, NULL, &undo)) {
			if (fstatat(dir, temp, &st, AT_SYMLINK_NOFOLLOW) == 0 && S_ISREG(st.st_mode) &&
			    (guint64)st.st_ino == f->inode) {
				g_autofree gchar *shown = axis_library_name_display(dest_dir);

				/* The file has its temporary name, and its download name does
				 * not lead to it: kept, recorded. */
				note(run, "%s was moved out of the download, and the move could not be completed or undone (%s): it is "
					"kept in %s's folder %s under the temporary name %s. Nothing of it was lost; retry the import.",
					f->name, undo->message, run->root->name, shown, temp);
				strand(run, NULL, FALSE);
				g_error_free(undo);
				if (src_dir >= 0)
					close(src_dir);
				g_free(*checksum);
				*checksum = NULL;
				g_propagate_error(error, local);
				return FALSE;
			}
			g_debug("import %" G_GINT64_FORMAT ": no second name of a file that was not moved to remove: %s",
				run->import_id, undo->message);
			g_error_free(undo);
		}
	} else if (made) {
		GError *undo = NULL;
		gboolean last_ok = copy && source_still_there(run, f->path, (gint64)f->inode);
		guint64 kept_ino = copy ? temp_ino : f->inode;
		struct stat st;

		if (!axis_volume_write_unlink_temp(run->dest, dir, temp, kept_ino, last_ok, NULL, &undo)) {
			/* Kept because it may be the file's only name (a copy whose
			 * download's file something else deleted while it was copied, a
			 * link whose download's name went): the row keeps its step and the
			 * import stops for a person, naming it; a retry gives it its name. */
			if (fstatat(dir, temp, &st, AT_SYMLINK_NOFOLLOW) == 0 && S_ISREG(st.st_mode) &&
			    (guint64)st.st_ino == kept_ino && (copy ? last_ok : st.st_nlink >= 2)) {
				/* Not removed now (storage went read-only, say), and nothing is
				 * lost by it: the step stays, so that the next run removes it. */
				g_warning("import %" G_GINT64_FORMAT ": a temporary file could not be removed, and is left for the "
					"next run: %s", run->import_id, undo->message);
				g_error_free(undo);
				if (src_dir >= 0)
					close(src_dir);
				g_free(*checksum);
				*checksum = NULL;
				g_propagate_error(error, local);
				return FALSE;
			}
			if (fstatat(dir, temp, &st, AT_SYMLINK_NOFOLLOW) == 0 && S_ISREG(st.st_mode) &&
			    (guint64)st.st_ino == kept_ino) {
				g_autofree gchar *shown = axis_library_name_display(dest_dir);

				note(run, "%s could not be given its name in the library (%s), and its download's file is not there any "
					"more: %s is kept in %s's folder %s under the temporary name %s, and may be the only copy. Nothing of "
					"it was lost; make room for its name (or put it where it belongs by hand) and retry the import.",
					f->name, local != NULL ? local->message : "?", copy ? "its verified copy" : "it", run->root->name, shown,
					temp);
				strand(run, NULL, FALSE);
				g_error_free(undo);
				if (src_dir >= 0)
					close(src_dir);
				g_free(*checksum);
				*checksum = NULL;
				g_propagate_error(error, local);
				return FALSE;
			}
			/* Not there, or not the file placed: nothing of it to keep. */
			g_debug("import %" G_GINT64_FORMAT ": no temporary file of its own to remove: %s", run->import_id,
				undo->message);
			g_error_free(undo);
		}
	}
	if (src_dir >= 0)
		close(src_dir);
	/* (What may be a file's only name kept the step above.) */
	if (!set_step(run, row, NULL, 0, NULL))
		g_warning("import %" G_GINT64_FORMAT ": a step could not be cleared", run->import_id);
	g_free(*checksum);
	*checksum = NULL;
	g_propagate_error(error, local);
	return FALSE;
}

static gchar *stored_of(const gchar *raw);

/* The folder @name in @parent, made when needed (and remembered, to be
 * removed again if the run fails and it is still empty).  *@stored: its
 * name as the disk lists it, stored (a folder that was there already may
 * have other letters on a disk that ignores case), which is what the index
 * records. */
static gint
folder(
	Run          *run,
	gint          parent,
	const gchar  *name,
	gchar       **stored,
	GError      **error
){
	g_autofree gchar *listed = NULL;
	gboolean created = FALSE;
	gboolean synced = TRUE;
	guint64 ino = 0;
	gint fd = axis_volume_write_mkdir_listed(run->dest, parent, name, run->settings.dir_mode, &created, &ino, &synced,
		&listed, error);

	*stored = NULL;
	if (fd >= 0) {
		if (strcmp(listed, name) != 0)
			g_message("import %" G_GINT64_FORMAT ": a folder of the library is listed by other letters on its disk; its "
				"path is recorded as the disk lists it", run->import_id);
		*stored = stored_of(listed);
	}

	if (fd >= 0 && created && !synced)
		run->folders_unsynced = TRUE;
	if (fd >= 0 && created) {
		MadeDir made;

		made.parent = fcntl(parent, F_DUPFD_CLOEXEC, 0);
		made.name = g_strdup(name);
		made.ino = ino;
		g_array_append_val(run->made, made);
	}
	return fd;
}

static void
undo_folders(Run *run)
{
	guint i;

	if (run->crashed || run->made == NULL || run->dest == NULL)
		return;
	for (i = run->made->len; i > 0; i--) {
		MadeDir *made = &g_array_index(run->made, MadeDir, i - 1);

		if (made->parent >= 0)
			axis_volume_write_rmdir_created(run->dest, made->parent, made->name, made->ino, NULL);
	}
	g_array_set_size(run->made, 0);
}

/* ── The index ──────────────────────────────────────────────────── */

/* A placed file in the library index (inserted, or the row of its path
 * brought up to date: an upgrade to the same name).  Its generations fit
 * the root's scans so that a scan running now does not take it for gone,
 * and the probe takes it as soon as the root has had a complete scan. */
gboolean
axis_import_index_file(
	AxisDbConn   *conn,
	gint64        root_id,
	gint64        volume_id,
	gint          dir,
	const gchar  *name,
	const gchar  *rel_stored,
	gint64       *file_id,
	GError      **error
){
	g_autoptr(AxisDbResult) gen = NULL;
	g_autoptr(AxisDbResult) row = NULL;
	g_autofree gchar *root = axis_import_int_text(root_id);
	g_autofree gchar *volume = axis_import_int_text(volume_id);
	g_autofree gchar *size = NULL;
	g_autofree gchar *ms = NULL;
	g_autofree gchar *mn = NULL;
	g_autofree gchar *cs = NULL;
	g_autofree gchar *cn = NULL;
	g_autofree gchar *ino = NULL;
	g_autofree gchar *links = NULL;
	g_autofree gchar *first = NULL;
	g_autofree gchar *last = NULL;
	gint64 generation = 0;
	gint64 complete = 0;
	gint64 f;
	gint64 l;
	struct stat st;
	const gchar *params[16];
	gboolean racy;

	*file_id = 0;
	if (fstatat(dir, name, &st, AT_SYMLINK_NOFOLLOW) != 0 || !S_ISREG(st.st_mode)) {
		g_set_error_literal(error, G_IO_ERROR, G_IO_ERROR_NOT_FOUND, "A placed file is not there to be indexed.");
		return FALSE;
	}
	params[0] = root;
	if (!axis_db_conn_exec(conn, "SELECT coalesce(s.generation, 0), coalesce(s.complete_generation, 0)"
	        " FROM library_root r LEFT JOIN library_root_state s ON s.root_id = r.id WHERE r.id = $1::bigint", 1, params,
	        &gen, error))
		return FALSE;
	if (axis_db_result_get_n_rows(gen) > 0) {
		axis_db_result_get_int64(gen, 0, 0, &generation);
		axis_db_result_get_int64(gen, 0, 1, &complete);
	}
	f = complete >= 1 ? complete : MAX(generation, 1);
	l = MAX(generation, f);
	racy = g_get_real_time() / G_USEC_PER_SEC - (gint64)st.st_mtim.tv_sec < 2;
	size = axis_import_int_text((gint64)st.st_size);
	ms = axis_import_int_text((gint64)st.st_mtim.tv_sec);
	mn = axis_import_int_text((gint64)st.st_mtim.tv_nsec);
	cs = axis_import_int_text((gint64)st.st_ctim.tv_sec);
	cn = axis_import_int_text((gint64)st.st_ctim.tv_nsec);
	ino = axis_import_int_text((gint64)st.st_ino);
	links = axis_import_int_text((gint64)st.st_nlink);
	first = axis_import_int_text(f);
	last = axis_import_int_text(l);
	params[0] = root;
	params[1] = volume;
	params[2] = rel_stored;
	params[3] = axis_library_name_is_invalid(rel_stored) ? "true" : "false";
	params[4] = axis_file_kind_to_string(axis_file_kind_from_name(name, strlen(name)));
	params[5] = size;
	params[6] = ms;
	params[7] = mn;
	params[8] = cs;
	params[9] = cn;
	params[10] = ino;
	params[11] = links;
	params[12] = st.st_nlink > 1 ? "true" : "false";
	params[13] = racy ? "true" : "false";
	params[14] = first;
	params[15] = last;
	if (!axis_db_conn_exec(conn, "INSERT INTO library_file AS f (root_id, volume_id, rel_path, name_invalid_utf8, kind,"
	        " size, mtime_sec, mtime_nsec, ctime_sec, ctime_nsec, inode, nlink, link_target, pinned, pinned_links,"
	        " pinned_downloads, stat_racy, first_seen_generation, last_seen_generation, changed, changed_generation)"
	        " VALUES ($1::bigint, $2::bigint, $3, $4::boolean, $5, $6::bigint, $7::bigint, $8::integer, $9::bigint,"
	        "  $10::integer, $11::bigint, $12::bigint, NULL, $13::boolean, $13::boolean, false, $14::boolean,"
	        "  $15::bigint, $16::bigint, true, $15::bigint)"
	        " ON CONFLICT (root_id, path_hash) DO UPDATE SET"
	        /* (A DVD title's count describes its own content only: the
	         * linking of a film or an episode sets it again.) */
	        "  equal_dts = CASE WHEN f.size <> EXCLUDED.size OR f.mtime_sec <> EXCLUDED.mtime_sec"
	        "   OR f.mtime_nsec <> EXCLUDED.mtime_nsec OR f.inode <> EXCLUDED.inode THEN NULL ELSE f.equal_dts END,"
	        "  kind = EXCLUDED.kind, size = EXCLUDED.size,"
	        "  mtime_sec = EXCLUDED.mtime_sec, mtime_nsec = EXCLUDED.mtime_nsec, ctime_sec = EXCLUDED.ctime_sec,"
	        "  ctime_nsec = EXCLUDED.ctime_nsec, inode = EXCLUDED.inode, nlink = EXCLUDED.nlink, link_target = NULL,"
	        "  pinned = EXCLUDED.pinned OR f.pinned_downloads, pinned_links = EXCLUDED.pinned_links,"
	        "  stat_racy = EXCLUDED.stat_racy, state = 'present', suspected_at = NULL, suspected_scan_id = NULL,"
	        "  suspected_boot_id = NULL, suspected_boottime_us = NULL, missing_at = NULL, changed = true,"
	        "  changed_generation = greatest(f.first_seen_generation, EXCLUDED.first_seen_generation),"
	        "  last_seen_generation = greatest(f.last_seen_generation, EXCLUDED.last_seen_generation,"
	        "   f.first_seen_generation, EXCLUDED.first_seen_generation),"
	        "  content_changed_at = now()"
	        " RETURNING id", 16, params, &row, error))
		return FALSE;
	return axis_db_result_get_int64(row, 0, 0, file_id);
}

static gboolean
index_file(
	Run          *run,
	AxisDbConn   *conn,
	gint          dir,
	const gchar  *name,
	const gchar  *rel_stored,
	gint64       *file_id,
	GError      **error
){
	return axis_import_index_file(conn, run->root->id, run->root->volume_id, dir, name, rel_stored, file_id, error);
}

/* ── The film ───────────────────────────────────────────────────── */

static gchar *
stored_of(const gchar *raw)
{
	GString *s = g_string_new(NULL);

	axis_library_name_encode(s, raw, strlen(raw));
	return g_string_free(s, FALSE);
}

/* The existing file an upgrade to the same name replaces, if one does. */
static const AxisImportExisting *
same_name_existing(
	Run         *run,
	const gchar *rel_stored
){
	guint i;

	for (i = 0; run->verdict.replace != NULL && i < run->verdict.replace->len; i++) {
		const AxisImportExisting *e = g_ptr_array_index(run->verdict.replace, i);

		if (e->root_id == run->root->id && g_strcmp0(e->rel_path, rel_stored) == 0)
			return e;
	}
	return NULL;
}

static gchar **
recycle_where(
	const gchar *root_path,
	const gchar *rel_stored
){
	g_autoptr(GPtrArray) where = g_ptr_array_new_with_free_func(g_free);
	g_auto(GStrv) root_parts = root_path != NULL && root_path[0] != '\0' ? g_strsplit(root_path, "/", -1) :
		g_new0(gchar *, 1);
	g_auto(GStrv) rel_parts = stored_parts(rel_stored);
	guint i;

	if (rel_parts == NULL)
		return NULL;
	for (i = 0; root_parts[i] != NULL; i++)
		g_ptr_array_add(where, g_strdup(root_parts[i]));
	/* The folders of the file, not its own name. */
	for (i = 0; rel_parts[i] != NULL && rel_parts[i + 1] != NULL; i++)
		g_ptr_array_add(where, g_strdup(rel_parts[i]));
	g_ptr_array_add(where, NULL);
	return (gchar **)g_ptr_array_free(g_steal_pointer(&where), FALSE);
}

static gchar *
recycle_stored(
	gchar       **where,
	const gchar  *name
){
	GString *s = g_string_new(AXIS_VOLUME_RECYCLE_DIR);
	guint i;

	for (i = 0; where[i] != NULL; i++) {
		g_string_append_c(s, '/');
		axis_library_name_encode(s, where[i], strlen(where[i]));
	}
	g_string_append_c(s, '/');
	axis_library_name_encode(s, name, strlen(name));
	return g_string_free(s, FALSE);
}

static gchar *
original_stored(
	const gchar *root_path,
	const gchar *rel_stored
){
	return root_path != NULL && root_path[0] != '\0' ? g_strconcat(root_path, "/", rel_stored, NULL) :
		g_strdup(rel_stored);
}

/* A recycle row, written before the file is moved. */
static gboolean
recycle_row(
	Run          *run,
	gint64        volume_id,
	const gchar  *original,
	gint64        inode,
	gint64        size,
	const gchar  *how,
	gint64       *row,
	GError      **error
){
	g_autoptr(AxisDbResult) result = NULL;
	/* No import: a duplicate a person removed (axis_import_retire_duplicate()). */
	g_autofree gchar *id = run->import_id > 0 ? axis_import_int_text(run->import_id) : NULL;
	g_autofree gchar *volume = axis_import_int_text(volume_id);
	g_autofree gchar *ino = axis_import_int_text(inode);
	g_autofree gchar *bytes = axis_import_int_text(size);
	g_autofree gchar *owner = NULL;
	g_autofree gchar *items = NULL;
	g_autofree gchar *release = NULL;
	const AxisImportFileLink *link = run->dup_link;
	g_autofree gchar *hand_by = NULL;
	const gchar *params[18];

	params[0] = id;
	params[1] = volume;
	params[2] = original;
	params[3] = ino;
	params[4] = bytes;
	params[5] = how;
	/* Only a duplicate removed by hand says what it was and who removed it,
	 * and (by-hand) what it is linked to now, for a person who puts it
	 * back. */
	params[6] = run->dup_label != NULL && run->dup_label[0] != '\0' ? run->dup_label : NULL;
	params[7] = run->dup_user != NULL && run->dup_user[0] != '\0' ? run->dup_user : NULL;
	if (link != NULL && run->dup_module != NULL && run->dup_owner > 0 &&
	    (link->items == NULL || link->items->len <= 64)) {
		GString *array = g_string_new("{");
		guint i;

		for (i = 0; link->items != NULL && i < link->items->len; i++)
			g_string_append_printf(array, "%s%" G_GINT64_FORMAT, i > 0 ? "," : "", g_array_index(link->items, gint64, i));
		g_string_append_c(array, '}');
		items = g_string_free(array, FALSE);
		owner = axis_import_int_text(run->dup_owner);
		release = axis_import_text_cut(link->release_name, 300);
		hand_by = axis_import_text_cut(link->hand_by, 200);
	}
	params[8] = owner != NULL ? run->dup_module : NULL;
	params[9] = owner;
	params[10] = items;
	params[11] = owner != NULL && link->quality != AXIS_QUALITY_UNKNOWN ? axis_quality_name(link->quality) : NULL;
	params[12] = release;
	/* The standing its link had, to give back (0091_restore_standing.sql):
	 * with a link read, whether it was kept, why, and the hand facts it had;
	 * with none, nothing, and it goes back as an ordinary link. */
	params[13] = owner != NULL ? (link->kept ? "true" : "false") : NULL;
	params[14] = owner != NULL && link->kept ? link->kept_how : NULL;
	params[15] = owner != NULL ? link->hand_how : NULL;
	params[16] = owner != NULL && link->hand_how != NULL && hand_by != NULL && hand_by[0] != '\0' ? hand_by : NULL;
	params[17] = owner != NULL && link->hand_how != NULL ? link->hand_at : NULL;
	if (!axis_db_pool_exec(run->self->pool, "INSERT INTO import_recycle (import_id, volume_id, original_path, inode,"
	        " size, how, label, by_user, owner_module, owner_id, owner_items, link_quality, link_release, link_kept,"
	        " link_kept_how, link_hand_how, link_hand_by, link_hand_at)"
	        " VALUES ($1::bigint, $2::bigint, $3, $4::bigint, $5::bigint, $6, left($7, 500), left($8, 200), $9,"
	        " $10::bigint, $11::bigint[], $12, $13, $14::boolean, $15, $16, $17, CASE WHEN $16::text IS NOT NULL"
	        " THEN coalesce($18::timestamptz, now()) END) RETURNING id", 18, params, &result, error))
		return FALSE;
	return axis_db_result_get_int64(result, 0, 0, row);
}

static gboolean
recycle_kept(
	Run          *run,
	AxisDbConn   *conn,
	gint64        row,
	const gchar  *recycle_path,
	GError      **error
){
	g_autofree gchar *id = axis_import_int_text(row);
	g_autofree gchar *retention = axis_import_int_text(run->settings.retention_s);
	const gchar *params[3];

	params[0] = id;
	params[1] = recycle_path;
	params[2] = retention;
	/* An import's files get their time when it is recorded complete
	 * (finish()); a row with no import (a duplicate a person removed) has no
	 * such moment, so its retention counts from now. */
	return axis_db_conn_exec(conn, "UPDATE import_recycle SET state = 'kept', recycle_path = $2,"
		" remove_after = CASE WHEN import_id IS NULL THEN now() + $3::bigint * interval '1 second' ELSE remove_after END"
		" WHERE id = $1::bigint", 3, params, NULL, error);
}

/* The record that a file is in the recycle folder (its recycle row kept at
 * @path) and, when it was moved out of its place, no longer in the index at
 * that place (its row by @file's id, or by @root and @rel, or by @volume and
 * @original from the volume's top; with its @inode), in one transaction: a
 * step taken on the disk, made with axis_db_pool_record() (run again after a
 * deadlock or a lock not had in time, and read before it is made again or
 * said to have failed when its answer was lost).  Made twice is made once. */
typedef struct
{
	Run         *run;
	gint64       row;
	const gchar *path;
	const gchar *file;
	const gchar *root;
	const gchar *rel;
	const gchar *volume;
	const gchar *original;
	const gchar *inode;
} Kept;

static gboolean
kept_work(
	AxisDbConn  *conn,
	gpointer     data,
	GError     **error
){
	Kept *k = data;
	const gchar *params[3];

	if (!recycle_kept(k->run, conn, k->row, k->path, error))
		return FALSE;
	/* Out of the index (its link to the title goes with it). */
	if (k->file != NULL) {
		params[0] = k->file;
		params[1] = k->inode;
		return axis_db_conn_exec(conn, "DELETE FROM library_file WHERE id = $1::bigint AND inode = $2::bigint", 2,
			params, NULL, error);
	}
	if (k->root != NULL && k->rel != NULL) {
		params[0] = k->rel;
		params[1] = k->inode;
		params[2] = k->root;
		return axis_db_conn_exec(conn, "DELETE FROM library_file WHERE root_id = $3::bigint"
			" AND path_hash = library_path_hash($1) AND rel_path = $1 AND inode = $2::bigint", 3, params, NULL, error);
	}
	if (k->volume != NULL && k->original != NULL) {
		params[0] = k->volume;
		params[1] = k->inode;
		params[2] = k->original;
		return axis_db_conn_exec(conn, "DELETE FROM library_file lf USING library_root r WHERE r.id = lf.root_id"
			" AND lf.volume_id = $1::bigint AND lf.inode = $2::bigint"
			" AND CASE WHEN r.rel_path = '' THEN lf.rel_path ELSE r.rel_path || '/' || lf.rel_path END = $3", 3, params,
			NULL, error);
	}
	return TRUE;
}

/* Whether the record is there: its recycle row kept at its place (the
 * index row goes in the same transaction). */
static gboolean
kept_there(
	AxisDbConn  *conn,
	gpointer     data,
	gboolean    *there,
	GError     **error
){
	g_autoptr(AxisDbResult) result = NULL;
	g_autofree gchar *id = NULL;
	Kept *k = data;
	const gchar *params[2];

	*there = FALSE;
	id = axis_import_int_text(k->row);
	params[0] = id;
	params[1] = k->path;
	if (!axis_db_conn_exec(conn, "SELECT 1 FROM import_recycle WHERE id = $1::bigint AND state = 'kept'"
	        " AND recycle_path = $2", 2, params, &result, error))
		return FALSE;
	*there = axis_db_result_get_n_rows(result) > 0;
	return TRUE;
}

static gboolean
record_kept(
	Kept    *k,
	GError **error
){
	return axis_db_pool_record(k->run->self->pool, "recording a file in the recycle folder", kept_work, kept_there, k,
		error);
}

static gboolean
recycle_forget(
	Run          *run,
	gint64        row,
	GError      **error
){
	g_autofree gchar *id = axis_import_int_text(row);
	const gchar *params[1];

	params[0] = id;
	return axis_db_pool_exec(run->self->pool, "DELETE FROM import_recycle WHERE id = $1::bigint AND state = 'moving'",
		1, params, NULL, error);
}

/* Places the film's file; on failure the library is as it was. */
static gboolean
place_film(
	Run                   *run,
	const AxisImportName  *name,
	GError               **error
){
	AxisImportFound *film = run->verdict.film;
	g_autofree gchar *rel = NULL;
	g_autofree gchar *checksum = NULL;
	const AxisImportExisting *same;
	guint64 inode = 0;
	gint64 recycle = 0;
	g_autofree gchar *recycle_name = NULL;
	GError *local = NULL;

	run->root_fd = axis_volume_guard_open_dir(run->dest, run->root->rel_path, error);
	if (run->root_fd < 0)
		return FALSE;
	run->folder = g_strdup(name->folder);
	run->stem = g_strdup(name->stem);
	run->film_name = g_strdup(name->file);
	if (run->book) {
		/* A book's: two folders, the author's and the title's in it; and a
		 * name that is taken is seen before anything is made or written
		 * (the publish that never replaces stays the guard). */
		g_autofree gchar *author_stored = stored_of(name->folder);
		g_autofree gchar *title_stored = stored_of(name->season_folder);
		g_autofree gchar *author_listed = NULL;
		g_autofree gchar *title_listed = NULL;
		g_autofree gchar *path = g_build_filename(name->folder, name->season_folder, name->file, NULL);
		struct stat st;
		gint author_fd;

		run->dest_dir = g_strconcat(author_stored, "/", title_stored, NULL);
		if (fstatat(run->root_fd, path, &st, AT_SYMLINK_NOFOLLOW) == 0) {
			g_autofree gchar *shown = axis_library_name_display(run->dest_dir);

			local = g_error_new(G_IO_ERROR, G_IO_ERROR_EXISTS, "A file is already at the book's name in the "
				"library folder %s: %s/%s.", run->root->name, shown, name->file);
			goto fail;
		}
		author_fd = folder(run, run->root_fd, name->folder, &author_listed, &local);
		if (author_fd < 0)
			goto fail;
		run->film_fd = folder(run, author_fd, name->season_folder, &title_listed, &local);
		close(author_fd);
		if (run->film_fd >= 0) {
			g_free(run->dest_dir);
			run->dest_dir = g_strconcat(author_listed, "/", title_listed, NULL);
		}
	} else {
		g_autofree gchar *listed = NULL;

		run->dest_dir = stored_of(name->folder);
		run->film_fd = folder(run, run->root_fd, name->folder, &listed, &local);
		if (listed != NULL) {
			g_free(run->dest_dir);
			run->dest_dir = g_steal_pointer(&listed);
		}
	}
	if (run->film_fd < 0)
		goto fail;
	if (!step(run, "folder", run->film_row, &local))
		goto fail;
	{
		g_autofree gchar *file_stored = stored_of(name->file);

		rel = g_strconcat(run->dest_dir, "/", file_stored, NULL);
	}
	same = same_name_existing(run, rel);
	/* A book's file never takes another's place (the decision blocks a book
	 * that has a file; this holds whatever it said). */
	if (same != NULL && run->book) {
		local = g_error_new(G_IO_ERROR, G_IO_ERROR_EXISTS, "The book's file in the library is at that name.");
		goto fail;
	}
	if (same != NULL) {
		/* An upgrade to the same name: the old file gets its name in the
		 * recycle folder first, so that it is never without one. */
		g_auto(GStrv) where = recycle_where(run->root->rel_path, rel);
		g_autofree gchar *original = original_stored(run->root->rel_path, rel);
		gboolean ok;

		if (where == NULL || !recycle_row(run, run->root->volume_id, original, same->inode, same->size, "linked",
		        &recycle, &local))
			goto fail;
		if (!axis_volume_write_retire(run->dest, run->film_fd, name->file, (guint64)same->inode,
		        (const gchar *const *)where, run->settings.dir_mode, AXIS_VOLUME_RETIRE_LINK, &recycle_name, &local)) {
			recycle_forget(run, recycle, NULL);
			goto fail;
		}
		{
			g_autofree gchar *path = recycle_stored(where, recycle_name);
			Kept k;

			memset(&k, 0, sizeof(k));
			k.run = run;
			k.row = recycle;
			k.path = path;
			/* Not recorded: its row stays 'moving', and the next run's
			 * recover_recycled() finds the name. */
			ok = record_kept(&k, &local);
		}
		if (!ok)
			goto fail;
		run->recycled++;
	}
	if (!place_one(run, film, run->film_row, run->film_fd, run->dest_dir, name->file,
	        same != NULL ? (guint64)same->inode : 0, NULL, NULL, &inode, &checksum, &local))
		goto fail;
	run->film_inode = inode;
	if (run->report != NULL)
		run->report->placed++;
	return TRUE;

fail:
	if (!run->crashed) {
		/* The old file's extra name in the recycle folder is not needed
		 * when the swap did not happen: it stays (it is a second name of a
		 * file the library still names) and is removed after the
		 * retention like any recycled file. */
		undo_folders(run);
	}
	g_propagate_error(error, local);
	return FALSE;
}

/* ── Recording the film ─────────────────────────────────────────── */

/* The record of a file given its name in the library, in one transaction:
 * the file in the index (looked at through its folder's descriptor), the
 * owner's link to it, the import's mode and folder (@import_sql, with its
 * nine parameters), and the import's row of it.  Made with
 * axis_db_pool_record(): run again after a deadlock or a lock not had in
 * time (a scan that ends holds the index rows for a while), and read before
 * it is made again or said to have failed when its answer was lost.  Not
 * made even so: the run stops, and the next one (recover()) finds the file
 * at its name and links it. */
typedef struct
{
	Run                *run;
	gint                dir;
	const gchar        *name;
	const gchar        *rel;
	AxisImportLinked    linked;	/* its library_file_id set by the work */
	const gchar        *import_sql;
	const gchar *const *import_params;
	const gchar        *row;	/* the import_file row */
	gint64              library_id;	/* set afresh by each attempt */
	/* The import_disc_title row of a DVD title Axis assembled that is this
	 * file, or 0 (AxisImportFound.disc_row). */
	gint64              disc_row;
} Linking;

static gboolean
linking_work(
	AxisDbConn  *conn,
	gpointer     data,
	GError     **error
){
	Linking *l = data;
	AxisImportLinked linked = l->linked;
	g_autofree gchar *library = NULL;
	const gchar *params[2];

	l->library_id = 0;
	if (!index_file(l->run, conn, l->dir, l->name, l->rel, &l->library_id, error))
		return FALSE;
	/* A DVD title Axis assembled keeps, with its library file, how many of
	 * its frames repeat a timestamp at a join (its check 3's count): a
	 * conversion's check 5 allows none, so it is not converted.  Any other
	 * file linked at this path has none. */
	{
		g_autofree gchar *file = axis_import_int_text(l->library_id);
		g_autofree gchar *disc = axis_import_int_text(l->disc_row);
		const gchar *counted[2];

		counted[0] = file;
		counted[1] = disc;
		if (!axis_db_conn_exec(conn, "UPDATE library_file SET equal_dts = (SELECT"
		        " CASE WHEN jsonb_typeof(t.evidence->'decode'->'equal_dts') = 'number'"
		        "  AND (t.evidence->'decode'->>'equal_dts')::numeric BETWEEN 1 AND 2147483647"
		        "  THEN (t.evidence->'decode'->>'equal_dts')::integer END"
		        " FROM import_disc_title t WHERE t.id = $2::bigint AND t.state = 'placed')"
		        " WHERE id = $1::bigint", 2, counted, NULL, error))
			return FALSE;
	}
	linked.library_file_id = l->library_id;
	if (!l->run->owner->info->link(l->run->owner->data, conn, l->run->target, &linked, error))
		return FALSE;
	if (!axis_db_conn_exec(conn, l->import_sql, 9, l->import_params, NULL, error))
		return FALSE;
	library = axis_import_int_text(l->library_id);
	params[0] = l->row;
	params[1] = library;
	return axis_db_conn_exec(conn, "UPDATE import_file SET library_file_id = $2::bigint WHERE id = $1::bigint", 2,
		params, NULL, error);
}

/* Whether the record is there, once its transaction was found committed
 * (axis_db_pool_record() decides by that): the import's row of the file
 * names its index row (the last statement of the transaction).  Alone it
 * would not tell, as an earlier run of the import may have set it. */
static gboolean
linking_there(
	AxisDbConn  *conn,
	gpointer     data,
	gboolean    *there,
	GError     **error
){
	g_autoptr(AxisDbResult) result = NULL;
	Linking *l = data;
	const gchar *params[1];

	*there = FALSE;
	params[0] = l->row;
	if (!axis_db_conn_exec(conn, "SELECT library_file_id FROM import_file WHERE id = $1::bigint"
	        " AND library_file_id IS NOT NULL", 1, params, &result, error))
		return FALSE;
	if (axis_db_result_get_n_rows(result) == 0)
		return TRUE;
	*there = axis_db_result_get_int64(result, 0, 0, &l->library_id);
	return TRUE;
}

static gboolean
link_film(
	Run     *run,
	GError **error
){
	g_autofree gchar *file_stored = stored_of(run->film_name);
	g_autofree gchar *rel = g_strconcat(run->dest_dir, "/", file_stored, NULL);
	g_autofree gchar *id = axis_import_int_text(run->import_id);
	g_autofree gchar *row = axis_import_int_text(run->film_row);
	g_autofree gchar *root = axis_import_int_text(run->root->id);
	g_autofree gchar *volume = axis_import_int_text(run->root->volume_id);
	const gchar *params[9];
	Linking l;

	memset(&l, 0, sizeof(l));
	l.run = run;
	l.dir = run->film_fd;
	l.name = run->film_name;
	l.rel = rel;
	l.row = row;
	l.disc_row = run->verdict.film != NULL && run->verdict.film->assembled ? run->verdict.film->disc_row : 0;
	l.linked.import_id = run->import_id;
	l.linked.quality = run->verdict.quality;
	l.linked.quality_text = run->verdict.quality_text;
	l.linked.release_name = run->target->grab_release != NULL ? run->target->grab_release : run->release_name;
	l.linked.mode = run->mode;
	l.linked.upgrade = run->verdict.upgrade;
	l.linked.user = run->override_by != NULL ? run->override_by : run->requested_by;
	/* Assigned by hand: the link is that person's, and kept. */
	if (run->assigned != NULL) {
		l.linked.hand_how = "assigned";
		l.linked.hand_by = run->assigned_by;
	}
	/* A book's: what its file said when it was read. */
	if (run->book) {
		const AxisImportFound *book = run->verdict.film;

		l.linked.book = book != NULL ? book->book : run->book_reread;
		l.linked.book_sha256 = book != NULL ? book->book_sha256 : run->book_reread_sha;
		l.linked.book_format = axis_book_file_format_of_name(run->film_name, strlen(run->film_name));
	}
	params[0] = id;
	params[1] = run->mode;
	params[2] = run->mode_text;
	params[3] = axis_quality_name(run->verdict.quality);
	params[4] = run->verdict.quality_text;
	params[5] = run->verdict.upgrade ? "true" : "false";
	params[6] = run->dest_dir;
	params[7] = root;
	params[8] = volume;
	l.import_sql = "UPDATE import SET mode = $2, mode_text = $3, quality = $4, quality_text = $5,"
		" upgrade = $6::boolean, dest_dir = $7, root_id = $8::bigint, dest_volume_id = $9::bigint, updated_at = now()"
		" WHERE id = $1::bigint";
	l.import_params = params;
	if (!axis_db_pool_record(run->self->pool, "recording an imported file", linking_work, linking_there, &l, error))
		return FALSE;
	run->film_library_id = l.library_id;
	/* Its probe, now (the probe takes it once the root has had a complete
	 * scan).  A book's file has none. */
	if (!run->book) {
		g_autoptr(GError) local = NULL;

		if (!axis_probe_request_file(run->self->probe, run->film_library_id, NULL, &local))
			g_debug("import %" G_GINT64_FORMAT ": the probe of the new file was not queued: %s", run->import_id,
				local->message);
	}
	return step(run, "linked", run->film_row, error);
}

/* ── Subtitles and extras ───────────────────────────────────────── */

static gboolean
name_taken(
	GPtrArray   *names,
	const gchar *name
){
	guint i;

	for (i = 0; i < names->len; i++) {
		if (strcmp(g_ptr_array_index(names, i), name) == 0)
			return TRUE;
	}
	return FALSE;
}

/* The sidecars, each by itself: one that cannot be placed is noted. */
static gboolean
place_sidecars(
	Run     *run,
	GError **error
){
	g_autoptr(GPtrArray) names = g_ptr_array_new_with_free_func(g_free);
	g_autoptr(GPtrArray) placed = load_placed(run, error);
	guint i;

	if (placed == NULL)
		return FALSE;
	g_ptr_array_add(names, g_strdup(run->film_name));
	for (i = 0; run->found != NULL && i < run->found->len; i++) {
		AxisImportFound *f = g_ptr_array_index(run->found, i);
		g_autofree gchar *name = NULL;
		g_autofree gchar *checksum = NULL;
		g_autofree gchar *dest_dir = NULL;
		gint64 row = 0;
		gint dir = -1;
		guint64 inode = 0;
		gboolean was_stranded;
		GError *local = NULL;
		guint k;

		if (f == run->verdict.film || f->role == NULL || !f->accepted || main_role(f->role))
			continue;
		row = f->row_id;
		for (k = 0; k < placed->len; k++) {
			Placed *p = g_ptr_array_index(placed, k);

			if (p->id == row && g_strcmp0(p->step, "published") == 0)
				row = 0;
		}
		if (row <= 0)
			continue;
		if (g_strcmp0(f->role, "subtitle") == 0) {
			AxisImportSubtitle subtitle;
			guint number = 0;

			axis_import_subtitle_read(f->name, strlen(f->name), &subtitle);
			do {
				g_free(name);
				name = axis_import_subtitle_name(run->stem, &subtitle, number);
				number = number == 0 ? 2 : number + 1;
			} while (name_taken(names, name) && number < 100);
			dir = fcntl(run->film_fd, F_DUPFD_CLOEXEC, 0);
			dest_dir = g_strdup(run->dest_dir);
		} else {
			name = g_strdup(f->dest_name);
			if (f->dest_subdir != NULL) {
				g_autofree gchar *sub = NULL;

				dir = folder(run, run->film_fd, f->dest_subdir, &sub, &local);
				dest_dir = sub != NULL ? g_strconcat(run->dest_dir, "/", sub, NULL) : NULL;
			} else {
				dir = fcntl(run->film_fd, F_DUPFD_CLOEXEC, 0);
				dest_dir = g_strdup(run->dest_dir);
			}
		}
		if (name == NULL || dir < 0) {
			note(run, "%s could not be placed: %s", f->name, local != NULL ? local->message : "no name");
			g_clear_error(&local);
			if (dir >= 0)
				close(dir);
			continue;
		}
		g_ptr_array_add(names, g_strdup(name));
		was_stranded = run->stranded;
		if (!place_one(run, f, row, dir, dest_dir, name, 0, NULL, NULL, &inode, &checksum, &local)) {
			close(dir);
			if (run->crashed) {
				g_propagate_error(error, local);
				return FALSE;
			}
			if (local->domain == AXIS_STORAGE_ERROR && (local->code == AXIS_STORAGE_ERROR_UNAVAILABLE ||
			    local->code == AXIS_STORAGE_ERROR_READ_ONLY)) {
				g_propagate_error(error, local);
				return FALSE;
			}
			/* Kept under its temporary name (noted, and the import stops for
			 * it): not a file left in the download. */
			if (!was_stranded && run->stranded) {
				g_error_free(local);
				continue;
			}
			note(run, "%s was not placed: %s", f->name, local->message);
			{
				g_autofree gchar *id = axis_import_int_text(row);
				g_autofree gchar *text = axis_import_text_cut(local->message, 1000);
				const gchar *params[2];

				params[0] = id;
				params[1] = text;
				axis_db_pool_exec(run->self->pool, "UPDATE import_file SET note = $2 WHERE id = $1::bigint", 2, params,
					NULL, NULL);
			}
			g_error_free(local);
			continue;
		}
		if (run->report != NULL)
			run->report->placed++;
		{
			g_autofree gchar *file_stored = stored_of(name);
			g_autofree gchar *rel = g_strconcat(dest_dir, "/", file_stored, NULL);
			g_autofree gchar *id = axis_import_int_text(row);
			g_autofree gchar *library_id = NULL;
			AxisDbConn *conn = axis_db_pool_acquire(run->self->pool, &local);
			gint64 file_id = 0;
			gboolean ok = conn != NULL && index_file(run, conn, dir, name, rel, &file_id, &local);

			if (ok) {
				const gchar *params[2];

				library_id = axis_import_int_text(file_id);
				params[0] = id;
				params[1] = library_id;
				ok = axis_db_conn_exec(conn, "UPDATE import_file SET library_file_id = $2::bigint WHERE id = $1::bigint",
					2, params, NULL, &local);
			}
			if (conn != NULL)
				axis_db_pool_release(run->self->pool, conn);
			if (!ok) {
				note(run, "%s was placed but not indexed: %s", name, local != NULL ? local->message : "?");
				g_clear_error(&local);
			}
		}
		close(dir);
	}
	return TRUE;
}

/* ── Retiring what an upgrade replaces ──────────────────────────── */

/* The first half of a retirement: the recycle row, then the file moved into
 * its volume's recycle folder.  %FALSE (with @error) when it could not be
 * moved: it stays, and the row is forgotten.  *@row is the recycle row and
 * *@path where the file is now (stored form). */
static gboolean
retire_move(
	Run              *run,
	AxisVolumeGuard  *guard,
	gint              dir,
	const gchar      *root_path,
	gint64            volume_id,
	const gchar      *rel_stored,
	const gchar      *name,
	gint64            inode,
	gint64            size,
	gint64           *row,
	gchar           **path,
	GError          **error
){
	g_auto(GStrv) where = recycle_where(root_path, rel_stored);
	g_autofree gchar *original = original_stored(root_path, rel_stored);
	g_autofree gchar *recycle_name = NULL;

	*row = 0;
	*path = NULL;
	if (where == NULL) {
		g_set_error_literal(error, AXIS_IMPORT_ERROR, AXIS_IMPORT_ERROR_INVALID, "A recorded path is not valid.");
		return FALSE;
	}
	if (!recycle_row(run, volume_id, original, inode, size, "moved", row, error))
		return FALSE;
	if (!axis_volume_write_retire(guard, dir, name, (guint64)inode, (const gchar *const *)where,
	        run->settings.dir_mode, AXIS_VOLUME_RETIRE_MOVE, &recycle_name, error)) {
		recycle_forget(run, *row, NULL);
		return FALSE;
	}
	*path = recycle_stored(where, recycle_name);
	return TRUE;
}

/* The second half: the recycle row marked kept at @path and the file's row
 * dropped from the index (by its path when it was not recorded by id: a
 * subtitle), in one transaction (record_kept()).  When it cannot be made
 * even so, the row stays 'moving' and the next run's recover_recycled()
 * finishes it, by where the file is. */
static gboolean
retire_record(
	Run          *run,
	gint64        row,
	const gchar  *path,
	gint64        root_id,
	const gchar  *rel_stored,
	gint64        inode,
	gint64        library_file_id,
	GError      **error
){
	g_autofree gchar *file = library_file_id > 0 ? axis_import_int_text(library_file_id) : NULL;
	g_autofree gchar *ino = axis_import_int_text(inode);
	g_autofree gchar *root = axis_import_int_text(root_id);
	Kept k;

	/* A test's: the record fails here as a lost database would, or the
	 * daemon stops between the move and its record. */
	if (!step(run, "retire_moved", library_file_id, error))
		return FALSE;
	memset(&k, 0, sizeof(k));
	k.run = run;
	k.row = row;
	k.path = path;
	k.file = file;
	k.root = root;
	k.rel = rel_stored;
	k.inode = ino;
	return record_kept(&k, error);
}

/* Moves one file of the library into its volume's recycle folder and drops
 * it from the index.  %FALSE (with @error) when it could not: it stays,
 * unless *@moved says that it was moved and only its record failed (the
 * run then stops, and the next one finishes the record). */
static gboolean
retire_file(
	Run              *run,
	AxisVolumeGuard  *guard,
	gint              dir,
	const gchar      *root_path,
	gint64            root_id,
	gint64            volume_id,
	const gchar      *rel_stored,
	const gchar      *name,
	gint64            inode,
	gint64            size,
	gint64            library_file_id,
	gboolean         *moved,
	GError          **error
){
	g_autofree gchar *path = NULL;
	gint64 row = 0;
	gboolean ok;

	*moved = FALSE;
	if (!retire_move(run, guard, dir, root_path, volume_id, rel_stored, name, inode, size, &row, &path, error))
		return FALSE;
	*moved = TRUE;
	ok = retire_record(run, row, path, root_id, rel_stored, inode, library_file_id, error);
	if (ok) {
		run->recycled++;
		if (run->report != NULL)
			run->report->recycled++;
	}
	return ok;
}

/* A file moved into the recycle folder whose record could not be made: the
 * run stops (what it placed stays), and the next run finishes the record
 * (recover_recycled()) before it goes on. */
static void
moved_unrecorded(
	Run           *run,
	const gchar   *rel_stored,
	GError       **error,
	GError        *local
){
	g_autofree gchar *shown = axis_library_name_display(rel_stored);

	g_warning("import %" G_GINT64_FORMAT ": %s was moved into the recycle folder, but that could not be recorded "
		"(the next run records it): %s", run->import_id, shown, local != NULL ? local->message : "?");
	g_propagate_error(error, local);
}

/*
 * A duplicate a person removed on the Duplicates page (slice D of
 * add-force-grab-and-assign): retired by retire_move(), as an upgrade's old
 * file is, with no import behind it.  It is looked at on disk first: the
 * regular file the library records (inode and size), with one name only (a
 * second name means something else still uses it, whatever the last scan
 * said).  Its subtitles are not touched.
 */
/* The two statements of a moved duplicate's record, on @conn in its
 * transaction: the recycle row kept at @path, its retention counted from
 * now, and the file's row out of the index (its link goes with it).  A
 * recycle row that is no longer there (the rename took so long that the
 * cleanup took the row for one cut short and forgot it) is written again:
 * without a row nothing would list the file, and nothing would ever delete
 * it from the recycle folder. */
static gboolean
duplicate_statements(
	AxisDbConn                *conn,
	gint64                     row,
	const gchar               *path,
	const AxisImportExisting  *file,
	const gchar               *label,
	const gchar               *user,
	gint64                     retention_s,
	GError                   **error
){
	g_autoptr(AxisDbResult) kept = NULL;
	g_autofree gchar *id = axis_import_int_text(row);
	g_autofree gchar *retention = axis_import_int_text(retention_s);
	g_autofree gchar *volume = axis_import_int_text(file->volume_id);
	g_autofree gchar *original = original_stored(file->root_path, file->rel_path);
	g_autofree gchar *ino = axis_import_int_text(file->inode);
	g_autofree gchar *bytes = axis_import_int_text(file->size);
	g_autofree gchar *library = axis_import_int_text(file->library_file_id);
	const gchar *params[8];

	params[0] = id;
	params[1] = path;
	params[2] = retention;
	if (!axis_db_conn_exec(conn, "UPDATE import_recycle SET state = 'kept', recycle_path = $2,"
	        " remove_after = now() + $3::bigint * interval '1 second'"
	        " WHERE id = $1::bigint AND state IN ('moving', 'kept') RETURNING id", 3, params, &kept, error))
		return FALSE;
	if (axis_db_result_get_n_rows(kept) == 0) {
		params[0] = volume;
		params[1] = original;
		params[2] = path;
		params[3] = ino;
		params[4] = bytes;
		params[5] = retention;
		params[6] = label != NULL && label[0] != '\0' ? label : "a duplicate";
		params[7] = user != NULL && user[0] != '\0' ? user : NULL;
		g_warning("duplicates: the recycle row of a file that was moved was gone when the move ended; it is "
			"written again");
		if (!axis_db_conn_exec(conn, "INSERT INTO import_recycle (volume_id, original_path, recycle_path, inode, size,"
		        " how, state, remove_after, label, by_user) VALUES ($1::bigint, $2, $3, $4::bigint, $5::bigint, 'moved',"
		        " 'kept', now() + $6::bigint * interval '1 second', left($7, 500), left($8, 200))", 8, params, NULL,
		        error))
			return FALSE;
	}
	params[0] = library;
	params[1] = ino;
	return axis_db_conn_exec(conn, "DELETE FROM library_file WHERE id = $1::bigint AND inode = $2::bigint", 2, params,
		NULL, error);
}

/*
 * The record of a duplicate that was moved, tried once.  On @conn (the
 * transaction that holds the title and the files' links, locked: only that
 * connection can delete the link without waiting on the lock), under a
 * savepoint, so that a record that fails leaves the transaction usable; the
 * record is then committed with the title's transaction.  With no @conn (the
 * title's transaction is over): on a connection of its own, committed at
 * once.  The test hook's step "duplicate_moved" fails it as a lost database
 * would.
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
){
	AxisImportSettings settings;
	AxisDbConn *own;
	gint64 retention;
	gboolean ok;

	g_return_val_if_fail(self != NULL && file != NULL && recycle_path != NULL, FALSE);

	if (axis_import_hook(self, "duplicate_moved", 0, file->library_file_id) != AXIS_IMPORT_HOOK_GO) {
		g_set_error_literal(error, G_IO_ERROR, G_IO_ERROR_FAILED, "the test's hook failed the record");
		return FALSE;
	}
	axis_import_settings_read(self, &settings);
	retention = settings.retention_s;
	axis_import_settings_clear(&settings);
	if (conn != NULL) {
		if (!axis_db_conn_exec(conn, "SAVEPOINT axis_duplicate_record", 0, NULL, NULL, error))
			return FALSE;
		ok = duplicate_statements(conn, recycle_row, recycle_path, file, label, user, retention, error) &&
			axis_db_conn_exec(conn, "RELEASE SAVEPOINT axis_duplicate_record", 0, NULL, NULL, error);
		if (!ok)
			axis_db_conn_exec(conn, "ROLLBACK TO SAVEPOINT axis_duplicate_record", 0, NULL, NULL, NULL);
		return ok;
	}
	own = axis_db_pool_acquire(self->pool, error);
	if (own == NULL)
		return FALSE;
	ok = axis_db_conn_begin(own, error) &&
		duplicate_statements(own, recycle_row, recycle_path, file, label, user, retention, error) &&
		axis_db_conn_commit(own, error);
	axis_db_conn_rollback(own, NULL);
	axis_db_pool_release(self->pool, own);
	return ok;
}

/*
 * The folder of @file, opened for a move out of it (its descriptor, to be
 * closed), its volume's write guard (*@guard, to be released) and its parts
 * (*@parts, the last one its name), once the file at its name is the one the
 * library records: a regular file of its inode and size, with one name only.
 * Changes nothing.  -1 otherwise, nothing held.  Nothing at its name, or a
 * folder on its way not there, is %G_IO_ERROR_NOT_FOUND, so that a caller
 * can tell a file that is not where the library has it from one it must not
 * touch.
 */
static gint
duplicate_place(
	AxisImport                *self,
	const AxisImportExisting  *file,
	AxisVolumeGuard          **guard,
	gchar                   ***parts,
	GError                   **error
){
	static const gchar not_the_file[] = "The file on disk is not the one the library records (it is gone, or "
		"another file has its name): it was left alone. Scan the library, then look again.";
	g_auto(GStrv) names = stored_parts(file->rel_path);
	const gchar *last;
	struct stat st;
	guint n;
	gint root;
	gint dir = -1;
	gboolean ok;

	*guard = NULL;
	*parts = NULL;
	if (names == NULL || (n = g_strv_length(names)) == 0 || file->library_file_id <= 0 || file->inode <= 0) {
		g_set_error_literal(error, AXIS_IMPORT_ERROR, AXIS_IMPORT_ERROR_INVALID, "A recorded path is not valid.");
		return -1;
	}
	last = names[n - 1];
	*guard = axis_volume_guard_acquire(self->storage, file->volume_id, AXIS_VOLUME_INTENT_WRITE, error);
	if (*guard == NULL)
		return -1;
	root = axis_volume_guard_open_dir(*guard, file->root_path, error);
	if (root >= 0) {
		dir = open_below(root, names, n - 1, axis_volume_guard_get_dev(*guard), error);
		close(root);
	}
	ok = dir >= 0;
	if (ok && fstatat(dir, last, &st, AT_SYMLINK_NOFOLLOW) != 0) {
		gint err = errno;

		g_set_error_literal(error, err == ENOENT ? G_IO_ERROR : AXIS_STORAGE_ERROR, err == ENOENT ?
			G_IO_ERROR_NOT_FOUND : AXIS_STORAGE_ERROR_NOT_CONTAINED, not_the_file);
		ok = FALSE;
	} else if (ok && (!S_ISREG(st.st_mode) || (gint64)st.st_ino != file->inode || (gint64)st.st_size != file->size)) {
		g_set_error_literal(error, AXIS_STORAGE_ERROR, AXIS_STORAGE_ERROR_NOT_CONTAINED, not_the_file);
		ok = FALSE;
	}
	if (ok && st.st_nlink != 1) {
		g_set_error_literal(error, AXIS_STORAGE_ERROR, AXIS_STORAGE_ERROR_NOT_CONTAINED, "The file has another name on "
			"its disk (a hard link, as a download that still seeds has): it was left alone.");
		ok = FALSE;
	}
	if (!ok) {
		if (dir >= 0)
			close(dir);
		axis_volume_guard_release(*guard);
		*guard = NULL;
		return -1;
	}
	*parts = g_steal_pointer(&names);
	return dir;
}

gboolean
axis_import_look_duplicate(
	AxisImport                *self,
	const AxisImportExisting  *file,
	GError                   **error
){
	g_auto(GStrv) parts = NULL;
	AxisVolumeGuard *guard;
	gint dir;

	g_return_val_if_fail(self != NULL && file != NULL, FALSE);

	dir = duplicate_place(self, file, &guard, &parts, error);
	if (dir < 0)
		return FALSE;
	close(dir);
	axis_volume_guard_release(guard);
	return TRUE;
}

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
){
	g_auto(GStrv) parts = NULL;
	g_autofree gchar *path = NULL;
	AxisVolumeGuard *guard;
	Run run;
	gint64 row = 0;
	gint dir;
	gboolean ok;

	g_return_val_if_fail(self != NULL && file != NULL, FALSE);

	if (moved != NULL)
		*moved = FALSE;
	if (recycle_path != NULL)
		*recycle_path = NULL;
	if (recycle_row != NULL)
		*recycle_row = 0;
	dir = duplicate_place(self, file, &guard, &parts, error);
	if (dir < 0)
		return FALSE;
	memset(&run, 0, sizeof(run));
	run.self = self;
	run.dup_label = label;
	run.dup_user = user;
	run.dup_module = module;
	run.dup_owner = owner_id;
	run.dup_link = link;
	axis_import_settings_read(self, &run.settings);
	ok = retire_move(&run, guard, dir, file->root_path, file->volume_id, file->rel_path,
		parts[g_strv_length(parts) - 1], file->inode, file->size, &row, &path, error);
	close(dir);
	axis_volume_guard_release(guard);
	if (ok) {
		/* The file is in the recycle folder.  Its record is tried twice, on
		 * the title's connection (see axis_import_record_duplicate()); when
		 * both fail it is said where the file is.  The caller tries once more
		 * on a connection of its own when the title's transaction turns out
		 * to be lost, and the cleanup finishes whatever record is still
		 * missing (axis_import_recover_duplicates()). */
		g_autoptr(GError) first = NULL;
		g_autoptr(GError) second = NULL;

		if (moved != NULL)
			*moved = TRUE;
		if (recycle_path != NULL)
			*recycle_path = g_strdup(path);
		if (recycle_row != NULL)
			*recycle_row = row;
		ok = axis_import_record_duplicate(self, conn, row, path, file, label, user, &first) ||
			axis_import_record_duplicate(self, conn, row, path, file, label, user, &second);
		if (!ok) {
			g_autofree gchar *shown = axis_library_name_display(path);

			g_warning("duplicates: a file was moved into the recycle folder (%s), but its records could not be "
				"updated: %s; then: %s", shown, first != NULL ? first->message : "?",
				second != NULL ? second->message : "?");
			g_set_error(error, G_IO_ERROR, G_IO_ERROR_FAILED, "It was moved into the recycle folder of its "
				"disk (%s), but the database could not be reached to record that (%s). It is no longer at its place, "
				"though the library still lists it and its link remains for now: the clean-up job finishes the record "
				"within the hour, and deletes the file after the retention time counted from then.", shown,
				second != NULL ? second->message : "unknown");
		}
	}
	axis_import_settings_clear(&run.settings);
	return ok;
}

/*
 * Where the file of inode @inode, retired from @original (stored, from the
 * volume's top), is in the recycle folder of @guard's volume: under its name
 * or one with a number, as the write layer names it (*@path, stored; %NULL
 * when the folder and every such name were looked at and none is it).
 * %FALSE when a place could not be looked at now: nothing is known.
 */
static gboolean
recycled_at(
	AxisVolumeGuard  *guard,
	const gchar      *original,
	gint64            inode,
	gchar           **path,
	GError          **error
){
	g_auto(GStrv) parts = stored_parts(original);
	g_auto(GStrv) where = NULL;
	GError *local = NULL;
	guint n;
	guint k;
	gint dir;

	*path = NULL;
	if (parts == NULL || (n = g_strv_length(parts)) == 0) {
		g_set_error_literal(error, AXIS_IMPORT_ERROR, AXIS_IMPORT_ERROR_INVALID, "A recorded path is not valid.");
		return FALSE;
	}
	where = g_new0(gchar *, n + 1);
	where[0] = g_strdup(AXIS_VOLUME_RECYCLE_DIR);
	for (k = 0; k + 1 < n; k++)
		where[k + 1] = g_strdup(parts[k]);
	dir = open_below(axis_volume_guard_get_fd(guard), where, n, axis_volume_guard_get_dev(guard), &local);
	if (dir < 0) {
		if (g_error_matches(local, G_IO_ERROR, G_IO_ERROR_NOT_FOUND)) {
			g_error_free(local);
			return TRUE;
		}
		g_propagate_error(error, local);
		return FALSE;
	}
	for (k = 0; k < AXIS_VOLUME_RECYCLE_TRIES; k++) {
		g_autofree gchar *candidate = axis_volume_write_recycle_candidate(parts[n - 1], k);
		struct stat st;

		if (fstatat(dir, candidate, &st, AT_SYMLINK_NOFOLLOW) != 0) {
			gint err = errno;

			if (err == ENOENT)
				continue;
			close(dir);
			g_set_error(error, G_IO_ERROR, g_io_error_from_errno(err), "The recycle folder cannot be read: %s.",
				g_strerror(err));
			return FALSE;
		}
		if (S_ISREG(st.st_mode) && (gint64)st.st_ino == inode) {
			g_auto(GStrv) inside = g_new0(gchar *, n);
			guint m;

			for (m = 0; m + 1 < n; m++)
				inside[m] = g_strdup(parts[m]);
			*path = recycle_stored(inside, candidate);
			break;
		}
	}
	close(dir);
	return TRUE;
}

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
){
	g_autoptr(AxisDbResult) rows = NULL;
	g_autoptr(AxisVolumeGuard) guard = NULL;
	g_autofree gchar *original = NULL;
	g_autofree gchar *volume = axis_import_int_text(volume_id);
	g_autofree gchar *ino = axis_import_int_text(inode);
	g_autofree gchar *path = NULL;
	AxisImportSettings settings;
	const gchar *params[4];
	gint64 row = 0;
	gboolean ok;

	g_return_val_if_fail(self != NULL && conn != NULL && recycle_path != NULL, FALSE);

	*recycle_path = NULL;
	if (folder == NULL || folder[0] == '\0' || name == NULL || name[0] == '\0' || inode <= 0) {
		g_set_error_literal(error, AXIS_IMPORT_ERROR, AXIS_IMPORT_ERROR_INVALID, "A recorded path is not valid.");
		return FALSE;
	}
	original = original_stored(folder, name);
	params[0] = volume;
	params[1] = original;
	params[2] = ino;
	if (!axis_db_conn_exec(conn, "SELECT id FROM import_recycle WHERE volume_id = $1::bigint AND original_path = $2"
	        " AND inode = $3::bigint AND state = 'moving' ORDER BY id DESC LIMIT 1 FOR UPDATE", 3, params, &rows, error))
		return FALSE;
	if (axis_db_result_get_n_rows(rows) == 0)
		return TRUE;
	axis_db_result_get_int64(rows, 0, 0, &row);
	guard = axis_volume_guard_acquire(self->storage, volume_id, AXIS_VOLUME_INTENT_READ, error);
	if (guard == NULL || !recycled_at(guard, original, inode, &path, error))
		return FALSE;
	{
		g_autofree gchar *id = axis_import_int_text(row);
		g_autofree gchar *retention = NULL;
		const gchar *more[3];

		axis_import_settings_read(self, &settings);
		retention = axis_import_int_text(settings.retention_s);
		axis_import_settings_clear(&settings);
		more[0] = id;
		more[1] = path;
		more[2] = retention;
		/* In the recycle folder: kept, its retention counted from now.  Not
		 * there: the move was never made (the file is where it was, or the
		 * application took it from there), and the row goes. */
		if (path != NULL)
			ok = axis_db_conn_exec(conn, "UPDATE import_recycle SET state = 'kept', recycle_path = $2,"
				" remove_after = now() + $3::bigint * interval '1 second' WHERE id = $1::bigint AND state = 'moving'", 3,
				more, NULL, error);
		else
			ok = axis_db_conn_exec(conn, "DELETE FROM import_recycle WHERE id = $1::bigint AND state = 'moving'", 1,
				more, NULL, error);
	}
	if (ok && path != NULL)
		*recycle_path = g_steal_pointer(&path);
	return ok;
}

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
){
	g_autoptr(GString) bytes = NULL;
	g_autofree gchar *path = NULL;
	g_autofree gchar *sum = NULL;
	AxisVolumeGuard *guard;
	struct stat st;
	Run run;
	gint64 row = 0;
	gint dir = -1;
	gint fd = -1;
	gboolean ok = FALSE;

	g_return_val_if_fail(self != NULL && conn != NULL && outcome != NULL && recycle_path != NULL, FALSE);

	*outcome = AXIS_IMPORT_TAKEN_BACK_GONE;
	*recycle_path = NULL;
	if (folder == NULL || folder[0] == '\0' || name == NULL || !axis_library_name_decode(name, &bytes) ||
	    bytes->len == 0 || memchr(bytes->str, '/', bytes->len) != NULL || memchr(bytes->str, '\0', bytes->len) != NULL ||
	    inode <= 0 || size < 0 || sha256 == NULL || strlen(sha256) != 64) {
		g_set_error_literal(error, AXIS_IMPORT_ERROR, AXIS_IMPORT_ERROR_INVALID, "A recorded path is not valid.");
		return FALSE;
	}
	/* An earlier "Take it back" that moved the file and could not record
	 * it: recorded now, and nothing else is done. */
	if (!axis_import_handed_recycled(self, conn, volume_id, folder, name, inode, &path, error))
		return FALSE;
	if (path != NULL) {
		*outcome = AXIS_IMPORT_TAKEN_BACK_EARLIER;
		*recycle_path = g_steal_pointer(&path);
		return TRUE;
	}
	memset(&run, 0, sizeof(run));
	run.self = self;
	run.import_id = import_id;
	axis_import_settings_read(self, &run.settings);
	guard = axis_volume_guard_acquire(self->storage, volume_id, AXIS_VOLUME_INTENT_WRITE, error);
	if (guard == NULL) {
		axis_import_settings_clear(&run.settings);
		return FALSE;
	}
	dir = axis_volume_guard_open_dir(guard, folder, error);
	if (dir < 0)
		goto out;
	/* The file handed over, proven: at its name, the inode and the size
	 * recorded, and the SHA-256, read on a descriptor held open until it
	 * is moved (the inode cannot be another file's meanwhile).  Anything
	 * else at that name is the application's, or someone's: the file
	 * handed over was taken, and what is there is left as it is. */
	if (fstatat(dir, bytes->str, &st, AT_SYMLINK_NOFOLLOW) != 0) {
		gint err = errno;

		if (err != ENOENT) {
			g_set_error(error, G_IO_ERROR, g_io_error_from_errno(err), "The ingest folder cannot be read: %s.",
				g_strerror(err));
			goto out;
		}
		ok = TRUE;
		goto out;
	}
	if (!S_ISREG(st.st_mode) || (gint64)st.st_ino != inode) {
		ok = TRUE;
		goto out;
	}
	if ((gint64)st.st_size != size) {
		g_set_error_literal(error, AXIS_STORAGE_ERROR, AXIS_STORAGE_ERROR_NOT_CONTAINED, "The file is still in the "
			"ingest folder, but its size changed since Axis handed it over: the library application may be working on "
			"it, so it was left alone. Look again in a while.");
		goto out;
	}
	fd = openat(dir, bytes->str, O_RDONLY | O_NOFOLLOW | O_NOCTTY | O_CLOEXEC | O_NONBLOCK);
	if (fd < 0) {
		gint err = errno;

		/* (Gone or replaced since the look: not the file handed over.) */
		if (err == ENOENT || err == ELOOP) {
			ok = TRUE;
			goto out;
		}
		g_set_error(error, G_IO_ERROR, g_io_error_from_errno(err), "The file in the ingest folder cannot be read: %s.",
			g_strerror(err));
		goto out;
	}
	if (fstat(fd, &st) != 0 || !S_ISREG(st.st_mode) || (gint64)st.st_ino != inode) {
		ok = TRUE;
		goto out;
	}
	if ((gint64)st.st_size != size) {
		g_set_error_literal(error, AXIS_STORAGE_ERROR, AXIS_STORAGE_ERROR_NOT_CONTAINED, "The file is still in the "
			"ingest folder, but its size changed since Axis handed it over: the library application may be working on "
			"it, so it was left alone. Look again in a while.");
		goto out;
	}
	sum = axis_import_book_checksum(fd, (guint64)size);
	if (sum == NULL) {
		g_set_error_literal(error, G_IO_ERROR, G_IO_ERROR_FAILED, "The file in the ingest folder could not be read "
			"whole, so Axis could not tell that it is the file it handed over; it was left alone.");
		goto out;
	}
	if (g_ascii_strcasecmp(sum, sha256) != 0) {
		ok = TRUE;
		goto out;
	}
	/* (The recycle row is written, and committed, before the move: a run cut
	 * short after the move leaves it 'moving', and the next look finds the
	 * file in the recycle folder: axis_import_handed_recycled().) */
	if (!retire_move(&run, guard, dir, folder, volume_id, name, bytes->str, inode, size, &row, &path, error))
		goto out;
	*outcome = AXIS_IMPORT_TAKEN_BACK_MOVED;
	*recycle_path = g_strdup(path);
	{
		g_autofree gchar *id = axis_import_int_text(row);
		g_autofree gchar *retention = axis_import_int_text(run.settings.retention_s);
		const gchar *params[3];

		params[0] = id;
		params[1] = path;
		params[2] = retention;
		/* On the caller's transaction: kept with its hand-over's change, or
		 * left 'moving' with it. */
		if (axis_import_hook(self, "take_back_moved", import_id, row) != AXIS_IMPORT_HOOK_GO) {
			g_set_error_literal(error, G_IO_ERROR, G_IO_ERROR_FAILED, "the test's hook failed the record");
			goto out;
		}
		if (!axis_db_conn_exec(conn, "UPDATE import_recycle SET state = 'kept', recycle_path = $2,"
		        " remove_after = now() + $3::bigint * interval '1 second' WHERE id = $1::bigint AND state = 'moving'", 3,
		        params, NULL, error))
			goto out;
	}
	ok = TRUE;

out:
	if (fd >= 0)
		close(fd);
	if (dir >= 0)
		close(dir);
	axis_volume_guard_release(guard);
	axis_import_settings_clear(&run.settings);
	return ok;
}

/*
 * The recycle rows with no import that are still 'moving' after
 * @older_than_s: a duplicate removed by hand whose record was cut short.  As
 * recover_recycled() does for an import, by where the recorded inode is now:
 * in the recycle folder with no other name (it is not at its place then),
 * the record is finished; at its place, the row is forgotten; anything else
 * is left for the next time.  Nothing is moved.
 */
gboolean
axis_import_recover_duplicates(
	AxisImport               *self,
	gint64                    older_than_s,
	AxisImportCleanupReport  *report,
	GError                  **error
){
	g_autoptr(AxisDbResult) rows = NULL;
	g_autofree gchar *age = axis_import_int_text(MAX(older_than_s, 0));
	const gchar *params[1];
	Run run;
	gboolean ok = TRUE;
	guint i;

	g_return_val_if_fail(self != NULL, FALSE);

	params[0] = age;
	/* Only a duplicate's rows (they have a label): a row whose import was
	 * deleted has no import either (ON DELETE SET NULL), and is not ours. */
	if (!axis_db_pool_exec(self->pool, "SELECT id, volume_id, original_path, inode, size FROM import_recycle"
	        " WHERE import_id IS NULL AND label IS NOT NULL AND state = 'moving'"
	        " AND retired_at <= now() - $1::bigint * interval '1 second' ORDER BY id LIMIT 500", 1, params, &rows, error))
		return FALSE;
	if (axis_db_result_get_n_rows(rows) == 0)
		return TRUE;
	memset(&run, 0, sizeof(run));
	run.self = self;
	axis_import_settings_read(self, &run.settings);
	for (i = 0; ok && i < axis_db_result_get_n_rows(rows); i++) {
		const gchar *original = axis_db_result_get_text(rows, i, 2);
		g_auto(GStrv) parts = stored_parts(original);
		g_auto(GStrv) where = NULL;
		g_autoptr(AxisVolumeGuard) guard = NULL;
		g_autofree gchar *path = NULL;
		gint64 row = 0;
		gint64 volume = 0;
		gint64 inode = 0;
		gint64 size = 0;
		gboolean recycled = FALSE;
		gboolean in_place = FALSE;
		struct stat st;
		guint n;
		guint k;
		gint dir;

		axis_db_result_get_int64(rows, i, 0, &row);
		axis_db_result_get_int64(rows, i, 1, &volume);
		axis_db_result_get_int64(rows, i, 3, &inode);
		axis_db_result_get_int64(rows, i, 4, &size);
		if (parts == NULL || (n = g_strv_length(parts)) == 0 || inode <= 0)
			continue;
		/* A volume that cannot be read now tells nothing: next time. */
		guard = axis_volume_guard_acquire(self->storage, volume, AXIS_VOLUME_INTENT_READ, NULL);
		if (guard == NULL)
			continue;
		/* In the recycle folder, under its name or one with a number: the
		 * regular file recorded, and its only name. */
		where = g_new0(gchar *, n + 1);
		where[0] = g_strdup(AXIS_VOLUME_RECYCLE_DIR);
		for (k = 0; k + 1 < n; k++)
			where[k + 1] = g_strdup(parts[k]);
		dir = open_below(axis_volume_guard_get_fd(guard), where, n, axis_volume_guard_get_dev(guard), NULL);
		for (k = 0; dir >= 0 && k < AXIS_VOLUME_RECYCLE_TRIES && !recycled; k++) {
			g_autofree gchar *candidate = axis_volume_write_recycle_candidate(parts[n - 1], k);

			if (fstatat(dir, candidate, &st, AT_SYMLINK_NOFOLLOW) != 0)
				continue;
			if (S_ISREG(st.st_mode) && (gint64)st.st_ino == inode && (gint64)st.st_size == size && st.st_nlink == 1) {
				g_auto(GStrv) inside = g_new0(gchar *, n);
				guint m;

				for (m = 0; m + 1 < n; m++)
					inside[m] = g_strdup(parts[m]);
				path = recycle_stored(inside, candidate);
				recycled = TRUE;
			}
		}
		if (dir >= 0)
			close(dir);
		if (!recycled) {
			/* Still at its place: the very file, looked at now. */
			dir = open_below(axis_volume_guard_get_fd(guard), parts, n - 1, axis_volume_guard_get_dev(guard), NULL);
			in_place = dir >= 0 && fstatat(dir, parts[n - 1], &st, AT_SYMLINK_NOFOLLOW) == 0 && S_ISREG(st.st_mode) &&
				(gint64)st.st_ino == inode;
			if (dir >= 0)
				close(dir);
		}
		/* Looked at again through the guard: the volume is still the one. */
		if (!axis_volume_guard_check(guard, NULL))
			continue;
		if (recycled) {
			g_autoptr(AxisDbResult) kept = NULL;
			g_autofree gchar *id = axis_import_int_text(row);
			g_autofree gchar *retention = axis_import_int_text(run.settings.retention_s);
			g_autofree gchar *vol = axis_import_int_text(volume);
			g_autofree gchar *ino = axis_import_int_text(inode);
			g_autofree gchar *shown = axis_library_name_display(path);
			AxisDbConn *conn = axis_db_pool_acquire(self->pool, error);
			const gchar *mark[3];
			const gchar *more[3];
			gboolean ours = FALSE;

			if (conn == NULL) {
				ok = FALSE;
				break;
			}
			mark[0] = id;
			mark[1] = path;
			mark[2] = retention;
			more[0] = vol;
			more[1] = ino;
			more[2] = original;
			/* The row kept, only while it is still moving (a removal that was
			 * merely slow may have finished it meanwhile, and then the rest
			 * is its own), and the file's row out of the index, its link with
			 * it: the file is not at that place. */
			ok = axis_db_conn_begin(conn, error) &&
				axis_db_conn_exec(conn, "UPDATE import_recycle SET state = 'kept', recycle_path = $2,"
					" remove_after = now() + $3::bigint * interval '1 second'"
					" WHERE id = $1::bigint AND state = 'moving' RETURNING id", 3, mark, &kept, error);
			ours = ok && axis_db_result_get_n_rows(kept) > 0;
			if (ours)
				ok = axis_db_conn_exec(conn, "DELETE FROM library_file lf USING library_root r WHERE r.id = lf.root_id"
					" AND lf.volume_id = $1::bigint AND lf.inode = $2::bigint"
					" AND CASE WHEN r.rel_path = '' THEN lf.rel_path ELSE r.rel_path || '/' || lf.rel_path END = $3", 3,
					more, NULL, error) &&
				axis_db_conn_commit(conn, error);
			axis_db_conn_rollback(conn, NULL);
			axis_db_pool_release(self->pool, conn);
			if (ok && ours) {
				g_message("import cleanup: a duplicate removed by hand was in the recycle folder (%s) with its record "
					"unfinished; the record is finished now", shown);
				if (report != NULL)
					report->recovered++;
			}
		} else if (in_place) {
			ok = recycle_forget(&run, row, error);
			if (ok && report != NULL)
				report->recovered++;
		}
	}
	axis_import_settings_clear(&run.settings);
	return ok;
}

/* Whether @file is on its disk now as the library records it: a regular file
 * with that inode and size, reached through a read guard without a link.
 * %FALSE for anything else, and when it cannot be looked at. */
gboolean
axis_import_library_file_seen(
	AxisImport                *self,
	const AxisImportExisting  *file
){
	g_auto(GStrv) parts = stored_parts(file->rel_path);
	AxisVolumeGuard *guard;
	struct stat st;
	guint n;
	gint root;
	gint dir = -1;
	gboolean seen;

	if (parts == NULL || (n = g_strv_length(parts)) == 0)
		return FALSE;
	guard = axis_volume_guard_acquire(self->storage, file->volume_id, AXIS_VOLUME_INTENT_READ, NULL);
	if (guard == NULL)
		return FALSE;
	root = axis_volume_guard_open_dir(guard, file->root_path, NULL);
	if (root >= 0) {
		dir = open_below(root, parts, n - 1, axis_volume_guard_get_dev(guard), NULL);
		close(root);
	}
	seen = dir >= 0 && fstatat(dir, parts[n - 1], &st, AT_SYMLINK_NOFOLLOW) == 0 && S_ISREG(st.st_mode) &&
		(gint64)st.st_ino == file->inode && (gint64)st.st_size == file->size;
	if (dir >= 0)
		close(dir);
	axis_volume_guard_release(guard);
	return seen;
}

gboolean
axis_import_look_library_file(
	AxisImport                *self,
	const AxisImportExisting  *file,
	gint64                     mtime_sec,
	gint64                     mtime_nsec,
	GError                   **error
){
	g_auto(GStrv) parts = NULL;
	AxisVolumeGuard *guard;
	struct stat st;
	gchar byte;
	guint n;
	gint root;
	gint dir = -1;
	gint fd = -1;
	gboolean ok = FALSE;

	g_return_val_if_fail(self != NULL && file != NULL, FALSE);

	parts = stored_parts(file->rel_path);
	if (parts == NULL || (n = g_strv_length(parts)) == 0) {
		g_set_error_literal(error, AXIS_IMPORT_ERROR, AXIS_IMPORT_ERROR_INVALID, "A recorded path is not valid.");
		return FALSE;
	}
	guard = axis_volume_guard_acquire(self->storage, file->volume_id, AXIS_VOLUME_INTENT_READ, error);
	if (guard == NULL)
		return FALSE;
	root = axis_volume_guard_open_dir(guard, file->root_path, error);
	if (root >= 0) {
		dir = open_below(root, parts, n - 1, axis_volume_guard_get_dev(guard), error);
		close(root);
	}
	if (dir >= 0) {
		/* (O_NONBLOCK: a pipe at its name is refused, not waited for.) */
		fd = openat(dir, parts[n - 1], O_RDONLY | O_NOFOLLOW | O_NONBLOCK | O_NOCTTY | O_CLOEXEC);
		if (fd < 0)
			g_set_error(error, G_IO_ERROR, errno == ENOENT ? G_IO_ERROR_NOT_FOUND : G_IO_ERROR_FAILED,
				"The file cannot be opened (%s).", g_strerror(errno));
		close(dir);
	}
	if (fd >= 0) {
		if (fstat(fd, &st) != 0)
			g_set_error(error, G_IO_ERROR, G_IO_ERROR_FAILED, "The file cannot be looked at (%s).", g_strerror(errno));
		else if (!S_ISREG(st.st_mode) || (gint64)st.st_ino != file->inode)
			g_set_error_literal(error, G_IO_ERROR, G_IO_ERROR_FAILED, "Another file has its name.");
		else if (st.st_size == 0)
			g_set_error_literal(error, G_IO_ERROR, G_IO_ERROR_FAILED, "The file is empty.");
		else if ((gint64)st.st_size != file->size || (gint64)st.st_mtim.tv_sec != mtime_sec ||
		         (gint64)st.st_mtim.tv_nsec != mtime_nsec)
			g_set_error_literal(error, G_IO_ERROR, G_IO_ERROR_FAILED, "The file changed since the last scan.");
		else if (pread(fd, &byte, 1, 0) != 1)
			g_set_error(error, G_IO_ERROR, G_IO_ERROR_FAILED, "The file cannot be read (%s).", g_strerror(errno));
		else
			ok = TRUE;
		close(fd);
	}
	axis_volume_guard_release(guard);
	return ok;
}

/* The inodes of the files this import has placed (a run carried on after
 * one that died may have placed subtitles already: they are not the old
 * file's). */
static GHashTable *
placed_inodes(Run *run)
{
	g_autoptr(GPtrArray) placed = load_placed(run, NULL);
	GHashTable *inodes = g_hash_table_new_full(g_int64_hash, g_int64_equal, g_free, NULL);
	guint i;

	for (i = 0; placed != NULL && i < placed->len; i++) {
		Placed *p = g_ptr_array_index(placed, i);

		if (p->dest_inode > 0 && (g_strcmp0(p->step, "published") == 0 || g_strcmp0(p->step, "swapped") == 0))
			g_hash_table_add(inodes, g_memdup2(&p->dest_inode, sizeof(p->dest_inode)));
	}
	if (run->film_inode > 0) {
		gint64 film = (gint64)run->film_inode;

		g_hash_table_add(inodes, g_memdup2(&film, sizeof(film)));
	}
	return inodes;
}

/* The subtitles of a file being retired: "<its stem>.*" beside it, but none
 * this import placed.  %FALSE only when one was moved and could not be
 * recorded (the run stops). */
static gboolean
retire_sidecars(
	Run              *run,
	AxisVolumeGuard  *guard,
	gint              dir,
	const gchar      *root_path,
	gint64            root_id,
	gint64            volume_id,
	const gchar      *dir_stored,
	const gchar      *stem,
	GHashTable       *ours,
	GError          **error
){
	g_autoptr(GPtrArray) names = g_ptr_array_new_with_free_func(g_free);
	g_autoptr(GPtrArray) others = g_ptr_array_new_with_free_func(g_free);
	gint copy = openat(dir, ".", O_RDONLY | O_DIRECTORY | O_NOCTTY | O_CLOEXEC);
	DIR *listing = copy >= 0 ? fdopendir(copy) : NULL;
	struct dirent *entry;
	g_autofree gchar *prefix = g_strconcat(stem, ".", NULL);
	guint i;

	if (listing == NULL) {
		if (copy >= 0)
			close(copy);
		return TRUE;
	}
	while ((entry = readdir(listing)) != NULL) {
		AxisImportFileKind kind = axis_import_file_kind(entry->d_name, strlen(entry->d_name));

		if (!g_str_has_prefix(entry->d_name, prefix))
			continue;
		if (kind == AXIS_IMPORT_FILE_SUBTITLE && names->len < 64) {
			g_ptr_array_add(names, g_strdup(entry->d_name));
		} else if (kind == AXIS_IMPORT_FILE_VIDEO && others->len < 64) {
			/* Another video whose name begins with the old file's: the
			 * subtitles of its own name are its, not the old file's.  (The
			 * old file itself, and a new one of its name, have its stem.) */
			g_autofree gchar *ext = axis_import_extension(entry->d_name, strlen(entry->d_name));
			gchar *other_stem = ext != NULL ? g_strndup(entry->d_name, strlen(entry->d_name) - strlen(ext)) :
				g_strdup(entry->d_name);

			if (strlen(other_stem) > strlen(stem))
				g_ptr_array_add(others, other_stem);
			else
				g_free(other_stem);
		}
	}
	closedir(listing);
	for (i = 0; i < names->len; i++) {
		const gchar *name = g_ptr_array_index(names, i);
		g_autofree gchar *name_stored = stored_of(name);
		g_autofree gchar *rel = dir_stored[0] != '\0' ? g_strconcat(dir_stored, "/", name_stored, NULL) :
			g_strdup(name_stored);
		GError *local = NULL;
		struct stat st;
		gint64 ino;
		gboolean theirs = FALSE;
		gboolean moved = FALSE;
		guint k;

		for (k = 0; k < others->len; k++) {
			g_autofree gchar *other_prefix = g_strconcat(g_ptr_array_index(others, k), ".", NULL);

			if (g_str_has_prefix(name, other_prefix))
				theirs = TRUE;
		}
		if (theirs)
			continue;
		if (fstatat(dir, name, &st, AT_SYMLINK_NOFOLLOW) != 0 || !S_ISREG(st.st_mode))
			continue;
		ino = (gint64)st.st_ino;
		if (g_hash_table_contains(ours, &ino))
			continue;
		if (!retire_file(run, guard, dir, root_path, root_id, volume_id, rel, name, (gint64)st.st_ino,
		        (gint64)st.st_size, 0, &moved, &local)) {
			if (moved || run->crashed) {
				moved_unrecorded(run, rel, error, local);
				return FALSE;
			}
			note(run, "A subtitle of the old file (%s) could not be retired, and stays: %s", name, local->message);
			g_error_free(local);
		}
	}
	return TRUE;
}

static gchar *
episode_key(
	gint season,
	gint number
){
	return g_strdup_printf("%d:%d", season, number);
}

/* Whether this import places a file for every episode @e also holds (its
 * units, as decided). */
static gboolean
import_places(
	Run                       *run,
	const AxisImportExisting  *e
){
	guint i;
	guint k;
	guint m;

	if (e->also_episodes == NULL || e->also_episodes->len == 0 || run->units.plans == NULL)
		return FALSE;
	for (i = 0; i < e->also_episodes->len; i++) {
		const AxisImportEpisodeRef *ref = &g_array_index(e->also_episodes, AxisImportEpisodeRef, i);
		gboolean held = FALSE;

		for (k = 0; k < run->units.plans->len && !held; k++) {
			const AxisImportPlan *plan = g_ptr_array_index(run->units.plans, k);

			if (plan->unit == NULL || plan->unit->season != ref->season)
				continue;
			for (m = 0; m < plan->unit->n_episodes && !held; m++)
				held = plan->unit->episodes[m] == ref->number;
		}
		if (!held)
			return FALSE;
	}
	return TRUE;
}

static void
defer(
	Run                       *run,
	const AxisImportExisting  *e
){
	guint i;

	if (run->deferred == NULL)
		run->deferred = g_ptr_array_new();
	for (i = 0; i < run->deferred->len; i++) {
		if (((const AxisImportExisting *)g_ptr_array_index(run->deferred, i))->library_file_id == e->library_file_id)
			return;
	}
	g_ptr_array_add(run->deferred, (gpointer)e);
}

/* At most this many episodes are named in the note about the files that
 * stay beside the new ones; the rest are counted. */
#define BESIDE_NAMED 10

/* The unit @unit's file is in the library (placed and linked). */
static void
placed_unit(
	Run                   *run,
	const AxisImportUnit  *unit
){
	guint i;

	/* Its episodes whose files stay beside it, each counted once (a few
	 * named: a pack of doubles may have many). */
	if (unit != NULL && unit->beside != NULL) {
		g_auto(GStrv) labels = g_strsplit(unit->beside, ", ", 0);

		if (run->beside == NULL)
			run->beside = g_ptr_array_new_with_free_func(g_free);
		if (run->placed_beside == NULL)
			run->placed_beside = g_hash_table_new_full(g_str_hash, g_str_equal, g_free, NULL);
		for (i = 0; labels[i] != NULL; i++) {
			if (labels[i][0] == 0 || g_hash_table_contains(run->placed_beside, labels[i]))
				continue;
			g_hash_table_add(run->placed_beside, g_strdup(labels[i]));
			run->n_beside++;
			if (run->beside->len < BESIDE_NAMED)
				g_ptr_array_add(run->beside, g_strdup(labels[i]));
		}
	}

	if (run->placed_episodes == NULL)
		run->placed_episodes = g_hash_table_new_full(g_str_hash, g_str_equal, g_free, NULL);
	for (i = 0; unit != NULL && i < unit->n_episodes; i++)
		g_hash_table_add(run->placed_episodes, episode_key(unit->season, unit->episodes[i]));
}

static gboolean retire_list(Run *run, GPtrArray *replace, gint64 new_library_id, GError **error);

/* The files deferred by retire_list(): each retired once this import has
 * placed a file for every episode it holds; one that waits for a file not
 * placed (yet) stays, and is said. */
static gboolean
retire_deferred(
	Run     *run,
	GError **error
){
	g_autoptr(GPtrArray) ready = g_ptr_array_new();
	gboolean ok;
	guint i;
	guint k;

	for (i = 0; run->deferred != NULL && i < run->deferred->len; i++) {
		AxisImportExisting *e = g_ptr_array_index(run->deferred, i);
		gboolean all = TRUE;

		for (k = 0; all && k < e->also_episodes->len; k++) {
			const AxisImportEpisodeRef *ref = &g_array_index(e->also_episodes, AxisImportEpisodeRef, k);
			g_autofree gchar *key = episode_key(ref->season, ref->number);

			all = run->placed_episodes != NULL && g_hash_table_contains(run->placed_episodes, key);
		}
		if (all) {
			g_ptr_array_add(ready, e);
		} else {
			g_autofree gchar *shown = axis_library_name_display(e->rel_path);

			note(run, "The old file %s stays in the library beside the new one for now: it also holds %s, whose new "
				"file is not in the library yet, and removing it would take it from there too. It is retired when "
				"that one is placed; until then the Duplicates page lists it.", shown, e->also);
		}
	}
	if (ready->len == 0)
		return TRUE;
	run->retiring_deferred = TRUE;
	ok = retire_list(run, ready, 0, error);
	run->retiring_deferred = FALSE;
	return ok;
}

/* Moved by an earlier run, which died before its record. */
static gboolean
was_retired(
	Run                      *run,
	const AxisImportExisting *e
){
	g_autofree gchar *key = g_strdup_printf("%" G_GINT64_FORMAT ":%" G_GINT64_FORMAT, e->volume_id, e->inode);

	return g_hash_table_contains(run->retired, key);
}

/* Whether plugins let @e be replaced earlier in this run. */
static gboolean
was_let_go(
	Run                      *run,
	const AxisImportExisting *e
){
	g_autofree gchar *scope = g_strdup_printf("replace:%" G_GINT64_FORMAT ":%" G_GINT64_FORMAT, e->library_file_id,
		e->inode);

	return run->let_go != NULL && g_hash_table_contains(run->let_go, scope);
}

/* The files of @replace (AxisImportExisting) retired, but not the one that
 * is @new_library_id (an upgrade to the same name: swapped already). */
static gboolean
retire_list(
	Run        *run,
	GPtrArray  *replace,
	gint64      new_library_id,
	GError    **error
){
	g_autoptr(GHashTable) ours = placed_inodes(run);
	guint i;

	for (i = 0; replace != NULL && i < replace->len; i++) {
		const AxisImportExisting *e = g_ptr_array_index(replace, i);
		g_auto(GStrv) parts = stored_parts(e->rel_path);
		g_autoptr(AxisVolumeGuard) other = NULL;
		g_autoptr(GError) local = NULL;
		g_autofree gchar *dir_stored = NULL;
		g_autofree gchar *stem = NULL;
		AxisVolumeGuard *guard = run->dest;
		const gchar *last;
		guint n;
		gint root = -1;
		gint dir = -1;
		gboolean same = e->library_file_id == new_library_id;
		gboolean moved = FALSE;

		if (parts == NULL || (n = g_strv_length(parts)) == 0)
			continue;
		/* A file that also holds an episode outside this unit (a double
		 * episode's file, for a file of one of them): retiring it would take
		 * that episode's file too.  Retired at the end of the run when this
		 * import places a file for every such episode as well; else it
		 * stays, and is said; the Duplicates page offers it with the same
		 * words. */
		if (e->also != NULL && !same && !run->retiring_deferred) {
			g_autofree gchar *shown = NULL;

			if (import_places(run, e)) {
				defer(run, e);
				continue;
			}
			shown = axis_library_name_display(e->rel_path);
			note(run, "The old file %s stays in the library beside the new one: it also holds %s, which this import "
				"does not place, and removing it would take it from there too. The Duplicates page lists it, to remove "
				"by hand if you no longer want it.", shown, e->also);
			continue;
		}
		/* Once more, unless plugins let it go in this very run, before the
		 * new file was placed (a yes, then a no once the new file is there,
		 * would leave two copies): a run taken up again may be days later.
		 * What is not let go stays beside the new file, and is said. */
		/* (An album that is replaced: asked before the first file went, and
		 * finished now, so that no song keeps two.) */
		if (!same && !run->replacing && !(run->retired != NULL && was_retired(run, e)) && !was_let_go(run, e)) {
			g_autofree gchar *scope = NULL;
			g_autofree gchar *who = NULL;
			g_autofree gchar *reason = NULL;

			AxisPluginGuard said;

			/* The new file is in its place already: a "no" here is final, and
			 * a hold that a person released would retire nothing.  None is
			 * recorded; the note and the Duplicates page say what stays. */
			axis_plugin_guard_quietly(TRUE);
			said = ask_replace(run, e, &scope, &who, &reason);
			axis_plugin_guard_quietly(FALSE);
			if (said != AXIS_PLUGIN_GUARD_PASS) {
				g_autofree gchar *shown = axis_library_name_display(e->rel_path);

				note(run, "The old file %s stays in the library beside the new one: %s The Duplicates page lists it, "
					"to remove by hand if you no longer want it.", shown, reason);
				continue;
			}
		}
		last = parts[n - 1];
		{
			const gchar *slash = strrchr(e->rel_path, '/');

			dir_stored = slash != NULL ? g_strndup(e->rel_path, (gsize)(slash - e->rel_path)) : g_strdup("");
		}
		{
			g_autofree gchar *ext = axis_import_extension(last, strlen(last));

			stem = ext != NULL ? g_strndup(last, strlen(last) - strlen(ext)) : g_strdup(last);
		}
		if (e->volume_id != run->root->volume_id) {
			other = axis_volume_guard_acquire(run->self->storage, e->volume_id, AXIS_VOLUME_INTENT_WRITE, &local);
			if (other == NULL && run->replacing) {
				g_propagate_error(error, g_steal_pointer(&local));
				return FALSE;
			}
			if (other == NULL) {
				note(run, "The old file stays in the library beside the new one: its disk cannot be written now (%s).",
					local->message);
				continue;
			}
			guard = other;
		}
		root = axis_volume_guard_open_dir(guard, e->root_path, &local);
		if (root >= 0)
			dir = open_below(root, parts, n - 1, axis_volume_guard_get_dev(guard), &local);
		if (root >= 0)
			close(root);
		if (dir < 0 && run->replacing) {
			g_propagate_error(error, g_steal_pointer(&local));
			return FALSE;
		}
		if (dir < 0) {
			note(run, "The old file stays in the library beside the new one: its folder cannot be opened (%s).",
				local->message);
			continue;
		}
		/* Its subtitles first: the new file's come after.  (An album's songs
		 * have none; a lyrics file beside a song stays.) */
		if (!run->replacing && !retire_sidecars(run, guard, dir, e->root_path, e->root_id, e->volume_id, dir_stored, stem, ours,
		    error)) {
			close(dir);
			return FALSE;
		}
		/* Moved by an earlier run, which died before its record: that run's
		 * record is finished already (recover_recycled()). */
		if (!same && run->retired != NULL)
			same = was_retired(run, e);
		if (!same && !retire_file(run, guard, dir, e->root_path, e->root_id, e->volume_id, e->rel_path, last, e->inode,
		        e->size, e->library_file_id, &moved, &local)) {
			if (moved || run->crashed) {
				close(dir);
				moved_unrecorded(run, e->rel_path, error, g_steal_pointer(&local));
				return FALSE;
			}
			if (run->replacing || (g_error_matches(local, AXIS_STORAGE_ERROR, AXIS_STORAGE_ERROR_UNAVAILABLE) &&
			    guard == run->dest)) {
				close(dir);
				g_propagate_error(error, g_steal_pointer(&local));
				return FALSE;
			}
			{
				g_autofree gchar *shown = axis_library_name_display(e->rel_path);

				note(run, "The old file %s could not be moved into the recycle folder, so both it and the new one are "
					"in the library: %s", shown, local->message);
			}
		}
		close(dir);
	}
	return step(run, "retired", 0, error);
}

/* The library files @replace (AxisImportExisting) names, recorded on the
 * row @row of the file that replaces them before it is placed
 * (import_file.replaces): a run taken up after that file was placed retires
 * these and no other (resumed_retires()); one that also holds an episode
 * outside its unit is among them, and retire_list() judges it then. */
static gboolean
record_replaces(
	Run        *run,
	gint64      row,
	GPtrArray  *replace,
	GError    **error
){
	g_autoptr(GString) ids = g_string_new("{");
	g_autofree gchar *id = axis_import_int_text(row);
	const gchar *params[2];
	guint n = 0;
	guint i;

	if (row <= 0)
		return TRUE;
	for (i = 0; replace != NULL && i < replace->len && n < 1000; i++) {
		const AxisImportExisting *e = g_ptr_array_index(replace, i);

		if (e->library_file_id <= 0)
			continue;
		g_string_append_printf(ids, "%s%" G_GINT64_FORMAT, n > 0 ? "," : "", e->library_file_id);
		n++;
	}
	g_string_append_c(ids, '}');
	params[0] = id;
	params[1] = ids->str;
	return axis_db_pool_exec(run->self->pool, "UPDATE import_file SET replaces = $2::bigint[] WHERE id = $1::bigint", 2,
		params, NULL, error);
}

/* Whether a person ticked @id to be replaced for this import (the grab's
 * ticks, or those of the files assigned by hand). */
static gboolean
resume_ticked(
	Run    *run,
	gint64  id
){
	const GArray *ticked = run->target != NULL ? run->target->grab_ticked : NULL;
	guint i;
	guint k;

	for (i = 0; ticked != NULL && i < ticked->len; i++) {
		if (g_array_index(ticked, gint64, i) == id)
			return TRUE;
	}
	for (i = 0; run->assigned != NULL && i < run->assigned->len; i++) {
		const AxisImportAssigned *hand = g_ptr_array_index(run->assigned, i);

		for (k = 0; hand->replaces != NULL && k < hand->replaces->len; k++) {
			if (g_array_index(hand->replaces, gint64, k) == id)
				return TRUE;
		}
	}
	return FALSE;
}

/*
 * What a run taken up after the file was placed (the film given its name, an
 * episode's file published or linked by an earlier run) retires: of
 * @current (AxisImportExisting: the title's files as they are now), only
 * those the decision recorded (@recorded, library file ids), and of those
 * none that is kept by hand (or brought over and not let go of) now without
 * a tick for it or "import anyway" given against that.  A file linked to
 * the title since the decision (by a person, a migration, a scan) is never
 * retired here: it stays beside the new file, and so does every other file
 * left, each said.  @recorded %NULL: the import was decided before Axis
 * recorded that (0094_import_replaces.sql), and nothing is retired; the
 * import says a duplicate may remain.  The placed file itself (@new_id, or
 * the inode @new_inode) is never among them, nor said.  @what: "the movie",
 * "S01E02".  The elements are @current's (borrowed).
 */
static GPtrArray *
resumed_retires(
	Run           *run,
	GPtrArray     *current,
	const GArray  *recorded,
	gint64         new_id,
	guint64        new_inode,
	const gchar   *what
){
	GPtrArray *out = g_ptr_array_new();
	gboolean unrecorded = FALSE;
	guint i;
	guint k;

	for (i = 0; current != NULL && i < current->len; i++) {
		AxisImportExisting *e = g_ptr_array_index(current, i);
		g_autofree gchar *shown = NULL;
		gboolean named = FALSE;
		AxisLibraryRelease refusal;

		if ((new_id > 0 && e->library_file_id == new_id) || (new_inode > 0 && (guint64)e->inode == new_inode))
			continue;
		if (recorded == NULL) {
			unrecorded = TRUE;
			continue;
		}
		for (k = 0; k < recorded->len && !named; k++)
			named = g_array_index(recorded, gint64, k) == e->library_file_id;
		shown = axis_library_name_display(e->rel_path);
		if (!named) {
			note(run, "%s was linked to %s after this import was decided, and stays in the library beside the new file "
				"(the Duplicates page lists it).", shown != NULL ? shown : "A file", what);
			continue;
		}
		refusal = axis_library_release_may_replace(FALSE, e->kept, e->kept_from != NULL);
		if (axis_library_release_needs_tick(refusal) && !resume_ticked(run, e->library_file_id) &&
		    !axis_import_overridden(run->overrides, "kept_by_hand")) {
			note(run, "%s is %s now, and stays in the library beside the new file (the Duplicates page lists it).",
				shown != NULL ? shown : "The old file", refusal == AXIS_LIBRARY_RELEASE_BROUGHT ? "brought over and "
				"not upgraded automatically" : "kept by hand");
			continue;
		}
		g_ptr_array_add(out, e);
	}
	if (unrecorded)
		note(run, "This import was decided by an earlier version of Axis, which did not record which files it replaces, "
			"so nothing was retired when it was taken up again: an older file of %s may remain beside the new one (the "
			"Duplicates page lists it).", what);
	return out;
}

static gboolean
retire_old(
	Run     *run,
	GError **error
){
	return retire_list(run, run->verdict.replace, run->film_library_id, error);
}

/* Whether the place @parts (@n of them, from the volume's top) holds the
 * regular file @inode now; *@unknown when that cannot be told (a folder on
 * the way, or the name, cannot be looked at for another reason than its
 * absence). */
static gboolean
place_holds(
	AxisVolumeGuard  *guard,
	gchar           **parts,
	guint             n,
	gint64            inode,
	gboolean         *unknown
){
	g_autoptr(GError) local = NULL;
	struct stat st;
	gboolean held;
	gint dir;

	*unknown = FALSE;
	dir = open_below(axis_volume_guard_get_fd(guard), parts, n - 1, axis_volume_guard_get_dev(guard), &local);
	if (dir < 0) {
		*unknown = !g_error_matches(local, G_IO_ERROR, G_IO_ERROR_NOT_FOUND);
		return FALSE;
	}
	if (fstatat(dir, parts[n - 1], &st, AT_SYMLINK_NOFOLLOW) != 0) {
		*unknown = errno != ENOENT;
		close(dir);
		return FALSE;
	}
	held = S_ISREG(st.st_mode) && (gint64)st.st_ino == inode;
	close(dir);
	return held;
}

/* The recycle folder of a row left 'moving' cannot be looked at now (an I/O
 * error, access refused, no descriptor left): its record is kept, and the
 * import stops, waits and looks again a few times, then a person looks. */
static void
unreadable_recycled(
	Run          *run,
	const gchar  *original,
	const gchar  *why,
	gboolean      transient
){
	g_autofree gchar *shown = axis_library_name_display(original);

	note(run, "An earlier run of this import moved %s into the recycle folder of its disk and could not record it, and "
		"that place in the recycle folder cannot be looked at now (%s). Axis keeps the record and looks again when the "
		"import is retried; nothing is retired or moved meanwhile.", shown != NULL ? shown : "a file", why);
	strand(run, NULL, transient);
}

/* A recycle row left 'moving' by a run that died, or whose record after the
 * move could not be made: where is its inode?  In the recycle folder: the
 * record is finished, and for a file moved there (not a second name given it
 * there) that is no longer at its place, its index row at that place goes
 * with it, as retire_record() would have dropped it.  Not there: the row
 * goes, and the step is made again. */
static gboolean
recover_recycled(
	Run     *run,
	GError **error
){
	g_autoptr(AxisDbResult) rows = NULL;
	g_autofree gchar *id = axis_import_int_text(run->import_id);
	const gchar *params[1];
	guint i;

	params[0] = id;
	if (!axis_db_pool_exec(run->self->pool, "SELECT id, volume_id, original_path, inode, how FROM import_recycle"
	        " WHERE import_id = $1::bigint AND state = 'moving'", 1, params, &rows, error))
		return FALSE;
	for (i = 0; i < axis_db_result_get_n_rows(rows); i++) {
		gint64 row = 0;
		gint64 volume = 0;
		gint64 inode = 0;
		const gchar *original = axis_db_result_get_text(rows, i, 2);
		const gchar *how = axis_db_result_get_text(rows, i, 4);
		g_auto(GStrv) parts = stored_parts(original);
		g_autoptr(AxisVolumeGuard) other = NULL;
		AxisVolumeGuard *guard = run->dest;
		gchar **where;
		guint n;
		gint dir;
		guint k;
		gboolean found = FALSE;
		gboolean unseen = FALSE;
		GError *local = NULL;

		axis_db_result_get_int64(rows, i, 0, &row);
		axis_db_result_get_int64(rows, i, 1, &volume);
		axis_db_result_get_int64(rows, i, 3, &inode);
		if (parts == NULL || (n = g_strv_length(parts)) == 0)
			continue;
		if (volume != run->root->volume_id) {
			other = axis_volume_guard_acquire(run->self->storage, volume, AXIS_VOLUME_INTENT_READ, NULL);
			if (other == NULL)
				continue;
			guard = other;
		}
		/* In the recycle folder, under its name or one with a number, as
		 * the write layer names it.  Only a folder or names proven absent
		 * say it was not moved: one that cannot be looked at now keeps the
		 * row, and the run stops for that (hunt-disk-safety, finding 4). */
		where = g_new0(gchar *, n + 1);
		where[0] = g_strdup(AXIS_VOLUME_RECYCLE_DIR);
		for (k = 0; k + 1 < n; k++)
			where[k + 1] = g_strdup(parts[k]);
		dir = open_below(axis_volume_guard_get_fd(guard), where, n, axis_volume_guard_get_dev(guard), &local);
		if (dir < 0 && !g_error_matches(local, G_IO_ERROR, G_IO_ERROR_NOT_FOUND)) {
			unreadable_recycled(run, original, local->message, error_transient(local));
			g_clear_error(&local);
			g_strfreev(where);
			continue;
		}
		g_clear_error(&local);
		if (dir >= 0) {
			for (k = 0; k < AXIS_VOLUME_RECYCLE_TRIES && !found; k++) {
				g_autofree gchar *candidate = axis_volume_write_recycle_candidate(parts[n - 1], k);
				struct stat st;

				if (fstatat(dir, candidate, &st, AT_SYMLINK_NOFOLLOW) != 0) {
					gint err = errno;

					if (err == ENOENT)
						continue;
					unreadable_recycled(run, original, g_strerror(err), errno_transient(err));
					unseen = TRUE;
					break;
				}
				if (S_ISREG(st.st_mode) && (gint64)st.st_ino == inode) {
					g_auto(GStrv) inside = g_new0(gchar *, n);
					g_autofree gchar *path = NULL;
					g_autofree gchar *volume_text = axis_import_int_text(volume);
					g_autofree gchar *inode_text = axis_import_int_text(inode);
					gboolean unknown = FALSE;
					gboolean moved = FALSE;
					Kept kept;
					guint m;

					for (m = 0; m + 1 < n; m++)
						inside[m] = g_strdup(parts[m]);
					path = recycle_stored(inside, candidate);
					memset(&kept, 0, sizeof(kept));
					kept.run = run;
					kept.row = row;
					kept.path = path;
					if (g_strcmp0(how, "moved") == 0 && !place_holds(guard, parts, n, inode, &unknown) && !unknown) {
						kept.volume = volume_text;
						kept.original = original;
						kept.inode = inode_text;
						moved = TRUE;
					}
					if (!record_kept(&kept, error)) {
						close(dir);
						g_strfreev(where);
						return FALSE;
					}
					if (moved) {
						if (run->retired == NULL)
							run->retired = g_hash_table_new_full(g_str_hash, g_str_equal, g_free, NULL);
						g_hash_table_add(run->retired, g_strdup_printf("%" G_GINT64_FORMAT ":%" G_GINT64_FORMAT,
							volume, inode));
						run->recycled++;
						if (run->report != NULL)
							run->report->recycled++;
					}
					found = TRUE;
				}
			}
			close(dir);
		}
		g_strfreev(where);
		/* Not moved (every name proven absent): the row goes, and the step
		 * is made again. */
		if (!found && !unseen && !recycle_forget(run, row, error))
			return FALSE;
	}
	return TRUE;
}

/* ── Finishing ──────────────────────────────────────────────────── */

/* Records that the title's folder changed, for each media server that is set
 * up: they scan that folder (the compat module's job, a little later).  The
 * import is complete and recorded by now, and a media server never fails or
 * holds up one: a failure here is logged, and the server finds the file by
 * its own scan in time. */
static void
notify_servers(Run *run)
{
	g_autoptr(GError) local = NULL;

	if (!axis_compat_notify_record_import(run->self->pool, run->self->settings, run->import_id, &local))
		g_warning("import %" G_GINT64_FORMAT ": the media servers could not be told which folder changed (they find "
			"it when they scan): %s", run->import_id, local != NULL ? local->message : "unknown");
}

/* Tells whoever asked (the standing conversion runs) that the import placed
 * files and is recorded. */
static void
tell_imported(Run *run)
{
	AxisImportImported func;
	gpointer data;

	g_mutex_lock(&run->self->hook_lock);
	func = run->self->on_imported;
	data = run->self->on_imported_data;
	g_mutex_unlock(&run->self->hook_lock);
	if (func != NULL)
		func(run->import_id, data);
}

/* The import's row was not 'running' when its end was to be recorded: its
 * state was changed while the run placed its files (it should not be: the
 * sweep and the run each end an import only in a statement that checks for
 * the other).  Said, loudly, and the run fails; what it placed stays. */
static gboolean
not_running(
	Run     *run,
	GError **error
){
	g_autoptr(AxisDbResult) row = NULL;
	g_autofree gchar *id = axis_import_int_text(run->import_id);
	const gchar *params[1];
	const gchar *state = NULL;

	params[0] = id;
	if (axis_db_pool_exec(run->self->pool, "SELECT state || coalesce('/' || reason, '') FROM import"
	        " WHERE id = $1::bigint", 1, params, &row, NULL) && axis_db_result_get_n_rows(row) > 0)
		state = axis_db_result_get_text(row, 0, 0);
	g_warning("import %" G_GINT64_FORMAT ": its files were placed, but it is no longer running (%s): it is not "
		"recorded as imported", run->import_id, state != NULL ? state : "gone");
	g_set_error(error, AXIS_IMPORT_ERROR, AXIS_IMPORT_ERROR_REFUSED, "The import is no longer running (it is %s now): "
		"something changed it while its files were placed, so it is not recorded as imported. What was placed is in "
		"the library.", state != NULL ? state : "gone");
	return FALSE;
}

/* The record of an import that placed its files: its row from running to its
 * end, the recycled files' removal dates, the download done with, the
 * title's history.  The database only, so that axis_db_pool_transact() runs
 * it again after a deadlock or a lock not had in time; nothing on a disk
 * happens in it (the files were placed before, and recover() settles a run
 * whose record never committed). */
typedef struct
{
	Run                *run;
	const gchar        *sql;	/* the import's row, RETURNING id while it was running */
	guint               n_params;
	const gchar *const *params;	/* $1 the import */
	const gchar        *retention;
	gboolean            complete;	/* every wanted file placed: the download is done with */
	gboolean            finished;	/* tell the owner (a series' import) */
	const gchar        *kind;	/* of the title's history event */
	const gchar        *text;
	gboolean            marked;	/* the download marked imported (set afresh by each attempt) */
} Finish;

static gboolean
finish_work(
	AxisDbConn  *conn,
	gpointer     data,
	GError     **error
){
	Finish *f = data;
	Run *run = f->run;
	g_autoptr(AxisDbResult) done = NULL;
	const gchar *more[2];

	f->marked = FALSE;
	if (!axis_db_conn_exec(conn, f->sql, f->n_params, f->params, &done, error))
		return FALSE;
	/* Its state changed while it ran (something ended it meanwhile): never
	 * recorded as imported as if nothing had (the files placed stay). */
	if (axis_db_result_get_n_rows(done) == 0)
		return not_running(run, error);
	more[0] = f->params[0];
	more[1] = f->retention;
	if (!axis_db_conn_exec(conn, "UPDATE import_recycle SET remove_after = now() + $2::integer * interval"
	        " '1 second' WHERE import_id = $1::bigint AND state = 'kept' AND remove_after IS NULL", 2, more, NULL, error))
		return FALSE;
	/* Only a download whose every wanted file is in the library is done
	 * with (and, Usenet, removed from its client). */
	if (f->complete && run->download_id > 0 && !axis_downloads_mark_imported(conn, run->download_id, &f->marked, error))
		return FALSE;
	if (run->owner->info->note != NULL &&
	    !run->owner->info->note(run->owner->data, conn, run->target, f->kind, f->text, NULL, error))
		return FALSE;
	return !f->finished || run->owner->info->finished == NULL ||
		run->owner->info->finished(run->owner->data, conn, run->target, f->complete, error);
}

/* The sentence that says where the files came from when they are DVD titles
 * taken from the work area of the download's disk, because the download is
 * the disc folder itself (disc-download-is-the-disc), put before @said
 * (consumed); @said as it is otherwise. */
static gchar *
with_work_note(
	Run   *run,
	gchar *said
){
	g_autoptr(AxisDbResult) rows = NULL;
	g_autoptr(AxisVolumeInfo) volume = NULL;
	g_autoptr(GString) titles = g_string_new(NULL);
	g_autofree gchar *id = axis_import_int_text(run->import_id);
	g_autoptr(GError) local = NULL;
	const gchar *params[1];
	gchar *both;
	guint n = 0;
	guint total = 0;
	guint i;

	params[0] = id;
	if (!axis_db_pool_exec(run->self->pool, "SELECT DISTINCT t.title, t.placed_name FROM import_disc_title t"
	        " JOIN import_file f ON f.import_id = t.import_id AND f.path = t.placed_name"
	        " WHERE t.import_id = $1::bigint AND t.state = 'placed' AND f.library_file_id IS NOT NULL ORDER BY t.title", 1,
	        params, &rows, &local)) {
		g_debug("import %" G_GINT64_FORMAT ": where its DVD titles came from is not said: %s", run->import_id,
			local->message);
		return said;
	}
	for (i = 0; i < axis_db_result_get_n_rows(rows); i++)
		if (axis_import_disc_work_path(axis_db_result_get_text(rows, i, 1), NULL))
			total++;
	for (i = 0; i < axis_db_result_get_n_rows(rows); i++) {
		if (!axis_import_disc_work_path(axis_db_result_get_text(rows, i, 1), NULL))
			continue;
		n++;
		if (n > 1)
			g_string_append(titles, n == total ? " and " : ", ");
		g_string_append(titles, axis_db_result_get_text(rows, i, 0));
	}
	if (n == 0)
		return said;
	volume = axis_storage_get_volume(run->self->storage, run->source_volume_id);
	both = g_strdup_printf("The %s came from the work area of %s: Axis assembled DVD title%s %s there from the disc "
		"folder that is the download itself, because it writes nothing inside a disc folder.%s%s", n == 1 ? "file" :
		"files", volume != NULL ? volume->name : "the download's disk", n == 1 ? "" : "s", titles->str,
		said[0] != '\0' ? " " : "", said);
	g_free(said);
	return both;
}

static gboolean
finish(
	Run     *run,
	GError **error
){
	g_autofree gchar *id = axis_import_int_text(run->import_id);
	g_autofree gchar *retention = axis_import_int_text(run->settings.retention_s);
	g_autofree gchar *text = NULL;
	g_autofree gchar *shown = NULL;
	/* A torrent whose client let go of it before its files were moved keeps
	 * what was recorded then. */
	/* Files a person left alone when they assigned the others by hand stay
	 * where they are: the download is not removed from its client, and its
	 * folder is not deleted. */
	gboolean leaves = leaves_files(run);
	/* (A built-in client's: it is Axis's own, which keeps nothing to remove,
	 * and the folder it left the download in is its kind's to remove.) */
	const gchar *removal = run->not_ours ? "kept" : run->released != NULL ? run->released : run->download_id > 0 &&
		run->protocol_known && !builtin_download(run) ? (!leaves && (run->protocol ==
		AXIS_DOWNLOAD_USENET || run->protocol == AXIS_DOWNLOAD_SOULSEEK || run->settings.torrents_remove) ? "pending" :
		"kept") : NULL;
	/* What SABnzbd keeps of a Usenet job after removing it, and what a torrent
	 * whose files were moved left (axis-import-folder.c); never a torrent that
	 * is not Axis's any more. */
	const gchar *folder = !leaves && !run->not_ours && run->download_id > 0 && run->protocol_known &&
		(run->protocol == AXIS_DOWNLOAD_USENET || (run->released != NULL && mode_moves(run->mode))) ? "pending" : NULL;
	/* Which folder the film went into and why, when there is something to
	 * say (movies-existing-folder), then what went wrong but did not stop
	 * it. */
	g_autofree gchar *said = g_strdup_printf("%s%s%s", run->place_note != NULL ? run->place_note : "",
		run->place_note != NULL && run->notes->len > 0 ? " " : "", run->notes->str);
	const gchar *params[5];
	Finish f;

	said = with_work_note(run, g_steal_pointer(&said));
	if (run->ho_step != NULL) {
		/* A book handed to an ingest folder (hand_over()). */
		g_autoptr(AxisVolumeInfo) from = axis_storage_get_volume(run->self->storage, run->source_volume_id);
		g_autoptr(AxisVolumeInfo) to = axis_storage_get_volume(run->self->storage, run->ho_volume_id);
		g_autofree gchar *stored = stored_of(run->ho_dest_name);

		shown = axis_library_name_display(stored);
		text = g_strdup_printf("Handed to the ingest folder %s as %s: a verified copy from %s, written in the work area "
			"of %s and moved into the folder in one rename, so that the folder never held a part of it. Axis keeps no "
			"copy of it, and looks for the library application to take it.%s%s", run->root->name, shown,
			from != NULL ? from->name : "the download's disk", to != NULL ? to->name : "the folder's disk",
			said[0] != '\0' ? " " : "", said);
	} else {
		g_autofree gchar *file_stored = stored_of(run->film_name);
		g_autofree gchar *rel = g_strconcat(run->dest_dir, "/", file_stored, NULL);

		shown = axis_library_name_display(rel);
		text = g_strdup_printf("%s %s, in %s, by %s.%s%s%s", run->verdict.upgrade ? "Upgraded to" : "Imported as", shown,
			run->root->name, run->mode_text != NULL ? run->mode_text : run->mode,
			run->recycled > 0 ? " The file it replaced is in the recycle folder of its disk." : "",
			said[0] != '\0' ? " " : "", said);
	}
	params[0] = id;
	params[1] = removal;
	params[2] = said[0] != '\0' ? said : NULL;
	params[3] = folder;
	params[4] = run->released != NULL || run->not_ours ? "true" : "false";
	memset(&f, 0, sizeof(f));
	f.run = run;
	f.sql = "UPDATE import SET state = 'imported', finished_at = now(), updated_at = now(),"
		" reason = NULL, reason_text = left($3, 2000), blockers = '[]', retry_after = NULL,"
		" client_removal = CASE WHEN $5::boolean THEN client_removal ELSE $2 END,"
		" folder_removal = $4, folder_removal_text = NULL"
		" WHERE id = $1::bigint AND state = 'running' RETURNING id";
	f.n_params = 5;
	f.params = params;
	f.retention = retention;
	f.complete = TRUE;
	f.kind = run->ho_step != NULL ? "handed_over" : run->verdict.upgrade ? "upgraded" : "imported";
	f.text = text;
	if (!axis_db_pool_transact(run->self->pool, "recording an import", finish_work, &f, error))
		return FALSE;
	if (f.marked)
		axis_downloads_notify_changed(run->self->downloads, run->download_id);
	/* (A book handed over is in no folder of the library: no media server
	 * or conversion has anything of it.) */
	if (run->ho_step == NULL) {
		notify_servers(run);
		tell_imported(run);
	}
	if (run->report != NULL) {
		run->report->state = "imported";
		run->report->reason = NULL;
	}
	return step(run, "recorded", 0, error);
}

/* ── The gate and the decision ──────────────────────────────────── */

/* The volumes, through their guards; %TRUE with *@go %FALSE when the import
 * waits (the reason recorded). */
static gboolean
take_guards(
	Run       *run,
	gboolean  *go,
	GError   **error
){
	g_autoptr(AxisVolumeInfo) volume = NULL;
	GError *local = NULL;

	*go = FALSE;
	volume = axis_storage_get_volume(run->self->storage, run->root->volume_id);
	run->dest = axis_volume_guard_acquire(run->self->storage, run->root->volume_id, AXIS_VOLUME_INTENT_WRITE, &local);
	if (run->dest == NULL) {
		g_autofree gchar *text = NULL;
		const gchar *name = volume != NULL ? volume->name : "the destination's disk";
		gboolean ok;

		if (g_error_matches(local, AXIS_STORAGE_ERROR, AXIS_STORAGE_ERROR_READ_ONLY) &&
		    axis_storage_is_read_only_mode(run->self->storage)) {
			g_error_free(local);
			return wait_for(run, "read_only", "Read-only storage is on (Settings, Storage; storage.read_only), and "
				"Axis writes nothing to any disk while it is. Turn it off to let imports into the library.", 60, FALSE,
				error);
		}
		if (g_error_matches(local, AXIS_STORAGE_ERROR, AXIS_STORAGE_ERROR_READ_ONLY)) {
			text = g_strdup_printf("Disk %s, where %s goes, is mounted read-only: nothing is written to it until it "
				"is mounted read-write.", name, run->root->name);
			ok = wait_for(run, "volume_read_only", text, 60, FALSE, error);
		} else if (g_error_matches(local, AXIS_STORAGE_ERROR, AXIS_STORAGE_ERROR_NOT_FOUND)) {
			text = g_strdup_printf("The destination's disk is no longer known.");
			ok = block_one(run, "no_volume", FALSE, text, error);
		} else {
			text = g_strdup_printf("Disk %s, where %s goes, is offline: %s", name, run->root->name, local->message);
			ok = wait_for(run, "volume_offline", text, 60, FALSE, error);
		}
		g_error_free(local);
		return ok;
	}
	run->same_volume = run->source_volume_id == run->root->volume_id;
	if (run->same_volume) {
		run->source = run->dest;
	} else {
		run->source = axis_volume_guard_acquire(run->self->storage, run->source_volume_id, AXIS_VOLUME_INTENT_READ,
			&local);
		if (run->source == NULL) {
			g_autoptr(AxisVolumeInfo) source = axis_storage_get_volume(run->self->storage, run->source_volume_id);
			g_autofree gchar *text = g_strdup_printf("The download's disk, %s, is offline: %s", source != NULL ?
				source->name : "a disk", local->message);
			gboolean known = !g_error_matches(local, AXIS_STORAGE_ERROR, AXIS_STORAGE_ERROR_NOT_FOUND);

			g_error_free(local);
			return known ? wait_for(run, "source_offline", text, 60, FALSE, error) :
				block_one(run, "no_source", FALSE, "The download's place is not on a disk Axis knows.", error);
		}
	}
	*go = TRUE;
	return TRUE;
}

/*
 * A Usenet job of one file is reported by that file inside the job's folder
 * (SABnzbd: <category>/<job>/<file>, seen on a real server).  So that the
 * import takes what is beside it (a subtitle) as it would had the client
 * reported the folder, its source becomes the job's folder, by the one
 * definition the leftover folder's removal uses (axis_import_job_folder():
 * the first part beneath the folder the client keeps Axis's category in, as
 * it says now), and only when all of this holds: nothing of the import has
 * been placed yet; its source is still the place the download was recorded
 * at, a regular file reached without a link; the client's path for it maps,
 * through a mapping that holds the category's folder too, to that very
 * place; the job's folder is a folder reached without a link, and neither
 * inside the title's root nor holding it.  Otherwise (a file straight in the
 * category's folder, a client that keeps the category in no folder of its
 * own, or one that cannot be asked) the source stays the file, as before.
 */
static gboolean
widen_source(
	Run     *run,
	GError **error
){
	g_autoptr(AxisDbResult) rows = NULL;
	g_autoptr(GError) local = NULL;
	g_autofree gchar *id = axis_import_int_text(run->import_id);
	g_autofree gchar *download = axis_import_int_text(run->download_id);
	g_autofree gchar *client_path = NULL;
	g_autofree gchar *category = NULL;
	g_autofree gchar *mapped = NULL;
	g_autofree gchar *prefix = NULL;
	g_autofree gchar *problem = NULL;
	g_autofree gchar *job_rel = NULL;
	g_autofree gchar *parent = NULL;
	const gchar *params[3];
	const gchar *slash;
	struct stat st;
	gint64 client_id = 0;
	gint64 volume = 0;
	gint fd;

	if (run->download_id <= 0 || !run->protocol_known || run->protocol != AXIS_DOWNLOAD_USENET ||
	    run->source == NULL || run->source_path == NULL || run->source_path[0] == '\0')
		return TRUE;
	params[0] = id;
	params[1] = download;
	if (!axis_db_pool_exec(run->self->pool, "SELECT d.client_id, d.client_path, d.volume_id, d.rel_path,"
	        " EXISTS (SELECT 1 FROM import_file f WHERE f.import_id = $1::bigint AND (f.step IS NOT NULL"
	        "  OR f.temp_name IS NOT NULL OR f.dest_inode IS NOT NULL OR f.library_file_id IS NOT NULL))"
	        " FROM download d WHERE d.id = $2::bigint", 2, params, &rows, error))
		return FALSE;
	if (axis_db_result_get_n_rows(rows) == 0 || axis_db_result_is_null(rows, 0, 0) ||
	    axis_db_result_is_null(rows, 0, 2) || g_strcmp0(axis_db_result_get_text(rows, 0, 4), "f") != 0)
		return TRUE;
	axis_db_result_get_int64(rows, 0, 0, &client_id);
	axis_db_result_get_int64(rows, 0, 2, &volume);
	/* Still the recorded place, never widened before. */
	if (volume != run->source_volume_id || g_strcmp0(axis_db_result_get_text(rows, 0, 3), run->source_path) != 0 ||
	    axis_db_result_get_text(rows, 0, 1) == NULL ||
	    !axis_storage_path_normalize(axis_db_result_get_text(rows, 0, 1), TRUE, &client_path, NULL))
		return TRUE;
	/* A regular file at that place, reached without a link. */
	slash = strrchr(run->source_path, '/');
	parent = slash != NULL ? g_strndup(run->source_path, (gsize)(slash - run->source_path)) : g_strdup("");
	fd = axis_volume_guard_open_dir(run->source, parent, NULL);
	if (fd < 0)
		return TRUE;
	if (fstatat(fd, slash != NULL ? slash + 1 : run->source_path, &st, AT_SYMLINK_NOFOLLOW) != 0 ||
	    !S_ISREG(st.st_mode)) {
		close(fd);
		return TRUE;
	}
	close(fd);
	/* Where the client keeps Axis's category, as it says now. */
	if (!axis_downloads_category_folder(run->self->downloads, client_id, &category, &local)) {
		if (!g_error_matches(local, AXIS_DOWNLOAD_ERROR, AXIS_DOWNLOAD_ERROR_REFUSED) &&
		    !g_error_matches(local, AXIS_DOWNLOAD_ERROR, AXIS_DOWNLOAD_ERROR_INVALID) &&
		    !g_error_matches(local, AXIS_DOWNLOAD_ERROR, AXIS_DOWNLOAD_ERROR_NOT_FOUND))
			note(run, "Its client could not say where it keeps Axis's category (%s), so only the file it reported "
				"was looked at, not the job's folder around it.", local->message);
		return TRUE;
	}
	if (!axis_downloads_map_client_path(run->self->downloads, client_id, client_path, &volume, &mapped, &prefix,
	        &problem, error)) {
		if (error != NULL && *error != NULL)
			return FALSE;
		return TRUE;
	}
	if (volume != run->source_volume_id || g_strcmp0(mapped, run->source_path) != 0 || prefix == NULL ||
	    !axis_storage_path_contains(prefix, category))
		return TRUE;
	if (axis_import_job_folder(category, client_path, mapped, NULL, &job_rel, NULL) != AXIS_IMPORT_JOB_FOLDER)
		return TRUE;
	/* Never inside the title's root, nor holding it. */
	if (run->root != NULL && run->source_volume_id == run->root->volume_id &&
	    (axis_storage_path_contains(run->root->rel_path, job_rel) ||
	     axis_storage_path_contains(job_rel, run->root->rel_path)))
		return TRUE;
	/* A folder, reached without a link. */
	fd = axis_volume_guard_open_dir(run->source, job_rel, NULL);
	if (fd < 0)
		return TRUE;
	close(fd);
	params[1] = job_rel;
	params[2] = run->source_path;
	g_clear_pointer(&rows, axis_db_result_free);
	if (!axis_db_pool_exec(run->self->pool, "UPDATE import SET source_path = $2, source_inode = NULL, updated_at = now()"
	        " WHERE id = $1::bigint AND source_path = $3 AND state IN ('waiting', 'running') RETURNING id", 3, params,
	        &rows, error))
		return FALSE;
	if (axis_db_result_get_n_rows(rows) == 0)
		return TRUE;
	g_free(run->source_path);
	run->source_path = g_steal_pointer(&job_rel);
	return TRUE;
}

/*
 * Whether this import moves the download's files (import.take_files
 * "move"): a Usenet download's, and a torrent's when torrents are removed
 * after their import and its client can be asked to let go of it (or did
 * already, for an earlier run).  Never a manual import of a folder with no
 * download (whose files they are is not known), nor a download whose
 * protocol is not known.  *@why: when the setting moves but this import
 * does not, the reason, for the page.
 */
static gboolean
moves(
	Run       *run,
	gboolean  *moving,
	gchar    **why,
	GError   **error
){
	g_autoptr(AxisDownloadInfo) info = NULL;
	g_autoptr(GError) local = NULL;

	*moving = FALSE;
	*why = NULL;
	/* (Stage 4 of Music.)  What a person put into an import folder is moved:
	 * putting it there was their leave to, as for a book's import folder. */
	if (g_strcmp0(run->kind, "folder") == 0) {
		*moving = TRUE;
		return TRUE;
	}
	/* A built-in client's download is in a folder of Axis's own, and nothing
	 * else has it (a YouTube video fetched for an episode, where yt-dlp worked
	 * in the title's library root; a direct source's file, in the work area
	 * of its disk): it is moved, whatever import.take_files says.  Left there
	 * as a second name, it would pin the library's file until the folder goes
	 * (youtube-episode). */
	if (builtin_download(run)) {
		*moving = TRUE;
		return TRUE;
	}
	if (!run->settings.move)
		return TRUE;
	/* A torrent its client let go of for an earlier run is moved, its
	 * download's record gone since notwithstanding (its client is asked about
	 * it by its hash first: release_torrent()). */
	if (run->released != NULL && run->protocol_known && run->protocol == AXIS_DOWNLOAD_TORRENT &&
	    run->settings.torrents_remove) {
		*moving = TRUE;
		return TRUE;
	}
	if (run->download_id <= 0 || !run->protocol_known) {
		*why = g_strdup("files imported by hand from a folder are never moved: they stay where they are");
		return TRUE;
	}
	/* (Neither is seeded from there, whatever is done with torrents.) */
	if (run->protocol == AXIS_DOWNLOAD_USENET || run->protocol == AXIS_DOWNLOAD_SOULSEEK) {
		*moving = TRUE;
		return TRUE;
	}
	if (!run->settings.torrents_remove) {
		*why = g_strdup("the torrent is left seeding, as \"After a torrent is imported\" says");
		return TRUE;
	}
	if (run->released != NULL) {
		*moving = TRUE;
		return TRUE;
	}
	if (!axis_downloads_get(run->self->downloads, run->download_id, &info, &local)) {
		if (!g_error_matches(local, AXIS_DOWNLOAD_ERROR, AXIS_DOWNLOAD_ERROR_NOT_FOUND)) {
			g_propagate_error(error, g_steal_pointer(&local));
			return FALSE;
		}
		*why = g_strdup("Axis no longer has the record of the download, so its client cannot be asked to let go of "
			"the torrent");
		return TRUE;
	}
	if (info->client_id == 0 || info->client_ref == NULL) {
		*why = g_strdup("its client is no longer set up in Axis, so it cannot be asked to let go of the torrent");
		return TRUE;
	}
	*moving = TRUE;
	return TRUE;
}

/*
 * Before a torrent's files are moved: its client lets go of it.  The torrent
 * is removed from its client without its data, and the client is asked
 * again until it says itself that it no longer has it
 * (axis_downloads_release()); only then is anything moved, so that the
 * client never finds its files gone while it holds the torrent.  What the
 * client answered is recorded (client_removal "done", or "gone" when it had
 * no such torrent already).  Every run that moves files asks again, an
 * earlier release notwithstanding: a torrent added to its client again since
 * (by a person, an automation) is let go of again before its files are moved
 * (a torrent still gone costs one question).  When Axis first asked is
 * recorded before it asks, so that the next run, after one that died between
 * the client's removal and its record, does not say that something else
 * removed it.  A client that cannot be asked, or still has the torrent, makes
 * the import wait: nothing is moved.
 */
/* What the import page says of the client after Axis went on without asking
 * it (client_removal_text, said once), and in the import's own notes. */
static gboolean
went_on(
	Run          *run,
	const gchar  *text,
	GError      **error
){
	g_autofree gchar *id = axis_import_int_text(run->import_id);
	const gchar *params[2];

	params[0] = id;
	params[1] = text;
	note(run, "%s", text);
	return axis_db_pool_exec(run->self->pool, "UPDATE import SET client_removal_text = left(CASE WHEN"
		" client_removal_text IS NULL OR client_removal_text = '' THEN $2 ELSE client_removal_text || ' ' || $2 END,"
		" 1000), updated_at = now() WHERE id = $1::bigint AND position($2 IN coalesce(client_removal_text, '')) = 0", 2,
		params, NULL, error);
}

/*
 * The torrent's client has it in another category or label than Axis's (a
 * person moved it there, to keep it): it is theirs now.  Nothing more is asked
 * of the client, nothing of it is removed or deleted, and its files are taken
 * without moving them: hardlinked on one volume, copied with verification
 * across volumes, the download's files left where they are (client_removal
 * "kept", saying why).
 */
static gboolean
not_ours(
	Run          *run,
	const gchar  *why,
	gboolean     *go,
	GError      **error
){
	g_autoptr(AxisVolumeInfo) dest = axis_storage_get_volume(run->self->storage, run->root->volume_id);
	g_autoptr(AxisVolumeInfo) source = axis_storage_get_volume(run->self->storage, run->source_volume_id);
	g_autofree gchar *id = axis_import_int_text(run->import_id);
	g_autofree gchar *text = g_strdup_printf("The torrent is not Axis's any more: %s. Axis left it at its client, "
		"untouched, and took its files without moving them (a hardlink, or a verified copy across disks); nothing of "
		"it is removed or deleted.", why);
	const gchar *params[2];

	g_free(run->mode);
	g_free(run->mode_text);
	if (run->same_volume) {
		run->mode = g_strdup("hardlink");
		run->mode_text = g_strdup_printf("a hardlink on %s: the download's file is untouched and takes no more room "
			"(the torrent is not Axis's any more: a person moved it to another category or label at its client, so its "
			"files were not moved)", dest != NULL ? dest->name : "its disk");
	} else {
		run->mode = g_strdup("copy");
		run->mode_text = g_strdup_printf("a verified copy from %s to %s; the download's file stays (the torrent is not "
			"Axis's any more: a person moved it to another category or label at its client, so its files were not "
			"moved)", source != NULL ? source->name : "another disk", dest != NULL ? dest->name : "its disk");
	}
	run->not_ours = TRUE;
	note(run, "%s", text);
	params[0] = id;
	params[1] = text;
	if (!axis_db_pool_exec(run->self->pool, "UPDATE import SET client_removal = 'kept', client_removal_text ="
	        " left($2, 1000), updated_at = now() WHERE id = $1::bigint", 2, params, NULL, error))
		return FALSE;
	*go = TRUE;
	return TRUE;
}

typedef enum
{
	CLIENT_HAS,		/* the client lists the torrent */
	CLIENT_HAS_NOT,		/* its whole list of Axis's category, without it */
	CLIENT_CANNOT_TELL,	/* not reached, or its list not all read */
	CLIENT_NOT_IN_AXIS,	/* no such client in Axis any more */
	CLIENT_ELSEWHERE	/* it has it in another category or label */
} ClientHas;

/* Whether client @client_id has the torrent @ref now, asked by its hash
 * among the torrents of Axis's category there.  *@why: for
 * %CLIENT_CANNOT_TELL, why. */
static gboolean
client_has_torrent(
	Run          *run,
	gint64        client_id,
	const gchar  *ref,
	ClientHas    *has,
	gchar       **why,
	GError      **error
){
	g_autoptr(GPtrArray) items = NULL;
	GError *local = NULL;
	guint unreadable = 0;
	guint i;

	*has = CLIENT_CANNOT_TELL;
	*why = NULL;
	/* By its hash in every category, where the kind can: one a person moved
	 * to another category is not Axis's (and its files are not moved). */
	{
		g_autofree gchar *category = NULL;
		gboolean found = FALSE;
		gboolean ours = FALSE;

		if (axis_downloads_find_torrent(run->self->downloads, client_id, ref, &found, &ours, &category, &local)) {
			*has = !found ? CLIENT_HAS_NOT : ours ? CLIENT_HAS : CLIENT_ELSEWHERE;
			if (*has == CLIENT_ELSEWHERE)
				*why = g_strdup_printf("its client has it in the category or label \"%s\" now, not in Axis's: a person "
					"moved it there", category != NULL ? category : "");
			return TRUE;
		}
		if (local->domain == AXIS_DB_ERROR) {
			g_propagate_error(error, local);
			return FALSE;
		}
		if (g_error_matches(local, AXIS_DOWNLOAD_ERROR, AXIS_DOWNLOAD_ERROR_NOT_FOUND)) {
			*has = CLIENT_NOT_IN_AXIS;
			g_error_free(local);
			return TRUE;
		}
		if (!g_error_matches(local, AXIS_DOWNLOAD_ERROR, AXIS_DOWNLOAD_ERROR_INVALID)) {
			*why = g_strdup_printf("its client could not be asked (%s)", local->message);
			g_error_free(local);
			return TRUE;
		}
		/* A kind that cannot look a torrent up: by its list of Axis's
		 * category, as before. */
		g_clear_error(&local);
	}
	if (!axis_downloads_client_items(run->self->downloads, client_id, &items, &unreadable, &local)) {
		if (local->domain == AXIS_DB_ERROR) {
			g_propagate_error(error, local);
			return FALSE;
		}
		if (g_error_matches(local, AXIS_DOWNLOAD_ERROR, AXIS_DOWNLOAD_ERROR_NOT_FOUND))
			*has = CLIENT_NOT_IN_AXIS;
		else
			*why = g_strdup_printf("its client could not be asked (%s)", local->message);
		g_error_free(local);
		return TRUE;
	}
	/* The list holds every category: one in another than Axis's is not
	 * Axis's. */
	for (i = 0; i < items->len; i++) {
		const AxisDownloadItem *item = g_ptr_array_index(items, i);

		if ((item->client_ref != NULL && g_ascii_strcasecmp(item->client_ref, ref) == 0) ||
		    (item->info_hash != NULL && g_ascii_strcasecmp(item->info_hash, ref) == 0)) {
			g_autoptr(AxisDownloadClientInfo) info = NULL;

			if (!axis_downloads_get_client(run->self->downloads, client_id, &info, &local)) {
				if (local->domain == AXIS_DB_ERROR) {
					g_propagate_error(error, local);
					return FALSE;
				}
				*why = g_strdup_printf("its client could not be asked (%s)", local->message);
				g_error_free(local);
				return TRUE;
			}
			if (item->category != NULL && info->category != NULL &&
			    g_ascii_strcasecmp(item->category, info->category) != 0) {
				*has = CLIENT_ELSEWHERE;
				*why = g_strdup_printf("its client has it in the category or label \"%s\" now, not in Axis's: a person "
					"moved it there", item->category);
				return TRUE;
			}
			*has = CLIENT_HAS;
			return TRUE;
		}
	}
	if (unreadable > 0) {
		*why = g_strdup("its client's list of torrents could not all be read");
		return TRUE;
	}
	*has = CLIENT_HAS_NOT;
	return TRUE;
}

/* A torrent let go of by an earlier run (recorded) that its client cannot be
 * asked to let go of again now: the files are moved when nothing holds the
 * torrent; else the import waits, a few times, then a person decides. */
static gboolean
release_again_failed(
	Run       *run,
	GError    *failure,
	gboolean  *go,
	GError   **error
){
	g_autofree gchar *text = NULL;
	gboolean refused = g_error_matches(failure, AXIS_DOWNLOAD_ERROR, AXIS_DOWNLOAD_ERROR_REFUSED);
	g_autofree gchar *cannot = NULL;

	if (axis_import_overridden(run->overrides, "client_release")) {
		*go = TRUE;
		return TRUE;
	}
	/* The download's record cannot be used to ask its client any more (it
	 * is gone, or not a completed torrent any more: a person removed it on
	 * the Downloads page, its client lost it, or the client was removed from
	 * Axis): the client, when it is still in Axis, is asked by the torrent's
	 * hash; the files are moved only when it does not list it. */
	if (g_error_matches(failure, AXIS_DOWNLOAD_ERROR, AXIS_DOWNLOAD_ERROR_NOT_FOUND) ||
	    g_error_matches(failure, AXIS_DOWNLOAD_ERROR, AXIS_DOWNLOAD_ERROR_INVALID)) {
		g_autoptr(AxisDownloadInfo) info = NULL;
		g_autofree gchar *why = NULL;
		g_autofree gchar *cause = g_strdup_printf("the download's record in Axis can no longer be used to ask its "
			"client (%s)", failure->message);
		gint64 client_id = run->release_client_id;
		const gchar *ref = run->release_ref;
		ClientHas has;

		if (run->download_id > 0 && axis_downloads_get(run->self->downloads, run->download_id, &info, NULL) &&
		    info->client_id > 0 && info->client_ref != NULL) {
			client_id = info->client_id;
			ref = info->client_ref;
		}
		if (client_id <= 0 || ref == NULL) {
			text = g_strdup_printf("Axis moved the torrent's files without asking its client again: %s, and which "
				"client had it was not recorded.", cause);
			if (!went_on(run, text, error))
				return FALSE;
			*go = TRUE;
			return TRUE;
		}
		if (!client_has_torrent(run, client_id, ref, &has, &why, error))
			return FALSE;
		switch (has) {
		case CLIENT_NOT_IN_AXIS:
			text = g_strdup_printf("Axis moved the torrent's files without asking its client again: %s, and that "
				"client is no longer set up in Axis.", cause);
			if (!went_on(run, text, error))
				return FALSE;
			*go = TRUE;
			return TRUE;
		case CLIENT_HAS_NOT:
			text = g_strdup_printf("Axis moved the torrent's files without asking its client to let go of it again: "
				"%s; its client, asked by the torrent's hash, does not have it.", cause);
			if (!went_on(run, text, error))
				return FALSE;
			*go = TRUE;
			return TRUE;
		case CLIENT_HAS:
			text = g_strdup_printf("Its client let go of the torrent before (recorded), and has it again: asked by the "
				"torrent's hash, it lists it. Axis does not ask it to let go this time, as %s. Nothing was moved. Remove "
				"the torrent there (keeping its files), then retry; or import anyway.", cause);
			return block_one(run, "client_release", TRUE, text, error);
		case CLIENT_ELSEWHERE:
			/* At its client again, in a category of a person's: theirs. */
			return not_ours(run, why, go, error);
		case CLIENT_CANNOT_TELL:
		default:
			cannot = g_strdup_printf("%s, and whether its client has the torrent cannot be told now: %s", cause, why);
			break;
		}
	}
	/* One that exists and cannot be reached, or has the torrent again:
	 * waits, a few times, then a person decides. */
	if (cannot == NULL)
		cannot = g_strdup(failure->message);
	if (run->attempts + 1 < AXIS_IMPORT_PLACE_ATTEMPTS) {
		text = g_strdup_printf("Its client let go of the torrent before (recorded), and is asked again before its files "
			"are moved; it could not be now (%s): nothing was moved, and the import tries again (%d of %d tries).", cannot,
			run->attempts + 1, AXIS_IMPORT_PLACE_ATTEMPTS);
		return wait_for(run, "client_release", text, refused ? 600 : 60, TRUE, error);
	}
	text = g_strdup_printf("Its client let go of the torrent before (recorded), and could not be asked again before its "
		"files are moved, %d times (%s). Nothing was moved. If the torrent is not at its client any more, import anyway; "
		"if it is (added again), remove it there first.", AXIS_IMPORT_PLACE_ATTEMPTS, cannot);
	return block_one(run, "client_release", TRUE, text, error);
}

/* A torrent whose client could not be made to let go of it: nothing is
 * moved.  A cause that time may clear (a client not reached, one that still
 * lists the torrent) is tried again a few times; one it will not (the
 * download's record cannot be used to ask) blocks at once; then a person
 * decides: remove the torrent at its client, or import anyway. */
static gboolean
release_failed(
	Run       *run,
	GError    *failure,
	gboolean  *go,
	GError   **error
){
	g_autofree gchar *text = NULL;
	g_autofree gchar *cause = NULL;
	gboolean refused = g_error_matches(failure, AXIS_DOWNLOAD_ERROR, AXIS_DOWNLOAD_ERROR_REFUSED);
	gboolean lasting = g_error_matches(failure, AXIS_DOWNLOAD_ERROR, AXIS_DOWNLOAD_ERROR_NOT_FOUND) ||
		g_error_matches(failure, AXIS_DOWNLOAD_ERROR, AXIS_DOWNLOAD_ERROR_INVALID);

	if (axis_import_overridden(run->overrides, "client_release")) {
		text = g_strdup_printf("A person chose to import anyway: the torrent's client had not let go of it (%s), and "
			"its files were moved all the same.", failure->message);
		if (!went_on(run, text, error))
			return FALSE;
		*go = TRUE;
		return TRUE;
	}
	if (g_error_matches(failure, AXIS_DOWNLOAD_ERROR, AXIS_DOWNLOAD_ERROR_INVALID))
		cause = g_strdup_printf("Axis's record of the download no longer lets it ask the client (%s): the download "
			"was removed on the Downloads page, say, or its client lost it", failure->message);
	else if (g_error_matches(failure, AXIS_DOWNLOAD_ERROR, AXIS_DOWNLOAD_ERROR_NOT_FOUND))
		cause = g_strdup_printf("its client can no longer be asked (%s): the download's record, or its client, is "
			"gone from Axis", failure->message);
	else if (refused)
		cause = g_strdup_printf("its client did not confirm that it let go of the torrent (it refused the removal, "
			"without its files, or still has the torrent after it): %s", failure->message);
	else
		cause = g_strdup_printf("its client could not be asked (%s)", failure->message);
	if (!lasting && run->attempts + 1 < AXIS_IMPORT_PLACE_ATTEMPTS) {
		text = g_strdup_printf("Its files are moved into the library only once its client has let go of the torrent, "
			"and %s: nothing was moved, and the import tries again (%d of %d tries).", cause, run->attempts + 1,
			AXIS_IMPORT_PLACE_ATTEMPTS);
		return wait_for(run, "client_release", text, refused ? 600 : 60, TRUE, error);
	}
	if (lasting)
		text = g_strdup_printf("Its files are moved into the library only once its client has let go of the torrent, "
			"and %s. Nothing was moved. If the torrent is not at its client any more, import anyway; if it is, remove "
			"it there (keeping its files), then retry.", cause);
	else
		text = g_strdup_printf("Its files are moved into the library only once its client has let go of the torrent, "
			"and %s, %d times. Nothing was moved. If the torrent is not at its client any more, import anyway; if it "
			"is, remove it there (keeping its files), then retry.", cause, AXIS_IMPORT_PLACE_ATTEMPTS);
	return block_one(run, "client_release", TRUE, text, error);
}

static gboolean
release_torrent(
	Run       *run,
	gboolean  *go,
	GError   **error
){
	g_autoptr(GError) local = NULL;
	g_autofree gchar *id = axis_import_int_text(run->import_id);
	const gchar *params[3];
	gboolean was_gone = FALSE;

	*go = FALSE;
	if (!mode_moves(run->mode) || !run->protocol_known || run->protocol != AXIS_DOWNLOAD_TORRENT) {
		*go = TRUE;
		return TRUE;
	}
	params[0] = id;
	if (run->released == NULL) {
		g_autoptr(AxisDownloadInfo) info = NULL;
		g_autofree gchar *client = NULL;
		const gchar *more[3];

		/* When, and which client and torrent: recorded before it asks. */
		if (run->download_id > 0 && axis_downloads_get(run->self->downloads, run->download_id, &info, NULL) &&
		    info->client_id > 0 && info->client_ref != NULL) {
			client = axis_import_int_text(info->client_id);
			run->release_client_id = info->client_id;
			g_free(run->release_ref);
			run->release_ref = g_strdup(info->client_ref);
		}
		more[0] = id;
		more[1] = client;
		more[2] = client != NULL ? info->client_ref : NULL;
		if (!axis_db_pool_exec(run->self->pool, "UPDATE import SET release_asked_at = coalesce(release_asked_at, now()),"
		        " release_client_id = coalesce($2::bigint, release_client_id), release_ref = coalesce($3, release_ref)"
		        " WHERE id = $1::bigint", 3, more, NULL, error))
			return FALSE;
	}
	if (!step(run, "release", 0, error))
		return FALSE;
	if (!axis_downloads_release(run->self->downloads, run->download_id, &was_gone, &local)) {
		if (local->domain == AXIS_DB_ERROR) {
			g_propagate_error(error, g_steal_pointer(&local));
			return FALSE;
		}
		/* In another category or label now: a person's, left alone. */
		if (g_error_matches(local, AXIS_DOWNLOAD_ERROR, AXIS_DOWNLOAD_ERROR_NOT_OURS))
			return not_ours(run, local->message, go, error);
		if (run->released != NULL)
			return release_again_failed(run, local, go, error);
		return release_failed(run, local, go, error);
	}
	/* Let go of before and still gone: what was recorded stands. */
	if (run->released != NULL && was_gone) {
		*go = TRUE;
		return TRUE;
	}
	if (run->released != NULL) {
		params[1] = "done";
		params[2] = "The torrent was removed from its client without its files before they were moved into the "
			"library; it had been added to its client again after Axis's first release of it, and was removed again, "
			"without its files, the client saying it no longer has it.";
	} else if (was_gone && run->asked_before) {
		params[1] = "gone";
		params[2] = "Axis had asked its client to let go of it before the import was interrupted, and the client "
			"now says it does not have the torrent (whether because Axis asked or because of something else cannot be "
			"told), so its client deleted none of its files; they were then moved into the library.";
	} else if (was_gone) {
		params[1] = "gone";
		params[2] = "The torrent was already gone from its client (something else removed it), so its client "
			"deleted none of its files; they were then moved into the library.";
	} else {
		params[1] = "done";
		params[2] = "The torrent was removed from its client without its files, the client saying it no longer has "
			"it, before its files were moved into the library.";
	}
	if (!axis_db_pool_exec(run->self->pool, "UPDATE import SET client_removal = $2, client_removal_text = $3,"
	        " updated_at = now() WHERE id = $1::bigint", 3, params, NULL, error))
		return FALSE;
	g_free(run->released);
	run->released = g_strdup(params[1]);
	if (!step(run, "released", 0, error))
		return FALSE;
	*go = TRUE;
	return TRUE;
}

static gboolean elsewhere_full(Run *run, const gchar *why, gboolean *go, GError **error);

/* Hardlink or copy, and why; %TRUE with *@go %FALSE when it cannot be
 * placed now (blocked or waiting, recorded). */
static gboolean
choose_mode(
	Run       *run,
	gboolean  *go,
	GError   **error
){
	AxisImportFound *film = run->verdict.film;
	g_autoptr(AxisVolumeInfo) dest = axis_storage_get_volume(run->self->storage, run->root->volume_id);
	g_autoptr(AxisVolumeInfo) source = axis_storage_get_volume(run->self->storage, run->source_volume_id);
	/* (File by file there is no film: every file taken counts.) */
	guint64 need = film != NULL ? film->size : 0;
	struct statvfs vfs;
	guint i;

	g_autofree gchar *keep_why = NULL;
	gboolean moving;

	*go = FALSE;
	if (!moves(run, &moving, &keep_why, error))
		return FALSE;
	if (run->same_volume && moving) {
		run->mode = g_strdup("move");
		run->mode_text = g_strcmp0(run->kind, "folder") == 0 ? g_strdup_printf("a move on %s: the file was renamed "
			"from the import folder into the library", dest != NULL ? dest->name : "its disk") :
			g_strdup_printf("a move on %s: the download's file was renamed into the library, so nothing "
			"of it is left in the download's folder", dest != NULL ? dest->name : "its disk");
		*go = TRUE;
		return TRUE;
	}
	if (run->same_volume) {
		run->mode = g_strdup("hardlink");
		run->mode_text = g_strdup_printf("a hardlink on %s: the download's file is untouched and takes no more "
			"room%s%s%s", dest != NULL ? dest->name : "its disk", keep_why != NULL ? " (" : "",
			keep_why != NULL ? keep_why : "", keep_why != NULL ? ")" : "");
		*go = TRUE;
		return TRUE;
	}
	if (run->settings.hardlink_only) {
		g_autofree gchar *text = g_strdup_printf("The download is on %s and %s is on %s: a hardlink cannot cross "
			"disks, and \"Download and library on different disks\" (Settings, Imports) says to block, not copy.",
			source != NULL ? source->name : "another disk", run->root->name, dest != NULL ? dest->name : "another");

		return block_one(run, "hardlink_only", FALSE, text, error);
	}
	/* Room for everything that is copied, and the floor besides. */
	for (i = 0; i < run->found->len; i++) {
		AxisImportFound *f = g_ptr_array_index(run->found, i);

		if (f != film && f->accepted && f->role != NULL)
			need += f->size;
	}
	if (fstatvfs(axis_volume_guard_get_fd(run->dest), &vfs) == 0) {
		guint64 available = (guint64)vfs.f_bavail * (guint64)vfs.f_frsize;

		if (available < need + (guint64)run->settings.free_floor) {
			g_autofree gchar *needed = axis_size_format(need);
			g_autofree gchar *has = axis_size_format(available);
			g_autofree gchar *floor = axis_size_format((guint64)run->settings.free_floor);
			g_autofree gchar *text = NULL;

			/* The title's own folder on another disk, which has no room after
			 * all: the folder Axis names instead (series-existing-folder,
			 * movies-existing-folder). */
			if (run->elsewhere) {
				g_autofree gchar *why = g_strdup_printf("disk %s, where that folder is, has %s free, and a copy of the "
					"files there needs %s with %s more kept free (\"Free space to keep when copying\", Settings, "
					"Imports)", dest != NULL ? dest->name : "its disk", has, needed, floor);

				return elsewhere_full(run, why, go, error);
			}
			text = g_strdup_printf("%s has %s free; the copy needs %s, and %s more must stay free (\"Free space to "
				"keep when copying\", Settings, Imports).", dest != NULL ? dest->name : "The destination", has, needed,
				floor);
			return wait_for(run, "no_space", text, 600, FALSE, error);
		}
	}
	if (moving) {
		run->mode = g_strdup("move_copy");
		run->mode_text = g_strdup_printf("a move from %s to %s: a verified copy, and the %s file deleted once "
			"the import was recorded (different disks: a rename cannot cross them)", source != NULL ? source->name :
			"another disk", dest != NULL ? dest->name : "its disk", g_strcmp0(run->kind, "folder") == 0 ?
			"import folder's" : "download's");
		*go = TRUE;
		return TRUE;
	}
	run->mode = g_strdup("copy");
	run->mode_text = g_strdup_printf("a verified copy from %s to %s (different disks: a hardlink cannot cross them)%s%s%s",
		source != NULL ? source->name : "another disk", dest != NULL ? dest->name : "its disk",
		keep_why != NULL ? "; the download's file stays (" : "", keep_why != NULL ? keep_why : "",
		keep_why != NULL ? ")" : "");
	*go = TRUE;
	return TRUE;
}

/* A plugin's name for the film's file, asked for once for each import and
 * kept, so that a run taken up again gives the same.  One that is no name is
 * left out. */
static void
name_by_plugin(
	Run            *run,
	AxisImportName *name,
	const gchar    *ext
){
	g_autofree gchar *stem = axis_plugin_import_name(run->import_id, name->folder, name->stem, run->target->title,
		run->release_name, axis_quality_name(run->verdict.quality));
	g_autofree gchar *file = NULL;

	if (stem == NULL || strcmp(stem, name->stem) == 0)
		return;
	file = g_strconcat(stem, ext != NULL && *ext != '\0' && *ext != '.' ? "." : "", ext != NULL ? ext : "", NULL);
	if (!axis_import_name_valid(stem) || !axis_import_name_valid(file) || strlen(file) > 240) {
		g_message("import %" G_GINT64_FORMAT ": a plugin's name for the file is not one, and was left out", run->import_id);
		return;
	}
	g_free(name->stem);
	name->stem = g_steal_pointer(&stem);
	g_free(name->file);
	name->file = g_steal_pointer(&file);
}

static gboolean
name_film(
	Run             *run,
	AxisImportName  *name,
	GError         **error
){
	AxisImportFound *film = run->verdict.film;
	g_autofree gchar *ext = axis_import_extension(film->name, strlen(film->name));
	AxisImportNaming naming;
	const gchar *problem = NULL;

	memset(&naming, 0, sizeof(naming));
	naming.rename = run->settings.rename;
	naming.layout = run->settings.layout;
	naming.format = run->settings.format;
	naming.title = run->target->title;
	naming.year = run->target->year;
	naming.tmdb_id = run->target->tmdb_id;
	naming.imdb_id = run->target->imdb_id;
	naming.release = run->grab;
	naming.file = run->verdict.file_release;
	naming.file_name = film->name;
	naming.extension = ext;
	naming.quality = run->verdict.quality;
	naming.proper = run->verdict.proper;
	naming.video_codec = film->video_codec;
	naming.hdr = film->hdr;
	naming.audio_codec = film->audio_codec;
	naming.audio_profile = film->audio_profile;
	naming.audio_channels = film->audio_channels;
	if (!axis_import_names_for(&naming, name, &problem)) {
		g_set_error(error, AXIS_IMPORT_ERROR, AXIS_IMPORT_ERROR_INVALID, "The file cannot be named: %s.",
			problem != NULL ? problem : "no reason");
		return FALSE;
	}
	/* The film's own folder on disk, adopted (movies-existing-folder): its
	 * name as recorded; the file keeps the name Axis gives it.  (Before the
	 * plugins are asked: they are told the folder the file goes into.) */
	if (run->adopted != NULL) {
		g_free(name->folder);
		name->folder = g_strdup(run->adopted);
	}
	name_by_plugin(run, name, ext);
	return TRUE;
}

/* A book's names (the run of a book): "<book_author>/<book_title>/
 * <book_stem>.<ext>", the extension that of its format, in lower case (a
 * KEPUB keeps ".kepub.epub" when its name had it).  A plugin may name the
 * file as for a film. */
static gboolean
name_book(
	Run             *run,
	AxisImportName  *name,
	GError         **error
){
	const AxisImportFound *book = run->verdict.film;
	const AxisImportTarget *target = run->target;
	const gchar *ext = axis_book_format_name(book->book_format);
	gsize length = strlen(book->name);
	AxisImportName shown;

	if (book->book_format == AXIS_BOOK_FORMAT_KEPUB && length > 11 &&
	    g_ascii_strcasecmp(book->name + length - 11, ".kepub.epub") == 0)
		ext = "kepub.epub";
	if (target->book_author == NULL || target->book_title == NULL || target->book_stem == NULL ||
	    !axis_import_name_valid(target->book_author) || !axis_import_name_valid(target->book_title) ||
	    !axis_import_name_valid(target->book_stem) || *ext == '\0') {
		g_set_error_literal(error, AXIS_IMPORT_ERROR, AXIS_IMPORT_ERROR_INVALID, "The file cannot be named: the "
			"book's author or title gives no name a file may have.");
		return FALSE;
	}
	name->folder = g_strdup(target->book_author);
	name->season_folder = g_strdup(target->book_title);
	name->stem = g_strdup(target->book_stem);
	name->file = g_strconcat(target->book_stem, ".", ext, NULL);
	/* The plugins are told the two folders as one. */
	shown = *name;
	shown.folder = g_strconcat(name->folder, "/", name->season_folder, NULL);
	name_by_plugin(run, &shown, ext);
	g_free(shown.folder);
	name->stem = shown.stem;
	name->file = shown.file;
	if (!axis_import_name_valid(name->file)) {
		g_set_error_literal(error, AXIS_IMPORT_ERROR, AXIS_IMPORT_ERROR_INVALID, "The file cannot be named: the "
			"book's name is too long for a file.");
		return FALSE;
	}
	return TRUE;
}

/* A run of a book taken up after its file was given its name: what that
 * file says, read again where it is now (for its record). */
static void
reread_book(Run *run)
{
	AxisBookFormat format;
	struct stat st;
	gint fd;

	if (run->film_name == NULL || run->film_fd < 0)
		return;
	format = axis_book_file_format_of_name(run->film_name, strlen(run->film_name));
	fd = openat(run->film_fd, run->film_name, O_RDONLY | O_NOFOLLOW | O_CLOEXEC | O_NONBLOCK);
	if (fd < 0)
		return;
	if (format != AXIS_BOOK_FORMAT_NONE && fstat(fd, &st) == 0 && S_ISREG(st.st_mode)) {
		run->book_reread = axis_book_file_read_fd(format, fd, (guint64)st.st_size);
		if (run->book_reread->state != AXIS_BOOK_FILE_OK)
			g_clear_pointer(&run->book_reread, axis_book_file_free);
		else
			run->book_reread_sha = axis_import_book_checksum(fd, (guint64)st.st_size);
	}
	close(fd);
}

/* After a run that published the film and died: what it decided, again. */
static gboolean
reload_film(
	Run     *run,
	GError **error
){
	g_autoptr(AxisDbResult) row = NULL;
	g_autofree gchar *id = axis_import_int_text(run->import_id);
	g_autoptr(GString) name = NULL;
	const gchar *params[1];
	const gchar *quality;

	params[0] = id;
	if (!axis_db_pool_exec(run->self->pool, "SELECT f.id, f.dest_dir, f.dest_name, f.dest_inode, f.mode, i.mode_text,"
	        " i.quality, i.quality_text, i.upgrade, array_to_string(f.replaces, ',')"
	        " FROM import_file f JOIN import i ON i.id = f.import_id"
	        " WHERE f.import_id = $1::bigint AND f.role IN ('film', 'book') AND f.step IN ('published', 'swapped')"
	        " LIMIT 1", 1,
	        params, &row, error))
		return FALSE;
	if (axis_db_result_get_n_rows(row) == 0 ||
	    !axis_library_name_decode(axis_db_result_get_text(row, 0, 2), &name)) {
		g_set_error(error, AXIS_IMPORT_ERROR, AXIS_IMPORT_ERROR_INVALID, "The %s's placed file is not recorded as it "
			"should be.", run->book ? "book" : "movie");
		return FALSE;
	}
	axis_db_result_get_int64(row, 0, 0, &run->film_row);
	run->dest_dir = g_strdup(axis_db_result_get_text(row, 0, 1));
	run->film_name = g_strdup(name->str);
	{
		gint64 inode = 0;

		axis_db_result_get_int64(row, 0, 3, &inode);
		run->film_inode = (guint64)inode;
	}
	run->mode = g_strdup(axis_db_result_get_text(row, 0, 4));
	run->mode_text = g_strdup(axis_db_result_get_text(row, 0, 5));
	quality = axis_db_result_get_text(row, 0, 6);
	if (quality == NULL || !axis_quality_from_name(quality, &run->verdict.quality))
		run->verdict.quality = AXIS_QUALITY_UNKNOWN;
	run->verdict.quality_text = g_strdup(axis_db_result_get_text(row, 0, 7));
	run->film_upgrade = g_strcmp0(axis_db_result_get_text(row, 0, 8), "t") == 0;
	g_clear_pointer(&run->film_replaces, g_array_unref);
	if (!axis_db_result_is_null(row, 0, 9))
		run->film_replaces = axis_import_file_ids(axis_db_result_get_text(row, 0, 9));
	{
		g_autofree gchar *ext = axis_import_extension(run->film_name, strlen(run->film_name));

		run->stem = ext != NULL ? g_strndup(run->film_name, strlen(run->film_name) - strlen(ext)) :
			g_strdup(run->film_name);
	}
	run->film_fd = open_dest_dir(run, run->dest_dir, error);
	return run->film_fd >= 0;
}

/* A failure while placing: tried again a few times, then a person asks. */
static gboolean
placing_failed(
	Run          *run,
	GError       *failure,
	GError      **error
){
	g_autofree gchar *text = NULL;
	gboolean ok;

	if (g_error_matches(failure, G_IO_ERROR, G_IO_ERROR_EXISTS) && run->book) {
		text = g_strdup_printf("%s Axis does not replace it, and nothing was written. Move that file away, then retry "
			"the import; or dismiss it.", failure->message);
		ok = block_one(run, "name_taken", FALSE, text, error);
	} else if (g_error_matches(failure, G_IO_ERROR, G_IO_ERROR_EXISTS)) {
		text = g_strdup_printf("A file named as the movie's would be is already in its folder, and it is not the "
			"movie's file Axis knows: Axis does not replace it. Move it away, or import by hand. (%s)", failure->message);
		ok = block_one(run, "name_taken", FALSE, text, error);
	} else if (g_error_matches(failure, G_IO_ERROR, G_IO_ERROR_NOT_SUPPORTED)) {
		text = g_strdup_printf("The new file has the old one's name, and its filesystem cannot swap two names at "
			"once, which an upgrade to the same name needs: %s", failure->message);
		ok = block_one(run, "cannot_swap", FALSE, text, error);
	} else if (failure->domain == AXIS_STORAGE_ERROR && (failure->code == AXIS_STORAGE_ERROR_UNAVAILABLE ||
	           failure->code == AXIS_STORAGE_ERROR_READ_ONLY)) {
		text = g_strdup_printf("A disk went away or became read-only while the file was placed (nothing was "
			"left): %s", failure->message);
		ok = wait_for(run, failure->code == AXIS_STORAGE_ERROR_READ_ONLY ? "volume_read_only" : "volume_offline", text,
			60, FALSE, error);
	} else if (run->attempts + 1 < AXIS_IMPORT_PLACE_ATTEMPTS) {
		text = g_strdup_printf("Placing the file failed and nothing was left: %s Axis tries again.", failure->message);
		ok = wait_for(run, "place_failed", text, PLACE_RETRY_S, TRUE, error);
	} else {
		text = g_strdup_printf("Placing the file failed %d times, and nothing was left: %s", run->attempts + 1,
			failure->message);
		ok = block_one(run, "place_failed", FALSE, text, error);
	}
	g_error_free(failure);
	return ok;
}

/*
 * A book's file is in the library and could not be linked to its book (the
 * run of a book): it is never left running, nor tried for good.  What may
 * pass (a disk or a database that does not answer now, a lock not had) is
 * tried again a few times; anything else (a check of the table, a book no
 * longer managed, a book that has a file already) blocks the import for a
 * person at once, naming the book and where its file is.  Nothing is
 * deleted or moved back: a retry links the file where it is.
 */
static gboolean
link_failed(
	Run          *run,
	const GError *failure,
	GError      **error
){
	g_autofree gchar *file_stored = stored_of(run->film_name);
	g_autofree gchar *rel = g_strconcat(run->dest_dir, "/", file_stored, NULL);
	g_autofree gchar *shown = axis_library_name_display(rel);
	g_autofree gchar *text = NULL;
	gboolean passing = error_transient(failure) || storage_gone(failure) || axis_db_error_is_retryable(failure) ||
		axis_db_error_is_unknown_outcome(failure) || g_error_matches(failure, AXIS_DB_ERROR, AXIS_DB_ERROR_CONNECT);

	text = g_strdup_printf("The file of %s is in the library folder %s at %s, and Axis could not record it as the "
		"book's file: %s. Nothing was deleted, and the file stays where it is.", run->target->label != NULL ?
		run->target->label : "the book", run->root->name, shown, failure->message);
	if (passing && run->attempts + 1 < AXIS_IMPORT_PLACE_ATTEMPTS) {
		g_autofree gchar *more = g_strdup_printf("%s Axis tries again in a minute (%d of %d tries).", text,
			run->attempts + 1, AXIS_IMPORT_PLACE_ATTEMPTS);

		return wait_for(run, "link_failed", more, PLACE_RETRY_S, TRUE, error);
	}
	{
		g_autofree gchar *blocked = g_strdup_printf("%s Put right what stops it, then retry the import, which records "
			"the file where it is; or dismiss the import, and the file stays in the library.", text);

		return block_one(run, "link_failed", FALSE, blocked, error);
	}
}

/*
 * The run of a book, once it holds the book (set_owner()): what the book
 * has in the library is read again (its owner's resolve()), since the run
 * read it before another import of the book could have filed one, so that
 * the decision that a book that has a file takes no other is made on what
 * is so now.  A book no longer managed blocks the import.  *@go: carry on.
 */
static gboolean
existing_again(
	Run       *run,
	gboolean  *go,
	GError   **error
){
	g_autoptr(AxisImportTarget) again = NULL;
	g_autofree gchar *problem = NULL;
	AxisDbConn *conn;
	GPtrArray *swap;
	gboolean ok;

	*go = FALSE;
	conn = axis_db_pool_acquire(run->self->pool, error);
	if (conn == NULL)
		return FALSE;
	ok = run->owner->info->resolve(run->owner->data, conn, run->download_id, run->owner_id, &again, &problem, error);
	axis_db_pool_release(run->self->pool, conn);
	if (!ok)
		return FALSE;
	if (again == NULL)
		return block_one(run, "no_title", FALSE, problem != NULL ? problem : "The title this download was for is not "
			"managed any more.", error);
	swap = run->target->existing;
	run->target->existing = again->existing;
	again->existing = swap;
	/* (And its hand-overs, stage 2.) */
	g_free(run->target->book_handed);
	run->target->book_handed = g_steal_pointer(&again->book_handed);
	run->target->book_handed_taken = again->book_handed_taken;
	*go = TRUE;
	return TRUE;
}

/* ── Imports file by file ───────────────────────────────────────── */

/*
 * An owner that answers match() (a series): every video file of the
 * download is imported for itself, with what the owner says it holds (its
 * episodes), into its own folder (the series' folder, the season's folder)
 * under its own name, decided against the files of its own episodes.  Each
 * goes through the very steps a film's file does (place_one(): the
 * temporary dot-name recorded first, the link or the verified copy, the
 * publish that never replaces, the swap for an upgrade to the same name),
 * is linked in its own transaction, retires the files it replaces, and
 * takes its own subtitles.
 *
 * A file that fails is noted on its row and the next is placed: what was
 * imported stays, recorded, and the failed file's episodes are left as they
 * were.  It is tried again with the import a few times (place_failed), then
 * the import ends 'partial' (partly imported), with the reason on the file
 * and "retry" to take it up again.  A volume that goes away or becomes
 * read-only stops the run (the import waits).  A run taken up again (after
 * a crash, a wait or a retry) keeps the rows an earlier run recorded:
 * recover() has settled their files on disk, a file linked already is done,
 * one published but not linked is linked now, and only the others are
 * placed: each file is imported once.
 */

static gboolean read_source(Run *run, gboolean *go, gboolean *tool_missing, GError **error);

/* The files of @plan's unit an earlier run of it may retire: with the file
 * assigned by hand, only those the person ticked for it (a file that is on
 * the episode now and was not ticked stays).  A new list; its files are
 * borrowed. */
static GPtrArray *
retirable(
	Run            *run,
	AxisImportPlan *plan
){
	GPtrArray *out = g_ptr_array_new();
	guint i;
	guint a;
	guint k;

	for (i = 0; plan->unit->existing != NULL && i < plan->unit->existing->len; i++) {
		gpointer e = g_ptr_array_index(plan->unit->existing, i);
		gint64 id = ((const AxisImportExisting *)e)->library_file_id;
		gboolean ticked = !plan->unit->by_hand;

		for (a = 0; !ticked && run->assigned != NULL && a < run->assigned->len; a++) {
			const AxisImportAssigned *hand = g_ptr_array_index(run->assigned, a);

			if (hand->position != plan->found->position || g_strcmp0(hand->path, plan->found->path) != 0)
				continue;
			for (k = 0; hand->replaces != NULL && k < hand->replaces->len; k++)
				ticked = ticked || g_array_index(hand->replaces, gint64, k) == id;
		}
		if (ticked)
			g_ptr_array_add(out, e);
	}
	return out;
}

static Placed *
placed_by_id(
	GPtrArray *placed,
	gint64     row
){
	guint i;

	for (i = 0; placed != NULL && i < placed->len; i++) {
		Placed *p = g_ptr_array_index(placed, i);

		if (p->id == row)
			return p;
	}
	return NULL;
}

static gboolean
note_row(
	Run          *run,
	gint64        row,
	const gchar  *text
){
	g_autofree gchar *id = axis_import_int_text(row);
	g_autofree gchar *cut = axis_import_text_cut(text, 1000);
	const gchar *params[2];

	params[0] = id;
	params[1] = cut;
	return axis_db_pool_exec(run->self->pool, "UPDATE import_file SET note = $2 WHERE id = $1::bigint", 2, params,
		NULL, NULL);
}

/* What the files are decided to be; %TRUE with *@go %FALSE when the import
 * waits or is blocked (recorded). */
static gboolean album_refused(Run *run, GError **error);
static gboolean album_left(Run *run, gboolean settled, GError **error);
static gboolean replace_not_done(Run *run, const gchar *why, GError **error);
static gboolean album_resumed_end(Run *run, GError **error);
static gboolean disc_go(Run *run, gint disc_index, guint title, gboolean *placed, GError **error);
static gboolean disc_next_unplaced(Run *run, gint *disc_index, guint *title, gboolean *gone);
static gboolean program_after_decision(Run *run, gboolean blocked, const gchar *code, gboolean resume,
	gboolean *ended, GError **error);

static gboolean
decide_units(
	Run       *run,
	gboolean  *go,
	GError   **error
){
	guint round;

	*go = FALSE;
	/* Twice at most, as a film's (a DVD title placed by the first round is
	 * looked at by the second). */
	for (round = 0; round < 2; round++) {
	g_autoptr(GPtrArray) placed = NULL;
	AxisImportExpect expect;
	gboolean tool_missing = FALSE;
	gboolean resume = FALSE;
	gboolean disc_placed = FALSE;
	gboolean gone = FALSE;
	gint disc_index = -1;
	guint disc_title = 0;
	guint i;

	*go = FALSE;
	axis_import_units_verdict_clear(&run->units);
	g_clear_pointer(&run->kept, g_hash_table_unref);
	if (!read_source(run, go, &tool_missing, error))
		return FALSE;
	if (!*go)
		return TRUE;
	*go = FALSE;
	/* Taken up again: what an earlier run recorded stands. */
	placed = load_placed(run, error);
	if (placed == NULL)
		return FALSE;
	run->kept = g_hash_table_new_full(g_str_hash, g_str_equal, g_free, NULL);
	for (i = 0; i < placed->len; i++) {
		Placed *p = g_ptr_array_index(placed, i);

		if (p->step != NULL || p->library_file_id > 0)
			resume = TRUE;
		/* Kept is what a run really placed: with files assigned by hand, a
		 * file given the role and not placed is decided again, by its row. */
		if ((g_strcmp0(p->role, "episode") == 0 || g_strcmp0(p->role, "track") == 0) && p->path != NULL &&
		    (run->assigned == NULL || p->library_file_id > 0))
			g_hash_table_add(run->kept, g_strdup(p->path));
	}
	if (!resume)
		g_hash_table_remove_all(run->kept);
	/* Taken up again after files were moved out of the download: those are
	 * taken from their rows, and every file keeps its first walk's place. */
	if (resume && !align_found(run, FALSE, error))
		return FALSE;
	memset(&expect, 0, sizeof(expect));
	expect.target = run->target;
	expect.owner = run->owner->info;
	expect.owner_data = run->owner->data;
	expect.settings = &run->settings;
	expect.grab = run->grab;
	expect.grab_size = -1;
	expect.protocol = run->protocol_known ? run->protocol : AXIS_DOWNLOAD_TORRENT;
	expect.chosen = -1;
	expect.overrides = run->overrides;
	expect.probe_tool_missing = tool_missing;
	expect.now_us = g_get_real_time();
	expect.kept = resume ? run->kept : NULL;
	expect.assigned = run->assigned;
	expect.discs = run->discs;
	expect.disc_rows = run->disc_rows;
	if (run->album)
		axis_import_album_decide(&expect, run->found, &run->units);
	else
		axis_import_decide_units(&expect, run->found, resume ? AXIS_IMPORT_PROBE_ATTEMPTS : run->attempts, &run->units);
	/* An album its owner refused (nothing of it placed by an earlier run):
	 * the import ends so, and the follow-up gives up on the release. */
	if (run->units.refused && !resume) {
		if (!store_found(run, error))
			return FALSE;
		return album_refused(run, error);
	}
	/* An album with nothing to file from the download (every song of it
	 * there already): the import ends, so that no later import of the album
	 * waits for it; the download stays with its client. */
	if (run->album && !resume && run->units.blocked && g_strcmp0(run->units.code, "nothing_wanted") == 0) {
		if (!store_found(run, error))
			return FALSE;
		return album_left(run, FALSE, error);
	}
	/* An album taken up again that its owner would refuse now, or that has
	 * nothing more to file: what an earlier run filed stays, and the import
	 * ends partly imported; the release is never refused for it. */
	if (run->album && resume && (run->units.refused || (run->units.blocked &&
	    g_strcmp0(run->units.code, "nothing_wanted") == 0)))
		return album_resumed_end(run, error);
	{
		gboolean ended = FALSE;

		if (!program_after_decision(run, run->units.blocked, run->units.code, resume, &ended, error))
			return FALSE;
		if (ended)
			return TRUE;
	}
	if (!resume) {
		if (waits_for_assignment(run))
			nothing_accepted(run);
		if (!store_found(run, error))
			return FALSE;
	} else {
		g_autofree gchar *id = axis_import_int_text(run->import_id);
		const gchar *params[1];

		/* The rows stand; what this run takes that they did not say is
		 * written onto them. */
		params[0] = id;
		{
			g_autoptr(AxisDbResult) all = NULL;

			if (!axis_db_pool_exec(run->self->pool, "SELECT id, path, role FROM import_file WHERE import_id = $1::bigint",
			        1, params, &all, error))
				return FALSE;
			for (i = 0; i < run->found->len; i++) {
				AxisImportFound *f = g_ptr_array_index(run->found, i);
				guint r;

				for (r = 0; r < axis_db_result_get_n_rows(all); r++) {
					if (g_strcmp0(axis_db_result_get_text(all, r, 1), f->path) != 0)
						continue;
					axis_db_result_get_int64(all, r, 0, &f->row_id);
					if (f->role != NULL && g_strcmp0(axis_db_result_get_text(all, r, 2), f->role) != 0) {
						g_autofree gchar *row = axis_import_int_text(f->row_id);
						g_autofree gchar *reasons = axis_import_reasons_to_json(f->reasons);
						const gchar *more[4];

						more[0] = row;
						more[1] = f->role;
						more[2] = f->accepted ? "true" : "false";
						more[3] = reasons;
						if (!axis_db_pool_exec(run->self->pool, "UPDATE import_file SET role = $2, accepted = $3::boolean,"
						        " reasons = $4::jsonb WHERE id = $1::bigint AND library_file_id IS NULL", 4, more, NULL,
						        error))
							return FALSE;
					}
				}
			}
		}
	}
	if (!step(run, "decided", 0, error))
		return FALSE;
	/* The titles a person chose from a series' DVD, one after another, before
	 * anything else of the import (dvd-disc-folders). */
	if (!resume && disc_next_unplaced(run, &disc_index, &disc_title, &gone)) {
		if (gone)
			return block_one(run, "disc_choose", FALSE, "A DVD title was chosen from a disc folder that is not in the "
				"download any more: choose again, or dismiss the import.", error);
		if (!disc_go(run, disc_index, disc_title, &disc_placed, error))
			return FALSE;
		if (disc_placed && round == 0)
			continue;
		if (disc_placed)
			return wait_for(run, "disc_assembled", "A DVD title is assembled and in the download; the import looks "
				"again.", 0, FALSE, error);
		return TRUE;
	}
	if (waits_for_assignment(run))
		return block_waiting(run, error);
	if (run->units.blocked)
		return block_with(run, run->units.code, run->units.summary, run->units.blockers, error);
	if (run->units.retry_probe)
		return wait_for(run, run->units.code, run->units.summary, (gint64)PROBE_RETRY_S * (run->attempts + 1), TRUE,
			error);
	/* (Refused, of an album taken up again: album_resumed_end() above.) */
	if (run->units.refused)
		return block_one(run, "refused", FALSE, run->units.summary, error);
	/* What the album's match was, in its record. */
	if (run->units.record != NULL)
		note(run, "%s", run->units.record);
	*go = TRUE;
	return TRUE;
	}
	return TRUE;
}

/* The folder of @season in the folder used (bytes), or %NULL: the one an
 * earlier run of the import put that season's files in, else the one the
 * owner found for it there. */
static gchar *
adopted_season(
	Run  *run,
	gint  season
){
	const GPtrArray *seasons = run->target->folder_seasons;
	const gchar *earlier = run->season_dirs != NULL ? g_hash_table_lookup(run->season_dirs,
		GINT_TO_POINTER(season + 1)) : NULL;
	gchar *bytes = NULL;
	guint i;

	if (earlier != NULL && axis_import_folder_name_problem(earlier, &bytes) == NULL)
		return bytes;
	for (i = 0; run->adopted_seasons && seasons != NULL && i < seasons->len; i++) {
		const AxisImportSeasonFolder *folder = g_ptr_array_index(seasons, i);

		if (folder->season != season || folder->stored == NULL)
			continue;
		axis_import_folder_name_problem(folder->stored, &bytes);
		return bytes;
	}
	return NULL;
}

static gboolean
name_unit(
	Run             *run,
	AxisImportPlan  *plan,
	AxisImportName  *name,
	GError         **error
){
	AxisImportFound *f = plan->found;
	g_autofree gchar *ext = axis_import_extension(f->name, strlen(f->name));
	AxisImportNaming naming;
	const gchar *problem = NULL;

	/* An album's track: at the names its owner made (axis-import-album.c),
	 * each one name, checked once more here; the artist's folder may be one
	 * below another ("Rock/Bo Sample", where a person keeps the album), each
	 * of its names checked so. */
	if (run->album) {
		const AxisImportUnit *u = plan->unit;
		g_auto(GStrv) artist = u->album_artist != NULL ? g_strsplit(u->album_artist, "/", -1) : NULL;
		const gchar *parts[4];
		guint i;

		parts[0] = u->album_artist;
		parts[1] = u->album_folder;
		parts[2] = u->album_disc;
		parts[3] = u->album_file;
		for (i = 0; i < G_N_ELEMENTS(parts); i++) {
			if (i == 2 && parts[i] == NULL)
				continue;
			if (parts[i] == NULL || parts[i][0] == '\0' || (i > 0 && strchr(parts[i], '/') != NULL) ||
			    strcmp(parts[i], ".") == 0 || strcmp(parts[i], "..") == 0 || strlen(parts[i]) > (i == 0 ? 1024 : 255)) {
				g_set_error(error, AXIS_IMPORT_ERROR, AXIS_IMPORT_ERROR_INVALID, "The file cannot be named: a part of "
					"its name is not one name.");
				return FALSE;
			}
		}
		for (i = 0; artist != NULL && artist[i] != NULL; i++) {
			if (artist[i][0] == '\0' || strcmp(artist[i], ".") == 0 || strcmp(artist[i], "..") == 0 ||
			    strlen(artist[i]) > 255) {
				g_set_error(error, AXIS_IMPORT_ERROR, AXIS_IMPORT_ERROR_INVALID, "The file cannot be named: a part of "
					"its name is not one name.");
				return FALSE;
			}
		}
		name->folder = g_strdup(u->album_artist);
		name->season_folder = u->album_disc != NULL ? g_strconcat(u->album_folder, "/", u->album_disc, NULL) :
			g_strdup(u->album_folder);
		name->file = g_strdup(u->album_file);
		{
			const gchar *dot = strrchr(u->album_file, '.');

			name->stem = dot != NULL && dot != u->album_file ? g_strndup(u->album_file,
				(gsize)(dot - u->album_file)) : g_strdup(u->album_file);
		}
		return TRUE;
	}

	memset(&naming, 0, sizeof(naming));
	naming.rename = run->settings.rename;
	naming.layout = run->settings.layout;
	naming.format = run->settings.format;
	naming.title = run->target->title;
	naming.year = run->target->year;
	naming.tmdb_id = run->target->tmdb_id;
	naming.imdb_id = run->target->imdb_id;
	/* The file's own fields name it (a pack's release name is the pack's). */
	naming.release = plan->fields;
	naming.file = plan->file_release;
	naming.file_name = f->name;
	naming.extension = ext;
	naming.quality = plan->quality;
	naming.proper = plan->proper;
	naming.video_codec = f->video_codec;
	naming.hdr = f->hdr;
	naming.audio_codec = f->audio_codec;
	naming.audio_profile = f->audio_profile;
	naming.audio_channels = f->audio_channels;
	naming.episode = TRUE;
	naming.tvdb_id = run->target->tvdb_id;
	naming.season = plan->unit->season;
	naming.episodes = plan->unit->episodes;
	naming.n_episodes = plan->unit->n_episodes;
	naming.episode_title = plan->unit->episode_title;
	naming.air_date = plan->unit->air_date;
	if (!axis_import_names_for(&naming, name, &problem)) {
		g_set_error(error, AXIS_IMPORT_ERROR, AXIS_IMPORT_ERROR_INVALID, "The file cannot be named: %s.",
			problem != NULL ? problem : "no reason");
		return FALSE;
	}
	/* The series' own folder on disk, adopted: its name as recorded, and the
	 * folder in it that holds the season, if one does; the file keeps the
	 * name Axis gives it. */
	if (run->adopted != NULL) {
		g_autofree gchar *season = adopted_season(run, plan->unit->season);

		g_free(name->folder);
		name->folder = g_strdup(run->adopted);
		if (season != NULL) {
			g_free(name->season_folder);
			name->season_folder = g_steal_pointer(&season);
		}
	}
	return TRUE;
}

/* The existing file an upgrade to the same name replaces, if one does. */
static const AxisImportExisting *
same_name_in(
	GPtrArray   *replace,
	gint64       root_id,
	const gchar *rel_stored
){
	guint i;

	for (i = 0; replace != NULL && i < replace->len; i++) {
		const AxisImportExisting *e = g_ptr_array_index(replace, i);

		if (e->root_id == root_id && g_strcmp0(e->rel_path, rel_stored) == 0)
			return e;
	}
	return NULL;
}

/* Whether the old file @same of an album that is replaced has its name in the
 * recycle folder from an earlier run of this import, which died before the
 * new file took its place: that name serves, and no second one is made. */
static gboolean
linked_before(
	Run                       *run,
	const AxisImportExisting  *same,
	const gchar               *original,
	gboolean                  *linked,
	GError                   **error
){
	g_autoptr(AxisDbResult) rows = NULL;
	g_autofree gchar *id = axis_import_int_text(run->import_id);
	g_autofree gchar *volume = axis_import_int_text(run->root->volume_id);
	g_autofree gchar *inode = axis_import_int_text(same->inode);
	const gchar *params[4];
	guint i;

	*linked = FALSE;
	params[0] = id;
	params[1] = volume;
	params[2] = inode;
	params[3] = original;
	if (!axis_db_pool_exec(run->self->pool, "SELECT recycle_path FROM import_recycle WHERE import_id = $1::bigint"
	        " AND volume_id = $2::bigint AND inode = $3::bigint AND original_path = $4 AND state = 'kept'"
	        " AND recycle_path IS NOT NULL ORDER BY id", 4, params, &rows, error))
		return FALSE;
	for (i = 0; i < axis_db_result_get_n_rows(rows) && !*linked; i++) {
		g_auto(GStrv) parts = stored_parts(axis_db_result_get_text(rows, i, 0));
		gboolean unknown = FALSE;

		*linked = parts != NULL && g_strv_length(parts) > 0 &&
			place_holds(run->dest, parts, g_strv_length(parts), same->inode, &unknown);
	}
	return TRUE;
}

/* The old file @same, @name of the folder @dir, given its name in the recycle
 * folder, so that it is never without one when the new file takes its name. */
static gboolean
link_old(
	Run                       *run,
	gint                       dir,
	const gchar               *name,
	const gchar               *rel,
	const AxisImportExisting  *same,
	GError                   **error
){
	g_auto(GStrv) where = recycle_where(run->root->rel_path, rel);
	g_autofree gchar *original = original_stored(run->root->rel_path, rel);
	g_autofree gchar *recycle_name = NULL;
	g_autofree gchar *path = NULL;
	gint64 recycle = 0;
	Kept k;

	if (run->replacing) {
		gboolean linked = FALSE;

		if (!linked_before(run, same, original, &linked, error))
			return FALSE;
		if (linked) {
			run->recycled++;
			return TRUE;
		}
	}
	if (where == NULL) {
		g_set_error_literal(error, AXIS_IMPORT_ERROR, AXIS_IMPORT_ERROR_INVALID, "A recorded path is not valid.");
		return FALSE;
	}
	if (!recycle_row(run, run->root->volume_id, original, same->inode, same->size, "linked", &recycle, error))
		return FALSE;
	if (!axis_volume_write_retire(run->dest, dir, name, (guint64)same->inode, (const gchar *const *)where,
	        run->settings.dir_mode, AXIS_VOLUME_RETIRE_LINK, &recycle_name, error)) {
		recycle_forget(run, recycle, NULL);
		return FALSE;
	}
	path = recycle_stored(where, recycle_name);
	memset(&k, 0, sizeof(k));
	k.run = run;
	k.row = recycle;
	k.path = path;
	/* Not recorded: its row stays 'moving', and the next run's
	 * recover_recycled() finds the name. */
	if (!record_kept(&k, error))
		return FALSE;
	run->recycled++;
	return TRUE;
}

/* One file placed in the season's folder (made when needed); *@dir: that
 * folder, open; *@dest_dir: its stored form.  On failure the library is as
 * it was for this file.  With @staged (nullable; an album that is replaced)
 * the file has its temporary name only, and nothing of the library was
 * touched. */
static gboolean
place_unit(
	Run                   *run,
	AxisImportPlan        *plan,
	const AxisImportName  *name,
	Staged                *staged,
	gint                  *dir,
	gchar                **dest_dir,
	guint64               *inode,
	GError               **error
){
	AxisImportFound *f = plan->found;
	g_autofree gchar *rel = NULL;
	g_autofree gchar *checksum = NULL;
	g_autofree gchar *series_stored = NULL;
	g_autofree gchar *season_stored = NULL;
	const AxisImportExisting *same;
	gint series_fd = -1;
	gint season_fd = -1;
	GError *local = NULL;

	*dir = -1;
	*dest_dir = NULL;
	*inode = 0;
	if (run->album && plan->unit->album_beside) {
		/* (Stage 4.)  A person's own folder, which a person said to file
		 * beside: opened as it is, below the root without following a link
		 * and on its disk, never made, nor a folder on the way; only a disc's
		 * folder in it may be made. */
		g_auto(GStrv) names = g_strsplit(name->folder, "/", -1);
		g_auto(GStrv) parts = g_strsplit(name->season_folder, "/", 2);
		g_autoptr(GPtrArray) path = g_ptr_array_new();
		g_autofree gchar *album_stored = NULL;
		g_autofree gchar *disc_stored = NULL;
		GString *stored = g_string_new(NULL);
		gint album_fd;
		guint k;

		for (k = 0; names[k] != NULL; k++) {
			g_autofree gchar *one = stored_of(names[k]);

			if (k > 0)
				g_string_append_c(stored, '/');
			g_string_append(stored, one);
			g_ptr_array_add(path, names[k]);
		}
		series_stored = g_string_free(stored, FALSE);
		g_ptr_array_add(path, parts[0]);
		g_ptr_array_add(path, NULL);
		album_fd = open_below(run->root_fd, (gchar **)path->pdata, path->len - 1,
			axis_volume_guard_get_dev(run->dest), &local);
		if (album_fd < 0)
			goto fail;
		album_stored = stored_of(parts[0]);
		if (parts[1] != NULL) {
			season_fd = folder(run, album_fd, parts[1], &disc_stored, &local);
			close(album_fd);
			if (season_fd < 0)
				goto fail;
			season_stored = g_strconcat(album_stored, "/", disc_stored, NULL);
		} else {
			season_fd = album_fd;
			season_stored = g_steal_pointer(&album_stored);
		}
	} else if (run->album && strchr(name->folder, '/') != NULL) {
		/* (An album's artist's folder below another: each name in turn.) */
		g_auto(GStrv) names = g_strsplit(name->folder, "/", -1);
		GString *stored = g_string_new(NULL);
		guint k;

		series_fd = run->root_fd;
		for (k = 0; names[k] != NULL; k++) {
			g_autofree gchar *one = NULL;
			gint next = folder(run, series_fd, names[k], &one, &local);

			if (series_fd != run->root_fd)
				close(series_fd);
			series_fd = next;
			if (series_fd < 0)
				break;
			if (k > 0)
				g_string_append_c(stored, '/');
			g_string_append(stored, one);
		}
		series_stored = g_string_free(stored, FALSE);
	} else {
		series_fd = folder(run, run->root_fd, name->folder, &series_stored, &local);
	}
	if (season_fd >= 0) {
		/* (Beside a person's songs: opened above.) */
	} else if (series_fd < 0) {
		goto fail;
	} else if (run->album) {
		/* An album's: its folder in the artist's, and the disc's in that
		 * (each one name: name_unit()). */
		g_auto(GStrv) parts = g_strsplit(name->season_folder, "/", 2);
		g_autofree gchar *album_stored = NULL;
		g_autofree gchar *disc_stored = NULL;
		gint album_fd = folder(run, series_fd, parts[0], &album_stored, &local);

		close(series_fd);
		if (album_fd < 0)
			goto fail;
		if (parts[1] != NULL) {
			season_fd = folder(run, album_fd, parts[1], &disc_stored, &local);
			close(album_fd);
			if (season_fd < 0)
				goto fail;
			season_stored = g_strconcat(album_stored, "/", disc_stored, NULL);
		} else {
			season_fd = album_fd;
			season_stored = g_steal_pointer(&album_stored);
		}
	} else {
		season_fd = folder(run, series_fd, name->season_folder, &season_stored, &local);
		close(series_fd);
		if (season_fd < 0)
			goto fail;
	}
	{
		g_autofree gchar *file_stored = stored_of(name->file);

		*dest_dir = g_strconcat(series_stored, "/", season_stored, NULL);
		rel = g_strconcat(*dest_dir, "/", file_stored, NULL);
	}
	/* An album's song is never filed beside a file of its name in other
	 * letters or another Unicode form: a player, or a share that ignores
	 * case, takes the two for one. */
	if (run->album) {
		g_autofree gchar *other = axis_volume_write_folded_entry(season_fd, name->file);

		if (other != NULL) {
			g_autofree gchar *shown = g_utf8_make_valid(other, -1);

			g_set_error(&local, G_IO_ERROR, G_IO_ERROR_EXISTS, "%s is in its folder, the same name in other letters "
				"or another Unicode form", shown);
			goto fail;
		}
	}
	if (!step(run, "folder", f->row_id, &local))
		goto fail;
	same = same_name_in(plan->unit->existing, run->root->id, rel);
	if (same != NULL && same->also != NULL) {
		/* The file of that name also holds an episode this import does not
		 * place: never swapped away (see retire_list()). */
		g_set_error(&local, AXIS_IMPORT_ERROR, AXIS_IMPORT_ERROR_REFUSED, "a file of that name is in its folder "
			"already, and it also holds %s, which this import does not place: Axis does not replace it, as that would "
			"take it from there too", same->also);
		goto fail;
	}
	/* An upgrade to the same name: the old file gets its name in the recycle
	 * folder first, so that it is never without one. */
	if (same != NULL && staged == NULL && !link_old(run, season_fd, name->file, rel, same, &local))
		goto fail;
	/* (An album that is replaced: a file of the name that no one said may go
	 * is found before anything of the album goes.) */
	if (staged != NULL) {
		struct stat st;

		if (same == NULL && fstatat(season_fd, name->file, &st, AT_SYMLINK_NOFOLLOW) == 0) {
			g_autofree gchar *shown = g_utf8_make_valid(name->file, -1);

			g_set_error(&local, G_IO_ERROR, G_IO_ERROR_EXISTS, "%s is in its folder already, and it is not the file "
				"that this one replaces", shown);
			goto fail;
		}
		staged->same = same;
		staged->name = g_strdup(name->file);
		staged->dest_dir = g_strdup(*dest_dir);
	}
	if (!place_one(run, f, f->row_id, season_fd, *dest_dir, name->file, same != NULL ? (guint64)same->inode : 0,
	        run->album && plan->unit != NULL && plan->unit->album_tags && run->owner != NULL &&
	        run->owner->info->album_tag != NULL ? plan->unit : NULL, staged, inode, &checksum, &local))
		goto fail;
	if (run->report != NULL && staged == NULL)
		run->report->placed++;
	*dir = season_fd;
	return TRUE;

fail:
	if (season_fd >= 0)
		close(season_fd);
	g_clear_pointer(dest_dir, g_free);
	if (!run->crashed)
		undo_folders(run);
	g_propagate_error(error, local);
	return FALSE;
}

/* A file that waits under its temporary name (place_unit() with @staged)
 * given its name: the old file of that very name has one in the recycle
 * folder first.  Another name of the old file is retired once the new one is
 * the song's (retire_list()). */
static gboolean
commit_unit(
	Run           *run,
	const Staged  *staged,
	GError       **error
){
	gboolean synced = TRUE;
	gboolean swapped = FALSE;

	if (!step(run, "replacing", staged->row, error))
		return FALSE;
	if (staged->same != NULL) {
		g_autofree gchar *stored = stored_of(staged->name);
		g_autofree gchar *rel = g_strconcat(staged->dest_dir, "/", stored, NULL);

		if (!link_old(run, staged->dir, staged->name, rel, staged->same, error) ||
		    !step(run, "old_linked", staged->row, error))
			return FALSE;
	}
	if (!give_name(run, staged->row, staged->dir, staged->temp, staged->ino, staged->name, staged->same != NULL ?
	        (guint64)staged->same->inode : 0, &synced, &swapped, error) ||
	    !step(run, "named", staged->row, error) ||
	    !record_named(run, staged->row, staged->dest_dir, staged->mode, staged->ino, synced, staged->checksum, error))
		return FALSE;
	if (run->report != NULL)
		run->report->placed++;
	return step(run, "published", staged->row, error);
}

/* One placed file recorded: the index, the owner's links to its episodes,
 * the import's mode and folder. */
static gboolean
link_unit(
	Run             *run,
	AxisImportPlan  *plan,
	gint             dir,
	const gchar     *dest_dir,
	const gchar     *file_name,
	gint64          *library_id,
	GError         **error
){
	g_autofree gchar *file_stored = stored_of(file_name);
	g_autofree gchar *rel = g_strconcat(dest_dir, "/", file_stored, NULL);
	g_autofree gchar *id = axis_import_int_text(run->import_id);
	g_autofree gchar *row = axis_import_int_text(plan->found->row_id);
	g_autofree gchar *root = axis_import_int_text(run->root->id);
	g_autofree gchar *volume = axis_import_int_text(run->root->volume_id);
	g_autofree gchar *series_dir = NULL;
	g_autoptr(AxisDbResult) tags = NULL;
	const gchar *params[9];
	Linking l;

	{
		const gchar *slash = strchr(dest_dir, '/');

		/* (An album's: the artist's folder and the album's in it.) */
		if (run->album && slash != NULL && strchr(slash + 1, '/') != NULL)
			slash = strchr(slash + 1, '/');
		else if (run->album)
			slash = NULL;
		series_dir = slash != NULL ? g_strndup(dest_dir, (gsize)(slash - dest_dir)) : g_strdup(dest_dir);
	}
	*library_id = 0;
	memset(&l, 0, sizeof(l));
	l.run = run;
	l.dir = dir;
	l.name = file_name;
	l.rel = rel;
	l.row = row;
	l.disc_row = plan->found != NULL && plan->found->assembled ? plan->found->disc_row : 0;
	l.linked.import_id = run->import_id;
	l.linked.quality = plan->quality;
	l.linked.quality_text = plan->quality_text;
	l.linked.release_name = run->target->grab_release != NULL ? run->target->grab_release : run->release_name;
	l.linked.mode = run->mode;
	l.linked.upgrade = plan->upgrade;
	l.linked.user = run->override_by != NULL ? run->override_by : run->requested_by;
	l.linked.unit = plan->unit;
	/* Assigned by hand: the link is that person's, and kept. */
	if (plan->assigned) {
		l.linked.hand_how = "assigned";
		l.linked.hand_by = run->assigned_by;
	}
	/* An album's track: whether the file placed is the one its owner wrote
	 * with tags, as its row records it (also for a run taken up again). */
	if (run->album && plan->unit != NULL && plan->unit->album_tags) {
		const gchar *more[1];

		more[0] = row;
		if (!axis_db_pool_exec(run->self->pool, "SELECT tagged, untagged FROM import_file WHERE id = $1::bigint", 1,
		        more, &tags, error))
			return FALSE;
		if (axis_db_result_get_n_rows(tags) == 1) {
			axis_db_result_get_boolean(tags, 0, 0, &l.linked.tagged);
			l.linked.untagged = axis_db_result_get_text(tags, 0, 1);
		}
	}
	params[0] = id;
	params[1] = run->mode;
	params[2] = run->mode_text;
	params[3] = axis_quality_name(plan->quality);
	params[4] = plan->quality_text;
	params[5] = plan->upgrade ? "true" : "false";
	params[6] = series_dir;
	params[7] = root;
	params[8] = volume;
	/* The import's own quality is its first file's; upgrade when any is. */
	l.import_sql = "UPDATE import SET mode = $2, mode_text = $3, quality = coalesce(quality, $4),"
		" quality_text = coalesce(quality_text, $5), upgrade = upgrade OR $6::boolean, dest_dir = $7,"
		" root_id = $8::bigint, dest_volume_id = $9::bigint, updated_at = now() WHERE id = $1::bigint";
	l.import_params = params;
	if (!axis_db_pool_record(run->self->pool, "recording an imported file", linking_work, linking_there, &l, error))
		return FALSE;
	*library_id = l.library_id;
	{
		g_autoptr(GError) local = NULL;

		if (!axis_probe_request_file(run->self->probe, *library_id, NULL, &local))
			g_debug("import %" G_GINT64_FORMAT ": the probe of the new file was not queued: %s", run->import_id,
				local->message);
	}
	return step(run, "linked", plan->found->row_id, error);
}

/* The subtitles of one placed file, beside it, each by itself. */
static gboolean
place_unit_subtitles(
	Run             *run,
	AxisImportPlan  *plan,
	gint             dir,
	const gchar     *dest_dir,
	const gchar     *file_name,
	GPtrArray       *placed,
	GError         **error
){
	g_autoptr(GPtrArray) names = g_ptr_array_new_with_free_func(g_free);
	g_autofree gchar *ext = axis_import_extension(file_name, strlen(file_name));
	g_autofree gchar *stem = ext != NULL ? g_strndup(file_name, strlen(file_name) - strlen(ext)) :
		g_strdup(file_name);
	guint i;

	g_ptr_array_add(names, g_strdup(file_name));
	for (i = 0; i < run->found->len; i++) {
		AxisImportFound *f = g_ptr_array_index(run->found, i);
		g_autofree gchar *name = NULL;
		g_autofree gchar *checksum = NULL;
		AxisImportSubtitle subtitle;
		Placed *p;
		guint number = 0;
		guint64 inode = 0;
		gboolean was_stranded;
		gint copy;
		GError *local = NULL;

		if (g_strcmp0(f->role, "subtitle") != 0 || !f->accepted || f->unit_of != plan->found->position ||
		    f->row_id <= 0)
			continue;
		p = placed_by_id(placed, f->row_id);
		if (p != NULL && (g_strcmp0(p->step, "published") == 0 || p->library_file_id > 0))
			continue;
		axis_import_subtitle_read(f->name, strlen(f->name), &subtitle);
		do {
			g_free(name);
			name = axis_import_subtitle_name(stem, &subtitle, number);
			number = number == 0 ? 2 : number + 1;
		} while (name_taken(names, name) && number < 100);
		g_ptr_array_add(names, g_strdup(name));
		copy = fcntl(dir, F_DUPFD_CLOEXEC, 0);
		if (copy < 0)
			continue;
		was_stranded = run->stranded;
		if (!place_one(run, f, f->row_id, copy, dest_dir, name, 0, NULL, NULL, &inode, &checksum, &local)) {
			close(copy);
			if (run->crashed || (local->domain == AXIS_STORAGE_ERROR && (local->code == AXIS_STORAGE_ERROR_UNAVAILABLE ||
			    local->code == AXIS_STORAGE_ERROR_READ_ONLY))) {
				g_propagate_error(error, local);
				return FALSE;
			}
			/* Kept under its temporary name: noted, and the import stops for
			 * it (run_units()). */
			if (!was_stranded && run->stranded) {
				g_error_free(local);
				continue;
			}
			note(run, "%s was not placed: %s", f->name, local->message);
			note_row(run, f->row_id, local->message);
			g_error_free(local);
			continue;
		}
		if (run->report != NULL)
			run->report->placed++;
		{
			g_autofree gchar *file_stored = stored_of(name);
			g_autofree gchar *rel = g_strconcat(dest_dir, "/", file_stored, NULL);
			g_autofree gchar *row = axis_import_int_text(f->row_id);
			g_autofree gchar *library = NULL;
			AxisDbConn *conn = axis_db_pool_acquire(run->self->pool, &local);
			gint64 file_id = 0;
			gboolean ok = conn != NULL && index_file(run, conn, copy, name, rel, &file_id, &local);

			if (ok) {
				const gchar *params[2];

				library = axis_import_int_text(file_id);
				params[0] = row;
				params[1] = library;
				ok = axis_db_conn_exec(conn, "UPDATE import_file SET library_file_id = $2::bigint WHERE id = $1::bigint",
					2, params, NULL, &local);
			}
			if (conn != NULL)
				axis_db_pool_release(run->self->pool, conn);
			if (!ok) {
				note(run, "%s was placed but not indexed: %s", name, local != NULL ? local->message : "?");
				g_clear_error(&local);
			}
		}
		close(copy);
	}
	return TRUE;
}

/* The import's end, file by file: every file it was to import is in the
 * library (imported), or not (partly imported, with the reasons). */
static gboolean
finish_units(
	Run          *run,
	guint         done,
	const gchar  *failures,
	GError      **error
){
	g_autofree gchar *id = axis_import_int_text(run->import_id);
	/* (Kept as long as the page that a person confirmed said, at least.) */
	g_autofree gchar *retention = axis_import_int_text(run->replacing ? MAX(run->settings.retention_s,
		run->target->album_replace_kept_s) : run->settings.retention_s);
	g_autofree gchar *text = NULL;
	gboolean complete = failures == NULL || failures[0] == '\0';
	guint total = run->units.plans->len;
	/* Files a person left alone when they assigned the others by hand stay
	 * where they are: the download is not removed from its client, and its
	 * folder is not deleted. */
	gboolean leaves = leaves_files(run);
	/* (Nothing to ask of a built-in client: as in finish().) */
	const gchar *removal = run->not_ours ? "kept" : run->released != NULL ? run->released : complete &&
		run->download_id > 0 && run->protocol_known && !builtin_download(run) ? (!leaves &&
		(run->protocol == AXIS_DOWNLOAD_USENET || run->protocol == AXIS_DOWNLOAD_SOULSEEK ||
		run->settings.torrents_remove) ? "pending" : "kept") : NULL;
	/* What SABnzbd keeps of a Usenet job after removing it, and what a torrent
	 * whose files were moved left (axis-import-folder.c); never a torrent that
	 * is not Axis's any more. */
	const gchar *folder = !leaves && !run->not_ours && complete && run->download_id > 0 && run->protocol_known &&
		(run->protocol == AXIS_DOWNLOAD_USENET || (run->released != NULL && mode_moves(run->mode))) ? "pending" : NULL;
	/* Where they went and why, when there is something to say and a file went
	 * there (series-existing-folder), then what went wrong but did not stop
	 * it. */
	const gchar *place = done > 0 ? run->place_note : NULL;
	g_autofree gchar *said = g_strdup_printf("%s%s%s", place != NULL ? place : "", place != NULL && run->notes->len > 0 ?
		" " : "", run->notes->str);
	const gchar *params[7];
	Finish f;

	if (done > 0)
		said = with_work_note(run, g_steal_pointer(&said));
	if (complete)
		text = g_strdup_printf("Imported %u %s into %s, by %s.%s%s%s%s", total, total == 1 ? "file" : "files",
			run->root->name, run->mode_text != NULL ? run->mode_text : run->mode, run->recycled > 0 ?
			" The files they replaced are in the recycle folder of their disk." : "",
			run->units.left == 0 ? "" : run->assigned != NULL ? " The files were assigned by hand; those that were not "
			"assigned were left in the download." : run->album ? " Files of songs the album has already, and files of "
			"no song of it, were left in the download, each with its reason." : " Files that hold no wanted episode were "
			"left in the download, each with its reason.", said[0] != '\0' ? " " : "", said);
	else
		text = g_strdup_printf("Partly imported: %u of %u files are in the library; %s Retry the import once that is "
			"put right.%s%s", done, total, failures, said[0] != '\0' ? " " : "", said);
	params[0] = id;
	params[1] = complete ? "imported" : "partial";
	params[2] = removal;
	params[3] = complete ? (said[0] != '\0' ? said : NULL) : text;
	params[4] = complete ? NULL : "partly_imported";
	params[5] = folder;
	params[6] = run->released != NULL || run->not_ours ? "true" : "false";
	memset(&f, 0, sizeof(f));
	f.run = run;
	f.sql = "UPDATE import SET state = $2, finished_at = now(), updated_at = now(), reason = $5,"
		" reason_text = left($4, 2000), blockers = '[]', retry_after = NULL,"
		" client_removal = CASE WHEN $7::boolean THEN client_removal ELSE $3 END,"
		" folder_removal = $6, folder_removal_text = NULL"
		" WHERE id = $1::bigint AND state = 'running' RETURNING id";
	f.n_params = 7;
	f.params = params;
	f.retention = retention;
	f.complete = complete;
	f.finished = TRUE;
	f.kind = complete ? (run->replacing ? "upgraded" : "imported") : "import_blocked";
	f.text = text;
	if (!axis_db_pool_transact(run->self->pool, "recording an import", finish_work, &f, error))
		return FALSE;
	if (f.marked)
		axis_downloads_notify_changed(run->self->downloads, run->download_id);
	if (done > 0) {
		notify_servers(run);
		tell_imported(run);
	}
	if (run->report != NULL) {
		run->report->state = complete ? "imported" : "partial";
		run->report->reason = complete ? NULL : "partly_imported";
	}
	return step(run, "recorded", 0, error);
}

/* ── Plugins ────────────────────────────────────────────────────── */

/* What plugins said of an import or a replacement, and what becomes of it.
 * @scope: what a person who says "Import anyway" says it of (see lets()). */
static gboolean
guarded(
	Run              *run,
	AxisPluginGuard   guard,
	const gchar      *scope,
	const gchar      *who,
	const gchar      *reason,
	gboolean         *go,
	GError          **error
){
	*go = guard == AXIS_PLUGIN_GUARD_PASS;
	if (guard == AXIS_PLUGIN_GUARD_DENIED) {
		g_autoptr(GPtrArray) blockers = g_ptr_array_new_with_free_func((GDestroyNotify)axis_import_reason_free);
		g_autofree gchar *code = g_strconcat("plugin:", scope, ":", who, NULL);

		g_ptr_array_add(blockers, axis_import_reason_new(code, reason, TRUE));
		return block_with(run, "plugin", reason, blockers, error);
	}
	/* Held: looked at again from time to time, for a person's release. */
	if (guard == AXIS_PLUGIN_GUARD_HELD)
		return wait_for(run, "plugin_held", reason, 300, FALSE, error);
	return TRUE;
}

/* The plugins whose no, of this very @scope, a person has seen and decided
 * otherwise about.  Nothing else of theirs, and no other plugin's. */
static GPtrArray *
lets(
	Run         *run,
	const gchar *scope
){
	g_autoptr(GPtrArray) ids = g_ptr_array_new_with_free_func(g_free);
	g_autofree gchar *prefix = g_strconcat("plugin:", scope, ":", NULL);
	guint i;

	for (i = 0; run->overrides != NULL && run->overrides[i] != NULL; i++) {
		if (g_str_has_prefix(run->overrides[i], prefix))
			g_ptr_array_add(ids, g_strdup(run->overrides[i] + strlen(prefix)));
	}
	g_ptr_array_add(ids, NULL);
	return g_steal_pointer(&ids);
}

static gboolean
ask_plugins(
	Run       *run,
	gboolean  *go,
	GError   **error
){
	g_autoptr(GPtrArray) let = lets(run, "import");
	g_autofree gchar *id = axis_import_int_text(run->import_id);
	g_autofree gchar *title = axis_import_int_text(run->target->title_id);
	g_autofree gchar *download = axis_import_int_text(run->download_id);
	g_autofree gchar *entity = g_strdup_printf("import:%" G_GINT64_FORMAT, run->import_id);
	g_autofree gchar *reason = NULL;
	g_autofree gchar *who = NULL;
	AxisPluginGuard guard;

	guard = axis_plugin_guard_let("import.decide", entity, run->target->label, (const gchar *const *)let->pdata, &who, &reason,
		"title", run->target->title, "title_id", title, "title_kind", run->owner->info->match != NULL ? "series" : run->album ? "album" : "movie",
		"import_id", id, "download_id", download, "release", run->release_name, "quality", run->target->grab_release,
		"download_path", run->source_path, "library", run->root->name, NULL);
	return guarded(run, guard, "import", who, reason, go, error);
}

/* Whether an earlier run of this import placed anything, or began to. */
static gboolean
has_begun(
	Run       *run,
	gboolean  *begun,
	GError   **error
){
	g_autoptr(AxisDbResult) rows = NULL;
	g_autofree gchar *id = axis_import_int_text(run->import_id);
	const gchar *params[1];

	params[0] = id;
	if (!axis_db_pool_exec(run->self->pool, "SELECT 1 FROM import_file WHERE import_id = $1::bigint AND step IS NOT NULL"
	        " LIMIT 1", 1, params, &rows, error))
		return FALSE;
	*begun = axis_db_result_get_n_rows(rows) > 0;
	return TRUE;
}

/* What plugins say of the file @e being replaced.  No connection is held. */
static AxisPluginGuard
ask_replace(
	Run                       *run,
	const AxisImportExisting  *e,
	gchar                    **scope,
	gchar                    **who,
	gchar                    **reason
){
	g_autoptr(AxisVolumeInfo) volume = NULL;
	g_autoptr(GString) rel = NULL;
	g_autoptr(GPtrArray) let = NULL;
	g_autofree gchar *path = NULL;
	g_autofree gchar *size = NULL;
	g_autofree gchar *file = NULL;
	g_autofree gchar *entity = NULL;
	AxisPluginGuard said;

	*scope = g_strdup_printf("replace:%" G_GINT64_FORMAT ":%" G_GINT64_FORMAT, e->library_file_id, e->inode);
	/* Nothing is asked: nothing is made for asking. */
	if (!axis_plugin_guards("replace.before"))
		return AXIS_PLUGIN_GUARD_PASS;
	volume = axis_storage_get_volume(run->self->storage, e->volume_id);
	size = axis_import_int_text(e->size);
	file = axis_import_int_text(e->library_file_id);
	/* Of this import and this very file: what is let go is nothing else. */
	entity = g_strdup_printf("import:%" G_GINT64_FORMAT ":file:%" G_GINT64_FORMAT ":%" G_GINT64_FORMAT,
		run->import_id, e->library_file_id, e->inode);
	let = lets(run, *scope);
	if (e->rel_path == NULL || !axis_library_name_decode(e->rel_path, &rel)) {
		if (rel != NULL)
			g_string_free(g_steal_pointer(&rel), TRUE);
		rel = g_string_new("");
	}
	path = g_build_filename(volume != NULL ? volume->path : "/", e->root_path != NULL ? e->root_path : "", rel->str, NULL);
	said = axis_plugin_guard_let("replace.before", entity, path, (const gchar *const *)let->pdata, who, reason, "file_id", file,
		"file_path", path, "library", run->root->name, "title", run->target->title, "size_bytes", size, "by", "import", NULL);
	if (said == AXIS_PLUGIN_GUARD_PASS) {
		if (run->let_go == NULL)
			run->let_go = g_hash_table_new_full(g_str_hash, g_str_equal, g_free, NULL);
		g_hash_table_add(run->let_go, g_strdup(*scope));
	}
	return said;
}

/* What the decision replaces (AxisImportExisting), before anything is placed:
 * no connection is held, and nothing was moved yet. */
static gboolean
ask_replaces(
	Run        *run,
	GPtrArray  *existing,
	gboolean   *go,
	GError    **error
){
	guint i;

	*go = TRUE;
	for (i = 0; existing != NULL && i < existing->len && *go; i++) {
		g_autofree gchar *scope = NULL;
		g_autofree gchar *who = NULL;
		g_autofree gchar *reason = NULL;
		AxisPluginGuard guard = ask_replace(run, g_ptr_array_index(existing, i), &scope, &who, &reason);

		if (!guarded(run, guard, scope, who, reason, go, error))
			return FALSE;
	}
	return TRUE;
}

/* The same once more, when the new file is ready under its temporary name and
 * is about to get its own: the copy may have taken hours.  An error when one
 * says no now or cannot say; run->refused_* is what it said. */
static gboolean
ask_again(
	Run     *run,
	GError **error
){
	guint i;

	for (i = 0; run->asking != NULL && i < run->asking->len; i++) {
		g_autofree gchar *scope = NULL;
		g_autofree gchar *who = NULL;
		g_autofree gchar *reason = NULL;
		AxisPluginGuard guard = ask_replace(run, g_ptr_array_index(run->asking, i), &scope, &who, &reason);

		if (guard == AXIS_PLUGIN_GUARD_PASS)
			continue;
		run->refused = guard;
		g_free(run->refused_scope);
		g_free(run->refused_who);
		g_free(run->refused_reason);
		run->refused_scope = g_steal_pointer(&scope);
		run->refused_who = g_steal_pointer(&who);
		run->refused_reason = g_steal_pointer(&reason);
		g_set_error_literal(error, AXIS_IMPORT_ERROR, AXIS_IMPORT_ERROR_REFUSED, run->refused_reason != NULL ?
			run->refused_reason : "A plugin is against it.");
		return FALSE;
	}
	return TRUE;
}

/* The file-by-file import, from the decision on (the gate passed, the
 * guards taken, recover() done). */
/* An album's folder (stored, relative to the root) from the names of the
 * track @u ("Artist/Album", "Rock/Artist/Album": its artist's folder may be
 * one below another), for its cover.  %NULL for a track filed beside a
 * person's own songs: Axis writes no cover.jpg among them. */
static gchar *
album_dir_of(const AxisImportUnit *u)
{
	g_auto(GStrv) names = NULL;
	GString *out;
	guint i;

	if (u == NULL || u->album_artist == NULL || u->album_folder == NULL || u->album_beside)
		return NULL;
	names = g_strsplit(u->album_artist, "/", -1);
	out = g_string_new(NULL);
	for (i = 0; names[i] != NULL; i++) {
		g_autofree gchar *one = stored_of(names[i]);

		g_string_append(out, one);
		g_string_append_c(out, '/');
	}
	{
		g_autofree gchar *one = stored_of(u->album_folder);

		g_string_append(out, one);
	}
	return g_string_free(out, FALSE);
}

/* Whether @dir holds a picture a player takes for the album's cover:
 * cover, folder, front or albumart, as .jpg, .jpeg or .png, in any case
 * (a person's "Cover.jpg" or "folder.jpg" is the album's cover too). */
static gboolean
has_cover(gint dir)
{
	static const gchar *const stems[] = { "cover", "folder", "front", "albumart" };
	static const gchar *const exts[] = { ".jpg", ".jpeg", ".png" };
	gint copy = openat(dir, ".", O_RDONLY | O_DIRECTORY | O_CLOEXEC);
	DIR *listing = copy >= 0 ? fdopendir(copy) : NULL;
	struct dirent *entry;
	gboolean found = FALSE;

	if (listing == NULL) {
		if (copy >= 0)
			close(copy);
		/* (Unreadable: as if one were there; nothing is written.) */
		return TRUE;
	}
	while (!found && (entry = readdir(listing)) != NULL) {
		guint s;
		guint e;

		for (s = 0; s < G_N_ELEMENTS(stems) && !found; s++) {
			gsize n = strlen(stems[s]);

			if (g_ascii_strncasecmp(entry->d_name, stems[s], n) != 0)
				continue;
			for (e = 0; e < G_N_ELEMENTS(exts) && !found; e++)
				found = g_ascii_strcasecmp(entry->d_name + n, exts[e]) == 0;
		}
	}
	closedir(listing);
	return found;
}

/* The temporary name of an import's cover.jpg: twenty digits, a "1" before
 * the import's id in nineteen, so that it is never the temporary name of a
 * placed file, which is a row's id in nineteen digits at most. */
static gchar *
cover_temp_name(gint64 import_id)
{
	return g_strdup_printf(AXIS_VOLUME_TEMP_PREFIX "1%019" G_GINT64_FORMAT, MAX(import_id, 0));
}

/* An album's cover.jpg, once its songs are filed: the front of the release
 * it was matched to (the target's), in the album's folder, when no cover of
 * any of the names players read is there (has_cover()); never over a file,
 * and an import never waits or fails for it.  A temporary name a run that
 * died left for it is removed first. */
static void
album_cover(
	Run         *run,
	const gchar *album_dest
){
	GBytes *cover = run->target->album_cover;
	g_autofree gchar *temp = cover_temp_name(run->import_id);
	GError *local = NULL;
	gsize size = 0;
	const guint8 *data = g_bytes_get_data(cover, &size);
	gint dir;

	if (size == 0)
		return;
	dir = open_dest_dir(run, album_dest, &local);
	if (dir < 0) {
		g_debug("import %" G_GINT64_FORMAT ": no cover.jpg: %s", run->import_id, local->message);
		g_error_free(local);
		return;
	}
	if (!axis_volume_write_unlink_temp(run->dest, dir, temp, 0, TRUE, NULL, &local)) {
		g_debug("import %" G_GINT64_FORMAT ": an earlier cover's temporary name stays: %s", run->import_id,
			local->message);
		g_clear_error(&local);
		close(dir);
		return;
	}
	if (has_cover(dir)) {
		close(dir);
		return;
	}
	if (!axis_volume_write_new_file(run->dest, dir, temp, "cover.jpg", data, size, 0644, &local)) {
		/* (One that is there already stays as it is, whoever made it.) */
		if (!g_error_matches(local, G_IO_ERROR, G_IO_ERROR_EXISTS))
			note(run, "The album's cover.jpg was not written: %s", local->message);
		g_error_free(local);
	}
	close(dir);
}

/* At most this many names are read in an album's folder and its folders
 * (album_folder_read()); a folder of more is not filed into. */
#define ALBUM_FOLDER_ENTRIES_MAX 4000

/* Closes every descriptor of @fds (gint). */
static void
close_fds(GArray *fds)
{
	guint i;

	for (i = 0; i < fds->len; i++)
		close(g_array_index(fds, gint, i));
	g_array_set_size(fds, 0);
}

/* What album_folder_read() found in one folder of a person's, or the
 * album's: whether it is there, its audio files of an inode the owner and
 * the import counted and of another (the first few names of those), and
 * why it cannot be told. */
typedef struct
{
	gboolean   absent;
	guint      known;
	guint      unknown;
	GPtrArray *names;
	gchar     *why;
} FolderLook;

static void
folder_look_clear(FolderLook *look)
{
	g_clear_pointer(&look->names, g_ptr_array_unref);
	g_clear_pointer(&look->why, g_free);
}

/*
 * What the folder @parts (bytes, @n names below the root) and each folder
 * in it (a disc's) hold on disk: regular files of an audio extension whose
 * inode is in @own (the album's own songs, the person's songs the owner
 * counted, the files this import placed) or not.  Reads only, through
 * descriptors opened below the root without following a link; a link in
 * the folder is not followed.  -1 when it cannot be told (a folder that
 * cannot be read, one on the way that is a link or on another file system,
 * more than ALBUM_FOLDER_ENTRIES_MAX names), with @look's @why; a folder
 * that is not there is @absent.  Whether the library's index has seen the
 * folder plays no part.
 */
static gint
album_folder_read(
	Run          *run,
	gchar       **parts,
	guint         n,
	GHashTable   *own,
	FolderLook   *look
){
	g_autoptr(GArray) pending = g_array_new(FALSE, FALSE, sizeof(gint));
	guint64 dev = axis_volume_guard_get_dev(run->dest);
	guint budget = ALBUM_FOLDER_ENTRIES_MAX;
	GError *local = NULL;
	guint level = 0;
	guint i;
	gint top;

	memset(look, 0, sizeof(*look));
	look->names = g_ptr_array_new_with_free_func(g_free);
	top = open_below(run->root_fd, parts, n, dev, &local);
	if (top < 0) {
		look->absent = g_error_matches(local, G_IO_ERROR, G_IO_ERROR_NOT_FOUND);
		if (!look->absent)
			look->why = g_strdup(local->message);
		g_error_free(local);
		return look->absent ? 0 : -1;
	}
	g_array_append_val(pending, top);
	/* The folder (level 0), then the folders in it (level 1). */
	while (pending->len > 0) {
		g_autoptr(GArray) next = g_array_new(FALSE, FALSE, sizeof(gint));

		for (i = 0; i < pending->len; i++) {
			gint fd = g_array_index(pending, gint, i);
			DIR *listing = fdopendir(fd);
			struct dirent *entry;
			gint failed = 0;

			g_array_index(pending, gint, i) = -1;
			if (listing == NULL) {
				look->why = g_strdup_printf("a folder of it cannot be read (%s)", g_strerror(errno));
				close(fd);
				failed = -1;
			}
			while (failed == 0 && listing != NULL) {
				struct stat st;

				errno = 0;
				entry = readdir(listing);
				if (entry == NULL) {
					if (errno != 0) {
						look->why = g_strdup_printf("a folder of it cannot be read to its end (%s)", g_strerror(errno));
						failed = -1;
					}
					break;
				}
				if (strcmp(entry->d_name, ".") == 0 || strcmp(entry->d_name, "..") == 0)
					continue;
				if (budget-- == 0) {
					look->why = g_strdup_printf("it holds more than %d names", ALBUM_FOLDER_ENTRIES_MAX);
					failed = -1;
					break;
				}
				if (fstatat(dirfd(listing), entry->d_name, &st, AT_SYMLINK_NOFOLLOW) != 0) {
					if (errno == ENOENT)
						continue;
					look->why = g_strdup_printf("a name in it cannot be looked at (%s)", g_strerror(errno));
					failed = -1;
					break;
				}
				if (S_ISDIR(st.st_mode) && level == 0) {
					gint sub = openat(dirfd(listing), entry->d_name, O_RDONLY | O_DIRECTORY | O_NOFOLLOW | O_NOCTTY |
						O_CLOEXEC);
					struct stat sub_st;

					if (sub < 0 || fstat(sub, &sub_st) != 0 || (guint64)sub_st.st_dev != dev) {
						look->why = g_strdup_printf("a folder in it cannot be opened, or is on another disk (%s)",
							sub < 0 ? g_strerror(errno) : "another file system");
						if (sub >= 0)
							close(sub);
						failed = -1;
						break;
					}
					g_array_append_val(next, sub);
					continue;
				}
				if (!S_ISREG(st.st_mode) || !axis_import_audio_extension(entry->d_name, strlen(entry->d_name)))
					continue;
				if (g_hash_table_contains(own, &(gint64){ (gint64)st.st_ino })) {
					look->known++;
				} else {
					look->unknown++;
					g_ptr_array_add(look->names, g_utf8_make_valid(entry->d_name, -1));
				}
			}
			if (listing != NULL)
				closedir(listing);
			if (failed != 0) {
				guint j;

				for (j = i + 1; j < pending->len; j++)
					close(g_array_index(pending, gint, j));
				g_array_set_size(pending, 0);
				close_fds(next);
				return -1;
			}
		}
		g_array_set_size(pending, 0);
		g_array_append_vals(pending, next->data, next->len);
		g_array_set_size(next, 0);
		level++;
	}
	return 0;
}

/* "a.flac, b.flac and 3 more" of @look's unknown files, in the order of
 * their names. */
static gchar *
look_names(FolderLook *look)
{
	GString *out = g_string_new(NULL);
	guint shown = MIN(look->names->len, 5);
	guint i;

	g_ptr_array_sort_values(look->names, (GCompareFunc)g_strcmp0);
	for (i = 0; i < shown; i++) {
		if (i > 0)
			g_string_append(out, i + 1 == look->names->len ? " and " : ", ");
		g_string_append(out, g_ptr_array_index(look->names, i));
	}
	if (look->names->len > shown)
		g_string_append_printf(out, " and %u more", look->names->len - shown);
	return g_string_free(out, FALSE);
}

/*
 * (Stage 4.)  Before an album's run files anything: the album's folder on
 * disk, and when its songs go beside a person's (the unit's album_beside)
 * every folder of the person's that the owner counted, read as they are now
 * (album_folder_read()).  The import is held ("music_folder_unread", which
 * no answer lifts: Retry the import, after a scan) when a folder holds an
 * audio file that neither the album, nor the owner's count of the person's
 * songs, nor this import has (one the library's index has not seen), or
 * cannot be read whole; and for a person's folder, when it is not there, or
 * the folder the songs go into holds none of the songs counted in it (not
 * the folder a person agreed to).  *@held: the import was held.  The
 * owner's question is the Music owner's: the core only reads.
 */
static gboolean
album_folders_hold(
	Run                  *run,
	const AxisImportUnit *u,
	gboolean             *held,
	GError              **error
){
	g_autoptr(GHashTable) own = g_hash_table_new_full(g_int64_hash, g_int64_equal, g_free, NULL);
	g_autoptr(GPtrArray) placed = NULL;
	g_autoptr(GPtrArray) path = g_ptr_array_new();
	g_auto(GStrv) artist = NULL;
	g_autofree gchar *folder = NULL;
	g_autofree gchar *shown = NULL;
	g_autofree gchar *text = NULL;
	FolderLook look;
	gint got;
	guint i;

	*held = FALSE;
	if (u->album_artist == NULL || u->album_folder == NULL)
		return TRUE;
	for (i = 0; run->target->album_own_inodes != NULL && i < run->target->album_own_inodes->len; i++) {
		gint64 *key = g_new(gint64, 1);

		*key = (gint64)g_array_index(run->target->album_own_inodes, guint64, i);
		g_hash_table_add(own, key);
	}
	for (i = 0; run->target->album_person_inodes != NULL && i < run->target->album_person_inodes->len; i++) {
		gint64 *key = g_new(gint64, 1);

		*key = (gint64)g_array_index(run->target->album_person_inodes, guint64, i);
		g_hash_table_add(own, key);
	}
	/* (A file an earlier run of this import named and did not record yet is
	 * the album's too.) */
	placed = load_placed(run, NULL);
	for (i = 0; placed != NULL && i < placed->len; i++) {
		const Placed *p = g_ptr_array_index(placed, i);

		if (p->dest_inode > 0) {
			gint64 *key = g_new(gint64, 1);

			*key = p->dest_inode;
			g_hash_table_add(own, key);
		}
	}
	/* (The artist's folder may be one below another.) */
	artist = g_strsplit(u->album_artist, "/", -1);
	for (i = 0; artist[i] != NULL; i++)
		g_ptr_array_add(path, artist[i]);
	g_ptr_array_add(path, u->album_folder);
	g_ptr_array_add(path, NULL);
	folder = g_strconcat(u->album_artist, "/", u->album_folder, NULL);
	shown = g_utf8_make_valid(folder, -1);
	got = album_folder_read(run, (gchar **)path->pdata, path->len - 1, own, &look);
	if (got < 0) {
		text = u->album_beside ? g_strdup_printf("Axis cannot read your folder %s whole: %s. Nothing was filed, and "
			"Axis has not touched it. Select Retry the import once it can be read.", shown, look.why) :
			g_strdup_printf("Axis cannot read your library's folder for this album, %s, whole: %s. Nothing was filed, "
			"and Axis has not touched it. Select Retry the import once it can be read.", shown, look.why);
	} else if (u->album_beside && look.absent) {
		text = g_strdup_printf("Your folder %s, which these songs were to be filed beside, is not there as it was when "
			"Axis asked: it was renamed, moved or removed since. Nothing was filed, and Axis has not touched your "
			"folders. Once the Music folder's next scan has seen where it is now, select Retry the import, and Axis "
			"asks again.", shown);
	} else if (u->album_beside && look.known == 0) {
		text = g_strdup_printf("Your folder %s, which these songs were to be filed beside, holds none of the songs Axis "
			"counted in it when it asked, so it is not the same folder. Nothing was filed, and Axis has not touched "
			"your folders. Once the Music folder's next scan has seen your folders as they are now, select Retry the "
			"import, and Axis asks again.", shown);
	} else if (look.unknown > 0 && run->replacing) {
		g_autofree gchar *names = look_names(&look);

		text = g_strdup_printf("The album's folder %s has songs that Axis has not read yet (%s). Scan the library, then "
			"open this import's page again.", shown, names);
	} else if (look.unknown > 0) {
		g_autofree gchar *names = look_names(&look);

		text = g_strdup_printf("Your library already has a folder for this album with songs Axis has not read yet: %s "
			"(%s). Axis cannot tell which songs they are, so it files nothing into that folder, and has not touched "
			"it. Once the Music folder's next scan has read them, select Retry the import, and Axis asks again with "
			"them.", shown, names);
	}
	folder_look_clear(&look);
	/* (Beside a person's songs: every folder of theirs that the owner
	 * counted, so that a song of one that the index has not seen is never
	 * filed again into the other.) */
	for (i = 0; text == NULL && run->target->album_person_dirs != NULL && i < run->target->album_person_dirs->len;
	     i++) {
		const gchar *dir = g_ptr_array_index(run->target->album_person_dirs, i);
		g_auto(GStrv) parts = g_strsplit(dir, "/", -1);
		g_autofree gchar *its = g_utf8_make_valid(dir, -1);

		if (strcmp(dir, folder) == 0)
			continue;
		got = album_folder_read(run, parts, g_strv_length(parts), own, &look);
		if (got < 0)
			text = g_strdup_printf("Axis cannot read your folder %s whole: %s. Nothing was filed, and Axis has not "
				"touched it. Select Retry the import once it can be read.", its, look.why);
		else if (look.absent)
			text = g_strdup_printf("Your folder %s, which holds songs of this album, is not there as Axis last saw "
				"it: it was renamed, moved or removed since. Nothing was filed, and Axis has not touched your folders. "
				"Once the Music folder's next scan has seen where it is now, select Retry the import.", its);
		else if (look.unknown > 0) {
			g_autofree gchar *names = look_names(&look);

			text = g_strdup_printf("Your folder %s, which holds songs of this album, holds songs Axis has not read "
				"yet (%s). Axis cannot tell which songs they are, so it files nothing, and has not touched your "
				"folders. Once the Music folder's next scan has read them, select Retry the import.", its, names);
		}
		folder_look_clear(&look);
	}
	if (text == NULL)
		return TRUE;
	*held = TRUE;
	if (run->replacing)
		return replace_not_done(run, text, error);
	return block_one(run, "music_folder_unread", FALSE, text, error);
}

/* ── An album's files replaced (task 8.15 of add-music-module) ──── */

/*
 * An album's files give way to a download's only as a person confirmed on the
 * page that names them (the target's album_replace), and all of them or none:
 *
 *  1. Each old file is looked at on its disk: the very file, of its size, with
 *     one name.  Each new name must be free, or the old file's own.  Anything
 *     else, and the import ends as it had ended before the person's press,
 *     with nothing replaced (replace_not_done()).
 *  2. Every new file is moved, linked or copied into the album's folder under
 *     a temporary name, with its tags (replace_stage()).  What fails here is
 *     undone, and tried again; no file of the album was touched.
 *  3. Then song by song: the new file gets its name (one that the old file
 *     has: the old file has a name in the recycle folder first, and the two
 *     change places in one step), the song's record names it, and the old
 *     file goes to the recycle folder.  A song is never without a file.
 *
 * A run that ends inside 3 (a crash, a disk that went away) is finished by the
 * next one, which begins at 2 for the songs that are left.
 */

/* Ended with nothing replaced, as the import had ended before: @why. */
static gboolean
replace_not_done(
	Run          *run,
	const gchar  *why,
	GError      **error
){
	g_free(run->units.summary);
	run->units.summary = g_strdup(why);
	return album_left(run, TRUE, error);
}

/* What failed while the album was replaced, @done of its songs replaced: tried
 * again, then a person is asked (retry; or dismiss, and it stays as it is). */
static gboolean
replace_failed(
	Run      *run,
	guint     done,
	GError   *failure,
	GError  **error
){
	guint total = run->units.plans->len;
	g_autofree gchar *stands = NULL;
	g_autofree gchar *text = NULL;
	gboolean ok;

	if (run->crashed || stopped_by_job(run, failure)) {
		g_propagate_error(error, failure);
		return FALSE;
	}
	/* What waits under a temporary name goes back now, when it can; the next
	 * run does it otherwise. */
	if (!storage_gone(failure)) {
		g_autoptr(GError) local = NULL;
		gboolean film = FALSE;

		if (!recover(run, &film, &local))
			g_debug("import %" G_GINT64_FORMAT ": what waits is put back by the next run: %s", run->import_id,
				local != NULL ? local->message : "?");
		if (done == 0)
			undo_folders(run);
	}
	stands = done == 0 ? g_strdup("No file of the album was replaced yet.") : g_strdup_printf("%u of the album's %u "
		"songs have their new file, and the other %u still have their old one. Each song has a whole file.", done,
		total, total - done);
	if (storage_gone(failure)) {
		text = g_strdup_printf("A disk went away or became read-only while the album's files were being replaced: %s "
			"%s Axis goes on by itself once the disk is back.", failure->message, stands);
		ok = wait_for(run, failure->code == AXIS_STORAGE_ERROR_READ_ONLY ? "volume_read_only" : "volume_offline", text,
			60, FALSE, error);
	} else if (run->attempts + 1 < AXIS_IMPORT_PLACE_ATTEMPTS) {
		text = g_strdup_printf("Replacing the album's files stopped: %s %s Axis tries again in a minute.",
			failure->message, stands);
		ok = wait_for(run, "place_failed", text, PLACE_RETRY_S, TRUE, error);
	} else {
		text = g_strdup_printf("Replacing the album's files stopped %d times: %s %s Put right what stops it, then "
			"select Retry the import, and Axis goes on where it stopped. If you dismiss the import, the album stays as "
			"it is now.", run->attempts + 1, failure->message, stands);
		ok = block_one(run, "place_failed", FALSE, text, error);
	}
	g_error_free(failure);
	return ok;
}

/* Whether the old file @e is on its disk as it was confirmed: *@why when not
 * (%FALSE: it could not be looked at now). */
static gboolean
old_file_as_confirmed(
	Run                       *run,
	const AxisImportExisting  *e,
	gchar                    **why,
	GError                   **error
){
	g_autoptr(AxisVolumeGuard) other = NULL;
	g_auto(GStrv) parts = stored_parts(e->rel_path);
	g_autofree gchar *shown = axis_library_name_display(e->rel_path);
	g_autoptr(GError) local = NULL;
	AxisVolumeGuard *guard = run->dest;
	guint n = parts != NULL ? g_strv_length(parts) : 0;
	struct stat st;
	gint root;
	gint dir;
	gint got;
	gint err;

	*why = NULL;
	if (n == 0) {
		*why = g_strdup_printf("The recorded path of %s is not valid.", shown);
		return TRUE;
	}
	if (e->volume_id != run->root->volume_id) {
		other = axis_volume_guard_acquire(run->self->storage, e->volume_id, AXIS_VOLUME_INTENT_WRITE, error);
		if (other == NULL)
			return FALSE;
		guard = other;
	}
	root = axis_volume_guard_open_dir(guard, e->root_path, error);
	if (root < 0)
		return FALSE;
	dir = open_below(root, parts, n - 1, axis_volume_guard_get_dev(guard), &local);
	close(root);
	if (dir < 0) {
		*why = g_strdup_printf("The folder of %s cannot be opened (%s).", shown, local->message);
		return TRUE;
	}
	got = fstatat(dir, parts[n - 1], &st, AT_SYMLINK_NOFOLLOW);
	err = errno;
	close(dir);
	if (got != 0) {
		*why = g_strdup_printf("%s is not where the library has it (%s).", shown, g_strerror(err));
	} else if (!S_ISREG(st.st_mode) || (gint64)st.st_ino != e->inode || (gint64)st.st_size != e->size) {
		*why = g_strdup_printf("%s is not the file that was there when you confirmed.", shown);
	} else if (st.st_nlink > 1) {
		/* (The name that an earlier run of this import gave it in the recycle
		 * folder does not count.) */
		g_autofree gchar *original = original_stored(e->root_path, e->rel_path);
		gboolean linked = FALSE;

		if (guard == run->dest && !linked_before(run, e, original, &linked, error))
			return FALSE;
		if (st.st_nlink > (linked ? 2 : 1))
			*why = g_strdup_printf("%s has another name on its disk (a hard link, as a download that still seeds has).",
				shown);
	}
	return TRUE;
}

/* 1. of the above.  *@why: what stops it. */
static gboolean
replace_look(
	Run     *run,
	gchar  **why,
	GError **error
){
	guint first = 0;
	guint i;
	guint k;

	*why = NULL;
	for (i = 0; i < run->units.plans->len; i++) {
		const AxisImportPlan *plan = g_ptr_array_index(run->units.plans, i);

		if (plan->unit->existing->len == 0) {
			*why = g_strdup_printf("%s has no file of the album to replace now.", plan->unit->label);
			return TRUE;
		}
		for (k = 0; k < plan->unit->existing->len; k++) {
			if (!old_file_as_confirmed(run, g_ptr_array_index(plan->unit->existing, k), why, error))
				return FALSE;
			if (*why != NULL)
				return TRUE;
		}
	}
	/* The songs whose new file has the old one's name first: on a filesystem
	 * that cannot swap two names, the first one stops it, with nothing of the
	 * album touched. */
	for (i = 0; i < run->units.plans->len; i++) {
		AxisImportPlan *plan = g_ptr_array_index(run->units.plans, i);
		const AxisImportUnit *u = plan->unit;
		g_autofree gchar *raw = g_strjoin("/", u->album_artist, u->album_folder, u->album_disc != NULL ?
			u->album_disc : u->album_file, u->album_disc != NULL ? u->album_file : NULL, NULL);
		g_autofree gchar *rel = stored_of(raw);

		if (same_name_in(plan->unit->existing, run->root->id, rel) == NULL)
			continue;
		(void)g_ptr_array_steal_index(run->units.plans, i);
		g_ptr_array_insert(run->units.plans, (gint)first++, plan);
	}
	return TRUE;
}

/* 2. of the above: the album's files, but those an earlier run replaced
 * (@placed), each under its temporary name.  *@staged: one for each plan,
 * %NULL for one that is done.  %FALSE: a failure (@error), or what a plugin
 * said (Run.refused). */
static gboolean
replace_stage(
	Run         *run,
	GPtrArray   *placed,
	GPtrArray  **staged,
	GError     **error
){
	g_autoptr(GPtrArray) out = g_ptr_array_new_with_free_func(staged_free);
	guint i;

	for (i = 0; i < run->units.plans->len; i++) {
		AxisImportPlan *plan = g_ptr_array_index(run->units.plans, i);
		const Placed *p = placed_by_id(placed, plan->found->row_id);
		AxisImportName name;
		Staged *one;
		guint64 inode = 0;
		gint dir = -1;
		g_autofree gchar *dest_dir = NULL;
		gboolean ok;

		if (p != NULL && (p->library_file_id > 0 || g_strcmp0(p->step, "published") == 0)) {
			g_ptr_array_add(out, NULL);
			continue;
		}
		if (cancelled(run, error))
			return FALSE;
		if (plan->found->row_id <= 0) {
			g_set_error(error, AXIS_IMPORT_ERROR, AXIS_IMPORT_ERROR_INVALID, "%s came into the download after the "
				"import read it.", plan->found->name);
			return FALSE;
		}
		one = g_new0(Staged, 1);
		one->dir = -1;
		g_ptr_array_add(out, one);
		memset(&name, 0, sizeof(name));
		ok = name_unit(run, plan, &name, error) &&
			record_replaces(run, plan->found->row_id, plan->unit->existing, error);
		if (ok) {
			run->asking = plan->unit->existing;
			ok = place_unit(run, plan, &name, one, &dir, &dest_dir, &inode, error);
			run->asking = NULL;
		}
		axis_import_name_clear(&name);
		if (!ok)
			return FALSE;
		one->dir = dir;
	}
	*staged = g_steal_pointer(&out);
	return step(run, "staged", 0, error);
}

/*
 * An album on one disk, whose songs are written with their tags: each one
 * so written is a copy (where it would be moved or linked, taking no room),
 * so the disk must have room for them all and "Free space to keep when
 * copying" besides, as for a copy across disks.  Without it the album is
 * filed as it came, moved or linked, and each song's row says why
 * (run->untag_why); the disk is not filled.
 */
static void
tag_room(Run *run)
{
	g_autoptr(AxisVolumeInfo) dest = NULL;
	struct statvfs vfs;
	guint64 need = 0;
	guint64 available;
	guint i;

	g_clear_pointer(&run->untag_why, g_free);
	if (!run->album || !run->same_volume || mode_copies(run->mode) || run->owner == NULL ||
	    run->owner->info->album_tag == NULL)
		return;
	for (i = 0; i < run->units.plans->len; i++) {
		const AxisImportPlan *plan = g_ptr_array_index(run->units.plans, i);

		if (plan->unit != NULL && plan->unit->album_tags)
			need += plan->found->size;
	}
	if (need == 0 || fstatvfs(axis_volume_guard_get_fd(run->dest), &vfs) != 0)
		return;
	available = (guint64)vfs.f_bavail * (guint64)vfs.f_frsize;
	if (available >= need + (guint64)run->settings.free_floor)
		return;
	dest = axis_storage_get_volume(run->self->storage, run->root->volume_id);
	{
		g_autofree gchar *needed = axis_size_format(need);
		g_autofree gchar *has = axis_size_format(available);
		g_autofree gchar *floor = axis_size_format((guint64)run->settings.free_floor);

		run->untag_why = g_strdup_printf("there was no room on %s for the copies that writing the tags makes (it has "
			"%s free, the copies need %s, and %s more must stay free: \"Free space to keep when copying\", Settings, "
			"Imports)", dest != NULL ? dest->name : "the library's disk", has, needed, floor);
	}
}

static gboolean
run_units(
	Run     *run,
	GError **error
){
	g_autofree gchar *album_dest = NULL;
	g_autoptr(GPtrArray) placed = NULL;
	g_autoptr(GPtrArray) staged = NULL;
	g_autoptr(GString) failures = g_string_new(NULL);
	gboolean go = FALSE;
	gboolean begun = FALSE;
	guint done = 0;
	guint failed = 0;
	guint i;
	GError *local = NULL;

	run->replacing = run->album && run->target->album_replace;
	if (!decide_units(run, &go, error))
		return FALSE;
	if (!go)
		return TRUE;
	/* (Its files are being replaced since an earlier run: that is finished,
	 * and nothing is asked of it again.) */
	if (run->replacing) {
		placed = load_placed(run, error);
		if (placed == NULL)
			return FALSE;
		for (i = 0; i < placed->len; i++) {
			const Placed *p = g_ptr_array_index(placed, i);

			begun = begun || p->library_file_id > 0 || p->step != NULL;
		}
		g_clear_pointer(&placed, g_ptr_array_unref);
	}
	if (run->replacing && !begun) {
		g_autofree gchar *why = NULL;

		if (!replace_look(run, &why, &local))
			return replace_failed(run, 0, local, error);
		if (why != NULL)
			return replace_not_done(run, why, error);
	}
	/* The album's folder on disk, and a person's folders that its songs go
	 * beside, as they are now: a song there that no one counted (one the
	 * index has not seen yet), a folder of a person's that is gone or is
	 * another, holds the import whatever a person said before
	 * (album_folders_hold()). */
	if (run->album && !begun && run->target->album_own_inodes != NULL && run->units.plans->len > 0) {
		const AxisImportPlan *first = g_ptr_array_index(run->units.plans, 0);
		gboolean held = FALSE;

		if (!album_folders_hold(run, first->unit, &held, error))
			return FALSE;
		if (held)
			return TRUE;
	}
	for (i = 0; i < run->units.plans->len; i++) {
		const AxisImportPlan *plan = g_ptr_array_index(run->units.plans, i);

		/* (A file an earlier run placed was asked about then.) */
		if (begun || (run->kept != NULL && plan->found->path != NULL &&
		    g_hash_table_contains(run->kept, plan->found->path)))
			continue;
		if (!ask_replaces(run, plan->upgrade ? plan->unit->existing : NULL, &go, error))
			return FALSE;
		if (!go)
			return TRUE;
	}
	if (!choose_mode(run, &go, error))
		return FALSE;
	if (!go)
		return TRUE;
	tag_room(run);
	if (!release_torrent(run, &go, error))
		return FALSE;
	if (!go)
		return TRUE;
	placed = load_placed(run, error);
	if (placed == NULL)
		return FALSE;
	/* The season folders earlier runs of the import used, in the folder they
	 * used: the rest of each season goes there too (series-existing-folder). */
	if (run->anchored && run->anchor_top != NULL) {
		gsize top = strlen(run->anchor_top);

		for (i = 0; i < run->units.plans->len; i++) {
			const AxisImportPlan *plan = g_ptr_array_index(run->units.plans, i);
			const Placed *p = placed_by_id(placed, plan->found->row_id);
			gpointer key = GINT_TO_POINTER(plan->unit->season + 1);

			if (p == NULL || p->dest_dir == NULL || (p->step == NULL && p->library_file_id <= 0) ||
			    strncmp(p->dest_dir, run->anchor_top, top) != 0 || p->dest_dir[top] != '/' ||
			    strchr(p->dest_dir + top + 1, '/') != NULL)
				continue;
			if (run->season_dirs == NULL)
				run->season_dirs = g_hash_table_new_full(g_direct_hash, g_direct_equal, NULL, g_free);
			if (!g_hash_table_contains(run->season_dirs, key))
				g_hash_table_insert(run->season_dirs, key, g_strdup(p->dest_dir + top + 1));
		}
	}
	close(run->root_fd);
	run->root_fd = axis_volume_guard_open_dir(run->dest, run->root->rel_path, error);
	if (run->root_fd < 0)
		return FALSE;
	if (run->replacing && !replace_stage(run, placed, &staged, &local)) {
		for (i = 0; i < placed->len; i++)
			done += ((const Placed *)g_ptr_array_index(placed, i))->library_file_id > 0;
		if (run->refused != AXIS_PLUGIN_GUARD_PASS && !run->crashed) {
			gboolean waits = FALSE;
			gboolean film = FALSE;

			g_clear_error(&local);
			/* (Nothing keeps a temporary name while a person is asked.) */
			if (!recover(run, &film, error))
				return FALSE;
			return guarded(run, run->refused, run->refused_scope, run->refused_who, run->refused_reason, &waits, error);
		}
		return replace_failed(run, done, local, error);
	}
	for (i = 0; i < run->units.plans->len; i++) {
		AxisImportPlan *plan = g_ptr_array_index(run->units.plans, i);
		Placed *p = placed_by_id(placed, plan->found->row_id);
		g_autofree gchar *dest_dir = NULL;
		g_autofree gchar *file_name = NULL;
		gint64 library_id = 0;
		guint64 inode = 0;
		gint dir = -1;
		gboolean resumed = FALSE;

		/* (Not between two songs of an album that is replaced: a rename each.) */
		if (!run->replacing && cancelled(run, error))
			return FALSE;
		if (plan->found->row_id <= 0) {
			note(run, "%s appeared after the import began and was left.", plan->found->name);
			continue;
		}
		if (p != NULL && p->library_file_id > 0 && p->dest_dir != NULL && p->dest_name != NULL) {
			/* Done by an earlier run: what its decision replaced is
			 * retired, its subtitles placed, if that run did not get so
			 * far.  Only what the decision recorded: a file linked since
			 * stays (resumed_retires()). */
			g_autoptr(GString) name = NULL;
			g_autoptr(GPtrArray) candidates = retirable(run, plan);
			g_autoptr(GPtrArray) retire = resumed_retires(run, candidates, p->replaces, p->library_file_id,
				(guint64)MAX(p->dest_inode, 0), plan->unit->label);

			dir = open_dest_dir(run, p->dest_dir, &local);
			if (dir < 0 && run->replacing)
				return replace_failed(run, done, local, error);
			if (run->replacing && !retire_list(run, retire, p->library_file_id, &local)) {
				close(dir);
				return replace_failed(run, done, local, error);
			}
			if (!run->replacing && dir >= 0 && axis_library_name_decode(p->dest_name, &name)) {
				if (!retire_list(run, retire, p->library_file_id, error) ||
				    !place_unit_subtitles(run, plan, dir, p->dest_dir, name->str, placed, error)) {
					close(dir);
					return FALSE;
				}
			}
			if (dir >= 0)
				close(dir);
			g_clear_error(&local);
			placed_unit(run, plan->unit);
			if (run->album && album_dest == NULL)
				album_dest = album_dir_of(plan->unit);
			done++;
			continue;
		}
		if (p != NULL && g_strcmp0(p->step, "published") == 0 && p->dest_dir != NULL && p->dest_name != NULL) {
			/* Published by an earlier run that died before linking it: what
			 * its decision replaced is retired, after the link. */
			g_autoptr(GString) name = NULL;

			resumed = TRUE;

			dir = open_dest_dir(run, p->dest_dir, &local);
			if (dir < 0 || !axis_library_name_decode(p->dest_name, &name)) {
				if (dir >= 0)
					close(dir);
				g_propagate_error(error, local != NULL ? local : g_error_new_literal(AXIS_IMPORT_ERROR,
					AXIS_IMPORT_ERROR_INVALID, "A placed file is not recorded as it should be."));
				return FALSE;
			}
			dest_dir = g_strdup(p->dest_dir);
			file_name = g_strdup(name->str);
		} else if (staged != NULL) {
			Staged *one = g_ptr_array_index(staged, i);

			if (!commit_unit(run, one, &local))
				return replace_failed(run, done, local, error);
			dir = one->dir;
			one->dir = -1;
			dest_dir = g_strdup(one->dest_dir);
			file_name = g_strdup(one->name);
		} else {
			AxisImportName name;

			memset(&name, 0, sizeof(name));
			if (!name_unit(run, plan, &name, &local)) {
				note_row(run, plan->found->row_id, local->message);
				g_string_append_printf(failures, "%s%s: %s", failures->len > 0 ? " " : "", plan->found->name,
					local->message);
				g_clear_error(&local);
				failed++;
				continue;
			}
			/* What this decision replaces, recorded before the file is
			 * placed: a run taken up after that retires these alone. */
			if (!record_replaces(run, plan->found->row_id, plan->upgrade ? plan->unit->existing : NULL, error)) {
				axis_import_name_clear(&name);
				return FALSE;
			}
			run->asking = plan->upgrade ? plan->unit->existing : NULL;
			go = place_unit(run, plan, &name, NULL, &dir, &dest_dir, &inode, &local);
			run->asking = NULL;
			if (!go) {
				axis_import_name_clear(&name);
				/* A plugin said no, or could not say, right before the swap:
				 * as for a film, the import waits for it (what is placed
				 * stays, and the next run carries on and asks again), and a
				 * person who lets it go lets the import go on. */
				if (run->refused != AXIS_PLUGIN_GUARD_PASS && !run->crashed) {
					gboolean waits = FALSE;

					g_clear_error(&local);
					return guarded(run, run->refused, run->refused_scope, run->refused_who, run->refused_reason, &waits,
						error);
				}
				if (run->crashed || stopped_by_job(run, local)) {
					g_propagate_error(error, local);
					return FALSE;
				}
				if (local->domain == AXIS_STORAGE_ERROR && (local->code == AXIS_STORAGE_ERROR_UNAVAILABLE ||
				    local->code == AXIS_STORAGE_ERROR_READ_ONLY)) {
					/* The volume went away: the import waits; what is placed
					 * stays and the next run carries on. */
					return placing_failed(run, local, error);
				}
				{
					g_autofree gchar *why = g_error_matches(local, G_IO_ERROR, G_IO_ERROR_EXISTS) ?
						g_strdup_printf("a file named as this one would be is already in its folder, and it is not "
							"one Axis knows: Axis does not replace it (%s)", local->message) : g_strdup(local->message);

					note_row(run, plan->found->row_id, why);
					g_string_append_printf(failures, "%s%s (%s) was not placed: %s", failures->len > 0 ? " " : "",
						plan->found->name, plan->unit->label, why);
				}
				g_clear_error(&local);
				failed++;
				continue;
			}
			file_name = g_strdup(name.file);
			axis_import_name_clear(&name);
		}
		/* In place: the rest only adds to the library. */
		if (!link_unit(run, plan, dir, dest_dir, file_name, &library_id, &local)) {
			close(dir);
			if (run->replacing)
				return replace_failed(run, done, local, error);
			g_propagate_error(error, local);
			return FALSE;
		}
		{
			g_autoptr(GPtrArray) recorded = resumed ? resumed_retires(run, plan->unit->existing, p->replaces, library_id,
				(guint64)MAX(p->dest_inode, 0), plan->unit->label) : NULL;

			if ((recorded != NULL ? recorded->len > 0 : plan->upgrade) &&
			    !retire_list(run, recorded != NULL ? recorded : plan->unit->existing, library_id, &local)) {
				close(dir);
				if (run->replacing)
					return replace_failed(run, done + 1, local, error);
				g_propagate_error(error, local);
				return FALSE;
			}
		}
		if (!place_unit_subtitles(run, plan, dir, dest_dir, file_name, placed, error)) {
			close(dir);
			return FALSE;
		}
		close(dir);
		note_row(run, plan->found->row_id, NULL);
		placed_unit(run, plan->unit);
		if (run->album && album_dest == NULL)
			album_dest = album_dir_of(plan->unit);
		done++;
	}
	/* An album's cover, beside its songs. */
	if (run->album && done > 0 && album_dest != NULL && run->target->album_cover != NULL)
		album_cover(run, album_dest);
	/* The old files that also hold an episode of another unit: retired now,
	 * when every episode they hold has its new file. */
	if (!retire_deferred(run, error))
		return FALSE;
	/* The files its grab left in place: said once, plainly. */
	if (run->n_beside > 0) {
		g_autoptr(GString) named = g_string_new(NULL);
		guint b;

		for (b = 0; b < run->beside->len; b++)
			g_string_append_printf(named, "%s%s", b == 0 ? "" : run->n_beside <= BESIDE_NAMED && b + 1 ==
				run->beside->len ? " and " : ", ", (const gchar *)g_ptr_array_index(run->beside, b));
		if (run->n_beside > run->beside->len)
			g_string_append_printf(named, " and %u more", run->n_beside - run->beside->len);
		note(run, "%s %s beside the new %s, as the grab said when it took this release for the episodes that had "
			"none: %s not replaced, so %s two files now. The Duplicates page lists %s, to remove one by hand if you "
			"want.", named->str, run->n_beside == 1 ? "keeps its file" : "keep their files", run->n_beside == 1 ?
			"one" : "ones", run->n_beside == 1 ? "its file was" : "their files were", run->n_beside == 1 ? "it has" :
			"each has", run->n_beside == 1 ? "both" : "them");
	}
	/* A file kept under its temporary name (it could be neither given its
	 * name nor put back): a person looks, the import naming it; a retry
	 * carries on from what is recorded. */
	if (run->stranded)
		return block_one(run, STRANDED_CODE(run), FALSE, run->notes->str, error);
	if (failed > 0 && run->attempts + 1 < AXIS_IMPORT_PLACE_ATTEMPTS) {
		g_autofree gchar *text = g_strdup_printf("%u of %u files are in the library; %u could not be placed and are "
			"tried again: %s", done, run->units.plans->len, failed, failures->str);

		return wait_for(run, "place_failed", text, PLACE_RETRY_S, TRUE, error);
	}
	return finish_units(run, done, failures->str, error);
}

/* ── A title's own folder on disk (series-existing-folder, ─────────
 *    movies-existing-folder) */

/* A film's import (one file: movies-existing-folder), not a series' (file
 * by file: series-existing-folder). */
static gboolean
film_run(const Run *run)
{
	return run->owner->info->match == NULL;
}

/* "series" or "movie", for the sentences. */
static const gchar *
title_noun(const Run *run)
{
	return film_run(run) ? "movie" : "series";
}

/* "the series'" or "the movie's". */
static const gchar *
title_whose(const Run *run)
{
	return film_run(run) ? "the movie's" : "the series'";
}

/* The name Axis gives the title's folder under the run's layout (nullable). */
static gchar *
own_folder_name(const Run *run)
{
	return film_run(run) ? axis_import_film_folder_name(run->target, run->settings.layout) :
		axis_import_series_folder_name(run->target, run->settings.layout);
}

/* What makes the folder the title's, after its name in a sentence ("the
 * folder Harbour Lights, where its other episode files were found, ..."). */
static const gchar *
folder_where(const Run *run)
{
	if (!film_run(run))
		return "where its other episode files were found";
	switch (run->target->folder_from) {
	case AXIS_IMPORT_FOLDER_FROM_RECYCLED:
	case AXIS_IMPORT_FOLDER_FROM_MISSING:
		return "where its last file was";
	case AXIS_IMPORT_FOLDER_FROM_IDENTIFIED:
		return "which identification linked to the movie";
	default:
		return "where its file was found";
	}
}

/* The title's folder as the subject of a sentence ("the folder its other
 * episode files are in"). */
static const gchar *
folder_subject(const Run *run)
{
	if (!film_run(run))
		return "the folder its other episode files are in";
	switch (run->target->folder_from) {
	case AXIS_IMPORT_FOLDER_FROM_RECYCLED:
	case AXIS_IMPORT_FOLDER_FROM_MISSING:
		return "the folder its last file was in";
	case AXIS_IMPORT_FOLDER_FROM_IDENTIFIED:
		return "the folder identification linked to the movie";
	default:
		return "the folder its file is in";
	}
}

/* Which files of an import are "placed or recorded": a row (alias f) with a
 * folder of its own and either a step of its placing or a library file
 * recorded.  The one definition of choose_place()'s look at earlier runs, of
 * root_settled() and of set_owner(): the import's library folder is never
 * changed while a row like that exists. */
#define PLACED_ROW "f.dest_dir IS NOT NULL AND (f.step IS NOT NULL OR f.library_file_id IS NOT NULL)"
#define NO_PLACED_ROW "NOT EXISTS (SELECT 1 FROM import_file f WHERE f.import_id = $1::bigint AND " PLACED_ROW ")"

/* How many bytes a copy of the download takes: what its client reported,
 * else what its videos and subtitles (what the import may take) measure on
 * its disk now; -1 when neither can be had, with *@why saying why, or with
 * *@error set when the database could not be asked (the run fails and is
 * retried: the choice is not made on a guess). */
static gint64
download_need(
	Run     *run,
	gchar  **why,
	GError **error
){
	g_autoptr(AxisVolumeGuard) reader = NULL;
	g_autoptr(GPtrArray) found = NULL;
	g_autofree gchar *problem = NULL;
	gboolean is_file = FALSE;
	GError *local = NULL;
	gint64 need = 0;
	guint i;

	*why = NULL;
	if (run->download_id > 0) {
		g_autoptr(AxisDbResult) size = NULL;
		g_autofree gchar *id = axis_import_int_text(run->download_id);
		const gchar *params[1];
		gint64 bytes = 0;

		params[0] = id;
		if (!step(run, "download_size", 0, error))
			return -1;
		if (!axis_db_pool_exec(run->self->pool, "SELECT size_bytes FROM download WHERE id = $1::bigint", 1, params, &size,
		        error))
			return -1;
		if (axis_db_result_get_n_rows(size) > 0 && axis_db_result_get_int64(size, 0, 0, &bytes) && bytes > 0)
			return bytes;
	}
	/* Not known: its files, measured. */
	if (run->source_volume_id <= 0 || run->source_path == NULL) {
		*why = g_strdup("the download's size is not known, and Axis does not know where its files are");
		return -1;
	}
	reader = axis_volume_guard_acquire(run->self->storage, run->source_volume_id, AXIS_VOLUME_INTENT_READ, &local);
	if (reader == NULL || !axis_import_walk(reader, run->source_path, &found, &is_file, &problem, &local)) {
		*why = g_strdup_printf("the download's size is not known, and its files cannot be measured now (%s)",
			local != NULL ? local->message : "no reason given");
		g_clear_error(&local);
		return -1;
	}
	if (problem != NULL) {
		*why = g_strdup_printf("the download's size is not known, and its files cannot be measured now (%s)", problem);
		return -1;
	}
	for (i = 0; i < found->len; i++) {
		const AxisImportFound *f = g_ptr_array_index(found, i);

		if (f->type == AXIS_IMPORT_FOUND_FILE && (f->kind == AXIS_IMPORT_FILE_VIDEO ||
		    f->kind == AXIS_IMPORT_FILE_SUBTITLE))
			need += (gint64)MIN(f->size, (guint64)G_MAXINT64 / 2);
	}
	return need;
}

/* Why the folder @bytes (@shown) directly in the library folder @root
 * cannot take files now, or %NULL: it is there, a folder and not a symbolic
 * link, as the library index says.  %NULL too when the disk cannot be read
 * now (the run's own guards say so then). */
static gchar *
folder_refusal(
	Run                *run,
	const AxisRootInfo *root,
	const gchar        *bytes,
	const gchar        *shown
){
	g_autoptr(AxisVolumeGuard) reader = axis_volume_guard_acquire(run->self->storage, root->volume_id,
		AXIS_VOLUME_INTENT_READ, NULL);
	struct stat st;
	GError *local = NULL;
	gchar *why = NULL;
	gint dir;

	if (reader == NULL)
		return NULL;
	dir = axis_volume_guard_open_dir(reader, root->rel_path, &local);
	if (dir < 0) {
		why = g_strdup_printf("%s cannot be opened now (%s)", root->name, local->message);
		g_error_free(local);
		return why;
	}
	if (fstatat(dir, bytes, &st, AT_SYMLINK_NOFOLLOW) != 0) {
		gint err = errno;

		if (err == ENOENT) {
			/* (Files recorded present under it: the next scan marks them
			 * missing.  A film's last folder holds none.) */
			g_autofree gchar *scan = run->target->folder_from == AXIS_IMPORT_FOLDER_FROM_FILES ?
				g_strdup_printf(" (the next scan of %s marks %s missing)", root->name, film_run(run) &&
				run->target->folder_files == 1 ? "that file" : "those files") : g_strdup("");

			why = g_strdup_printf("the folder %s, %s, is not on the disk any more%s, and Axis does not make it again",
				shown, folder_where(run), scan);
		} else {
			why = g_strdup_printf("the folder %s cannot be looked at now (%s)", shown, g_strerror(err));
		}
	} else if (S_ISLNK(st.st_mode)) {
		why = g_strdup_printf("the folder %s is a symbolic link now, and Axis does not place files through one", shown);
	} else if (!S_ISDIR(st.st_mode)) {
		why = g_strdup_printf("%s, %s, is not a folder now", shown, folder_where(run));
	}
	close(dir);
	return why;
}

/* Why the title's folder, in the library folder @root (another than the
 * title's own, @series_root), is not used now; %NULL when it can be: Axis
 * knows the library folder and it is one for the title's media (TV for a
 * series, movies for a film), the import would not copy a file there that
 * it renames or hardlinks into the title's library folder,
 * the download is not inside it, its disk can be written now (a write guard,
 * taken and given back: the run takes its own), and a copy there has room
 * for the download and the free-space floor (the download's size as its
 * client reported it, else its files measured; neither: not used).  %NULL
 * with *@error set when the database could not be asked. */
static gchar *
elsewhere_refusal(
	Run                *run,
	const AxisRootInfo *series_root,
	const AxisRootInfo *root,
	GError            **error
){
	g_autoptr(AxisVolumeInfo) volume = NULL;
	g_autoptr(AxisVolumeInfo) series_volume = NULL;
	AxisVolumeGuard *guard;
	const gchar *name;
	gchar *why = NULL;
	GError *local = NULL;

	if (root == NULL)
		return g_strdup("Axis does not know that library folder now");
	if (root->media_type != (film_run(run) ? AXIS_MEDIA_MOVIES : AXIS_MEDIA_TV))
		return g_strdup_printf("%s is not a library folder for %s", root->name, film_run(run) ? "movies" : "TV");
	volume = axis_storage_get_volume(run->self->storage, root->volume_id);
	name = volume != NULL ? volume->name : "its disk";
	if (run->source_volume_id == series_root->volume_id && root->volume_id != series_root->volume_id) {
		series_volume = axis_storage_get_volume(run->self->storage, series_root->volume_id);
		return g_strdup_printf("the download is on %s, as %s is, and %s folder is on %s: putting the file "
			"there would take a copy instead of a rename or a hard link", series_volume != NULL ? series_volume->name :
			"one disk", series_root->name, title_whose(run), name);
	}
	if (run->source_volume_id == root->volume_id && run->source_path != NULL &&
	    (axis_storage_path_contains(root->rel_path, run->source_path) ||
	     axis_storage_path_contains(run->source_path, root->rel_path)))
		return g_strdup_printf("the download is inside %s (or holds it)", root->name);
	guard = axis_volume_guard_acquire(run->self->storage, root->volume_id, AXIS_VOLUME_INTENT_WRITE, &local);
	if (guard == NULL) {
		if (g_error_matches(local, AXIS_STORAGE_ERROR, AXIS_STORAGE_ERROR_READ_ONLY))
			why = g_strdup_printf("disk %s, where that folder is, is mounted read-only", name);
		else if (g_error_matches(local, AXIS_STORAGE_ERROR, AXIS_STORAGE_ERROR_NOT_FOUND))
			why = g_strdup("the disk that folder is on is no longer known");
		else
			why = g_strdup_printf("disk %s, where that folder is, is offline (%s)", name, local->message);
		g_error_free(local);
		return why;
	}
	/* A copy there (the download on another disk): room for it, and the
	 * floor. */
	if (run->source_volume_id != root->volume_id) {
		g_autofree gchar *unknown = NULL;
		struct statvfs vfs;
		gint64 need = download_need(run, &unknown, error);

		if (need < 0 && unknown == NULL) {
			/* The database could not be asked: no choice yet. */
			axis_volume_guard_release(guard);
			return NULL;
		}
		if (need < 0) {
			why = g_strdup_printf("%s, so Axis cannot tell that disk %s, where that folder is, has room for a copy",
				unknown, name);
		} else if (fstatvfs(axis_volume_guard_get_fd(guard), &vfs) != 0) {
			why = g_strdup_printf("the free space on disk %s, where that folder is, cannot be read (%s)", name,
				g_strerror(errno));
		} else {
			guint64 available = (guint64)vfs.f_bavail * (guint64)vfs.f_frsize;

			if (available < (guint64)need + (guint64)run->settings.free_floor) {
				g_autofree gchar *has = axis_size_format(available);
				g_autofree gchar *needed = axis_size_format((guint64)need);
				g_autofree gchar *floor = axis_size_format((guint64)run->settings.free_floor);

				why = g_strdup_printf("disk %s, where that folder is, has %s free, and a copy of the download there "
					"needs %s with %s more kept free (\"Free space to keep when copying\", Settings, Imports)", name, has,
					needed, floor);
			}
		}
	}
	axis_volume_guard_release(guard);
	return why;
}

/* After the choice: the download is not inside the library folder used, and
 * the import records that library folder while nothing of it is placed (one
 * that placed files keeps the library folder they are in).  %TRUE with *@go
 * %FALSE when blocked (recorded). */
static gboolean
root_settled(
	Run       *run,
	gboolean  *go,
	GError   **error
){
	*go = FALSE;
	if (run->source_volume_id == run->root->volume_id && !builtin_place(run) &&
	    (axis_storage_path_contains(run->root->rel_path, run->source_path) ||
	     axis_storage_path_contains(run->source_path, run->root->rel_path)))
		return block_one(run, "inside_root", FALSE, "The download is inside the title's library root (or holds it): "
			"Axis does not import a folder of the library into itself.", error);
	if (!run->anchored) {
		g_autofree gchar *id = axis_import_int_text(run->import_id);
		g_autofree gchar *root = axis_import_int_text(run->root->id);
		const gchar *params[2];

		/* (Whatever choose_place() found: never while a row of the import has
		 * something on disk or recorded.) */
		params[0] = id;
		params[1] = root;
		if (!axis_db_pool_exec(run->self->pool, "UPDATE import SET root_id = $2::bigint WHERE id = $1::bigint AND "
		        NO_PLACED_ROW, 2, params, NULL, error))
			return FALSE;
	}
	*go = TRUE;
	return TRUE;
}

/* The title's own folder on another disk, adopted by the checks, has no
 * room for the copy after all (@why): nothing of the import is there, so its
 * files go to the folder Axis names, in the title's library folder, as when
 * the checks refuse that disk; the run takes that library folder's guards
 * and chooses how to place the files again.  %TRUE with *@go %FALSE when it
 * cannot go on now (recorded). */
static gboolean
elsewhere_full(
	Run       *run,
	const gchar *why,
	gboolean  *go,
	GError   **error
){
	g_autoptr(AxisRootInfo) series_root = NULL;
	g_autofree gchar *own = own_folder_name(run);
	gboolean begun = FALSE;
	GError *local = NULL;

	*go = FALSE;
	run->elsewhere = FALSE;
	if (!has_begun(run, &begun, error))
		return FALSE;
	/* (Something of it is there after all: it waits there, as any import
	 * does.) */
	if (begun || !axis_storage_get_root(run->self->storage, run->series_root_id, &series_root, NULL)) {
		g_autofree gchar *text = g_strdup_printf("The %s folder %s in %s is where this import's files go, and %s.",
			film_run(run) ? "movie's" : "series'", run->elsewhere_shown, run->elsewhere_from, why);

		return wait_for(run, "no_space", text, 600, FALSE, error);
	}
	g_free(run->place_note);
	run->place_note = g_strdup_printf("Imported into Axis's own folder for the %s, %s, in %s, not into %s folder %s in "
		"%s: %s.", title_noun(run), own != NULL ? own : "the folder Axis names for it", series_root->name,
		title_whose(run), run->elsewhere_shown, run->elsewhere_from, why);
	/* The title's library folder from here on, with its own guards. */
	if (run->root_fd >= 0) {
		close(run->root_fd);
		run->root_fd = -1;
	}
	if (run->source != NULL && run->source != run->dest)
		axis_volume_guard_release(run->source);
	axis_volume_guard_release(run->dest);
	run->source = NULL;
	run->dest = NULL;
	axis_root_info_free(run->root);
	run->root = g_steal_pointer(&series_root);
	run->target->root_id = run->root->id;
	g_clear_pointer(&run->adopted, g_free);
	run->adopted_seasons = FALSE;
	if (!root_settled(run, go, error))
		return FALSE;
	if (!*go)
		return TRUE;
	if (!take_guards(run, go, error))
		return FALSE;
	if (!*go)
		return TRUE;
	*go = FALSE;
	run->root_fd = axis_volume_guard_open_dir(run->dest, run->root->rel_path, &local);
	if (run->root_fd < 0) {
		g_autofree gchar *text = g_strdup_printf("The title's root cannot be opened: %s", local->message);

		g_error_free(local);
		return block_one(run, "no_root", FALSE, text, error);
	}
	return choose_mode(run, go, error);
}

/* The title's folder, as the end of the sentence that says the import used
 * the folder Axis names because that folder is the title's own ("..., F,
 * where its other episode files are; that folder also holds ..."). */
static const gchar *
folder_what(const Run *run)
{
	if (!film_run(run))
		return "where its other episode files are";
	switch (run->target->folder_from) {
	case AXIS_IMPORT_FOLDER_FROM_RECYCLED:
	case AXIS_IMPORT_FOLDER_FROM_MISSING:
		return "the folder its last file was in";
	case AXIS_IMPORT_FOLDER_FROM_IDENTIFIED:
		return "the folder identification linked to the movie";
	default:
		return "the folder of its file on disk";
	}
}

/* The sentence for a title's own folder used (@shown, @in: " in R (not in
 * S, ...)" or ""), with how its files lie. */
static gchar *
adopted_note(
	const Run   *run,
	const gchar *shown,
	const gchar *in
){
	const AxisImportTarget *t = run->target;

	if (!film_run(run)) {
		if (t->folder_capped)
			return g_strdup_printf("Imported into the series' own folder %s%s, which holds at least %u of its more than %u "
				"episode files on disk.", shown, in, t->folder_files, t->folder_files + t->folder_others);
		if (t->folder_others == 0)
			return g_strdup_printf("Imported into the series' own folder %s%s, where its other episodes are.", shown, in);
		return g_strdup_printf("Imported into the series' own folder %s%s, which holds %u of its %u episode files on "
			"disk; the others are in %u other %s.", shown, in, t->folder_files, t->folder_files + t->folder_others,
			t->folder_places, t->folder_places == 1 ? "place" : "places");
	}
	switch (t->folder_from) {
	case AXIS_IMPORT_FOLDER_FROM_RECYCLED:
		return g_strdup_printf("Imported into the movie's own folder %s%s, where its last file was before it went into "
			"the recycle folder.", shown, in);
	case AXIS_IMPORT_FOLDER_FROM_MISSING:
		return g_strdup_printf("Imported into the movie's own folder %s%s, where its last file was before a scan found "
			"it missing.", shown, in);
	case AXIS_IMPORT_FOLDER_FROM_IDENTIFIED:
		return g_strdup_printf("Imported into the movie's own folder %s%s, which identification linked to the movie.",
			shown, in);
	default:
		break;
	}
	if (t->folder_capped)
		return g_strdup_printf("Imported into the movie's own folder %s%s, which holds at least %u of its more than %u "
			"files on disk.", shown, in, t->folder_files, t->folder_files + t->folder_others);
	if (t->folder_others == 0)
		return g_strdup_printf("Imported into the movie's own folder %s%s, the folder of its %s on disk.", shown, in,
			t->folder_files == 1 ? "file" : "files");
	return g_strdup_printf("Imported into the movie's own folder %s%s, which holds %u of its %u files on disk; %s in %u "
		"other %s.", shown, in, t->folder_files, t->folder_files + t->folder_others, t->folder_others == 1 ?
		"the other is" : "the others are", t->folder_places, t->folder_places == 1 ? "place" : "places");
}

/*
 * Where a title's files go (series-existing-folder, movies-existing-folder),
 * chosen once the run holds the title (set_owner(): no other import of it
 * runs), before the run opens its library folder, so that every guard of
 * the run (the write guard, read-only storage and disks, the room for a
 * copy, a hard link or a copy) is of the library folder chosen:
 *
 * - an import that earlier runs placed or recorded files of keeps their
 *   library folder (import.root_id: recorded before its first file is
 *   placed, and never changed while one is) and their folder, whatever the
 *   files of the title say now, with the season folder each season of a
 *   series got then; a library folder that cannot be written now makes the
 *   import wait for it (the run's guards), never place elsewhere;
 * - else the title's own folder on disk that the owner found
 *   (AxisImportTarget.folder), in its library folder, instead of the folder
 *   Axis names, when the checks allow it; else the folder Axis names, in the
 *   title's library folder, as before.
 *
 * An owner with no own_folder() (a module that names its folders itself)
 * chooses nothing here: its files go to the folder Axis names.
 *
 * Run.place_note: the sentence that says what was chosen and why, when
 * there is one to say.  %TRUE with *@go %FALSE when the import cannot go on
 * (recorded).
 */
static gboolean
choose_place(
	Run       *run,
	gboolean  *go,
	GError   **error
){
	AxisImportTarget *t = run->target;
	g_autoptr(AxisRootInfo) series_root = NULL;
	g_autoptr(AxisRootInfo) root = NULL;
	g_autoptr(AxisDbResult) anchor = NULL;
	g_autofree gchar *own = NULL;
	g_autofree gchar *shown = NULL;
	g_autofree gchar *bytes = NULL;
	g_autofree gchar *id = axis_import_int_text(run->import_id);
	const gchar *noun = title_noun(run);
	const gchar *whose = title_whose(run);
	const gchar *own_shown;
	const gchar *problem;
	const gchar *params[1];
	AxisDbConn *conn;
	GError *local = NULL;
	gboolean axis_form;
	gboolean ok;

	*go = TRUE;
	if (run->owner->info->own_folder == NULL)
		return TRUE;
	/* What earlier runs of the import placed or recorded, before anything
	 * else is asked, so that an import with files placed is always anchored:
	 * the folder of the first file not recorded yet, else of the first
	 * recorded. */
	params[0] = id;
	if (!axis_db_pool_exec(run->self->pool, "SELECT i.root_id, a.top FROM import i LEFT JOIN LATERAL"
	        " (SELECT split_part(f.dest_dir, '/', 1) AS top FROM import_file f WHERE f.import_id = i.id"
	        "  AND " PLACED_ROW
	        "  ORDER BY f.library_file_id IS NULL DESC, f.id LIMIT 1) a ON true WHERE i.id = $1::bigint", 1, params,
	        &anchor, error))
		return FALSE;
	if (axis_db_result_get_n_rows(anchor) > 0 && !axis_db_result_is_null(anchor, 0, 1)) {
		run->anchored = TRUE;
		run->anchor_top = g_strdup(axis_db_result_get_text(anchor, 0, 1));
	}
	/* The title's library folder.  The title has none, or it is gone: the run
	 * carries on without choosing, and the title's own checks block it, as
	 * before.  A lookup that fails otherwise fails the run, to be retried. */
	if (!step(run, "root_lookup", 0, error))
		return FALSE;
	if (t->root_id <= 0)
		return TRUE;
	if (!axis_storage_get_root(run->self->storage, t->root_id, &series_root, &local)) {
		if (g_error_matches(local, AXIS_STORAGE_ERROR, AXIS_STORAGE_ERROR_NOT_FOUND)) {
			g_error_free(local);
			return TRUE;
		}
		g_propagate_error(error, local);
		return FALSE;
	}
	own = own_folder_name(run);
	own_shown = own != NULL ? own : "the folder Axis names for it";
	if (axis_db_result_get_n_rows(anchor) > 0 && !axis_db_result_is_null(anchor, 0, 1)) {
		const gchar *top = axis_db_result_get_text(anchor, 0, 1);
		g_autoptr(AxisRootInfo) placed_root = NULL;
		g_autofree gchar *in = NULL;
		gint64 placed_id = 0;

		if (!axis_db_result_get_int64(anchor, 0, 0, &placed_id) ||
		    !axis_storage_get_root(run->self->storage, placed_id, &placed_root, &local)) {
			g_autofree gchar *exact = axis_library_name_exact(top);
			g_autofree gchar *text = NULL;

			if (local != NULL && !g_error_matches(local, AXIS_STORAGE_ERROR, AXIS_STORAGE_ERROR_NOT_FOUND)) {
				g_propagate_error(error, local);
				return FALSE;
			}
			g_clear_error(&local);
			text = g_strdup_printf("The library folder that an earlier run of this import placed files in is no longer "
				"one of Axis's, so Axis cannot finish this import. The files that run placed are still on the disk, in "
				"the folder %s inside that library folder: dismiss the import, then import what is left by hand or "
				"search again.", exact);
			*go = FALSE;
			return block_one(run, "no_root", FALSE, text, error);
		}
		problem = axis_import_folder_name_problem(top, &bytes);
		if (problem != NULL) {
			g_autofree gchar *exact = axis_library_name_exact(top);
			g_autofree gchar *text = g_strdup_printf("An earlier run of this import placed files in the folder %s in %s, "
				"and its recorded name %s, so the rest of its files cannot go there: dismiss the import.", exact,
				placed_root->name, problem);

			*go = FALSE;
			return block_one(run, "bad_name", FALSE, text, error);
		}
		/* That folder's season folders, and the counts, from the owner. */
		t->folder_root_id = placed_id;
		t->folder = g_strdup(top);
		conn = axis_db_pool_acquire(run->self->pool, error);
		if (conn == NULL)
			return FALSE;
		ok = run->owner->info->own_folder(run->owner->data, conn, t, error);
		axis_db_pool_release(run->self->pool, conn);
		if (!ok)
			return FALSE;
		t->root_id = placed_id;
		run->adopted = g_steal_pointer(&bytes);
		run->adopted_seasons = TRUE;
		/* The folder Axis names, in the title's library folder: said only
		 * when the title has files elsewhere. */
		if (placed_id == series_root->id && own != NULL && strcmp(own, run->adopted) == 0) {
			if (t->folder_others > 0)
				run->place_note = g_strdup_printf("Imported into Axis's own folder for the %s, %s, in %s, where an "
					"earlier run of this import began placing its files.", noun, own_shown, series_root->name);
			return TRUE;
		}
		shown = axis_library_name_display(top);
		in = placed_id != series_root->id ? g_strdup_printf(" in %s (not in %s, %s library folder)",
			placed_root->name, series_root->name, whose) : g_strdup("");
		run->place_note = g_strdup_printf("Imported into %s folder %s%s, where an earlier run of this import began "
			"placing its files.", whose, shown, in);
		return TRUE;
	}

	/* Nothing placed yet: the title's own folder, as its files say now. */
	conn = axis_db_pool_acquire(run->self->pool, error);
	if (conn == NULL)
		return FALSE;
	ok = run->owner->info->own_folder(run->owner->data, conn, t, error);
	axis_db_pool_release(run->self->pool, conn);
	if (!ok)
		return FALSE;
	if (t->folder == NULL) {
		g_autofree gchar *shared = NULL;

		if (t->folder_refused == NULL)
			return TRUE;
		/* The folder Axis names is the one shared with another title: the
		 * files go there, as before, and the import says what is true. */
		if (t->folder_shared != NULL && t->folder_shared_root_id == series_root->id && own != NULL &&
		    axis_import_folder_name_problem(t->folder_shared, &shared) == NULL && strcmp(shared, own) == 0)
			run->place_note = g_strdup_printf("Imported into Axis's own folder for the %s, %s, %s; that folder also "
				"holds files of another title, which may be linked to the wrong title: look at them.", noun, own_shown,
				folder_what(run));
		else
			run->place_note = g_strdup_printf("Imported into Axis's own folder for the %s, %s: %s.", noun, own_shown,
				t->folder_refused);
		return TRUE;
	}
	shown = axis_library_name_display(t->folder);
	/* (The owner reads the name as recorded; read again here, byte for
	 * byte.) */
	problem = axis_import_folder_name_problem(t->folder, &bytes);
	if (problem != NULL) {
		g_autofree gchar *exact = axis_library_name_exact(t->folder);

		run->place_note = g_strdup_printf("Imported into Axis's own folder for the %s, %s: the name of %s, %s, %s, and "
			"Axis uses a folder's name only when it can write it exactly.", noun, own_shown, folder_subject(run), exact,
			problem);
		return TRUE;
	}
	axis_form = t->folder_root_id == series_root->id && own != NULL && strcmp(own, bytes) == 0;
	if (t->folder_root_id != series_root->id) {
		g_autofree gchar *why = NULL;

		if (!axis_storage_get_root(run->self->storage, t->folder_root_id, &root, NULL))
			g_clear_pointer(&root, axis_root_info_free);
		why = elsewhere_refusal(run, series_root, root, &local);
		if (why == NULL && local != NULL) {
			g_propagate_error(error, local);
			return FALSE;
		}
		if (why == NULL)
			why = folder_refusal(run, root, bytes, shown);
		if (why != NULL) {
			run->place_note = g_strdup_printf("Imported into Axis's own folder for the %s, %s, in %s, not into %s "
				"folder %s in %s: %s.", noun, own_shown, series_root->name, whose, shown, root != NULL ? root->name :
				"another library folder", why);
			return TRUE;
		}
		t->root_id = t->folder_root_id;
		if (root->volume_id != series_root->volume_id) {
			run->elsewhere = TRUE;
			run->elsewhere_from = g_strdup(root->name);
			run->elsewhere_shown = g_strdup(shown);
		}
	} else if (!axis_form) {
		g_autofree gchar *why = folder_refusal(run, series_root, bytes, shown);

		if (why != NULL) {
			run->place_note = g_strdup_printf("Imported into Axis's own folder for the %s, %s: %s.", noun, own_shown, why);
			return TRUE;
		}
	}
	run->adopted = g_steal_pointer(&bytes);
	run->adopted_seasons = TRUE;
	/* The folder Axis names, in the title's library folder: as before, said
	 * by nothing. */
	if (axis_form)
		return TRUE;
	{
		g_autofree gchar *in = root != NULL ? g_strdup_printf(" in %s (not in %s, %s library folder)", root->name,
			series_root->name, whose) : g_strdup("");

		run->place_note = adopted_note(run, shown, in);
	}
	return TRUE;
}

/* The owner's other work on the title's files, which the import waits for
 * (AxisImportOwnerInfo.wait_first). */
static gboolean
owner_wait(
	Run       *run,
	gboolean  *go,
	GError   **error
){
	g_autoptr(GError) local = NULL;
	g_autofree gchar *text = NULL;
	const gchar *code = NULL;
	gint64 after_s = 60;
	AxisDbConn *conn;
	gboolean ok;

	*go = TRUE;
	if (run->owner->info->wait_first == NULL)
		return TRUE;
	conn = axis_db_pool_acquire(run->self->pool, error);
	if (conn == NULL)
		return FALSE;
	ok = axis_db_conn_begin(conn, &local) &&
		run->owner->info->wait_first(run->owner->data, conn, run->target, &code, &text, &after_s, &local) &&
		axis_db_conn_commit(conn, &local);
	if (!ok)
		axis_db_conn_rollback(conn, NULL);
	axis_db_pool_release(run->self->pool, conn);
	/* The title's row stayed locked (the removal of its files on a slow disk):
	 * looked at again soon, not left "running" with no reason until the sweep
	 * finds it. */
	if (!ok && g_error_matches(local, AXIS_DB_ERROR, AXIS_DB_ERROR_LOCK_TIMEOUT)) {
		g_autofree gchar *busy = g_strdup_printf("Axis is changing something else of this %s, which takes longer than "
			"usual (deleting a copy of its files, for example). Nothing is imported yet, and Axis looks again in a minute.",
			run->owner->info->noun);

		*go = FALSE;
		/* (Without a line in the title's history, which needs the very row and
		 * would wait for it in vain once more; the import's page says it.) */
		return set_waiting(run, "title_in_use", busy, 60, FALSE, FALSE, error);
	}
	if (!ok) {
		g_propagate_error(error, g_steal_pointer(&local));
		return FALSE;
	}
	if (code == NULL)
		return TRUE;
	*go = FALSE;
	return wait_for(run, code, text, after_s, FALSE, error);
}

/* ── The run ────────────────────────────────────────────────────── */

static gboolean
set_owner(
	Run     *run,
	gboolean *go,
	GError  **error
){
	g_autoptr(AxisDbResult) other = NULL;
	g_autofree gchar *id = axis_import_int_text(run->import_id);
	g_autofree gchar *owner = axis_import_int_text(run->target->owner_id);
	g_autofree gchar *grab = run->target->grab_id > 0 ? axis_import_int_text(run->target->grab_id) : NULL;
	g_autofree gchar *title = run->target->title_id > 0 ? axis_import_int_text(run->target->title_id) : NULL;
	g_autofree gchar *label = axis_import_text_cut(run->target->label != NULL ? run->target->label : "Untitled", 600);
	/* (A series' import starts with the series' library folder when it has none
	 * and nothing placed, so that its first run says it as before, records the
	 * one it chooses once it has chosen it, and keeps it while it has files
	 * placed: choose_place().  A film's whose owner finds its own folder
	 * takes the film's library folder at every run while nothing is placed,
	 * as before, and keeps the one its files are in once they are.) */
	g_autofree gchar *root = run->target->root_id > 0 ? axis_import_int_text(run->target->root_id) : NULL;
	const gchar *params[8];

	*go = FALSE;
	params[0] = id;
	params[1] = run->module;
	params[2] = owner;
	/* A film's imports one at a time, from the first to the last; an owner
	 * that imports file by file (a series: each download its own episodes)
	 * only places one at a time, so that one blocked download does not hold
	 * up the others (0028_series.sql has the index for it). */
	if (!axis_db_pool_exec(run->self->pool, run->owner->info->match != NULL ?
	        "SELECT id FROM import WHERE module = $2 AND owner_id = $3::bigint AND state = 'running'"
	        " AND id <> $1::bigint" :
	        "SELECT id FROM import WHERE module = $2 AND owner_id = $3::bigint"
	        " AND state IN ('waiting', 'running', 'blocked') AND id <> $1::bigint", 3, params, &other, error))
		return FALSE;
	if (axis_db_result_get_n_rows(other) > 0)
		return wait_for(run, "busy", "Another import of the same title is open; this one waits for it.", 60, FALSE,
			error);
	params[1] = owner;
	params[2] = grab;
	params[3] = title;
	params[4] = label;
	params[5] = root;
	params[6] = run->owner->info->match != NULL ? "true" : "false";
	params[7] = run->owner->info->own_folder != NULL ? "true" : "false";
	{
		g_autoptr(AxisDbResult) updated = NULL;
		GError *local = NULL;

		/* Only while it is still open as it was read: the hourly sweep may
		 * have ended it meanwhile (its files gone). */
		if (!axis_db_pool_exec(run->self->pool, "UPDATE import SET owner_id = $2::bigint,"
		        " grab_id = coalesce($3::bigint, grab_id), title_id = coalesce($4::bigint, title_id), title_label = $5,"
		        " root_id = CASE WHEN NOT $7::boolean AND NOT $8::boolean THEN $6::bigint"
		        " WHEN NOT $7::boolean AND " NO_PLACED_ROW " THEN $6::bigint"
		        " WHEN root_id IS NULL AND " NO_PLACED_ROW " THEN $6::bigint ELSE root_id END,"
		        " state = 'running', updated_at = now() WHERE id = $1::bigint"
		        " AND state IN ('waiting', 'running') RETURNING id", 8, params, &updated, &local)) {
			/* File by file: another run began placing between the look and
			 * this (a film's run fails here as it always has). */
			if (run->owner->info->match != NULL && g_error_matches(local, AXIS_DB_ERROR,
			        AXIS_DB_ERROR_UNIQUE_VIOLATION)) {
				g_error_free(local);
				return wait_for(run, "busy", "Another import of the same title is open; this one waits for it.", 60,
					FALSE, error);
			}
			g_propagate_error(error, local);
			return FALSE;
		}
		if (axis_db_result_get_n_rows(updated) == 0) {
			/* Ended meanwhile: nothing more is done. */
			if (run->report != NULL)
				run->report->state = "dismissed";
			return TRUE;
		}
	}
	run->owner_id = run->target->owner_id;
	*go = TRUE;
	return TRUE;
}

/*
 * The checked DVD titles of a download that is the disc folder itself, in
 * the work area of its disk (disc-download-is-the-disc): the walk never
 * finds them there, so each placed one whose file is there, the very file
 * placed, is added to what was found, after the walk's entries, as one of
 * the download's videos.  From @run->disc_rows, or the import's rows when
 * the run has not loaded them.
 */
static gboolean
add_work_titles(
	Run     *run,
	GError **error
){
	g_autoptr(GPtrArray) loaded = NULL;
	const GPtrArray *rows = run->disc_rows;
	gint work = -1;
	guint i;

	if (rows == NULL) {
		if (!axis_import_disc_rows_load(run->self, run->import_id, &loaded, error))
			return FALSE;
		rows = loaded;
	}
	for (i = 0; rows != NULL && i < rows->len; i++) {
		const AxisImportDiscRow *r = g_ptr_array_index(rows, i);
		const gchar *name = NULL;
		AxisImportFound *f;
		struct stat st;
		guint k;
		gboolean known = FALSE;

		if (g_strcmp0(r->state, "placed") != 0 || r->placed_inode <= 0 || r->volume_id != run->source_volume_id ||
		    !axis_import_disc_work_path(r->placed_name, &name))
			continue;
		for (k = 0; k < run->found->len && !known; k++)
			known = g_strcmp0(((AxisImportFound *)g_ptr_array_index(run->found, k))->path, r->placed_name) == 0;
		if (known)
			continue;
		if (work < 0)
			work = axis_import_disc_open_work(run->source, NULL);
		if (work < 0)
			break;
		if (fstatat(work, name, &st, AT_SYMLINK_NOFOLLOW) != 0 || !S_ISREG(st.st_mode) ||
		    (gint64)st.st_ino != r->placed_inode || (gint64)st.st_size != r->output_size)
			continue;
		f = g_new0(AxisImportFound, 1);
		f->position = (gint)run->found->len;
		f->type = AXIS_IMPORT_FOUND_FILE;
		f->path = g_strdup(r->placed_name);
		f->dir = g_strdup(AXIS_VOLUME_WORK_DIR);
		f->name = g_strdup(name);
		f->kind = axis_import_file_kind(f->name, strlen(f->name));
		f->folder = AXIS_IMPORT_FOLDER_PLAIN;
		f->size = (guint64)st.st_size;
		f->inode = (guint64)st.st_ino;
		g_ptr_array_add(run->found, f);
	}
	if (work >= 0)
		close(work);
	return TRUE;
}

/* ── A fake release (block-fake-releases) ───────────────────────── */

/* The first file of the download, in the walk's order, whose name is a
 * program's, a script's or a shortcut's (axis_import_program_kind()); %NULL
 * when none is.  A file anywhere the walk looks counts, in a folder of the
 * download too; a folder the walk leaves out (samples, proofs, screens) is
 * not looked into here either. */
static AxisImportFound *
program_found(GPtrArray *found)
{
	guint i;

	for (i = 0; found != NULL && i < found->len; i++) {
		AxisImportFound *f = g_ptr_array_index(found, i);

		if ((f->type == AXIS_IMPORT_FOUND_FILE || f->type == AXIS_IMPORT_FOUND_LINK) && f->name != NULL &&
		    axis_import_is_program(f->name, strlen(f->name)))
			return f;
	}
	return NULL;
}

/* Whether @year, read from a name, is the title's @wanted, as the import
 * compares a film's year: either one unknown, or one apart at most. */
static gboolean
year_fits(
	gint year,
	gint wanted
){
	return year <= 0 || wanted <= 0 || ABS(year - wanted) <= 1;
}

/*
 * Whether the name of the program @f carries the release's name, or the
 * title's name as the import reads it: the name without its extension (and
 * without a second one that a video, a subtitle or a book carries, as in
 * "Name.mkv.exe"), read as a release name, has the title of the grabbed
 * release's name, or of the title the import is for, compared as the import
 * compares names (axis_release_parse() and axis_release_title_key(), as
 * film_name_is_title() does), with the year as it does.  A name that merely
 * ends in a web address ("www.example.com") reads as the title "www example"
 * and is the title's only when the title is that.
 */
static gboolean
program_carries_name(
	const Run             *run,
	const AxisImportFound *f
){
	g_autofree gchar *ext = NULL;
	g_autofree gchar *more = NULL;
	g_autofree gchar *stem = NULL;
	g_autofree gchar *key = NULL;
	g_autoptr(AxisRelease) parsed = NULL;
	gsize length = strlen(f->name);
	gboolean carries = FALSE;

	/* (As axis_import_program_kind() reads it.) */
	while (length > 0 && (f->name[length - 1] == '.' || f->name[length - 1] == ' '))
		length--;
	ext = axis_import_extension(f->name, length);
	if (ext == NULL)
		return FALSE;
	length -= strlen(ext);
	more = axis_import_extension(f->name, length);
	if (more != NULL) {
		AxisImportFileKind kind = axis_import_file_kind(f->name, length);

		if (kind == AXIS_IMPORT_FILE_VIDEO || kind == AXIS_IMPORT_FILE_SUBTITLE || kind == AXIS_IMPORT_FILE_ARCHIVE ||
		    axis_book_file_format_of_name(f->name, length) != AXIS_BOOK_FORMAT_NONE ||
		    axis_book_file_name_is_prc(f->name, length))
			length -= strlen(more);
	}
	stem = g_strndup(f->name, length);
	parsed = axis_release_parse(stem);
	key = axis_release_title_key(parsed->title);
	if (key == NULL || key[0] == '\0')
		return FALSE;
	if (run->grab != NULL && run->grab->title != NULL) {
		g_autofree gchar *own = axis_release_title_key(run->grab->title);

		carries = own != NULL && strcmp(key, own) == 0 && year_fits(parsed->year, run->grab->year);
	}
	if (!carries && run->target != NULL && run->target->title != NULL) {
		g_autofree gchar *own = axis_release_title_key(run->target->title);

		carries = own != NULL && strcmp(key, own) == 0 && year_fits(parsed->year, run->target->year);
	}
	return carries;
}

/*
 * Whether a program is the sign of a fake release, and which words say why
 * (block-fake-releases).  A program alone is not: many genuine releases
 * carry a small harmless one beside the real files (the best known is the
 * dummy "RARBG_DO_NOT_MIRROR.exe", a few hundred kilobytes).  The download
 * is a fake only when it holds a program AND one of these holds:
 *
 *   1. no file in it would be imported for the title it was grabbed for
 *      (@nothing_imported, from the decision);
 *   2. the program is large, more than %AXIS_IMPORT_PROGRAM_LARGE: no marker
 *      or dummy is that big, and a fake carries a full-size payload;
 *   3. the program's name carries the release's name, or the title's name
 *      as the import reads it (program_carries_name()).
 *
 * Returns: the first program of the download that is one, with *@why, the
 *   words of the rule, or %NULL when none is (every program is then left
 *   alone: program_left_alone())
 */
static AxisImportFound *
fake_program(
	const Run  *run,
	gboolean    nothing_imported,
	gchar     **why
){
	AxisImportFound *first = NULL;
	guint i;

	*why = NULL;
	for (i = 0; run->found != NULL && i < run->found->len; i++) {
		AxisImportFound *f = g_ptr_array_index(run->found, i);

		if ((f->type != AXIS_IMPORT_FOUND_FILE && f->type != AXIS_IMPORT_FOUND_LINK) || f->name == NULL ||
		    !axis_import_is_program(f->name, strlen(f->name)))
			continue;
		if (first == NULL)
			first = f;
		if (f->size > AXIS_IMPORT_PROGRAM_LARGE) {
			g_autofree gchar *size = axis_size_format(f->size);

			*why = g_strdup_printf("The program is large (%s), and no marker or dummy file is that big", size);
			return f;
		}
		if (program_carries_name(run, f)) {
			*why = g_strdup("The program's name carries the name of the release");
			return f;
		}
	}
	if (first != NULL && nothing_imported) {
		*why = g_strdup("No file in the download would be imported for this title");
		return first;
	}
	return NULL;
}

/* Where @f is in the download, as a person reads it: its path below the
 * download's folder, or its name when the download is that one file. */
static gchar *
found_shown(const AxisImportFound *f)
{
	g_autoptr(GString) stored = NULL;
	g_autofree gchar *shown = NULL;

	if (f->path != NULL && f->path[0] != '\0') {
		shown = axis_library_name_display(f->path);
	} else {
		stored = g_string_new(NULL);
		axis_library_name_encode(stored, f->name, strlen(f->name));
		shown = axis_library_name_display(stored->str);
	}
	return axis_import_text_cut(shown, 300);
}

/* A program that does not make the download a fake: never imported, and the
 * import's page says so, with its name ("RARBG_DO_NOT_MIRROR.exe: a program,
 * not imported").  The download is then handled as any finished download:
 * nothing is deleted because of the program. */
static void
programs_left_alone(Run *run)
{
	guint i;

	for (i = 0; run->found != NULL && i < run->found->len; i++) {
		AxisImportFound *f = g_ptr_array_index(run->found, i);
		const gchar *kind;

		if ((f->type != AXIS_IMPORT_FOUND_FILE && f->type != AXIS_IMPORT_FOUND_LINK) || f->name == NULL)
			continue;
		kind = axis_import_program_kind(f->name, strlen(f->name));
		if (kind == NULL)
			continue;
		f->accepted = FALSE;
		f->role = NULL;
		if (f->reasons != NULL) {
			guint k;

			for (k = f->reasons->len; k > 0; k--) {
				if (g_strcmp0(((const AxisImportReason *)g_ptr_array_index(f->reasons, k - 1))->code, "program") == 0)
					g_ptr_array_remove_index(f->reasons, k - 1);
			}
		}
		{
			g_autofree gchar *shown = found_shown(f);

			axis_import_found_reason(f, "program", FALSE, "%s: a program, not imported (%s). It is small, its name has "
				"nothing of the release, and the download holds what is imported, so Axis leaves it alone.", shown,
				kind);
		}
	}
}

/*
 * The download holds a program, a script or a shortcut, and fake_program()
 * found why it is a fake (the "install this codec" lure; @why says which of
 * its three rules held): nothing of it is imported, whatever else it holds.
 * Every file is recorded with why, and the import ends dismissed with the
 * reason fake_release, in the one statement that ends it (as files_gone:
 * running and held by this run, nothing of it placed or moved).  Nothing
 * waits for a person: the follow-up of the title's module does what Block
 * and search again does, as Axis (axis-acquire-follow.c, handle_fakes()):
 * the release on the title's blocklist by its name and its hash, the grab
 * closed, the download removed from its client with its files, and the next
 * best looked for as after a failed download.  An import with no download
 * (a folder a person chose), or one an earlier run placed files of, has no
 * release to give up on, and is blocked instead, saying why.
 */
static gboolean
fake_release(
	Run              *run,
	AxisImportFound  *program,
	const gchar      *why,
	GError          **error
){
	g_autoptr(AxisDbResult) ended = NULL;
	g_autofree gchar *id = axis_import_int_text(run->import_id);
	g_autofree gchar *shown = found_shown(program);
	g_autofree gchar *text = NULL;
	g_autofree gchar *cut = NULL;
	const gchar *kind = axis_import_program_kind(program->name, strlen(program->name));
	const gchar *params[2];
	gint placed;
	guint i;

	placed = axis_import_placed_count(run->self, run->import_id, error);
	if (placed < 0)
		return FALSE;
	g_message("import %" G_GINT64_FORMAT ": the download holds a program (%s): a fake release, nothing of it is "
		"imported", run->import_id, shown);
	/* Nothing to give up on by Axis: a folder a person chose, a download no
	 * grab of Axis's sent (assigned by hand), or one an earlier run placed
	 * files of.  Blocked, for a person, saying why. */
	if (run->download_id <= 0 || placed > 0 || run->target == NULL || run->target->grab_id <= 0) {
		text = g_strdup_printf("The %s holds a program: %s (%s). %s, so it is a fake release, and Axis imports nothing "
			"%sfrom it.%s Delete it, or dismiss this import.", run->download_id > 0 ? "download" : "folder", shown,
			kind, why, placed > 0 ? "more " : "", run->download_id > 0 && placed == 0 ?
			" No search of Axis's grabbed it, so there is no release to put on a blocklist." : "");
		return block_one(run, "program", FALSE, text, error);
	}
	for (i = 0; i < run->found->len; i++) {
		AxisImportFound *f = g_ptr_array_index(run->found, i);
		const gchar *its = f->name != NULL && f->type != AXIS_IMPORT_FOUND_FOLDER ?
			axis_import_program_kind(f->name, strlen(f->name)) : NULL;

		f->accepted = FALSE;
		f->role = NULL;
		/* (The one that makes it a fake is the one the follow-up names.) */
		if (its != NULL && f == program)
			axis_import_found_reason(f, "program", FALSE, "A program, script or shortcut (%s). %s: the download is a "
				"fake release.", its, why);
		else if (its != NULL)
			axis_import_found_reason(f, "fake_release", FALSE, "Not imported: a program, script or shortcut (%s) in a "
				"download that is a fake release.", its);
		else
			axis_import_found_reason(f, "fake_release", FALSE, "Not imported: the download holds a program, so it is "
				"a fake release, and Axis imports nothing from it.");
	}
	if (!store_found(run, error) || !step(run, "fake_release", 0, error))
		return FALSE;
	text = g_strdup_printf("Fake release: the download held a program (%s). %s. Axis imported nothing from it, puts the "
		"release on the blocklist, asks the download client to remove it with its files, and searches again as after "
		"a failed download.", shown, why);
	cut = axis_import_text_cut(text, 2000);
	params[0] = id;
	params[1] = cut;
	if (!axis_db_pool_exec(run->self->pool, "UPDATE import i SET state = 'dismissed', reason = 'fake_release',"
	        " reason_text = $2, blockers = '[]', retry_after = NULL, finished_at = now(), updated_at = now()"
	        " WHERE i.id = $1::bigint AND i.state = 'running'"
	        " AND NOT EXISTS (SELECT 1 FROM import_file f WHERE f.import_id = i.id AND (f.step IS NOT NULL"
	        "  OR f.library_file_id IS NOT NULL OR f.source_state IS NOT NULL))"
	        " RETURNING i.id", 2, params, &ended, error))
		return FALSE;
	if (axis_db_result_get_n_rows(ended) == 0)
		return block_one(run, "program", FALSE, text, error);
	if (run->report != NULL) {
		run->report->state = "dismissed";
		run->report->reason = "fake_release";
	}
	return TRUE;
}

/*
 * The run of an album whose owner refused the download (axis-import-
 * album.c): nothing of it is filed, and the import ends dismissed with the
 * reason "refused" and the owner's words, in the one statement that ends it
 * (running and held by this run, nothing of it placed or moved), as a fake
 * release's does.  Nothing waits for a person: the follow-up of the album's
 * module puts the release on its blocklist, closes the grab and looks for
 * the next best (axis-acquire-follow.c, handle_refused()).  One with
 * nothing to give up on (no grab of Axis's) is blocked instead; so is one
 * whose download gave the library a file by an import before this one, which
 * is never refused (its release is not put on a blocklist for it, nor its
 * download deleted).
 */
static gboolean
album_refused(
	Run     *run,
	GError **error
){
	g_autoptr(AxisDbResult) ended = NULL;
	g_autofree gchar *id = axis_import_int_text(run->import_id);
	g_autofree gchar *text = NULL;
	g_autofree gchar *cut = NULL;
	const gchar *said = run->units.summary != NULL ? run->units.summary : "The download is not this album.";
	const gchar *params[2];

	if (run->download_id <= 0 || run->target == NULL || run->target->grab_id <= 0) {
		text = g_strdup_printf("%s No search of Axis's grabbed it, so there is no release to put on a blocklist: "
			"delete it, or dismiss this import.", said);
		return block_one(run, "refused", FALSE, text, error);
	}
	if (!step(run, "refused", 0, error))
		return FALSE;
	text = g_strdup_printf("Refused: %s Axis filed nothing from it, %sremoves the download from its client with its files, "
		"and searches again.", said, run->units.no_block ? "" : "puts the release on the album's blocklist, ");
	cut = axis_import_text_cut(text, 2000);
	params[0] = id;
	params[1] = cut;
	if (!axis_db_pool_exec(run->self->pool, "UPDATE import i SET state = 'dismissed', reason = 'refused',"
	        " reason_text = $2, blockers = '[]', retry_after = NULL, finished_at = now(), updated_at = now()"
	        " WHERE i.id = $1::bigint AND i.state = 'running'"
	        " AND NOT EXISTS (SELECT 1 FROM import_file f WHERE f.import_id = i.id AND (f.step IS NOT NULL"
	        "  OR f.library_file_id IS NOT NULL OR f.source_state IS NOT NULL))"
	        " AND NOT EXISTS (SELECT 1 FROM import j JOIN import_file f ON f.import_id = j.id"
	        "  WHERE j.download_id = i.download_id AND f.library_file_id IS NOT NULL)"
	        " RETURNING i.id", 2, params, &ended, error))
		return FALSE;
	if (axis_db_result_get_n_rows(ended) == 0) {
		g_free(text);
		text = g_strdup_printf("%s Files of this download are in the library already, so Axis neither refuses it nor "
			"puts its release on the blocklist: retry the import once that is put right, or dismiss it.", said);
		return block_one(run, "refused", FALSE, text, error);
	}
	g_message("import %" G_GINT64_FORMAT ": refused by its owner: %s", run->import_id, said);
	if (run->report != NULL) {
		run->report->state = "dismissed";
		run->report->reason = "refused";
	}
	return TRUE;
}

/*
 * The run of an album with nothing to file (every song the download brings
 * is the album's already): the import ends dismissed with the reason
 * nothing_wanted, in the one statement that ends it (running and held by
 * this run, nothing of it placed or moved), and its grab is let go (the
 * owner's stuck()) in the same transaction.  The download is left with its
 * client, and its release is not put on a blocklist: it is not at fault.
 * Nothing waits for a person, and no later import of the album waits for
 * this one (set_owner()).  One that something of it was placed for is
 * blocked instead, as before; with @settled (a run taken up again, whose
 * steps recover() settled and that filed nothing), only a file in the
 * library keeps it from ending.
 */
static gboolean
album_left(
	Run      *run,
	gboolean  settled,
	GError  **error
){
	g_autoptr(AxisDbResult) ended = NULL;
	g_autofree gchar *id = axis_import_int_text(run->import_id);
	g_autofree gchar *text = NULL;
	g_autofree gchar *cut = NULL;
	const gchar *said = run->units.summary != NULL ? run->units.summary : "The download brings no song the album lacks.";
	const gchar *params[3];
	AxisDbConn *conn;
	gboolean ok;

	/* (An import of a folder put into an import folder has no download.) */
	text = g_strcmp0(run->kind, "folder") == 0 ? g_strdup_printf("Nothing filed: %s Its files were left where they "
		"are.", said) : run->replacing ? g_strdup_printf("No file of the album was replaced. %s The download was left with "
		"its client.", said) : g_strdup_printf("Nothing filed: %s The download was left with its client, and its release is "
		"not put on the blocklist.", said);
	cut = axis_import_text_cut(text, 2000);
	params[0] = id;
	params[1] = cut;
	params[2] = settled ? "t" : "f";
	conn = axis_db_pool_acquire(run->self->pool, error);
	if (conn == NULL)
		return FALSE;
	ok = axis_db_conn_begin(conn, error) &&
		axis_db_conn_exec(conn, "UPDATE import i SET state = 'dismissed', reason = 'nothing_wanted',"
			" reason_text = $2, blockers = '[]', retry_after = NULL, finished_at = now(), updated_at = now()"
			" WHERE i.id = $1::bigint AND i.state = 'running'"
			" AND NOT EXISTS (SELECT 1 FROM import_file f WHERE f.import_id = i.id AND (f.library_file_id IS NOT NULL"
			"  OR (NOT $3::boolean AND (f.step IS NOT NULL OR f.source_state IS NOT NULL))))"
			" RETURNING i.id", 3, params, &ended, error);
	if (ok && axis_db_result_get_n_rows(ended) > 0 && run->target != NULL && run->owner->info->stuck != NULL)
		ok = run->owner->info->stuck(run->owner->data, conn, run->target, "nothing_wanted", cut, error);
	ok = ok && axis_db_conn_commit(conn, error);
	axis_db_conn_rollback(conn, NULL);
	axis_db_pool_release(run->self->pool, conn);
	if (!ok)
		return FALSE;
	if (axis_db_result_get_n_rows(ended) == 0)
		return block_with(run, run->units.code, run->units.summary, run->units.blockers, error);
	history(run, "import_blocked", text);
	if (run->report != NULL) {
		run->report->state = "dismissed";
		run->report->reason = "nothing_wanted";
	}
	return TRUE;
}

/*
 * The run of an album taken up again (an earlier run of it placed files)
 * whose owner would refuse the download now, or finds nothing more in it to
 * file: what was filed stays, and the import ends partly imported (its grab
 * closed so by the owner's finished()), so that nothing offers to put the
 * release on a blocklist or to delete a download that filed songs.  One with
 * a file left half placed by a run that died is blocked for a person to look
 * at, its grab left open so that the album's notice links to it.
 */
static gboolean
album_resumed_end(
	Run     *run,
	GError **error
){
	g_autoptr(GPtrArray) placed = load_placed(run, error);
	g_autofree gchar *id = axis_import_int_text(run->import_id);
	g_autofree gchar *retention = axis_import_int_text(run->settings.retention_s);
	g_autofree gchar *text = NULL;
	const gchar *said = run->units.summary != NULL ? run->units.summary : "The download is not this album.";
	const gchar *params[2];
	guint filed = 0;
	guint half = 0;
	guint i;
	Finish f;

	if (placed == NULL)
		return FALSE;
	for (i = 0; i < placed->len; i++) {
		const Placed *p = g_ptr_array_index(placed, i);
		static const gchar *const placing[] = { "temp", "copying", "copied", "verifying", "published", NULL };

		if (p->library_file_id > 0)
			filed++;
		else if (p->step != NULL && g_strv_contains(placing, p->step))
			half++;
	}
	/* A file left between its copy and its name, or named and not yet
	 * recorded (recover() settled what it could): blocked with the grab
	 * left open, never as nothing wanted, which closes it, so that the
	 * album's notice links to the import, which waits for a person to retry
	 * it or to dismiss it, which settles that file. */
	if (half > 0) {
		g_autofree gchar *words = g_strdup_printf("%s An earlier run of this import left a file half placed: retry the "
			"import, or dismiss it on its page, which settles that file.", said);

		return block_one(run, run->units.refused ? "refused" : "half_placed", FALSE, words, error);
	}
	/* Nothing filed: refused, a person looks, as before; nothing more to
	 * file, it ends as any download that brings nothing. */
	if (filed == 0)
		return run->units.refused ? block_one(run, "refused", FALSE, said, error) : album_left(run, TRUE, error);
	text = g_strdup_printf("Partly imported: %u %s of this download %s in the library. Axis files nothing more from it "
		"now: %s The download was left with its client, and its release is not put on the blocklist. Retry the import "
		"once that is put right.", filed, filed == 1 ? "song" : "songs", filed == 1 ? "is" : "are", said);
	if (run->replacing) {
		g_free(text);
		text = g_strdup_printf("%u of the album's songs %s the file of this download now, and Axis replaces no more: %s "
			"Each song has a whole file. Retry the import once that is put right, or dismiss it to leave the album as it "
			"is.", filed, filed == 1 ? "has" : "have", said);
		g_free(retention);
		retention = axis_import_int_text(MAX(run->settings.retention_s, run->target->album_replace_kept_s));
	}
	params[0] = id;
	params[1] = text;
	memset(&f, 0, sizeof(f));
	f.run = run;
	f.sql = "UPDATE import SET state = 'partial', finished_at = now(), updated_at = now(), reason = 'partly_imported',"
		" reason_text = left($2, 2000), blockers = '[]', retry_after = NULL"
		" WHERE id = $1::bigint AND state = 'running' RETURNING id";
	f.n_params = 2;
	f.params = params;
	f.retention = retention;
	f.complete = FALSE;
	f.finished = TRUE;
	f.kind = "import_blocked";
	f.text = text;
	if (!axis_db_pool_transact(run->self->pool, "recording an import", finish_work, &f, error))
		return FALSE;
	if (run->report != NULL) {
		run->report->state = "partial";
		run->report->reason = "partly_imported";
	}
	return step(run, "recorded", 0, error);
}

/* The walk and the probe of the source; %TRUE with *@go %FALSE when the
 * import waits, is blocked or ended as a fake release (recorded). */
static gboolean
read_source(
	Run       *run,
	gboolean  *go,
	gboolean  *tool_missing,
	GError   **error
){
	g_autofree gchar *problem = NULL;
	AxisImportFound *program;
	g_autofree gchar *why = NULL;
	gboolean is_file = FALSE;
	GError *local = NULL;

	*go = FALSE;
	*tool_missing = FALSE;
	g_clear_pointer(&run->found, g_ptr_array_unref);
	g_clear_pointer(&run->discs, g_ptr_array_unref);
	g_clear_pointer(&run->disc_rows, g_ptr_array_unref);
	if (!axis_import_walk(run->source, run->source_path, &run->found, &is_file, &problem, &local)) {
		if (local->domain == AXIS_STORAGE_ERROR) {
			g_autofree gchar *text = g_strdup_printf("The download's disk went away while it was read: %s",
				local->message);

			g_error_free(local);
			return wait_for(run, "source_offline", text, 60, FALSE, error);
		}
		g_propagate_error(error, local);
		return FALSE;
	}
	if (problem != NULL) {
		gint absent = axis_import_source_absent(run->source, run->source_path, NULL);
		gint placed = absent == 1 ? axis_import_placed_count(run->self, run->import_id, error) : 0;

		if (placed < 0)
			return FALSE;
		/* Deleted or moved by something else before anything of it was
		 * imported: a final state, saying so, and its title wanted again
		 * (the follow-up closes its grab). */
		if (absent == 1 && placed == 0 && run->download_id > 0) {
			gboolean done = FALSE;

			if (!axis_import_files_gone(run->self, run->import_id, FALSE, &done, error))
				return FALSE;
			if (run->report != NULL) {
				run->report->state = "dismissed";
				run->report->reason = "files_gone";
			}
			return TRUE;
		}
		/* Everything of it the import took was moved out already (a run taken
		 * up again): the rest is in its rows. */
		if (absent == 1 && placed > 0) {
			run->found = g_ptr_array_new_with_free_func((GDestroyNotify)axis_import_found_free);
		} else {
			return block_one(run, "source_problem", FALSE, problem, error);
		}
	} else {
		/* Seen, and what the folder imported from is (for its removal after a
		 * move, when the files are not in it any more). */
		guint64 inode = 0;

		if (axis_import_source_absent(run->source, run->source_path, &inode) == 0 && inode > 0) {
			g_autofree gchar *id = axis_import_int_text(run->import_id);
			g_autofree gchar *ino = axis_import_int_text((gint64)inode);
			const gchar *params[2];

			params[0] = id;
			params[1] = ino;
			if (!axis_db_pool_exec(run->self->pool, "UPDATE import SET seen_at = now(),"
			        " source_inode = coalesce(source_inode, $2::bigint) WHERE id = $1::bigint", 2, params, NULL, error))
				return FALSE;
		}
	}
	/* A large program, or one whose name carries the release's: a fake
	 * release, of which nothing is imported (block-fake-releases).  Before
	 * anything is probed or decided, for every module.  A small program of
	 * another name is a fake only when nothing else would be imported, which
	 * the decision says (program_after_decision()). */
	program = fake_program(run, FALSE, &why);
	if (program != NULL)
		return fake_release(run, program, why, error);
	/* A book's: no disc folder, and nothing probed (axis-import-book.c reads
	 * the one file it takes). */
	if (run->book) {
		*go = TRUE;
		return TRUE;
	}
	/* An album's: no disc folder either, and its audio files probed. */
	if (run->album) {
		axis_import_album_kinds(run->found);
		if (!axis_import_probe_audio(run->self->probe, run->source, run->source_path, run->found, &local)) {
			if (g_error_matches(local, AXIS_PROBE_ERROR, AXIS_PROBE_ERROR_TOOL)) {
				g_autofree gchar *text = g_strdup_printf("The probe cannot run, so the download's audio files cannot be "
					"checked: %s", local->message);

				g_error_free(local);
				return wait_for(run, "probe_tool", text, PROBE_RETRY_S, FALSE, error);
			}
			if (local->domain == AXIS_STORAGE_ERROR || g_error_matches(local, AXIS_PROBE_ERROR,
			    AXIS_PROBE_ERROR_UNAVAILABLE)) {
				g_autofree gchar *text = g_strdup_printf("The download could not be read: %s", local->message);

				g_error_free(local);
				return wait_for(run, "source_offline", text, 60, FALSE, error);
			}
			g_propagate_error(error, local);
			return FALSE;
		}
		*go = TRUE;
		return TRUE;
	}
	/* Disc folders first: their files are the disc's, and no VOB is probed
	 * as a film of its own. */
	run->discs = axis_import_discs_find(run->source, run->source_path, run->found);
	if (!axis_import_disc_rows_load(run->self, run->import_id, &run->disc_rows, error) ||
	    !axis_import_discs_store(run->self, run->import_id, run->discs, error) || !add_work_titles(run, error))
		return FALSE;
	if (!axis_import_probe_found(run->self->probe, run->source, run->source_path, run->found, &local)) {
		if (g_error_matches(local, AXIS_PROBE_ERROR, AXIS_PROBE_ERROR_TOOL)) {
			*tool_missing = TRUE;
			g_clear_error(&local);
		} else if (local->domain == AXIS_STORAGE_ERROR || g_error_matches(local, AXIS_PROBE_ERROR,
		           AXIS_PROBE_ERROR_UNAVAILABLE)) {
			g_autofree gchar *text = g_strdup_printf("The download could not be read: %s", local->message);

			g_error_free(local);
			return wait_for(run, "source_offline", text, 60, FALSE, error);
		} else {
			g_propagate_error(error, local);
			return FALSE;
		}
	}
	*go = TRUE;
	return TRUE;
}

/*
 * After the decision, a program the download holds (block-fake-releases):
 * when @code, the code of the import's block, says that no file of it would
 * be imported for the title, the download is a fake release (rule 1 of
 * fake_program()) and the import ends so (*@ended); when it does not, every
 * program is left alone, and the import goes on as it would without it.
 * Nothing is judged when the files were assigned by hand, a file was chosen,
 * a run placed files, or the import has no grab of Axis's: a person's
 * decision stands, and the block says its own reason.
 */
static gboolean
program_after_decision(
	Run          *run,
	gboolean      blocked,
	const gchar  *code,
	gboolean      resume,
	gboolean     *ended,
	GError      **error
){
	static const gchar *const nothing[] = {
		"nothing_wanted", "no_video", "archive", "no_book", "format_not_taken", NULL
	};
	g_autofree gchar *why = NULL;
	AxisImportFound *program;
	gboolean none = FALSE;
	guint i;

	*ended = FALSE;
	if (program_found(run->found) == NULL)
		return TRUE;
	for (i = 0; blocked && code != NULL && nothing[i] != NULL; i++)
		none = none || strcmp(code, nothing[i]) == 0;
	if (none && !resume && run->assigned == NULL && run->chosen < 0 && !waits_for_assignment(run) &&
	    run->download_id > 0 && run->target != NULL && run->target->grab_id > 0) {
		program = fake_program(run, TRUE, &why);
		if (program != NULL) {
			*ended = TRUE;
			return fake_release(run, program, why, error);
		}
	}
	programs_left_alone(run);
	return TRUE;
}

/*
 * A DVD title to assemble (dvd-disc-folders): the one the decision picked,
 * or the next one a person chose for a series.  Its row is made when it has
 * none, then it is taken one step on (axis_import_disc_advance()): the
 * import waits for its job, or is blocked saying why, or (*@placed) the
 * title's checked file is in the download now and the run looks again.
 */
static gboolean
disc_go(
	Run      *run,
	gint      disc_index,
	guint     title,
	gboolean *placed,
	GError  **error
){
	const AxisImportDisc *disc = g_ptr_array_index(run->discs, disc_index);
	g_autofree gchar *text = NULL;
	AxisImportDiscRow *row = NULL;
	AxisImportDiscStep stepped = AXIS_IMPORT_DISC_BLOCKED;
	const gchar *code = NULL;
	guint i;

	*placed = FALSE;
	for (i = 0; run->disc_rows != NULL && i < run->disc_rows->len && row == NULL; i++) {
		AxisImportDiscRow *r = g_ptr_array_index(run->disc_rows, i);

		if (r->title == title && g_strcmp0(r->folder, disc->stored) == 0)
			row = r;
	}
	if (row == NULL) {
		g_autofree gchar *id = axis_import_int_text(run->import_id);
		g_autofree gchar *number = axis_import_int_text(title);
		const gchar *params[3];

		params[0] = id;
		params[1] = disc->stored;
		params[2] = number;
		g_clear_pointer(&run->disc_rows, g_ptr_array_unref);
		if (!axis_db_pool_exec(run->self->pool, "INSERT INTO import_disc_title (import_id, folder, title)"
		        " VALUES ($1::bigint, $2, $3::integer) ON CONFLICT (import_id, folder, title) DO NOTHING", 3, params,
		        NULL, error) ||
		    !axis_import_disc_rows_load(run->self, run->import_id, &run->disc_rows, error))
			return FALSE;
		for (i = 0; i < run->disc_rows->len && row == NULL; i++) {
			AxisImportDiscRow *r = g_ptr_array_index(run->disc_rows, i);

			if (r->title == title && g_strcmp0(r->folder, disc->stored) == 0)
				row = r;
		}
		if (row == NULL) {
			g_set_error_literal(error, AXIS_IMPORT_ERROR, AXIS_IMPORT_ERROR_NOT_FOUND, "the DVD title's row is gone");
			return FALSE;
		}
	}
	if (!axis_import_disc_advance(run->self, run->import_id, disc, row, run->source_volume_id, run->source_path,
	        &stepped, &code, &text, error))
		return FALSE;
	switch (stepped) {
	case AXIS_IMPORT_DISC_PLACED:
		g_debug("import %" G_GINT64_FORMAT ": %s", run->import_id, text);
		*placed = TRUE;
		return TRUE;
	case AXIS_IMPORT_DISC_WAIT:
		return wait_for(run, code, text, 600, FALSE, error);
	default:
		return block_one(run, code, FALSE, text, error);
	}
}

/* For a series: the first title a person chose that is not placed yet, as
 * the disc's index and its number; FALSE when every one is placed.  One
 * whose disc is not in the download any more blocks (*@gone). */
static gboolean
disc_next_unplaced(
	Run      *run,
	gint     *disc_index,
	guint    *title,
	gboolean *gone
){
	guint i;

	*gone = FALSE;
	for (i = 0; run->disc_rows != NULL && i < run->disc_rows->len; i++) {
		const AxisImportDiscRow *r = g_ptr_array_index(run->disc_rows, i);

		if (g_strcmp0(r->state, "placed") == 0)
			continue;
		*disc_index = axis_import_disc_index(run->discs, r->folder);
		*title = r->title;
		*gone = *disc_index < 0;
		return TRUE;
	}
	return FALSE;
}

static gboolean
decide(
	Run       *run,
	gboolean  *go,
	GError   **error
){
	guint round;

	*go = FALSE;
	/* Twice at most: a DVD title placed in the download by the first round
	 * is imported by the second. */
	for (round = 0; round < 2; round++) {
	AxisImportExpect expect;
	gboolean tool_missing = FALSE;
	gboolean placed = FALSE;

	*go = FALSE;
	axis_import_verdict_clear(&run->verdict);
	if (!read_source(run, go, &tool_missing, error))
		return FALSE;
	if (!*go)
		return TRUE;
	*go = FALSE;
	memset(&expect, 0, sizeof(expect));
	expect.target = run->target;
	expect.owner = run->owner->info;
	expect.owner_data = run->owner->data;
	expect.settings = &run->settings;
	expect.grab = run->grab;
	expect.grab_size = -1;
	expect.protocol = run->protocol_known ? run->protocol : AXIS_DOWNLOAD_TORRENT;
	expect.chosen = run->chosen;
	expect.overrides = run->overrides;
	expect.probe_tool_missing = tool_missing;
	expect.now_us = g_get_real_time();
	expect.assigned = run->assigned;
	expect.discs = run->discs;
	expect.disc_rows = run->disc_rows;
	if (run->book)
		axis_import_book_decide(&expect, run->source, run->source_path, run->found, run->attempts, &run->verdict);
	else
		axis_import_decide(&expect, run->found, run->attempts, &run->verdict);
	{
		gboolean ended = FALSE;

		if (!program_after_decision(run, run->verdict.blocked, run->verdict.code, FALSE, &ended, error))
			return FALSE;
		if (ended)
			return TRUE;
	}
	if (waits_for_assignment(run))
		nothing_accepted(run);
	if (!store_found(run, error))
		return FALSE;
	if (!step(run, "decided", 0, error))
		return FALSE;
	if (waits_for_assignment(run))
		return block_waiting(run, error);
	if (run->verdict.blocked)
		return block_with(run, run->verdict.code, run->verdict.summary, run->verdict.blockers, error);
	if (run->verdict.retry_probe)
		return wait_for(run, run->verdict.code, run->verdict.summary, (gint64)PROBE_RETRY_S * (run->attempts + 1), TRUE,
			error);
	if (run->verdict.disc_index >= 0) {
		if (!disc_go(run, run->verdict.disc_index, run->verdict.disc_title, &placed, error))
			return FALSE;
		if (placed && round == 0)
			continue;
		if (placed)
			return wait_for(run, "disc_assembled", "The DVD's title is assembled and in the download; the import "
				"looks again.", 0, FALSE, error);
		return TRUE;
	}
	*go = TRUE;
	return TRUE;
	}
	return TRUE;
}

/* ── Handing a book over (add-books-module, stage 2) ────────────── */

/*
 * A book whose library folder is an ingest folder (AXIS_ROOT_MODE_HANDOVER):
 * another program, a library application such as Calibre-Web-Automated,
 * watches that folder, takes each file that appears in it and removes it.
 * The folder must never hold a part of a file, nor the file under another
 * name than its own, and Axis keeps nothing there.  So the file is written
 * where the application never looks, and appears in the folder by one
 * rename:
 *
 *   copying   import_handover: the folder, the download's file (its path in
 *             the download and its inode), the work file's name and the name
 *             it gets, recorded BEFORE anything is made, in the transaction
 *             that holds the folder's row and finds it an ingest folder still
 *             (kind_held()); then a verified copy of the download's file
 *             written to the volume's work area as
 *             ".axis-work/.axis-partial-<import id>" (its inode recorded as
 *             soon as it is made: axis_volume_write_copy_temp()).  Always a
 *             copy, whatever import.take_files says: the application may
 *             change or delete the file it takes, and the download's file is
 *             never what it gets.  A book whose check gave no SHA-256 is not
 *             copied at all.
 *   copied    the copy's SHA-256 that of the file the decision read, and
 *             only then: the row's SHA-256 is always the decision's.  A copy
 *             that is not the file that was checked is removed, never kept.
 *   handed    the copy made readable by others (0644) and flushed, then
 *             renamed into the folder's top under its name, never over a name
 *             (axis_volume_write_hand_over()): the application sees one whole
 *             file appear, by a move into its folder.  Once the kernel has
 *             made the rename the file is handed over, whatever is at the
 *             name a moment later.
 *   recorded  one transaction: the owner's record of the hand-over (its
 *             book_handover), the import's mode and folder
 *   finish    as any import's: the import imported, the download done with
 *             and removed from its client as after a copy
 *
 * The work file is removed only once 'removing' is recorded, so that a run
 * taken up after a crash (handover_settle()) can tell what became of it: in
 * 'copying' or 'removing' it removes the work file if it is there and
 * starts again; in 'copied' it finds the file at its name in the folder (by
 * the work file's inode: handed; a second name of it left in the work area by
 * a link and a removal cut short goes), or the work file still there and
 * still the copy that was verified (handed now), or another file there, which
 * is never removed whatever its inode is (blocked; 'removing' with no inode
 * records it, and a retry blocks again while it is there and starts afresh
 * once it is gone), or neither, both looked at
 * and found absent (handed, and taken by the application before the run came
 * back, as nothing else removes a work file of an open import); a lookup that
 * fails otherwise (the work area or the folder gone or unreadable) concludes
 * nothing, removes nothing and waits; in 'handed' it records; in 'recorded'
 * it finishes.
 *
 * A hand-over that cannot be made writes nothing in the folder: a name
 * that is taken there, a folder that is missing, that is a link or on
 * another filesystem, or that Axis may not write to, blocks the import with
 * what to put right; no room waits.  Its work file is removed when the
 * download's file is still there, and kept (said, and handed over by a
 * retry) when it is the verified copy and the only copy left.
 */

#define HANDOVER_FILE_MODE 0644

static void
handover_clear(Run *run)
{
	g_clear_pointer(&run->ho_step, g_free);
	g_clear_pointer(&run->ho_folder, g_free);
	g_clear_pointer(&run->ho_source_path, g_free);
	g_clear_pointer(&run->ho_work_name, g_free);
	g_clear_pointer(&run->ho_dest_name, g_free);
	g_clear_pointer(&run->ho_sha256, g_free);
	run->ho_root_id = 0;
	run->ho_volume_id = 0;
	run->ho_source_inode = 0;
	run->ho_work_inode = 0;
	run->ho_dest_inode = 0;
	run->ho_size = 0;
}

/* The import's import_handover row, into the run. */
static gboolean
handover_load(
	Run     *run,
	GError **error
){
	g_autoptr(AxisDbResult) row = NULL;
	g_autoptr(GString) name = NULL;
	g_autofree gchar *id = axis_import_int_text(run->import_id);
	const gchar *params[1];
	gint64 v = 0;

	handover_clear(run);
	params[0] = id;
	if (!axis_db_pool_exec(run->self->pool, "SELECT step, root_id, volume_id, folder, source_path, source_inode,"
	        " work_name, coalesce(work_inode, 0), dest_name, coalesce(dest_inode, 0), size_bytes, sha256"
	        " FROM import_handover WHERE import_id = $1::bigint", 1, params, &row, error))
		return FALSE;
	if (axis_db_result_get_n_rows(row) == 0)
		return TRUE;
	if (!axis_library_name_decode(axis_db_result_get_text(row, 0, 8), &name)) {
		g_set_error_literal(error, AXIS_IMPORT_ERROR, AXIS_IMPORT_ERROR_INVALID, "The book's hand-over is not recorded "
			"as it should be.");
		return FALSE;
	}
	run->ho_step = g_strdup(axis_db_result_get_text(row, 0, 0));
	axis_db_result_get_int64(row, 0, 1, &run->ho_root_id);
	axis_db_result_get_int64(row, 0, 2, &run->ho_volume_id);
	run->ho_folder = g_strdup(axis_db_result_get_text(row, 0, 3));
	run->ho_source_path = g_strdup(axis_db_result_get_text(row, 0, 4));
	axis_db_result_get_int64(row, 0, 5, &run->ho_source_inode);
	run->ho_work_name = g_strdup(axis_db_result_get_text(row, 0, 6));
	axis_db_result_get_int64(row, 0, 7, &v);
	run->ho_work_inode = (guint64)v;
	run->ho_dest_name = g_strdup(name->str);
	axis_db_result_get_int64(row, 0, 9, &v);
	run->ho_dest_inode = (guint64)v;
	axis_db_result_get_int64(row, 0, 10, &v);
	run->ho_size = (guint64)v;
	run->ho_sha256 = g_strdup(axis_db_result_get_text(row, 0, 11));
	return TRUE;
}

/* The row's step, with what the run knows of the files by now. */
static gboolean
handover_write(
	Run          *run,
	const gchar  *step_name,
	GError      **error
){
	g_autofree gchar *id = axis_import_int_text(run->import_id);
	g_autofree gchar *work = run->ho_work_inode > 0 ? axis_import_int_text((gint64)run->ho_work_inode) : NULL;
	g_autofree gchar *dest = run->ho_dest_inode > 0 ? axis_import_int_text((gint64)run->ho_dest_inode) : NULL;
	const gchar *params[5];

	params[0] = id;
	params[1] = step_name;
	params[2] = work;
	params[3] = dest;
	params[4] = run->ho_sha256;
	if (!axis_db_pool_exec(run->self->pool, "UPDATE import_handover SET step = $2, work_inode = $3::bigint,"
	        " dest_inode = $4::bigint, sha256 = $5, updated_at = now() WHERE import_id = $1::bigint", 5, params, NULL,
	        error))
		return FALSE;
	g_free(run->ho_step);
	run->ho_step = g_strdup(step_name);
	return TRUE;
}

/* The row gone: nothing of the hand-over is on any disk. */
static gboolean
handover_drop(
	Run     *run,
	GError **error
){
	g_autofree gchar *id = axis_import_int_text(run->import_id);
	const gchar *params[1];

	params[0] = id;
	if (!axis_db_pool_exec(run->self->pool, "DELETE FROM import_handover WHERE import_id = $1::bigint", 1, params, NULL,
	        error))
		return FALSE;
	handover_clear(run);
	return TRUE;
}

/* The work area at the top of the folder's volume, made when @make. */
static gint
handover_work_area(
	Run       *run,
	gboolean   make,
	GError   **error
){
	gint fd;

	if (make)
		return axis_volume_write_mkdir(run->dest, axis_volume_guard_get_fd(run->dest), AXIS_VOLUME_WORK_DIR, 0700, NULL,
			NULL, error);
	fd = openat(axis_volume_guard_get_fd(run->dest), AXIS_VOLUME_WORK_DIR, O_RDONLY | O_DIRECTORY | O_NOFOLLOW |
		O_NOCTTY | O_CLOEXEC);
	if (fd < 0) {
		gint err = errno;

		if (err == ELOOP || err == ENOTDIR)
			g_set_error_literal(error, AXIS_STORAGE_ERROR, AXIS_STORAGE_ERROR_NOT_CONTAINED, "Something that is not a "
				"folder is where the work area should be.");
		else
			g_set_error(error, G_IO_ERROR, g_io_error_from_errno(err), "The work area cannot be opened: %s",
				g_strerror(err));
	}
	return fd;
}

typedef struct
{
	Run      *run;
	gboolean  recorded;
} HandCopy;

/* The copy's steps: its inode recorded before any data is written. */
static gboolean
handover_copy_step(
	gpointer   data,
	guint64    ino,
	guint64    written,
	GError   **error
){
	HandCopy *hc = data;
	Run *run = hc->run;

	(void)written;
	if (!hc->recorded) {
		run->ho_work_inode = ino;
		if (!handover_write(run, "copying", error))
			return FALSE;
		hc->recorded = TRUE;
		return step(run, "handover-copying", 0, error);
	}
	return !cancelled(run, error);
}

/* "the ingest folder <name> (<disk>: <folder>)", for the sentences. */
static gchar *
handover_where(Run *run)
{
	g_autoptr(AxisVolumeInfo) volume = axis_storage_get_volume(run->self->storage, run->root->volume_id);

	return g_strdup_printf("the ingest folder %s (folder %s on disk %s)", run->root->name, run->root->rel_path,
		volume != NULL ? volume->name : "?");
}

/*
 * The hand-over could not be made (@failure, consumed): the import waits or
 * is blocked, saying why and what to put right; @kept: (nullable) the
 * sentence that says the work file is kept.
 */
static gboolean
handover_failed(
	Run          *run,
	GError       *failure,
	const gchar  *kept,
	GError      **error
){
	g_autofree gchar *where = handover_where(run);
	g_autofree gchar *stored = run->ho_dest_name != NULL ? stored_of(run->ho_dest_name) : NULL;
	g_autofree gchar *shown = stored != NULL ? axis_library_name_display(stored) : NULL;
	g_autofree gchar *text = NULL;
	const gchar *code;
	const gchar *more = kept != NULL ? kept : "Nothing was written in the folder.";
	gboolean waits = FALSE;
	gboolean ok;

	if (g_error_matches(failure, G_IO_ERROR, G_IO_ERROR_EXISTS)) {
		code = "name_taken";
		text = g_strdup_printf("A file named %s is in %s already, and Axis does not hand a book over under a name that "
			"is taken, nor replace what is there. %s Once the library application has taken that file (or you have "
			"moved it away), retry the import; or dismiss it.", shown != NULL ? shown : "as the book", where, more);
	} else if (storage_gone(failure)) {
		code = failure->code == AXIS_STORAGE_ERROR_READ_ONLY ? "volume_read_only" : "volume_offline";
		text = g_strdup_printf("The disk of %s went away or became read-only while the book was handed over: %s %s",
			where, failure->message, more);
		waits = TRUE;
	} else if (g_error_matches(failure, G_IO_ERROR, G_IO_ERROR_NOT_FOUND)) {
		code = "ingest_missing";
		text = g_strdup_printf("%s is not there: %s Axis never makes an ingest folder itself, because the library "
			"application that empties it must be watching it. Make the folder (or mount the application's folder "
			"there), as the guide \"Hand books to Calibre-Web-Automated\" says, then retry the import. %s", where,
			failure->message, more);
		text[0] = g_ascii_toupper(text[0]);
	} else if (failure->domain == AXIS_STORAGE_ERROR && failure->code == AXIS_STORAGE_ERROR_NOT_CONTAINED) {
		code = "ingest_refused";
		text = g_strdup_printf("Axis does not hand a book to %s: %s Axis writes only in a folder of the disk itself, "
			"reached without a link and on the disk's own filesystem. Mount the application's folder at the folder "
			"itself, then retry the import. %s", where, failure->message, more);
	} else if (g_error_matches(failure, AXIS_IMPORT_ERROR, AXIS_IMPORT_ERROR_INVALID)) {
		/* The copy is not the file that was checked: nothing is handed over
		 * until a person has the download read again. */
		code = "copy_changed";
		text = g_strdup_printf("Axis did not hand the book to %s: %s %s%s", where, failure->message, more, kept == NULL ?
			" Retry the import to read the download's file again; or dismiss it." : "");
	} else if (g_error_matches(failure, G_IO_ERROR, G_IO_ERROR_NO_SPACE)) {
		code = "no_space";
		text = g_strdup_printf("The disk of %s has no room for the book's copy: %s %s Axis tries again in ten minutes.",
			where, failure->message, more);
		waits = TRUE;
	} else if (g_error_matches(failure, G_IO_ERROR, G_IO_ERROR_PERMISSION_DENIED)) {
		code = "ingest_not_writable";
		text = g_strdup_printf("Axis may not write in %s: %s Give the user Axis runs as the right to write there (the "
			"guide \"Hand books to Calibre-Web-Automated\" says which owner and mode work for both programs), then "
			"retry the import. %s", where, failure->message, more);
	} else if (run->attempts + 1 < AXIS_IMPORT_PLACE_ATTEMPTS) {
		code = "place_failed";
		text = g_strdup_printf("Handing the book to %s failed: %s %s Axis tries again in a minute (%d of %d tries).",
			where, failure->message, more, run->attempts + 1, AXIS_IMPORT_PLACE_ATTEMPTS);
		waits = TRUE;
	} else {
		code = "place_failed";
		text = g_strdup_printf("Handing the book to %s failed %d times: %s %s", where, run->attempts + 1,
			failure->message, more);
	}
	g_error_free(failure);
	if (waits)
		ok = wait_for(run, code, text, g_strcmp0(code, "place_failed") == 0 ? PLACE_RETRY_S :
			g_strcmp0(code, "no_space") == 0 ? 600 : 60, g_strcmp0(code, "place_failed") == 0, error);
	else
		ok = block_one(run, code, FALSE, text, error);
	return ok;
}

/*
 * The work file was not handed over (@failure, consumed).  @verified: it is
 * the verified copy, recorded 'copied' with the SHA-256 of the file the
 * decision read.  That copy is kept when the download's file is gone (the
 * row stays 'copied': a retry hands it over); anything else in the work file
 * (a copy cut short, or one that is not the file that was checked) is
 * removed, as is the verified copy of a download whose file is still there:
 * 'removing' recorded first, then the row dropped.  Then the import waits or
 * is blocked (handover_failed()), saying what became of the work file.  A
 * copy that could not be made because the download's file is gone blocks,
 * saying so.
 */
static gboolean
handover_not_handed(
	Run      *run,
	gint      work,
	GError   *failure,
	gboolean  verified,
	GError  **error
){
	g_autoptr(AxisVolumeInfo) volume = NULL;
	g_autofree gchar *said = NULL;
	GError *local = NULL;
	gboolean source;
	gboolean gone;
	gboolean removed = FALSE;

	if (run->ho_step == NULL)
		return handover_failed(run, failure, NULL, error);
	volume = axis_storage_get_volume(run->self->storage, run->root->volume_id);
	source = source_still_there(run, run->ho_source_path, run->ho_source_inode);
	if (verified && !source) {
		said = g_strdup_printf("The verified copy of the book is kept in the work area of disk %s, as %s/%s, because "
			"the download's file is no longer there to copy again: a retry hands that copy over.", volume != NULL ?
			volume->name : "?", AXIS_VOLUME_WORK_DIR, run->ho_work_name);
		return handover_failed(run, failure, said, error);
	}
	/* (A 'removing' row carries no SHA-256: what it names is not kept.) */
	g_clear_pointer(&run->ho_sha256, g_free);
	if (!handover_write(run, "removing", &local)) {
		g_error_free(failure);
		g_propagate_error(error, local);
		return FALSE;
	}
	gone = work < 0 || axis_volume_write_unlink_temp(run->dest, work, run->ho_work_name, run->ho_work_inode, TRUE,
		&removed, &local);
	if (gone) {
		if (!handover_drop(run, &local)) {
			g_error_free(failure);
			g_propagate_error(error, local);
			return FALSE;
		}
	} else {
		/* Not removed: said, and a retry removes it (the row stays
		 * 'removing'). */
		said = g_strdup_printf("Axis's unfinished copy in the work area of disk %s (%s/%s) could not be removed (%s); a "
			"retry of the import removes it.", volume != NULL ? volume->name : "?", AXIS_VOLUME_WORK_DIR,
			run->ho_work_name, local != NULL ? local->message : "?");
		g_clear_error(&local);
	}
	/* The download's file gone before it could be copied whole and checked:
	 * nothing to hand over, and nothing a minute changes. */
	if (!source && !g_error_matches(failure, AXIS_IMPORT_ERROR, AXIS_IMPORT_ERROR_INVALID) && !storage_gone(failure)) {
		g_autofree gchar *where = handover_where(run);
		g_autofree gchar *text = g_strdup_printf("Axis did not hand the book to %s: the download's file is no longer "
			"there as it was checked, so no verified copy of it could be made. %s Nothing was written in the folder.%s%s "
			"Check the download, then retry the import; or dismiss it.", where, failure->message, said != NULL ? " " : "",
			said != NULL ? said : "");

		g_error_free(failure);
		return block_one(run, "source_problem", FALSE, text, error);
	}
	if (said != NULL) {
		g_autofree gchar *more = g_strdup_printf("Nothing was written in the folder. %s", said);

		return handover_failed(run, failure, more, error);
	}
	/* A copy that is not the file that was checked, removed: said. */
	if (removed && g_error_matches(failure, AXIS_IMPORT_ERROR, AXIS_IMPORT_ERROR_INVALID))
		return handover_failed(run, failure, source ? "Nothing was written in the folder, and Axis removed its copy from "
			"the work area. Retry the import to read the download's file again; or dismiss it." : "Nothing was written in "
			"the folder, and Axis removed its copy from the work area. The download's file is no longer there to read "
			"again: dismiss the import, or retry it once the file is back.", error);
	return handover_failed(run, failure, NULL, error);
}

/* The hand-over recorded: the owner's record, the import's mode and folder,
 * and the row 'recorded', in one transaction (axis_db_pool_record()). */
typedef struct
{
	Run               *run;
	AxisImportLinked   linked;
	const gchar *const *params;
} HandLink;

static gboolean
handover_link_work(
	AxisDbConn  *conn,
	gpointer     data,
	GError     **error
){
	HandLink *h = data;
	Run *run = h->run;

	if (!run->owner->info->link(run->owner->data, conn, run->target, &h->linked, error))
		return FALSE;
	if (!axis_db_conn_exec(conn, "UPDATE import SET mode = 'copy', mode_text = $2, dest_dir = NULL, root_id = $3::bigint,"
	        " dest_volume_id = $4::bigint, updated_at = now() WHERE id = $1::bigint", 4, h->params, NULL, error))
		return FALSE;
	return axis_db_conn_exec(conn, "UPDATE import_handover SET step = 'recorded', updated_at = now()"
		" WHERE import_id = $1::bigint", 1, h->params, NULL, error);
}

static gboolean
handover_link_there(
	AxisDbConn  *conn,
	gpointer     data,
	gboolean    *there,
	GError     **error
){
	g_autoptr(AxisDbResult) result = NULL;
	HandLink *h = data;

	*there = FALSE;
	if (!axis_db_conn_exec(conn, "SELECT 1 FROM import_handover WHERE import_id = $1::bigint AND step = 'recorded'", 1,
	        h->params, &result, error))
		return FALSE;
	*there = axis_db_result_get_n_rows(result) > 0;
	return TRUE;
}

static gboolean
handover_link(
	Run     *run,
	GError **error
){
	g_autoptr(AxisVolumeInfo) from = axis_storage_get_volume(run->self->storage, run->source_volume_id);
	g_autofree gchar *id = axis_import_int_text(run->import_id);
	/* (A folder no longer of the library: recorded with none.) */
	g_autofree gchar *root = run->ho_root_gone ? NULL : axis_import_int_text(run->root->id);
	g_autofree gchar *volume = axis_import_int_text(run->ho_volume_id);
	g_autofree gchar *mode_text = g_strdup_printf("a verified copy from %s, handed to the ingest folder %s in one "
		"rename (the download's file was left where it was)", from != NULL ? from->name : "the download's disk",
		run->root->name);
	const gchar *params[4];
	HandLink h;

	memset(&h, 0, sizeof(h));
	h.run = run;
	h.linked.import_id = run->import_id;
	h.linked.release_name = run->target->grab_release != NULL ? run->target->grab_release : run->release_name;
	h.linked.mode = "copy";
	h.linked.user = run->override_by != NULL ? run->override_by : run->requested_by;
	h.linked.book = run->verdict.film != NULL ? run->verdict.film->book : NULL;
	h.linked.book_format = axis_book_file_format_of_name(run->ho_dest_name, strlen(run->ho_dest_name));
	h.linked.book_sha256 = run->ho_sha256;
	h.linked.handed_name = run->ho_dest_name;
	h.linked.handed_root_id = run->ho_root_gone ? 0 : run->root->id;
	h.linked.handed_volume_id = run->ho_volume_id;
	h.linked.handed_folder = run->ho_folder;
	h.linked.handed_folder_name = run->root->name;
	h.linked.handed_inode = run->ho_dest_inode;
	h.linked.handed_size = run->ho_size;
	params[0] = id;
	params[1] = mode_text;
	params[2] = root;
	params[3] = volume;
	h.params = params;
	if (!axis_db_pool_record(run->self->pool, "recording a book handed over", handover_link_work, handover_link_there, &h,
	        error))
		return FALSE;
	g_free(run->ho_step);
	run->ho_step = g_strdup("recorded");
	return step(run, "handover-recorded", 0, error);
}

/*
 * The book's file is in the ingest folder and its hand-over could not be
 * recorded (as link_failed(), for a file filed in a folder Axis keeps): what
 * may pass is tried again a few times; anything else blocks the import for a
 * person.  Nothing is removed: a retry records the hand-over.
 */
static gboolean
handover_link_failed(
	Run      *run,
	GError   *failure,
	GError  **error
){
	g_autofree gchar *where = handover_where(run);
	g_autofree gchar *stored = stored_of(run->ho_dest_name);
	g_autofree gchar *shown = axis_library_name_display(stored);
	g_autofree gchar *text = NULL;
	gboolean passing = error_transient(failure) || storage_gone(failure) || axis_db_error_is_retryable(failure) ||
		axis_db_error_is_unknown_outcome(failure) || g_error_matches(failure, AXIS_DB_ERROR, AXIS_DB_ERROR_CONNECT);
	gboolean ok;

	text = g_strdup_printf("The file of %s was handed to %s as %s, and Axis could not record the hand-over: %s. Nothing "
		"was removed.", run->target->label != NULL ? run->target->label : "the book", where, shown, failure->message);
	g_error_free(failure);
	if (passing && run->attempts + 1 < AXIS_IMPORT_PLACE_ATTEMPTS) {
		g_autofree gchar *more = g_strdup_printf("%s Axis tries again in a minute (%d of %d tries).", text,
			run->attempts + 1, AXIS_IMPORT_PLACE_ATTEMPTS);

		return wait_for(run, "link_failed", more, PLACE_RETRY_S, TRUE, error);
	}
	{
		g_autofree gchar *blocked = g_strdup_printf("%s Put right what stops it, then retry the import, which records "
			"the hand-over; or dismiss the import.", text);

		ok = block_one(run, "link_failed", FALSE, blocked, error);
	}
	return ok;
}

/*
 * A run taken up again cannot tell now what became of the book's copy (@why,
 * a sentence's end: the work area or the folder gone or unreadable): nothing
 * is concluded and nothing removed; the import looks again a few times, then
 * a person looks.
 */
static gboolean
handover_unsure(
	Run          *run,
	const gchar  *why,
	GError      **error
){
	g_autofree gchar *where = handover_where(run);
	g_autofree gchar *text = g_strdup_printf("Axis cannot tell whether the book was handed to %s: %s. Nothing was "
		"removed, and nothing is handed over or recorded until Axis can look.", where, why);

	if (run->attempts + 1 < AXIS_IMPORT_PLACE_ATTEMPTS) {
		g_autofree gchar *more = g_strdup_printf("%s Axis looks again in a minute (%d of %d tries).", text,
			run->attempts + 1, AXIS_IMPORT_PLACE_ATTEMPTS);

		return wait_for(run, "file_unreadable", more, PLACE_RETRY_S, TRUE, error);
	}
	{
		g_autofree gchar *more = g_strdup_printf("%s Put right what stops Axis from looking there, then retry the "
			"import; or dismiss it.", text);

		return block_one(run, "file_unreadable", FALSE, more, error);
	}
}

/* A file at the work file's name that Axis cannot prove is the copy it
 * verified (its SHA-256, read through an open descriptor, is not the
 * decision's): never removed, whatever its inode is, as an inode number
 * proves nothing (a file system gives a freed one to the next file made).
 * Left as it is, and the import blocked until a person removes or moves it. */
static gboolean
handover_not_ours(
	Run     *run,
	GError **error
){
	g_autoptr(AxisVolumeInfo) volume = axis_storage_get_volume(run->self->storage, run->root->volume_id);
	g_autofree gchar *where = handover_where(run);
	g_autofree gchar *text = g_strdup_printf("Axis did not hand %s to %s: the file at %s/%s in the work area of disk %s "
		"is not the copy Axis verified. Axis left it as it is and wrote nothing in the ingest folder. Remove or move "
		"that file, then retry the import (it starts afresh from the download's file, if that is still there); or "
		"dismiss it.", run->target->label != NULL ? run->target->label : "the book", where, AXIS_VOLUME_WORK_DIR,
		run->ho_work_name, volume != NULL ? volume->name : "?");

	return block_one(run, "copy_changed", FALSE, text, error);
}

/* Axis's own work file could not be removed (@failure, consumed): the
 * import waits and tries again (the row stays 'removing'), then a person
 * looks. */
static gboolean
handover_not_removed(
	Run      *run,
	GError   *failure,
	GError  **error
){
	g_autoptr(AxisVolumeInfo) volume = axis_storage_get_volume(run->self->storage, run->root->volume_id);
	g_autofree gchar *where = handover_where(run);
	g_autofree gchar *text = g_strdup_printf("Axis did not hand the book to %s yet: its unfinished copy in the work "
		"area of disk %s (%s/%s) could not be removed (%s). Nothing was written in the folder.", where, volume != NULL ?
		volume->name : "?", AXIS_VOLUME_WORK_DIR, run->ho_work_name, failure->message);
	gboolean waits = storage_gone(failure) || run->attempts + 1 < AXIS_IMPORT_PLACE_ATTEMPTS;
	gboolean ok;

	if (waits) {
		g_autofree gchar *more = storage_gone(failure) ? g_strdup_printf("%s Axis tries again once the disk is back.",
			text) : g_strdup_printf("%s Axis tries again in a minute (%d of %d tries).", text, run->attempts + 1,
			AXIS_IMPORT_PLACE_ATTEMPTS);

		ok = wait_for(run, storage_gone(failure) ? "volume_offline" : "place_failed", more, storage_gone(failure) ? 60 :
			PLACE_RETRY_S, !storage_gone(failure), error);
	} else {
		g_autofree gchar *more = g_strdup_printf("%s Put right what stops it, then retry the import; or dismiss it.",
			text);

		ok = block_one(run, "place_failed", FALSE, more, error);
	}
	g_error_free(failure);
	return ok;
}

/* The verified copy, renamed into the folder (@dir); 'handed' after. */
static gboolean
handover_rename(
	Run      *run,
	gint      work,
	gint      dir,
	gboolean *go,
	GError  **error
){
	GError *local = NULL;

	*go = FALSE;
	/* (It fails only when the kernel did not give the name: not handed.) */
	if (!axis_volume_write_hand_over(run->dest, work, run->ho_work_name, run->ho_work_inode, run->ho_size, dir,
	        run->ho_dest_name, HANDOVER_FILE_MODE, &local))
		return handover_not_handed(run, work, local, TRUE, error);
	run->ho_dest_inode = run->ho_work_inode;
	if (!handover_write(run, "handed", error) || !step(run, "handover-handed", 0, error))
		return FALSE;
	*go = TRUE;
	return TRUE;
}

/* Whether the work file is the copy that was verified: the same inode, one
 * name, its size and its SHA-256 read again. */
static gboolean
handover_work_verified(
	Run  *run,
	gint  work
){
	g_autofree gchar *sum = NULL;
	struct stat st;
	gint fd;

	if (work < 0 || run->ho_sha256 == NULL)
		return FALSE;
	fd = openat(work, run->ho_work_name, O_RDONLY | O_NOFOLLOW | O_NOCTTY | O_CLOEXEC | O_NONBLOCK);
	if (fd < 0)
		return FALSE;
	if (fstat(fd, &st) == 0 && S_ISREG(st.st_mode) && (guint64)st.st_ino == run->ho_work_inode && st.st_nlink == 1 &&
	    (guint64)st.st_size == run->ho_size)
		sum = axis_import_book_checksum(fd, run->ho_size);
	close(fd);
	return sum != NULL && strcmp(sum, run->ho_sha256) == 0;
}

/*
 * A run taken up again with the hand-over recorded (Run.ho_step): see the
 * top of this section.  *@go: carry on (a fresh hand-over when the row was
 * dropped; linking or finishing otherwise).
 */
static gboolean
handover_settle(
	Run       *run,
	gboolean  *go,
	GError   **error
){
	g_autoptr(AxisVolumeInfo) volume = NULL;
	GError *local = NULL;
	struct stat st;
	gint work = -1;
	gint dir = -1;
	gint err;
	gboolean ok;

	*go = FALSE;
	if (g_strcmp0(run->ho_step, "handed") == 0 || g_strcmp0(run->ho_step, "recorded") == 0) {
		*go = TRUE;
		return TRUE;
	}
	volume = axis_storage_get_volume(run->self->storage, run->root->volume_id);
	work = handover_work_area(run, FALSE, &local);

	/* Begun and never handed: the work file goes (it is Axis's, and the
	 * download's file is copied again), and the hand-over starts afresh.  No
	 * work area: nothing of it to remove. */
	if (g_strcmp0(run->ho_step, "copied") != 0) {
		if (work < 0 && !g_error_matches(local, G_IO_ERROR, G_IO_ERROR_NOT_FOUND))
			return handover_not_removed(run, local, error);
		g_clear_error(&local);
		/* 'removing' with no inode is the record of a file that Axis could not
		 * prove its own (below, in 'copied'): never removed.  Found there, it
		 * blocks again; gone, the hand-over starts afresh. */
		if (work >= 0 && g_strcmp0(run->ho_step, "removing") == 0 && run->ho_work_inode == 0) {
			if (fstatat(work, run->ho_work_name, &st, AT_SYMLINK_NOFOLLOW) == 0) {
				close(work);
				return handover_not_ours(run, error);
			}
			if ((err = errno) != ENOENT) {
				close(work);
				g_set_error(&local, G_IO_ERROR, g_io_error_from_errno(err), "%s", g_strerror(err));
				return handover_not_removed(run, local, error);
			}
		} else if (work >= 0 && !axis_volume_write_unlink_temp(run->dest, work, run->ho_work_name, run->ho_work_inode,
		        TRUE, NULL, &local)) {
			close(work);
			/* (Another inode at its name: not Axis's, left as it is.) */
			if (g_error_matches(local, AXIS_STORAGE_ERROR, AXIS_STORAGE_ERROR_NOT_CONTAINED)) {
				g_error_free(local);
				return handover_not_ours(run, error);
			}
			return handover_not_removed(run, local, error);
		}
		if (work >= 0)
			close(work);
		if (!handover_drop(run, error))
			return FALSE;
		*go = TRUE;
		return TRUE;
	}

	/* 'copied': where is the copy now?  Only what is looked at and found
	 * says it: a work area or a folder that cannot be looked at now
	 * concludes nothing and removes nothing. */
	if (work < 0) {
		g_autofree gchar *why = g_error_matches(local, G_IO_ERROR, G_IO_ERROR_NOT_FOUND) ?
			g_strdup_printf("the work area %s of disk %s, where its verified copy was, is not there", AXIS_VOLUME_WORK_DIR,
			volume != NULL ? volume->name : "?") : g_strdup_printf("the work area %s of disk %s cannot be opened (%s)",
			AXIS_VOLUME_WORK_DIR, volume != NULL ? volume->name : "?", local->message);

		g_error_free(local);
		return handover_unsure(run, why, error);
	}
	dir = axis_volume_guard_open_dir(run->dest, run->root->rel_path, &local);
	if (dir < 0) {
		close(work);
		return handover_failed(run, local, "Nothing was removed: Axis looks for its copy again when the import is "
			"retried.", error);
	}
	if (fstatat(dir, run->ho_dest_name, &st, AT_SYMLINK_NOFOLLOW) == 0) {
		if (S_ISREG(st.st_mode) && (guint64)st.st_ino == run->ho_work_inode) {
			/* Renamed before the run died.  A second name of it still in the
			 * work area (a link whose removal was cut short, where there is
			 * no RENAME_NOREPLACE) goes: it leads to the file the folder
			 * names. */
			if (!axis_volume_write_unlink_temp_beside(run->dest, work, run->ho_work_name, run->ho_work_inode, dir,
			        run->ho_dest_name, NULL, &local)) {
				g_debug("import %" G_GINT64_FORMAT ": a second name of the book handed over stays in the work area: %s",
					run->import_id, local->message);
				g_clear_error(&local);
			}
			axis_volume_write_flush_dir(run->dest, dir);
			close(dir);
			close(work);
			run->ho_dest_inode = run->ho_work_inode;
			if (!handover_write(run, "handed", error))
				return FALSE;
			*go = TRUE;
			return TRUE;
		}
	} else if ((err = errno) != ENOENT) {
		g_autofree gchar *why = g_strdup_printf("the folder cannot be read (%s)", g_strerror(err));

		close(dir);
		close(work);
		return handover_unsure(run, why, error);
	}
	if (handover_work_verified(run, work)) {
		ok = handover_rename(run, work, dir, go, error);
		close(dir);
		close(work);
		return ok;
	}
	if (fstatat(work, run->ho_work_name, &st, AT_SYMLINK_NOFOLLOW) == 0) {
		/* Something at the work file's name that is not the verified copy
		 * (its SHA-256, read through an open descriptor, is not the
		 * decision's): never removed, whatever its inode is, for an inode
		 * number does not prove a file is Axis's (a file system gives a
		 * freed one to the next file made).  Left as it is, nothing handed
		 * over.  'removing' is recorded with no inode, so that a retry
		 * finds the file still there and blocks again, or finds it gone
		 * and starts afresh from the download's file. */
		close(dir);
		close(work);
		g_clear_pointer(&run->ho_sha256, g_free);
		run->ho_work_inode = 0;
		if (!handover_write(run, "removing", error))
			return FALSE;
		return handover_not_ours(run, error);
	} else if ((err = errno) != ENOENT) {
		g_autofree gchar *why = g_strdup_printf("its verified copy in the work area %s of disk %s cannot be looked at (%s)",
			AXIS_VOLUME_WORK_DIR, volume != NULL ? volume->name : "?", g_strerror(err));

		close(dir);
		close(work);
		return handover_unsure(run, why, error);
	}
	/* Neither at its name (absent there, or another file of the
	 * application's) nor in the work area, both looked at: the rename was
	 * made and the application took the file before the run came back
	 * (nothing else removes the work file of an open import: a removal is
	 * recorded as 'removing' first, and the work area's tidy passes it by). */
	close(dir);
	close(work);
	note(run, "The book's file was moved into the ingest folder before Axis was stopped, and was no longer there when "
		"Axis came back: the library application took it.");
	run->ho_dest_inode = run->ho_work_inode;
	if (!handover_write(run, "handed", error))
		return FALSE;
	*go = TRUE;
	return TRUE;
}

/*
 * A book's run reads its folder's kind again, before it writes anything in
 * the folder, under the share lock of the folder's row: a change of kind
 * (axis_storage_set_root_mode()) takes that row for update and then counts
 * the imports that have begun to put a file there, so it waits for this
 * transaction and, once it is over, finds this import begun (its first step
 * recorded meanwhile), or this run finds the kind it changed to.  The run
 * acts only when the kind is still @mode.  *@conn: the transaction that holds
 * the lock, for the caller to record its first step in, or to end once that
 * step is recorded (kind_release()); %NULL with %TRUE when the run does not
 * go on (recorded: it waits for its next run, which takes the folder as it
 * is, or is blocked when the folder is no longer a library folder).
 */
static gboolean
kind_held(
	Run           *run,
	AxisRootMode   mode,
	AxisDbConn   **conn,
	GError       **error
){
	g_autoptr(AxisDbResult) row = NULL;
	g_autofree gchar *id = axis_import_int_text(run->root->id);
	const gchar *params[1];
	AxisRootMode now = AXIS_ROOT_MODE_KEEP;
	AxisDbConn *held;

	*conn = NULL;
	held = axis_db_pool_acquire(run->self->pool, error);
	if (held == NULL)
		return FALSE;
	params[0] = id;
	if (!axis_db_conn_begin(held, error) ||
	    !axis_db_conn_exec(held, "SELECT mode FROM library_root WHERE id = $1::bigint FOR SHARE", 1, params, &row,
	        error)) {
		axis_db_conn_rollback(held, NULL);
		axis_db_pool_release(run->self->pool, held);
		return FALSE;
	}
	if (axis_db_result_get_n_rows(row) == 0 || !axis_root_mode_from_string(axis_db_result_get_text(row, 0, 0), &now) ||
	    now != mode) {
		gboolean gone = axis_db_result_get_n_rows(row) == 0;
		g_autofree gchar *text = NULL;

		axis_db_conn_rollback(held, NULL);
		axis_db_pool_release(run->self->pool, held);
		if (gone) {
			text = g_strdup_printf("The library folder %s is no longer one of Axis's: nothing was written there. Choose "
				"the book's folder on its page, then retry the import; or dismiss it.", run->root->name);
			return block_one(run, "no_root", FALSE, text, error);
		}
		text = g_strdup_printf("The library folder %s changed its kind (%s) as this import began: nothing was written "
			"there. Axis begins again in a minute, as the folder is now.", run->root->name, now ==
			AXIS_ROOT_MODE_HANDOVER ? "it is now an ingest folder that a library application watches" :
			now == AXIS_ROOT_MODE_CALIBRE ? "it is now a Calibre library that Axis only reads" :
			now == AXIS_ROOT_MODE_IMPORT ? "it is now an import folder" : "it is now a folder Axis keeps itself");
		return wait_for(run, "folder_changed", text, 60, FALSE, error);
	}
	*conn = held;
	return TRUE;
}

/* The lock kind_held() took, let go (nothing else was written on it). */
static void
kind_release(
	Run         *run,
	AxisDbConn  *conn
){
	if (conn == NULL)
		return;
	axis_db_conn_rollback(conn, NULL);
	axis_db_pool_release(run->self->pool, conn);
}

/*
 * A fresh hand-over: decided, checked, copied into the work area and
 * renamed into the folder.  *@go: handed (link next).
 */
static gboolean
handover_fresh(
	Run       *run,
	gboolean  *go,
	GError   **error
){
	AxisImportName name;
	AxisImportFound *book;
	g_autoptr(AxisVolumeInfo) dest = NULL;
	g_autofree gchar *checksum = NULL;
	g_autofree gchar *work_name = g_strdup_printf(AXIS_VOLUME_TEMP_PREFIX "%" G_GINT64_FORMAT, run->import_id);
	GError *local = NULL;
	struct statvfs vfs;
	struct stat st;
	HandCopy hc;
	gint dir = -1;
	gint work = -1;
	gint src_dir = -1;
	gint src_fd = -1;
	guint64 ino = 0;
	gboolean ok = FALSE;

	*go = FALSE;
	if (!decide(run, go, error))
		return FALSE;
	if (!*go)
		return TRUE;
	*go = FALSE;
	book = run->verdict.film;
	if (book == NULL)
		return block_one(run, "no_book", FALSE, "No file of the download was taken as the book.", error);
	/* Only a copy that can be verified against the file the check read is
	 * handed over: with no SHA-256 of it (the file could not be read whole
	 * then), nothing is copied, and the next run reads it again. */
	if (book->book_sha256 == NULL)
		return handover_failed(run, g_error_new_literal(G_IO_ERROR, G_IO_ERROR_FAILED, "The check of the book's file "
			"could not read it whole, so Axis has no SHA-256 to verify a copy against, and it hands over only a "
			"verified copy."), NULL, error);

	memset(&name, 0, sizeof(name));
	if (!name_book(run, &name, &local)) {
		ok = block_one(run, "bad_name", FALSE, local->message, error);
		g_error_free(local);
		return ok;
	}
	/* (A name that begins with a dot is one the application may pass by.) */
	if (name.file[0] == '.') {
		axis_import_name_clear(&name);
		return block_one(run, "bad_name", FALSE, "The file cannot be named: the book's name begins with a dot, which "
			"a library application may take for a hidden file and pass by.", error);
	}
	run->ho_dest_name = g_strdup(name.file);
	axis_import_name_clear(&name);
	run->ho_size = book->size;
	run->mode = g_strdup("copy");

	/* Room for the copy, and the floor besides. */
	dest = axis_storage_get_volume(run->self->storage, run->root->volume_id);
	if (fstatvfs(axis_volume_guard_get_fd(run->dest), &vfs) == 0) {
		guint64 available = (guint64)vfs.f_bavail * (guint64)vfs.f_frsize;

		if (available < book->size + (guint64)run->settings.free_floor) {
			g_autofree gchar *needed = axis_size_format(book->size);
			g_autofree gchar *has = axis_size_format(available);
			g_autofree gchar *floor = axis_size_format((guint64)run->settings.free_floor);
			g_autofree gchar *text = g_strdup_printf("%s, where the ingest folder %s is, has %s free; the book's copy "
				"needs %s, and %s more must stay free (\"Free space to keep when copying\", Settings, Imports). Nothing "
				"was written.", dest != NULL ? dest->name : "The disk", run->root->name, has, needed, floor);

			return wait_for(run, "no_space", text, 600, FALSE, error);
		}
	}

	/* The folder, as it is: there, a folder of the disk, the name free in
	 * it, and Axis may write there.  Nothing is made or written in it but
	 * the one rename. */
	dir = axis_volume_guard_open_dir(run->dest, run->root->rel_path, &local);
	if (dir < 0)
		return handover_failed(run, local, NULL, error);
	if (fstatat(dir, run->ho_dest_name, &st, AT_SYMLINK_NOFOLLOW) == 0)
		local = g_error_new_literal(G_IO_ERROR, G_IO_ERROR_EXISTS, "the name is taken");
	else if (errno != ENOENT)
		local = g_error_new(G_IO_ERROR, g_io_error_from_errno(errno), "%s.", g_strerror(errno));
	if (local != NULL) {
		close(dir);
		return handover_failed(run, local, NULL, error);
	}
	if (faccessat(dir, ".", W_OK | X_OK, AT_EACCESS) != 0) {
		gint err = errno;

		local = g_error_new(G_IO_ERROR, g_io_error_from_errno(err), "%s.", g_strerror(err));
		close(dir);
		return handover_failed(run, local, NULL, error);
	}

	work = handover_work_area(run, TRUE, &local);
	if (work < 0) {
		close(dir);
		return handover_failed(run, local, NULL, error);
	}

	/* Recorded before anything is made, in the transaction that finds the
	 * folder an ingest folder still (kind_held()). */
	{
		g_autofree gchar *id = axis_import_int_text(run->import_id);
		g_autofree gchar *root = axis_import_int_text(run->root->id);
		g_autofree gchar *volume = axis_import_int_text(run->root->volume_id);
		g_autofree gchar *source_inode = axis_import_int_text((gint64)book->inode);
		g_autofree gchar *size = axis_import_int_text((gint64)book->size);
		g_autofree gchar *stored = stored_of(run->ho_dest_name);
		const gchar *params[9];
		AxisDbConn *held = NULL;

		if (!kind_held(run, AXIS_ROOT_MODE_HANDOVER, &held, error))
			goto done;
		if (held == NULL) {
			ok = TRUE;
			goto done;
		}
		params[0] = id;
		params[1] = root;
		params[2] = volume;
		params[3] = run->root->rel_path;
		params[4] = book->path;
		params[5] = source_inode;
		params[6] = work_name;
		params[7] = stored;
		params[8] = size;
		if (!axis_db_conn_exec(held, "INSERT INTO import_handover (import_id, root_id, volume_id, folder,"
		        " source_path, source_inode, work_name, dest_name, size_bytes, step) VALUES ($1::bigint, $2::bigint,"
		        " $3::bigint, $4, $5, $6::bigint, $7, $8, $9::bigint, 'copying')", 9, params, NULL, error) ||
		    !axis_db_conn_commit(held, error)) {
			kind_release(run, held);
			goto done;
		}
		axis_db_pool_release(run->self->pool, held);
		run->ho_step = g_strdup("copying");
		run->ho_root_id = run->root->id;
		run->ho_volume_id = run->root->volume_id;
		run->ho_folder = g_strdup(run->root->rel_path);
		run->ho_source_path = g_strdup(book->path);
		run->ho_source_inode = (gint64)book->inode;
		run->ho_work_name = g_strdup(work_name);
	}
	if (!step(run, "handover-temp", 0, error))
		goto done;

	/* The verified copy, in the work area. */
	if (!axis_import_open_found(run->source, run->source_path, book, &src_dir, &src_fd, &local)) {
		ok = handover_not_handed(run, work, local, FALSE, error);
		goto done;
	}
	hc.run = run;
	hc.recorded = FALSE;
	if (!axis_volume_write_copy_temp(run->dest, src_fd, src_dir, book->name, book->size, work, work_name,
	        handover_copy_step, &hc, &ino, NULL, &checksum, &local)) {
		if (run->crashed || stopped_by_job(run, local)) {
			g_propagate_error(error, local);
			goto done;
		}
		/* (The copy removed what it wrote; whatever is left of it, by the
		 * inode recorded, goes too.  Before that record the work name is not
		 * known to be the copy's, and is not touched.) */
		ok = handover_not_handed(run, run->ho_work_inode > 0 ? work : -1, local, FALSE, error);
		goto done;
	}
	run->ho_work_inode = ino;
	/* The very file the decision read and judged, or no copy: one that is
	 * not goes, and 'copied' is recorded only with the decision's SHA-256. */
	if (checksum == NULL || strcmp(book->book_sha256, checksum) != 0) {
		local = g_error_new_literal(AXIS_IMPORT_ERROR, AXIS_IMPORT_ERROR_INVALID, "The book's file changed after it was "
			"checked: its copy is not the file that was checked.");
		ok = handover_not_handed(run, work, local, FALSE, error);
		goto done;
	}
	run->ho_sha256 = g_strdup(book->book_sha256);
	if (!handover_write(run, "copied", error) || !step(run, "handover-copied", 0, error))
		goto done;
	if (cancelled(run, error))
		goto done;
	ok = handover_rename(run, work, dir, go, error);

done:
	if (src_fd >= 0)
		close(src_fd);
	if (src_dir >= 0)
		close(src_dir);
	if (work >= 0)
		close(work);
	if (dir >= 0)
		close(dir);
	return ok;
}

/*
 * The run of a book whose library folder is an ingest folder, or whose
 * hand-over an earlier run recorded: from the decision (or where the
 * earlier run was) to the import's end.  The value is axis_import_run()'s.
 */
static gboolean
hand_over(
	Run     *run,
	GError **error
){
	gboolean go = FALSE;

	/* (A settled hand-over that waits or is blocked ends the run here, its
	 * row dropped or not; one dropped to start afresh goes on.) */
	if (run->ho_step != NULL) {
		if (!handover_settle(run, &go, error))
			return FALSE;
		if (!go)
			return TRUE;
	}
	if (run->ho_step == NULL) {
		if (!handover_fresh(run, &go, error))
			return FALSE;
		if (!go)
			return TRUE;
	}
	if (g_strcmp0(run->ho_step, "handed") == 0) {
		GError *linking = NULL;

		if (!handover_link(run, &linking)) {
			if (run->crashed || stopped_by_job(run, linking)) {
				g_propagate_error(error, linking);
				return FALSE;
			}
			return handover_link_failed(run, linking, error);
		}
	}
	if (cancelled(run, error) || !finish(run, error))
		return FALSE;
	if (run->download_id > 0) {
		AxisImportCleanupReport removals;
		GError *local = NULL;

		memset(&removals, 0, sizeof(removals));
		if (!axis_import_client_removals(run->self, run->import_id, &removals, &local)) {
			g_debug("import %" G_GINT64_FORMAT ": the client removal is left for the cleanup: %s", run->import_id,
				local->message);
			g_clear_error(&local);
		}
	}
	return TRUE;
}

gboolean
axis_import_run(
	AxisImport        *self,
	gint64             import_id,
	AxisJobContext    *context,
	AxisImportReport  *report,
	GError           **error
){
	Run run;
	g_autofree gchar *problem = NULL;
	gboolean film_published = FALSE;
	gboolean go = FALSE;
	gboolean ok = FALSE;
	GError *local = NULL;

	g_return_val_if_fail(self != NULL, FALSE);

	memset(&run, 0, sizeof(run));
	run.self = self;
	run.context = context;
	run.report = report;
	run.import_id = import_id;
	run.root_fd = -1;
	run.film_fd = -1;
	run.made = g_array_new(FALSE, TRUE, sizeof(MadeDir));
	g_array_set_clear_func(run.made, made_dir_clear);
	run.notes = g_string_new(NULL);
	if (report != NULL)
		memset(report, 0, sizeof(*report));
	axis_import_settings_read(self, &run.settings);

	if (!load(&run, error))
		goto out;
	if (report != NULL)
		report->state = g_intern_string(run.state);
	/* Done, dismissed, or for a person to decide. */
	if (g_strcmp0(run.state, "waiting") != 0 && g_strcmp0(run.state, "running") != 0) {
		ok = TRUE;
		goto out;
	}

	/* Who it is for. */
	run.owner = axis_import_find_owner(self, run.module);
	if (run.owner == NULL) {
		ok = block_one(&run, "no_owner", FALSE, "Nothing in this version of Axis imports for what this download is "
			"for.", error);
		goto out;
	}
	run.book = run.owner->info->book_judge != NULL;
	run.album = !run.book && run.owner->info->album_decide != NULL;
	{
		AxisDbConn *conn = axis_db_pool_acquire(self->pool, error);

		if (conn == NULL)
			goto out;
		ok = run.owner->info->resolve(run.owner->data, conn, run.download_id, run.owner_id, &run.target, &problem,
			error);
		axis_db_pool_release(self->pool, conn);
		if (!ok)
			goto out;
		/* From here on every way out says how it went. */
		ok = FALSE;
	}
	if (run.target == NULL) {
		ok = block_one(&run, "no_title", FALSE, problem != NULL ? problem : "The title this download was for is not "
			"managed any more.", error);
		goto out;
	}
	/* (One its owner holds although the title is known, a series whose
	 * numbering changed since the grab, goes on until its files are read and
	 * recorded, and is blocked then: see waits_for_assignment().) */
	if (run.target->grab_release != NULL)
		run.grab = axis_release_parse(run.target->grab_release);
	else if (run.release_name != NULL)
		run.grab = axis_release_parse(run.release_name);

	/* Nothing at all is written while storage is read-only. */
	if (axis_storage_is_read_only_mode(self->storage)) {
		ok = wait_for(&run, "read_only", "Read-only storage is on (Settings, Storage; storage.read_only), and Axis "
			"writes nothing to any disk while it is. Turn it off to let imports into the library.", 60, FALSE, error);
		goto out;
	}
	/* (The title's library folder; where its files go is chosen once the run
	 * holds the title: choose_place().) */
	run.series_root_id = run.target->root_id;
	if (run.target->root_id <= 0 || !axis_storage_get_root(self->storage, run.target->root_id, &run.root, NULL)) {
		ok = block_one(&run, "no_root", FALSE, "The title has no destination root: choose one on its page.", error);
		goto out;
	}
	if (run.source_volume_id <= 0 || run.source_path == NULL) {
		ok = block_one(&run, "no_source", FALSE, "The download's place is not on a disk Axis knows.", error);
		goto out;
	}
	/* A download inside the root (or holding it) is never imported into
	 * it.  Except one that a built-in client left in a folder of its own, in
	 * Axis's folder for it at the top of the root or of the disk (a YouTube
	 * video fetched for an episode, a direct source's file): that is Axis's
	 * own, never a folder of the library, and both media servers and the
	 * scans pass it by. */
	if (run.source_volume_id == run.root->volume_id && !builtin_place(&run) &&
	    (axis_storage_path_contains(run.root->rel_path, run.source_path) ||
	     axis_storage_path_contains(run.source_path, run.root->rel_path))) {
		ok = block_one(&run, "inside_root", FALSE, "The download is inside the title's library root (or holds it): "
			"Axis does not import a folder of the library into itself.", error);
		goto out;
	}
	/* Asked once, before the import begins: one that has begun goes on, in
	 * whatever state it waits. */
	if (g_strcmp0(run.state, "waiting") == 0) {
		gboolean begun = FALSE;

		/* (Not looked for when no plugin takes part: nothing is asked.) */
		if (axis_plugin_guards("import.decide") && !has_begun(&run, &begun, error))
			goto out;
		go = TRUE;
		if (!begun && !ask_plugins(&run, &go, error))
			goto out;
		if (!go) {
			ok = TRUE;
			goto out;
		}
		go = FALSE;
	}
	if (!set_owner(&run, &go, error))
		goto out;
	if (!go) {
		ok = TRUE;
		goto out;
	}
	/* (The run holds the title from here on.) */
	if (!step(&run, "running", 0, error))
		goto out;
	if (!owner_wait(&run, &go, error))
		goto out;
	if (!go) {
		ok = TRUE;
		goto out;
	}
	/* A book's: whether it has a file is read again now that the run holds
	 * it, before anything is placed (its owner's link refuses a second file
	 * as a last line).  Films and series go on as before. */
	if (run.book) {
		if (!existing_again(&run, &go, error))
			goto out;
		if (!go) {
			ok = TRUE;
			goto out;
		}
		/* A hand-over an earlier run recorded is finished in the folder it
		 * began in, whatever the book's folder is now (stage 2). */
		if (!handover_load(&run, error))
			goto out;
		if (run.ho_step != NULL && run.ho_root_id != run.root->id) {
			g_clear_pointer(&run.root, axis_root_info_free);
			if (!axis_storage_get_root(self->storage, run.ho_root_id, &run.root, NULL) ||
			    run.root->volume_id != run.ho_volume_id || g_strcmp0(run.root->rel_path, run.ho_folder) != 0) {
				/* (No longer a library folder, or another one now: the place
				 * recorded, named by its last folder, and recorded with no
				 * folder.) */
				g_autofree gchar *last = g_path_get_basename(run.ho_folder);

				g_clear_pointer(&run.root, axis_root_info_free);
				run.root = g_new0(AxisRootInfo, 1);
				run.root->id = run.ho_root_id;
				run.root->volume_id = run.ho_volume_id;
				run.root->rel_path = g_strdup(run.ho_folder);
				run.root->media_type = AXIS_MEDIA_BOOKS;
				run.root->name = axis_import_text_cut(last, 64);
				run.root->mode = AXIS_ROOT_MODE_HANDOVER;
				run.ho_root_gone = TRUE;
			}
		}
	}
	/* Where a title's files go: the folder its import placed files in
	 * already, its own folder on disk, or the folder Axis names
	 * (series-existing-folder, movies-existing-folder), chosen now that no
	 * other import of the title runs; that library folder from here on.  (A
	 * film's owner that finds no folder of its own places as before.) */
	if (run.owner->info->match != NULL || run.owner->info->own_folder != NULL) {
		if (!choose_place(&run, &go, error))
			goto out;
		if (go && run.target->root_id != run.root->id) {
			g_clear_pointer(&run.root, axis_root_info_free);
			if (!axis_storage_get_root(self->storage, run.target->root_id, &run.root, NULL)) {
				ok = block_one(&run, "no_root", FALSE, "The title has no destination root: choose one on its page.",
					error);
				goto out;
			}
		}
		if (go && !root_settled(&run, &go, error))
			goto out;
		if (!go) {
			ok = TRUE;
			goto out;
		}
	}
	if (!take_guards(&run, &go, error))
		goto out;
	if (!go) {
		ok = TRUE;
		goto out;
	}
	/* A Usenet job reported by its file: imported from the job's folder. */
	if (!widen_source(&run, error))
		goto out;
	/* A book whose folder is an ingest folder is handed over, unless an
	 * earlier run began to file it while the folder was one Axis keeps (it
	 * goes on as begun); one whose hand-over was recorded goes on with it. */
	if (run.book && run.ho_step == NULL && !has_begun(&run, &run.book_begun, error))
		goto out;
	if (run.book && (run.ho_step != NULL || (run.root->mode == AXIS_ROOT_MODE_HANDOVER && !run.book_begun))) {
		ok = hand_over(&run, error);
		goto out;
	}
	/* (add-books-module, stage 3.)  Axis never writes in a Calibre library:
	 * no book has one as its folder, and none is filed there. */
	if (run.root->mode == AXIS_ROOT_MODE_CALIBRE) {
		g_autofree gchar *text = g_strdup_printf("The library folder %s is a Calibre library that Axis only reads: "
			"nothing was written there. Choose the book's folder on its page, then retry the import; or dismiss it.",
			run.root->name);

		ok = block_one(&run, "no_root", FALSE, text, error);
		goto out;
	}
	run.root_fd = axis_volume_guard_open_dir(run.dest, run.root->rel_path, &local);
	if (run.root_fd < 0) {
		g_autofree gchar *text = g_strdup_printf("The title's root cannot be opened: %s", local->message);

		g_error_free(local);
		ok = block_one(&run, "no_root", FALSE, text, error);
		goto out;
	}
	if (!recover(&run, &film_published, error))
		goto out;
	/* A file an earlier run moved could be neither put back nor given its
	 * name: a person looks (its row keeps it recorded). */
	if (run.stranded) {
		/* Only a folder or a name that cannot be read now (an I/O error,
		 * access refused, no descriptor left): looked at again a few times
		 * first. */
		if (!run.strand_lasting && run.attempts + 1 < AXIS_IMPORT_PLACE_ATTEMPTS) {
			g_autofree gchar *text = g_strdup_printf("%s Axis looks again in a minute (%d of %d tries).", run.notes->str,
				run.attempts + 1, AXIS_IMPORT_PLACE_ATTEMPTS);

			ok = wait_for(&run, "file_unreadable", text, PLACE_RETRY_S, TRUE, error);
			goto out;
		}
		ok = block_one(&run, STRANDED_CODE(&run), FALSE, run.notes->str, error);
		goto out;
	}

	/* File by file (a series, an album): its own path from here on. */
	if (run.owner->info->match != NULL || run.album) {
		if (!run_units(&run, error))
			goto out;
		if (report == NULL || g_strcmp0(report->state, "imported") == 0) {
			AxisImportCleanupReport removals;

			memset(&removals, 0, sizeof(removals));
			if (run.download_id > 0 && !axis_import_client_removals(self, import_id, &removals, &local)) {
				g_debug("import %" G_GINT64_FORMAT ": the client removal is left for the cleanup: %s", import_id,
					local->message);
				g_clear_error(&local);
			}
		}
		if (run.settings.retention_s == 0 && run.recycled > 0 && !axis_import_cleanup_due(self, import_id, &local)) {
			g_debug("import %" G_GINT64_FORMAT ": the recycled files are left for the cleanup: %s", import_id,
				local->message);
			g_clear_error(&local);
		}
		ok = TRUE;
		goto out;
	}

	if (film_published) {
		GError *reload = NULL;

		if (!reload_film(&run, &reload)) {
			g_autofree gchar *text = NULL;

			/* Its folder in the library cannot be opened now (renamed, or
			 * unreadable): a person looks; nothing is forgotten. */
			if (reload->domain == AXIS_DB_ERROR || reload->domain == AXIS_IMPORT_ERROR || storage_gone(reload) ||
			    run.dest_dir == NULL) {
				g_propagate_error(error, reload);
				goto out;
			}
			{
				g_autofree gchar *shown = axis_library_name_display(run.dest_dir);

				text = g_strdup_printf("The %s's file was given its name by an earlier run of this import, in %s's "
					"folder %s, and that folder cannot be opened now (%s). Put it back if it was moved, then retry the "
					"import; or dismiss it (what is in the library stays).", run.book ? "book" : "movie", run.root->name,
					shown, reload->message);
			}
			/* One that cannot be read now (an I/O error, access refused):
			 * looked at again a few times first. */
			if (error_transient(reload) && run.attempts + 1 < AXIS_IMPORT_PLACE_ATTEMPTS) {
				g_autofree gchar *more = g_strdup_printf("%s Axis looks again in a minute (%d of %d tries).", text,
					run.attempts + 1, AXIS_IMPORT_PLACE_ATTEMPTS);

				g_error_free(reload);
				ok = wait_for(&run, "file_unreadable", more, PLACE_RETRY_S, TRUE, error);
				goto out;
			}
			g_error_free(reload);
			ok = block_one(&run, "film_folder_gone", FALSE, text, error);
			goto out;
		}
		/* A book's: nothing else of the download is placed; what its file
		 * says is read again from the library, for its record. */
		if (run.book) {
			run.found = g_ptr_array_new_with_free_func((GDestroyNotify)axis_import_found_free);
			if (run.verdict.replace == NULL)
				run.verdict.replace = g_ptr_array_new();
			reread_book(&run);
		} else
		/* What it decided about the rest, again (the walk is read only).
		 * After a move the download no longer holds what was moved: those
		 * files are taken from their rows, and the decisions recorded
		 * stand (align_found()). */
		{
			g_autofree gchar *walk_problem = NULL;
			gboolean is_file = FALSE;
			gboolean moved = mode_moves(run.mode);
			AxisImportExpect expect;

			if (!axis_import_walk(run.source, run.source_path, &run.found, &is_file, &walk_problem, NULL) ||
			    run.found == NULL) {
				g_clear_pointer(&run.found, g_ptr_array_unref);
				run.found = g_ptr_array_new_with_free_func((GDestroyNotify)axis_import_found_free);
			}
			/* (A DVD title in the work area, still there after a link, as
			 * read_source() adds it.) */
			if (!add_work_titles(&run, error))
				goto out;
			if (moved && !align_found(&run, FALSE, error))
				goto out;
			if (run.found->len > 0) {
				AxisQuality quality = run.verdict.quality;
				g_autofree gchar *quality_text = g_steal_pointer(&run.verdict.quality_text);

				memset(&expect, 0, sizeof(expect));
				expect.target = run.target;
				expect.owner = run.owner->info;
				expect.owner_data = run.owner->data;
				expect.settings = &run.settings;
				expect.grab = run.grab;
				expect.protocol = run.protocol_known ? run.protocol : AXIS_DOWNLOAD_TORRENT;
				expect.chosen = run.chosen;
				expect.overrides = run.overrides;
				expect.assigned = run.assigned;
				expect.probe_tool_missing = TRUE;
				axis_import_verdict_clear(&run.verdict);
				axis_import_decide(&expect, run.found, AXIS_IMPORT_PROBE_ATTEMPTS, &run.verdict);
				run.verdict.quality = quality;
				g_free(run.verdict.quality_text);
				run.verdict.quality_text = g_steal_pointer(&quality_text);
				if (moved && !align_found(&run, TRUE, error))
					goto out;
				/* Rows ids of the sidecars, by position. */
				{
					g_autoptr(GPtrArray) placed = load_placed(&run, NULL);
					guint i;
					guint k;

					for (i = 0; placed != NULL && i < placed->len; i++) {
						Placed *p = g_ptr_array_index(placed, i);

						for (k = 0; k < run.found->len; k++) {
							AxisImportFound *f = g_ptr_array_index(run.found, k);

							if (g_strcmp0(f->path, p->path) == 0)
								f->row_id = p->id;
						}
					}
				}
			} else {
				g_clear_pointer(&run.found, g_ptr_array_unref);
				run.found = g_ptr_array_new_with_free_func((GDestroyNotify)axis_import_found_free);
			}
			if (run.verdict.replace == NULL)
				run.verdict.replace = g_ptr_array_new();
			g_ptr_array_set_size(run.verdict.replace, 0);
			{
				/* What it replaces: what its decision recorded, of the
				 * title's files now, but not the new one (linked already
				 * when the earlier run died after that); a file linked
				 * since stays (resumed_retires()). */
				g_autoptr(GPtrArray) recorded = resumed_retires(&run, run.target->existing, run.film_replaces, 0,
					run.film_inode, "the movie");
				guint i;

				for (i = 0; i < recorded->len; i++)
					g_ptr_array_add(run.verdict.replace, g_ptr_array_index(recorded, i));
			}
			run.verdict.upgrade = run.film_upgrade || run.verdict.replace->len > 0;
		}
	} else {
		AxisImportName name;

		if (!decide(&run, &go, error))
			goto out;
		if (!go) {
			ok = TRUE;
			goto out;
		}
		if (!ask_replaces(&run, run.verdict.upgrade ? run.verdict.replace : NULL, &go, error))
			goto out;
		if (!go) {
			ok = TRUE;
			goto out;
		}
		/* What this decision replaces, recorded before the film is placed:
		 * a run taken up after that retires these alone. */
		if (!record_replaces(&run, run.film_row, run.verdict.upgrade ? run.verdict.replace : NULL, error))
			goto out;
		if (!choose_mode(&run, &go, error))
			goto out;
		if (!go) {
			ok = TRUE;
			goto out;
		}
		memset(&name, 0, sizeof(name));
		if (!(run.book ? name_book(&run, &name, &local) : name_film(&run, &name, &local))) {
			ok = block_one(&run, "bad_name", FALSE, local->message, error);
			g_error_free(local);
			goto out;
		}
		/* A torrent's client lets go of it before anything of it is
		 * moved. */
		if (!release_torrent(&run, &go, error)) {
			axis_import_name_clear(&name);
			goto out;
		}
		if (!go) {
			axis_import_name_clear(&name);
			ok = TRUE;
			goto out;
		}
		close(run.root_fd);
		run.root_fd = -1;
		/* A book filed into a folder Axis keeps: only while it is one, held
		 * until its first step is recorded (kind_held()).  One that began
		 * before goes on as it began. */
		if (run.book && !run.book_begun) {
			AxisDbConn *held = NULL;

			if (!kind_held(&run, AXIS_ROOT_MODE_KEEP, &held, error)) {
				axis_import_name_clear(&name);
				goto out;
			}
			if (held == NULL) {
				axis_import_name_clear(&name);
				ok = TRUE;
				goto out;
			}
			run.asking = run.verdict.upgrade ? run.verdict.replace : NULL;
			go = place_film(&run, &name, &local);
			kind_release(&run, held);
		} else {
			run.asking = run.verdict.upgrade ? run.verdict.replace : NULL;
			go = place_film(&run, &name, &local);
		}
		run.asking = NULL;
		if (!go) {
			axis_import_name_clear(&name);
			if (run.refused != AXIS_PLUGIN_GUARD_PASS && !run.crashed) {
				g_clear_error(&local);
				ok = guarded(&run, run.refused, run.refused_scope, run.refused_who, run.refused_reason, &go, error);
				goto out;
			}
			if (run.crashed || stopped_by_job(&run, local)) {
				g_propagate_error(error, local);
				goto out;
			}
			/* The film kept under its temporary name: a person looks. */
			if (run.stranded) {
				g_error_free(local);
				ok = block_one(&run, STRANDED_CODE(&run), FALSE, run.notes->str, error);
				goto out;
			}
			ok = placing_failed(&run, local, error);
			goto out;
		}
		axis_import_name_clear(&name);
	}
	if (cancelled(&run, error))
		goto out;
	/* The film's file is in place: the rest only adds to the library. */
	{
		GError *linking = NULL;

		if (!link_film(&run, &linking)) {
			/* A book's file not linked: waits or blocked for a person, never
			 * left running (link_failed()).  A film's goes as before. */
			if (run.book && !run.crashed && !stopped_by_job(&run, linking)) {
				ok = link_failed(&run, linking, error);
				g_error_free(linking);
				goto out;
			}
			g_propagate_error(error, linking);
			goto out;
		}
	}
	/* An upgrade retires what it replaces (with their subtitles), then the
	 * new file's subtitles and extras are placed. */
	if (run.verdict.upgrade && !retire_old(&run, error))
		goto out;
	/* A run taken up again after the film was given its name: the torrent is
	 * asked again (it may be at its client again) before the sidecars are
	 * moved, as before any file is. */
	if (film_published) {
		if (!release_torrent(&run, &go, error))
			goto out;
		if (!go) {
			ok = TRUE;
			goto out;
		}
	}
	if (!place_sidecars(&run, error))
		goto out;
	/* A sidecar kept under its temporary name: not imported silently; the
	 * import stops for a person, naming it, and a retry places it. */
	if (run.stranded) {
		ok = block_one(&run, STRANDED_CODE(&run), FALSE, run.notes->str, error);
		goto out;
	}
	if (!finish(&run, error))
		goto out;
	/* After: a Usenet download goes from its client; with no retention the
	 * recycled files go at once. */
	if (run.download_id > 0) {
		AxisImportCleanupReport removals;

		memset(&removals, 0, sizeof(removals));
		if (!axis_import_client_removals(self, import_id, &removals, &local)) {
			g_debug("import %" G_GINT64_FORMAT ": the client removal is left for the cleanup: %s", import_id,
				local->message);
			g_clear_error(&local);
		}
	}
	if (run.settings.retention_s == 0 && run.recycled > 0 && !axis_import_cleanup_due(self, import_id, &local)) {
		g_debug("import %" G_GINT64_FORMAT ": the recycled files are left for the cleanup: %s", import_id,
			local->message);
		g_clear_error(&local);
	}
	ok = TRUE;

out:
	if (!ok && !run.crashed && error != NULL && *error != NULL && run.state != NULL &&
	    g_strcmp0(run.state, "imported") != 0)
		undo_folders(&run);
	run_clear(&run);
	return ok;
}
