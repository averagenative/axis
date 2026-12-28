/*
 * axis-movies-import.c - the films' side of the import pipeline: whose a
 * download is (by its grab), what the film is called and how long it runs,
 * whether a file's name is the film's, the film's own folder on disk
 * (movies-existing-folder), linking the file to the film, and the film's
 * history
 * SPDX-License-Identifier: AGPL-3.0-or-later
 *
 * The pipeline's core (src/import/) knows nothing of films; this is what
 * the movies module answers for its titles.  Whose download it is comes
 * from the grab that sent it, never from the download's name.
 */

#include "modules/movies/axis-movies-private.h"

#include <string.h>

#include "identify/axis-identify-ids.h"
#include "import/axis-import.h"
#include "library/axis-library-hand.h"
#include "library/axis-library-kind.h"
#include "library/axis-library-name.h"

static gint64
row_int(
	AxisDbResult *result,
	guint         row,
	guint         column,
	gint64        fallback
){
	gint64 value = fallback;

	if (!axis_db_result_get_int64(result, row, column, &value))
		return fallback;
	return value;
}

static gchar *
row_text(
	AxisDbResult *result,
	guint         row,
	guint         column
){
	const gchar *text = axis_db_result_get_text(result, row, column);

	return text != NULL ? g_strdup(text) : NULL;
}

/* The film's title as the matcher reads it, from the store (no provider is
 * asked). */
static AxisMetaTitle *
stored_title(
	AxisDbConn   *conn,
	gint64        title_id,
	AxisDbResult *film,
	GError      **error
){
	g_autoptr(AxisDbResult) alts = NULL;
	g_autofree gchar *id = axis_movies_int_text(title_id);
	AxisMetaTitle *title = axis_meta_title_new(AXIS_META_KIND_FILM);
	const gchar *params[1];
	guint i;

	title->id = title_id;
	title->title = row_text(film, 0, 2);
	title->original_title = row_text(film, 0, 3);
	title->year = (gint)row_int(film, 0, 4, 0);
	params[0] = id;
	if (!axis_db_conn_exec(conn, "SELECT title FROM meta_alt_title WHERE title_id = $1::bigint ORDER BY title LIMIT 100",
	        1, params, &alts, error)) {
		axis_meta_title_free(title);
		return NULL;
	}
	if (axis_db_result_get_n_rows(alts) > 0)
		title->alt_titles = g_ptr_array_new_with_free_func((GDestroyNotify)axis_meta_alt_title_free);
	for (i = 0; i < axis_db_result_get_n_rows(alts); i++) {
		AxisMetaAltTitle *alt = g_new0(AxisMetaAltTitle, 1);

		alt->title = row_text(alts, i, 0);
		g_ptr_array_add(title->alt_titles, alt);
	}
	return title;
}

static gboolean
resolve(
	gpointer            data,
	AxisDbConn         *conn,
	gint64              download_id,
	gint64              owner_id,
	AxisImportTarget  **target_out,
	gchar             **problem,
	GError            **error
){
	AxisMovies *self = data;
	g_autoptr(AxisDbResult) grab = NULL;
	g_autoptr(AxisDbResult) film = NULL;
	g_autoptr(AxisDbResult) files = NULL;
	g_autoptr(AxisImportTarget) target = NULL;
	g_autofree gchar *download = axis_movies_int_text(download_id);
	g_autofree gchar *movie_text = NULL;
	g_autofree gchar *unusable = NULL;
	const gchar *params[2];
	gint64 movie_id = owner_id;
	gint64 grab_id = 0;
	gchar *grab_release = NULL;
	g_autofree gchar *ticked = NULL;
	g_autofree gchar *grab_by = NULL;
	gboolean set_aside = FALSE;
	gboolean bound = FALSE;
	guint i;

	*target_out = NULL;
	*problem = NULL;
	/* Whose it is: the grab that sent it, and whether a person set the
	 * profile aside for it; the files they ticked replacing, those still
	 * at the quality the confirmation showed. */
	if (download_id > 0) {
		params[0] = download;
		if (!axis_db_conn_exec(conn, "SELECT g.id, g.movie_id, g.release_name, g.set_aside IS NOT NULL,"
		        " (SELECT string_agg(x->>'f', ',') FROM jsonb_array_elements(g.replaces_files) x JOIN movie_file mf"
		        "  ON mf.file_id = (x->>'f')::bigint AND mf.movie_id = g.movie_id WHERE coalesce(x->>'q', '') ="
		        "  coalesce((SELECT coalesce(c.source_quality, '') FROM conversion c WHERE c.file_id = mf.file_id"
		        "  AND c.state = 'done' AND c.outcome = 'replace' ORDER BY c.id DESC LIMIT 1), mf.quality, '')),"
		        " g.bound, g.grabbed_by"
		        " FROM movie_grab g WHERE g.download_id = $1::bigint ORDER BY g.closed_at IS NULL DESC, g.id DESC"
		        " LIMIT 1", 1, params, &grab, error))
			return FALSE;
		if (axis_db_result_get_n_rows(grab) > 0) {
			gint64 grabbed_for = row_int(grab, 0, 1, 0);

			if (owner_id <= 0 || owner_id == grabbed_for) {
				movie_id = grabbed_for;
				grab_id = row_int(grab, 0, 0, 0);
				grab_release = row_text(grab, 0, 2);
				axis_db_result_get_boolean(grab, 0, 3, &set_aside);
				ticked = row_text(grab, 0, 4);
				/* By force: bound to this movie (the name is not judged
				 * again), for the person who made it. */
				axis_db_result_get_boolean(grab, 0, 5, &bound);
				grab_by = row_text(grab, 0, 6);
			}
		}
	}
	if (movie_id <= 0) {
		*problem = g_strdup("This download was not grabbed for a movie Axis manages: import it by hand, choosing the "
			"movie.");
		return TRUE;
	}
	movie_text = axis_movies_int_text(movie_id);
	params[0] = movie_text;
	if (!axis_db_conn_exec(conn, "SELECT m.id, m.title_id, t.title, t.original_title, t.year, t.runtime_minutes,"
	        " m.root_id, qp.format, qp.definition, t.provider, t.provider_id,"
	        " (SELECT e.value FROM meta_external_id e WHERE e.title_id = t.id AND e.scheme = 'tmdb' LIMIT 1),"
	        " (SELECT e.value FROM meta_external_id e WHERE e.title_id = t.id AND e.scheme = 'imdb' LIMIT 1)"
	        " FROM movie m JOIN meta_title t ON t.id = m.title_id JOIN quality_profile qp ON qp.id = m.quality_profile_id"
	        " WHERE m.id = $1::bigint", 1, params, &film, error)) {
		g_free(grab_release);
		return FALSE;
	}
	if (axis_db_result_get_n_rows(film) == 0) {
		g_free(grab_release);
		*problem = g_strdup("The movie this download was for is not managed any more.");
		return TRUE;
	}
	target = axis_import_target_new();
	target->owner_id = movie_id;
	target->grab_id = grab_id;
	target->grab_set_aside = set_aside;
	target->grab_ticked = axis_import_file_ids(set_aside ? ticked : NULL);
	target->grab_bound = set_aside && bound;
	target->grab_by = g_steal_pointer(&grab_by);
	target->grab_release = grab_release;
	target->title_id = row_int(film, 0, 1, 0);
	target->title = row_text(film, 0, 2);
	target->original_title = row_text(film, 0, 3);
	target->year = (gint)row_int(film, 0, 4, 0);
	target->runtime_minutes = (gint)row_int(film, 0, 5, 0);
	target->root_id = row_int(film, 0, 6, 0);
	target->label = axis_movies_title_label(target->title, target->year);
	target->profile_ok = axis_quality_stored_check((gint)row_int(film, 0, 7, 0), axis_db_result_get_text(film, 0, 8),
		&target->profile, &unusable);
	target->tmdb_id = row_text(film, 0, 11);
	if (target->tmdb_id == NULL && g_strcmp0(axis_db_result_get_text(film, 0, 9), "tmdb") == 0)
		target->tmdb_id = row_text(film, 0, 10);
	target->imdb_id = row_text(film, 0, 12);
	target->languages = axis_movies_setting_languages(self);
	/* For the audio check (add-region-rule). */
	if (!axis_import_target_read_language(conn, target, error))
		return FALSE;
	target->owner_data = stored_title(conn, target->title_id, film, error);
	target->owner_free = (GDestroyNotify)axis_meta_title_free;
	if (target->owner_data == NULL)
		return FALSE;

	/* Its files in the library now: what an import replaces. */
	if (!axis_db_conn_exec(conn, "SELECT lf.id, lf.root_id, lf.volume_id, r.rel_path, lf.rel_path, lf.inode, lf.size,"
	        " mf.quality, mf.release_name, mf.resolution, mf.kept,"
	        " coalesce(mf.kept_how = '" AXIS_MOVIE_KEPT_HOW_BROUGHT "' AND mf.hand_how = 'brought', false)"
	        " FROM movie_file mf JOIN library_file lf ON lf.id = mf.file_id"
	        " JOIN library_root r ON r.id = lf.root_id WHERE mf.movie_id = $1::bigint AND lf.state = 'present'"
	        " AND lf.kind = 'video' ORDER BY lf.id", 1, params, &files, error))
		return FALSE;
	for (i = 0; i < axis_db_result_get_n_rows(files); i++) {
		AxisImportExisting *existing = g_new0(AxisImportExisting, 1);
		const gchar *quality = axis_db_result_get_text(files, i, 7);

		existing->library_file_id = row_int(files, i, 0, 0);
		existing->root_id = row_int(files, i, 1, 0);
		existing->volume_id = row_int(files, i, 2, 0);
		existing->root_path = row_text(files, i, 3);
		existing->rel_path = row_text(files, i, 4);
		existing->inode = row_int(files, i, 5, 0);
		existing->size = row_int(files, i, 6, 0);
		if (quality == NULL || !axis_quality_from_name(quality, &existing->quality))
			existing->quality = AXIS_QUALITY_UNKNOWN;
		existing->release_name = row_text(files, i, 8);
		existing->resolution = existing->quality == AXIS_QUALITY_UNKNOWN ?
			axis_identify_resolution_from_name(axis_db_result_get_text(files, i, 9)) : AXIS_RELEASE_RESOLUTION_NONE;
		axis_db_result_get_boolean(files, i, 10, &existing->kept);
		{
			gboolean brought = FALSE;

			axis_db_result_get_boolean(files, i, 11, &brought);
			existing->kept_from = existing->kept && brought ? "Radarr" : NULL;
		}
		g_ptr_array_add(target->existing, existing);
	}
	*target_out = g_steal_pointer(&target);
	return TRUE;
}

static gboolean
name_matches(
	gpointer                data,
	const AxisImportTarget *target,
	const AxisRelease      *parsed,
	gchar                 **reason
){
	const AxisMetaTitle *film = target->owner_data;
	AxisReleaseMatch match;
	gint matched = -1;

	*reason = NULL;
	if (film == NULL)
		return TRUE;
	match = axis_release_match(parsed, &film, 1, &matched, NULL);
	/* Ambiguous here only means its year cannot be compared: it has the
	 * film's name. */
	if (match != AXIS_RELEASE_MATCH_NONE)
		return TRUE;
	if (parsed->year > 0)
		*reason = g_strdup_printf("it says \"%s\" (%d), not %s", parsed->title, parsed->year, target->label);
	else
		*reason = g_strdup_printf("it says \"%s\", not %s", parsed->title, target->label);
	return FALSE;
}

static gboolean
note_event(
	gpointer                data,
	AxisDbConn             *conn,
	const AxisImportTarget *target,
	const gchar            *kind,
	const gchar            *text,
	const gchar            *user,
	GError                **error
){
	g_autofree gchar *cut = axis_movies_text_cut(text, 4000);

	return axis_movies_store_event(conn, target->owner_id, target->title_id, target->label, kind,
		cut != NULL ? cut : kind, user, 0, target->grab_id, error);
}

static gboolean
link_file(
	gpointer                data,
	AxisDbConn             *conn,
	const AxisImportTarget *target,
	const AxisImportLinked *linked,
	GError                **error
){
	g_autofree gchar *file = axis_movies_int_text(linked->library_file_id);
	g_autofree gchar *movie = axis_movies_int_text(target->owner_id);
	/* (No import: a recycled duplicate a person put back, by-hand.) */
	g_autofree gchar *import = linked->import_id > 0 ? axis_movies_int_text(linked->import_id) : NULL;
	g_autofree gchar *release = axis_movies_text_cut(linked->release_name, 300);
	g_autofree gchar *quality_text = axis_movies_text_cut(linked->quality_text, 1000);
	g_autofree gchar *grab = target->grab_id > 0 ? axis_movies_int_text(target->grab_id) : NULL;
	/* A file a person assigned by hand is theirs ("assigned"); else the file
	 * of a grab by force is the person's who forced it. */
	g_autofree gchar *by = axis_movies_text_cut(linked->hand_how != NULL && linked->hand_by != NULL ? linked->hand_by :
		target->grab_by, 200);
	const gchar *how = linked->hand_how != NULL ? linked->hand_how : target->grab_bound ? "forced" : NULL;
	const gchar *params[11];

	params[0] = file;
	params[1] = movie;
	params[2] = linked->quality != AXIS_QUALITY_UNKNOWN ? axis_quality_name(linked->quality) : NULL;
	params[3] = linked->user;
	params[4] = import;
	params[5] = release;
	params[6] = quality_text;
	/* The file of a grab by force is linked by the person who forced it, and
	 * kept by hand: no automatic search replaces it until a person lets it
	 * go (0062_force_grab.sql); so is a file a person assigned by hand.  Any
	 * other import's link is the import's. */
	params[7] = how;
	params[8] = how != NULL ? by : NULL;
	/* A link put back as it was: when the hand made it, and why it is kept. */
	params[9] = how != NULL ? linked->hand_at : NULL;
	params[10] = how != NULL ? linked->kept_how : NULL;
	/* An import's link wins over identification's (which made the row, if
	 * any, from an identity: that is taken off it, and the identity is looked
	 * at again on the next run, where the import is its evidence). */
	if (!axis_db_conn_exec(conn, "INSERT INTO movie_file (file_id, movie_id, quality, linked_by, import_id, release_name,"
	        " quality_text, hand_how, hand_by, hand_at, kept, kept_how) VALUES ($1::bigint, $2::bigint, $3, $4, $5::bigint,"
	        " $6, $7, $8::text, $9::text, CASE WHEN $8::text IS NOT NULL THEN coalesce($10::timestamptz, now()) END,"
	        " $8::text IS NOT NULL, $11::text)"
	        " ON CONFLICT (file_id) DO UPDATE SET movie_id = EXCLUDED.movie_id, quality = EXCLUDED.quality,"
	        " linked_at = now(), linked_by = EXCLUDED.linked_by, import_id = EXCLUDED.import_id,"
	        " release_name = EXCLUDED.release_name, quality_text = EXCLUDED.quality_text, identity_id = NULL,"
	        " resolution = NULL,"
	        /* As the TV import: what a person did, or the bringing over, to the
	         * file stays (a re-link by an import is not theirs; the import's
	         * kept check stands before this); only a link by force or by
	         * assigning replaces it.  Kept because it was brought over only
	         * while the stamp stays the bringing over's. */
	        " hand_how = coalesce(EXCLUDED.hand_how, movie_file.hand_how),"
	        " hand_by = CASE WHEN EXCLUDED.hand_how IS NOT NULL THEN EXCLUDED.hand_by ELSE movie_file.hand_by END,"
	        " hand_at = coalesce(EXCLUDED.hand_at, movie_file.hand_at),"
	        " kept = EXCLUDED.kept OR movie_file.kept,"
	        " kept_how = CASE WHEN EXCLUDED.hand_how IS NULL THEN movie_file.kept_how ELSE EXCLUDED.kept_how END", 11,
	        params, NULL, error) ||
	    /* An import by Axis of a file at a path a person unlinked by hand is a
	     * new file: that decision does not hold for it. */
	    !axis_library_hand_unlink_clear(conn, linked->library_file_id, error) ||
	    !axis_db_conn_exec(conn, "UPDATE library_identity_scope s SET fingerprint = '00000000000000000000000000000000'"
	        " FROM library_identity i JOIN library_identity_file lif ON lif.identity_id = i.id"
	        " WHERE lif.file_id = $1::bigint AND s.root_id = i.root_id AND s.path_hash = i.scope_hash", 1, params, NULL,
	        error) ||
	    /* ... and its root's scheduler sees there is something to look at. */
	    !axis_db_conn_exec(conn, "UPDATE library_identity_root ir SET pending = pending + 1 FROM library_identity i"
	        " JOIN library_identity_file lif ON lif.identity_id = i.id WHERE lif.file_id = $1::bigint"
	        " AND ir.root_id = i.root_id", 1, params, NULL, error))
		return FALSE;
	if (grab == NULL)
		return TRUE;
	/* The grab is done with. */
	params[0] = grab;
	return axis_db_conn_exec(conn, "UPDATE movie_grab SET closed_at = now(), close_reason = 'imported',"
		" close_text = 'Imported into the library.', completed_at = coalesce(completed_at, now())"
		" WHERE id = $1::bigint AND closed_at IS NULL", 1, params, NULL, error);
}

static gboolean
dismissed(
	gpointer                data,
	AxisDbConn             *conn,
	const AxisImportTarget *target,
	const gchar            *user,
	GError                **error
){
	g_autofree gchar *grab = target->grab_id > 0 ? axis_movies_int_text(target->grab_id) : NULL;
	const gchar *params[1];

	if (grab == NULL)
		return TRUE;
	params[0] = grab;
	return axis_db_conn_exec(conn, "UPDATE movie_grab SET closed_at = now(), close_reason = 'dismissed',"
		" close_text = 'Its import was dismissed by a person; the download was left with its client.'"
		" WHERE id = $1::bigint AND closed_at IS NULL", 1, params, NULL, error);
}

/* "Delete this download" on the import's page: the grab closed as deleted,
 * the movie's history with who, the person's block when ticked. */
static gboolean
download_deleted(
	gpointer                data,
	AxisDbConn             *conn,
	const AxisImportTarget *target,
	const gchar            *user,
	gboolean                block,
	GError                **error
){
	AxisMovies *self = data;

	return axis_acquire_grab_deleted(self->acquire, conn, target->owner_id, target->grab_id, target->grab_release, user,
		block, error);
}

static gboolean
list_films(
	gpointer     data,
	AxisDbConn  *conn,
	GPtrArray  **choices,
	GError     **error
){
	g_autoptr(AxisDbResult) rows = NULL;
	guint i;

	*choices = NULL;
	if (!axis_db_conn_exec(conn, "SELECT m.id, t.title, t.year FROM movie m JOIN meta_title t ON t.id = m.title_id"
	        " ORDER BY lower(t.title), t.year, m.id LIMIT 5000", 0, NULL, &rows, error))
		return FALSE;
	*choices = g_ptr_array_new_with_free_func((GDestroyNotify)axis_import_choice_free);
	for (i = 0; i < axis_db_result_get_n_rows(rows); i++) {
		AxisImportChoice *choice = g_new0(AxisImportChoice, 1);

		choice->owner_id = row_int(rows, i, 0, 0);
		choice->label = axis_movies_title_label(axis_db_result_get_text(rows, i, 1), (gint)row_int(rows, i, 2, 0));
		g_ptr_array_add(*choices, choice);
	}
	return TRUE;
}

/* No file of the download can be taken (no video, an archive its client
 * did not unpack) and nothing can be imported anyway: a grab a person made by
 * force is closed (not_imported), and the movie's history says why.  The
 * import and the download stay, for a person, and the movie is not searched
 * for automatically while that import is blocked (held_forced).  A grab by
 * hand that is not forced, and a grab Axis made by itself, are left open, as
 * before. */
static gboolean
stuck(
	gpointer                data,
	AxisDbConn             *conn,
	const AxisImportTarget *target,
	const gchar            *code,
	const gchar            *text,
	GError                **error
){
	g_autoptr(AxisDbResult) closed = NULL;
	g_autofree gchar *grab = target->grab_id > 0 ? axis_movies_int_text(target->grab_id) : NULL;
	g_autofree gchar *why = NULL;
	g_autofree gchar *event = NULL;
	const gchar *params[2];

	(void)code;
	/* Only a grab by force: a grab by hand that is not forced stays open as it
	 * did, so the movie is not searched for again while a person unpacks. */
	if (grab == NULL || !target->grab_bound)
		return TRUE;
	why = g_strdup_printf("Grabbed by force, but its import could take no file of the download: %s", text);
	params[0] = grab;
	params[1] = why;
	if (!axis_db_conn_exec(conn, "UPDATE movie_grab SET closed_at = now(), close_reason = 'not_imported',"
	        " close_text = left($2, 1000) WHERE id = $1::bigint AND closed_at IS NULL AND set_aside = 'hand'"
	        " AND bound RETURNING id", 2, params, &closed, error))
		return FALSE;
	if (axis_db_result_get_n_rows(closed) == 0)
		return TRUE;
	event = g_strdup_printf("The grab by force of %s is let go: its import could take no file of the download. %s The "
		"movie is not searched for automatically while that download is held for you: open its import, or dismiss "
		"it and Axis searches again. The download is left with its client.", target->grab_release != NULL ?
		target->grab_release : "a release", text);
	return note_event(data, conn, target, "abandoned", event, NULL, error);
}

/* The movie is locked while one of a download's files is assigned to it by
 * hand (add-force-grab-and-assign, slice B). */
static gboolean
assign_lock(
	gpointer     data,
	AxisDbConn  *conn,
	gint64       owner_id,
	GError     **error
){
	g_autofree gchar *movie = axis_movies_int_text(owner_id);
	const gchar *params[1];

	params[0] = movie;
	return axis_db_conn_exec(conn, "SELECT 1 FROM movie WHERE id = $1::bigint FOR UPDATE", 1, params, NULL, error);
}

/* Another grab that is open for the movie has a download on the way for it.
 * (The import's own grab is expected.) */
static gboolean
assign_claimed(
	gpointer                 data,
	AxisDbConn              *conn,
	const AxisImportTarget  *target,
	const GArray            *ids,
	gchar                  **problem,
	GError                 **error
){
	g_autoptr(AxisDbResult) rows = NULL;
	g_autofree gchar *movie = axis_movies_int_text(target->owner_id);
	g_autofree gchar *grab = axis_movies_int_text(target->grab_id);
	const gchar *params[2];

	*problem = NULL;
	params[0] = movie;
	params[1] = grab;
	if (!axis_db_conn_exec(conn, "SELECT release_name FROM movie_grab WHERE movie_id = $1::bigint AND closed_at IS NULL"
	        " AND id <> $2::bigint LIMIT 1", 2, params, &rows, error))
		return FALSE;
	if (axis_db_result_get_n_rows(rows) > 0)
		*problem = g_strdup_printf("%s is being downloaded by another grab (%s). Wait for it, or remove that download "
			"on the Downloads page, then assign again.", target->label, axis_db_result_get_text(rows, 0, 0) != NULL ?
			axis_db_result_get_text(rows, 0, 0) : "a release");
	return TRUE;
}

/* ── Duplicates (add-force-grab-and-assign, slice D) ────────────── */

/* The movies that hold more than one linked video file that is present,
 * each with its files (the Duplicates page). */
static gboolean
dup_list(
	gpointer     data,
	AxisDbConn  *conn,
	gint64       owner_id,
	GPtrArray   *groups,
	GError     **error
){
	g_autoptr(AxisDbResult) rows = NULL;
	g_autofree gchar *movie = axis_movies_int_text(owner_id);
	AxisImportDupGroup *group = NULL;
	const gchar *params[1];
	guint i;

	params[0] = movie;
	if (!axis_db_conn_exec(conn, "SELECT m.id, m.title_id, t.title, t.year, qp.format, qp.definition,"
	        " lf.id, lf.root_id, lf.volume_id, r.rel_path, lf.rel_path, lf.inode, lf.size, mf.quality, mf.release_name,"
	        " mf.resolution, mf.kept, mf.hand_how, mf.hand_by, mf.import_id IS NOT NULL, lf.pinned_links,"
	        " lf.pinned_downloads, mi.status, mi.duration_ms, (mi.inode = lf.inode AND mi.file_size = lf.size),"
	        " coalesce(mf.kept_how = '" AXIS_MOVIE_KEPT_HOW_BROUGHT "' AND mf.hand_how = 'brought', false)"
	        " FROM movie_file mf JOIN library_file lf ON lf.id = mf.file_id JOIN library_root r ON r.id = lf.root_id"
	        " JOIN movie m ON m.id = mf.movie_id JOIN meta_title t ON t.id = m.title_id"
	        " JOIN quality_profile qp ON qp.id = m.quality_profile_id LEFT JOIN media_info mi ON mi.file_id = lf.id"
	        " WHERE lf.state = 'present' AND lf.kind = 'video' AND ($1::bigint = 0 OR m.id = $1::bigint)"
	        " AND (SELECT count(*) FROM movie_file o JOIN library_file ol ON ol.id = o.file_id"
	        "  WHERE o.movie_id = m.id AND ol.state = 'present' AND ol.kind = 'video') > 1"
	        " ORDER BY lower(t.title), m.id, lf.id LIMIT 2000", 1, params, &rows, error))
		return FALSE;
	for (i = 0; i < axis_db_result_get_n_rows(rows); i++) {
		AxisImportDupFile *f = axis_import_dup_file_new();
		const gchar *quality = axis_db_result_get_text(rows, i, 13);
		gint64 id = row_int(rows, i, 0, 0);
		gboolean current = FALSE;

		if (group == NULL || group->owner_id != id) {
			g_autofree gchar *unusable = NULL;

			group = axis_import_dup_group_new();
			group->owner_id = id;
			group->title_id = row_int(rows, i, 1, 0);
			group->title_label = axis_movies_title_label(axis_db_result_get_text(rows, i, 2), (gint)row_int(rows, i, 3, 0));
			group->label = g_strdup(group->title_label);
			group->href = g_strdup_printf("/title/%" G_GINT64_FORMAT, group->title_id);
			group->profile_ok = axis_quality_stored_check((gint)row_int(rows, i, 4, 0), axis_db_result_get_text(rows, i, 5),
				&group->profile, &unusable);
			g_ptr_array_add(groups, group);
		}
		f->file->library_file_id = row_int(rows, i, 6, 0);
		f->file->root_id = row_int(rows, i, 7, 0);
		f->file->volume_id = row_int(rows, i, 8, 0);
		f->file->root_path = row_text(rows, i, 9);
		f->file->rel_path = row_text(rows, i, 10);
		f->file->inode = row_int(rows, i, 11, 0);
		f->file->size = row_int(rows, i, 12, 0);
		if (quality == NULL || !axis_quality_from_name(quality, &f->file->quality))
			f->file->quality = AXIS_QUALITY_UNKNOWN;
		f->file->release_name = row_text(rows, i, 14);
		f->file->resolution = f->file->quality == AXIS_QUALITY_UNKNOWN ?
			axis_identify_resolution_from_name(axis_db_result_get_text(rows, i, 15)) : AXIS_RELEASE_RESOLUTION_NONE;
		axis_db_result_get_boolean(rows, i, 16, &f->file->kept);
		{
			gboolean brought = FALSE;

			axis_db_result_get_boolean(rows, i, 25, &brought);
			f->file->kept_from = f->file->kept && brought ? "Radarr" : NULL;
		}
		f->hand_how = row_text(rows, i, 17);
		f->hand_by = row_text(rows, i, 18);
		axis_db_result_get_boolean(rows, i, 19, &f->by_import);
		axis_db_result_get_boolean(rows, i, 20, &f->pinned_links);
		axis_db_result_get_boolean(rows, i, 21, &f->pinned_downloads);
		axis_db_result_get_boolean(rows, i, 24, &current);
		axis_import_dup_file_set_probe(f, axis_db_result_get_text(rows, i, 22), row_int(rows, i, 23, 0),
			!axis_db_result_is_null(rows, i, 24) && current);
		g_ptr_array_add(group->files, f);
	}
	return TRUE;
}

/* The movie is locked while its duplicates are judged and removed; a grab
 * that is open for it has a download on the way whose import may replace
 * these very files.  With @remove: every link of the movie is locked (none
 * is linked elsewhere, or unlinked, between the look and the removal), a
 * named file that is no longer the movie's refuses the request, and the
 * movie is appended to @others
 * with the present video files that would still be linked to it, read under
 * that lock.  Whether one of those can stay is the layer's to say. */
static gboolean
dup_guard(
	gpointer       data,
	AxisDbConn    *conn,
	gint64         owner_id,
	gint64         item_id,
	const GArray  *remove,
	GPtrArray     *others,
	gchar        **refusal,
	GError       **error
){
	g_autoptr(AxisDbResult) rows = NULL;
	g_autoptr(AxisDbResult) left = NULL;
	g_autoptr(AxisDbResult) gone = NULL;
	g_autoptr(GString) array = g_string_new("{");
	g_autofree gchar *movie = axis_movies_int_text(owner_id);
	AxisImportDupGroup *other;
	const gchar *params[2];
	guint i;

	*refusal = NULL;
	params[0] = movie;
	if (!axis_db_conn_exec(conn, "SELECT 1 FROM movie WHERE id = $1::bigint FOR UPDATE", 1, params, NULL, error) ||
	    !axis_db_conn_exec(conn, "SELECT release_name FROM movie_grab WHERE movie_id = $1::bigint AND closed_at IS NULL"
	        " LIMIT 1", 1, params, &rows, error))
		return FALSE;
	if (axis_db_result_get_n_rows(rows) > 0) {
		*refusal = g_strdup_printf("A download for this movie is on the way (%s), and its import may replace these very "
			"files. Wait for it, or remove that download on the Downloads page, then look again.",
			axis_db_result_get_text(rows, 0, 0) != NULL ? axis_db_result_get_text(rows, 0, 0) : "a release");
		return TRUE;
	}
	if (remove == NULL || remove->len == 0 || others == NULL)
		return TRUE;
	for (i = 0; i < remove->len; i++)
		g_string_append_printf(array, "%s%" G_GINT64_FORMAT, i > 0 ? "," : "", g_array_index(remove, gint64, i));
	g_string_append_c(array, '}');
	params[1] = array->str;
	/* Every link of the movie is locked, the named files' too (their
	 * retirement deletes those on this connection).  A named file that is no
	 * longer the movie's, read under the lock, may be another movie's by now:
	 * nothing is removed. */
	if (!axis_db_conn_exec(conn, "SELECT 1 FROM movie_file WHERE movie_id = $1::bigint ORDER BY file_id FOR UPDATE", 1,
	        params, NULL, error) ||
	    !axis_db_conn_exec(conn, "SELECT u.id FROM unnest($2::bigint[]) u(id) WHERE NOT EXISTS (SELECT 1 FROM movie_file"
	        " mf WHERE mf.file_id = u.id AND mf.movie_id = $1::bigint) LIMIT 1", 2, params, &gone, error))
		return FALSE;
	if (axis_db_result_get_n_rows(gone) > 0) {
		*refusal = g_strdup("A ticked file is no longer linked to this movie: its link changed while the request was "
			"checked, and it may be another movie's file now. Nothing was removed: look again.");
		return TRUE;
	}
	if (!axis_db_conn_exec(conn, "SELECT lf.id, lf.root_id, lf.volume_id, r.rel_path, lf.rel_path, lf.inode, lf.size,"
	        " mi.status, mi.duration_ms, (mi.inode = lf.inode AND mi.file_size = lf.size)"
	        " FROM movie_file mf JOIN library_file lf ON lf.id = mf.file_id JOIN library_root r ON r.id = lf.root_id"
	        " LEFT JOIN media_info mi ON mi.file_id = lf.id"
	        " WHERE mf.movie_id = $1::bigint AND NOT (mf.file_id = ANY ($2::bigint[])) AND lf.state = 'present'"
	        " AND lf.kind = 'video' ORDER BY lf.id LIMIT 2000", 2, params, &left, error))
		return FALSE;
	other = axis_import_dup_group_new();
	other->owner_id = owner_id;
	other->label = g_strdup("the movie");
	g_ptr_array_add(others, other);
	for (i = 0; i < axis_db_result_get_n_rows(left); i++) {
		AxisImportDupFile *f = axis_import_dup_file_new();
		gboolean current = FALSE;

		f->file->library_file_id = row_int(left, i, 0, 0);
		f->file->root_id = row_int(left, i, 1, 0);
		f->file->volume_id = row_int(left, i, 2, 0);
		f->file->root_path = row_text(left, i, 3);
		f->file->rel_path = row_text(left, i, 4);
		f->file->inode = row_int(left, i, 5, 0);
		f->file->size = row_int(left, i, 6, 0);
		axis_db_result_get_boolean(left, i, 9, &current);
		axis_import_dup_file_set_probe(f, axis_db_result_get_text(left, i, 7), row_int(left, i, 8, 0),
			!axis_db_result_is_null(left, i, 9) && current);
		g_ptr_array_add(other->files, f);
	}
	return TRUE;
}

/* (by-hand) How @file_id is linked to the movie @owner_id, if it is. */
static gboolean
file_link(
	gpointer             data,
	AxisDbConn          *conn,
	gint64               owner_id,
	gint64               file_id,
	AxisImportFileLink **link_out,
	GError             **error
){
	g_autoptr(AxisDbResult) row = NULL;
	g_autofree gchar *movie = axis_movies_int_text(owner_id);
	g_autofree gchar *file = axis_movies_int_text(file_id);
	const gchar *quality;
	AxisImportFileLink *link;
	const gchar *params[2];

	*link_out = NULL;
	params[0] = movie;
	params[1] = file;
	if (!axis_db_conn_exec(conn, "SELECT quality, release_name, hand_how, hand_by, kept, hand_at::text,"
	        " kept_how FROM movie_file"
	        " WHERE movie_id = $1::bigint AND file_id = $2::bigint", 2, params, &row, error))
		return FALSE;
	if (axis_db_result_get_n_rows(row) == 0)
		return TRUE;
	link = axis_import_file_link_new();
	quality = axis_db_result_get_text(row, 0, 0);
	if (quality == NULL || !axis_quality_from_name(quality, &link->quality))
		link->quality = AXIS_QUALITY_UNKNOWN;
	link->release_name = row_text(row, 0, 1);
	link->hand_how = row_text(row, 0, 2);
	link->hand_by = row_text(row, 0, 3);
	axis_db_result_get_boolean(row, 0, 4, &link->kept);
	link->hand_at = row_text(row, 0, 5);
	link->kept_how = row_text(row, 0, 6);
	*link_out = link;
	return TRUE;
}

/* ── A file's page (file-delete-and-replace) ────────────────────── */

/* The movie the library file @file_id is a file of, and whether a person's
 * Search now can be asked for it now, by the rules the search itself checks
 * (axis_movies_request_search()): it is out by its availability, and no grab
 * of it is under way. */
static gboolean
file_title(
	gpointer              data,
	AxisDbConn           *conn,
	gint64                file_id,
	AxisImportFileTitle  *title,
	GError              **error
){
	AxisMovies *self = data;
	g_autoptr(AxisDbResult) row = NULL;
	g_autoptr(AxisMovieFacts) facts = NULL;
	g_autofree gchar *file = axis_movies_int_text(file_id);
	g_autofree gchar *from = NULL;
	AxisMovieRules rules;
	const gchar *params[1];

	params[0] = file;
	if (!axis_db_conn_exec(conn, "SELECT m.id, m.title_id, t.title, t.year FROM movie_file mf"
	        " JOIN movie m ON m.id = mf.movie_id JOIN meta_title t ON t.id = m.title_id WHERE mf.file_id = $1::bigint",
	        1, params, &row, error))
		return FALSE;
	if (axis_db_result_get_n_rows(row) == 0)
		return TRUE;
	title->owner_id = row_int(row, 0, 0, 0);
	title->item_id = 0;
	title->title_id = row_int(row, 0, 1, 0);
	title->title_label = axis_movies_title_label(axis_db_result_get_text(row, 0, 2), (gint)row_int(row, 0, 3, 0));
	title->label = g_strdup(title->title_label);
	title->href = g_strdup_printf("/title/%" G_GINT64_FORMAT, title->title_id);
	if (!axis_movies_store_facts_one(conn, title->owner_id, &facts, error))
		return FALSE;
	axis_movies_get_rules(self, &rules);
	if (facts == NULL)
		title->search_why = g_strdup("Axis cannot read this movie now.");
	else if (!axis_movie_available(facts, &rules, &from))
		title->search_why = from != NULL ? g_strdup_printf("Axis does not search for %s before %s, when it counts as "
			"available by its settings.", title->label, from) : g_strdup_printf("Axis does not search for %s yet: no "
			"release date is known for it.", title->label);
	else if (axis_movie_in_flight(facts))
		title->search_why = g_strdup_printf("A download of %s is on the way, so no search is asked for it now.",
			title->label);
	return TRUE;
}

/* A person's Search now for the movie, as its page asks it (ACT_SEARCH in
 * axis-movies-web.c). */
static gboolean
search_now(
	gpointer       data,
	gint64         owner_id,
	const GArray  *items,
	const gchar   *user,
	gchar        **said,
	GError       **error
){
	AxisMoviesAsked asked = AXIS_MOVIES_ASKED_IN_HAND;

	*said = NULL;
	if (!axis_movies_ask_search(data, owner_id, FALSE, user, &asked, error))
		return FALSE;
	*said = g_strdup(asked == AXIS_MOVIES_ASKED_QUEUED ? "A search for the movie is queued: its page shows what it "
		"found once it has run." : asked == AXIS_MOVIES_ASKED_RECENT ? "No new search was queued: the movie was "
		"searched for a moment ago. You can ask again on its page in a minute." : "No new search was queued: a search "
		"of the movie was queued or running already.");
	return TRUE;
}

/* ── The film's own folder on disk (movies-existing-folder) ────── */

/* At most this many of the film's present files are read for it (the first
 * by their id, so that the same files give the same choice). */
#define FOLDER_FILES_MAX 1000

/* At most this many of the film's last files (recycled or missing, the
 * newest first) are read for the folder of its last one. */
#define LAST_FILES_MAX 200

/* One folder that holds the film's present files, or held its last one. */
typedef struct
{
	gint64       root_id;
	gchar       *root_name;
	gboolean     movies;	/* its library folder is one for movies */
	gchar       *dir;	/* the stored form of the folder ('/' between names) */
	guint        files;
	gint64       newest_sec;
	gint64       newest_nsec;
	gboolean     shared;
	gboolean     axis_form;
	/* Why its name cannot be used (axis_import_folder_name_problem()), or
	 * %NULL; and the identifier of another title its name carries ("TMDB
	 * 6002"), or %NULL. */
	const gchar *problem;
	gchar       *foreign;
} FilmFolder;

static void
film_folder_free(FilmFolder *g)
{
	g_free(g->root_name);
	g_free(g->dir);
	g_free(g->foreign);
	g_free(g);
}

/* The folder is directly in its library folder ("Hearth 1995", not
 * "Collection/Hearth 1995"). */
static gboolean
film_folder_direct(const FilmFolder *g)
{
	return strchr(g->dir, '/') == NULL;
}

/* The identifier of another title than @target that the folder's name
 * @bytes carries, as shown ("TMDB 6002"), or %NULL: one of a scheme the film
 * has an identifier of, with another value (as a series' folder is read:
 * series-existing-folder). */
static gchar *
film_foreign_id(
	const AxisImportTarget *target,
	const gchar            *bytes
){
	AxisIdentifyIds ids;
	g_autofree gchar *rest = axis_identify_name_ids(bytes, -1, &ids);

	if (ids.tmdb[0] != '\0' && target->tmdb_id != NULL && target->tmdb_id[0] != '\0' &&
	    strcmp(ids.tmdb, target->tmdb_id) != 0)
		return g_strdup_printf("TMDB %s", ids.tmdb);
	if (ids.imdb[0] != '\0' && target->imdb_id != NULL && target->imdb_id[0] != '\0' &&
	    g_ascii_strcasecmp(ids.imdb, target->imdb_id) != 0)
		return g_strdup_printf("IMDb %s", ids.imdb);
	return NULL;
}

/* Its name read (whether it can be written exactly, Axis's own form, another
 * title's identifier). */
static void
film_folder_read(
	const AxisImportTarget *target,
	FilmFolder             *g,
	const gchar *const     *axis_names,
	guint                   n_names
){
	g_autofree gchar *bytes = NULL;
	guint k;

	if (!film_folder_direct(g))
		return;
	g->problem = axis_import_folder_name_problem(g->dir, &bytes);
	if (bytes == NULL)
		return;
	for (k = 0; k < n_names; k++) {
		if (axis_names[k] != NULL && strcmp(axis_names[k], bytes) == 0)
			g->axis_form = TRUE;
	}
	g->foreign = film_foreign_id(target, bytes);
}

/* Whether @g can be the film's folder, but for its name. */
static gboolean
film_folder_candidate(const FilmFolder *g)
{
	return g->movies && film_folder_direct(g) && !g->shared && g->foreign == NULL;
}

/* Whether @a is to be chosen before @b, as a series' folder is: the most
 * files; on a tie the one not in Axis's own form when exactly one of the tied
 * is not (@one_not: that one, or NULL); then the newest file; then the lowest
 * library folder; then the name, byte-wise. */
static gboolean
film_folder_before(
	const FilmFolder *a,
	const FilmFolder *b,
	const FilmFolder *one_not
){
	if (a->files != b->files)
		return a->files > b->files;
	if (one_not != NULL && (a == one_not || b == one_not))
		return a == one_not;
	if (a->newest_sec != b->newest_sec)
		return a->newest_sec > b->newest_sec;
	if (a->newest_nsec != b->newest_nsec)
		return a->newest_nsec > b->newest_nsec;
	if (a->root_id != b->root_id)
		return a->root_id < b->root_id;
	return strcmp(a->dir, b->dir) < 0;
}

static gint
film_folder_order(
	gconstpointer a,
	gconstpointer b,
	gpointer      one_not
){
	const FilmFolder *x = *(const FilmFolder *const *)a;
	const FilmFolder *y = *(const FilmFolder *const *)b;

	if (x == y)
		return 0;
	return film_folder_before(x, y, one_not) ? -1 : 1;
}

/* Marks the folders of @groups that are shared with another title: a
 * present file under one is another movie's or a series', or identification
 * linked a folder or a file under it (or it) to another title. */
static gboolean
film_folders_shared(
	AxisDbConn              *conn,
	const AxisImportTarget  *target,
	GPtrArray               *groups,
	GError                 **error
){
	g_autoptr(AxisDbResult) shared = NULL;
	g_autoptr(GString) roots = g_string_new("{");
	g_autoptr(GString) tops = g_string_new("{");
	g_autofree gchar *movie = axis_movies_int_text(target->owner_id);
	g_autofree gchar *title = axis_movies_int_text(target->title_id);
	const gchar *params[4];
	guint i;

	if (groups->len == 0)
		return TRUE;
	for (i = 0; i < groups->len; i++) {
		const FilmFolder *g = g_ptr_array_index(groups, i);
		g_autoptr(GString) quoted = g_string_new(NULL);
		const gchar *p;

		/* An array literal of text: each name quoted, '"' and '\' escaped. */
		for (p = g->dir; *p != '\0'; p++) {
			if (*p == '"' || *p == '\\')
				g_string_append_c(quoted, '\\');
			g_string_append_c(quoted, *p);
		}
		g_string_append_printf(roots, "%s%" G_GINT64_FORMAT, i > 0 ? "," : "", g->root_id);
		g_string_append_printf(tops, "%s\"%s\"", i > 0 ? "," : "", quoted->str);
	}
	g_string_append_c(roots, '}');
	g_string_append_c(tops, '}');
	params[0] = movie;
	params[1] = roots->str;
	params[2] = tops->str;
	params[3] = title;
	if (!axis_db_conn_exec(conn, "SELECT g.ord FROM unnest($2::bigint[], $3::text[]) WITH ORDINALITY AS g(root_id, top, ord)"
	        " WHERE EXISTS (SELECT 1 FROM library_file o LEFT JOIN movie_file omf ON omf.file_id = o.id"
	        "   LEFT JOIN series_file osf ON osf.file_id = o.id"
	        "   WHERE o.root_id = g.root_id AND o.state = 'present' AND starts_with(o.rel_path, g.top || '/')"
	        "   AND left(o.rel_path, 600) COLLATE \"C\" >= left(g.top || '/', 600)"
	        "   AND (length(g.top) >= 599 OR left(o.rel_path, 600) COLLATE \"C\" < g.top || '0')"
	        "   AND ((omf.movie_id IS NOT NULL AND omf.movie_id <> $1::bigint) OR osf.series_id IS NOT NULL))"
	        " OR EXISTS (SELECT 1 FROM library_identity li WHERE li.root_id = g.root_id AND li.state = 'linked'"
	        "   AND li.title_id IS NOT NULL AND li.title_id <> $4::bigint"
	        "   AND (li.rel_path = g.top OR starts_with(li.rel_path, g.top || '/')))", 4, params, &shared, error))
		return FALSE;
	for (i = 0; i < axis_db_result_get_n_rows(shared); i++) {
		gint64 ord = row_int(shared, i, 0, 0);

		if (ord >= 1 && ord <= (gint64)groups->len)
			((FilmFolder *)g_ptr_array_index(groups, (guint)(ord - 1)))->shared = TRUE;
	}
	return TRUE;
}

/* Why the folder @g (@subject: "the folder its file is in") cannot be the
 * film's, as the end of a sentence; %NULL when it can. */
static gchar *
film_folder_refusal(
	const FilmFolder *g,
	const gchar      *subject
){
	g_autofree gchar *shown = axis_library_name_display(g->dir);

	if (!g->movies)
		return g_strdup_printf("%s, %s, is in %s, which is not a library folder for movies", subject, shown,
			g->root_name != NULL ? g->root_name : "another library folder");
	if (!film_folder_direct(g))
		return g_strdup_printf("%s, %s, is not a folder directly in the library folder", subject, shown);
	if (g->shared)
		return g_strdup_printf("%s, %s, also holds files of another title, so Axis does not put this movie's files "
			"there", subject, shown);
	if (g->foreign != NULL)
		return g_strdup_printf("%s, %s, has the identifier of another title in its name (%s), so Axis does not put "
			"this movie's files there", subject, shown, g->foreign);
	if (g->problem != NULL) {
		g_autofree gchar *exact = axis_library_name_exact(g->dir);

		return g_strdup_printf("the name of %s, %s, %s, and Axis uses a folder's name only when it can write it "
			"exactly", subject, exact, g->problem);
	}
	return NULL;
}

/* @g refused (@why), into @target; a shared folder is named, so that the
 * core can tell when it is the very folder Axis names. */
static void
film_folder_refused(
	AxisImportTarget *target,
	const FilmFolder *g,
	gchar            *why
){
	target->folder_refused = why;
	if (g != NULL && g->shared && g->movies && film_folder_direct(g)) {
		target->folder_shared_root_id = g->root_id;
		target->folder_shared = g_strdup(g->dir);
	}
}

/* The names Axis gives the film's folder, under each of its layouts. */
static void
film_axis_names(
	const AxisImportTarget *target,
	gchar                 **names
){
	names[0] = axis_import_film_folder_name(target, AXIS_IMPORT_LAYOUT_TMDB);
	names[1] = axis_import_film_folder_name(target, AXIS_IMPORT_LAYOUT_JELLYFIN);
	names[2] = axis_import_film_folder_name(target, AXIS_IMPORT_LAYOUT_PLAIN);
}

/* A film with no file on disk: the folder that held its last file (the
 * newest of the files of it that went into the recycle folder, by an
 * upgrade or by a person, and of its files a scan found missing), else the
 * folder identification linked to it. */
static gboolean
last_folder(
	AxisDbConn        *conn,
	AxisImportTarget  *target,
	GError           **error
){
	g_autoptr(AxisDbResult) last = NULL;
	g_autoptr(GPtrArray) one = g_ptr_array_new_with_free_func((GDestroyNotify)film_folder_free);
	g_autofree gchar *movie = axis_movies_int_text(target->owner_id);
	g_autofree gchar *title = axis_movies_int_text(target->title_id);
	gchar *names[3];
	const gchar *params[2];
	const gchar *rel;
	const gchar *kind;
	const gchar *subject;
	const gchar *slash;
	FilmFolder *g;
	gchar *why;
	gint at = -1;
	guint i;
	guint k;

	params[0] = movie;
	params[1] = title;
	/* The newest first.  A recycled file's place is recorded from its volume:
	 * its library folder is the deepest one on that volume that holds the
	 * place.  (The recycle record says nothing of a file's kind, and an
	 * upgrade retires the old file's subtitles with it: the first video by
	 * its name is taken, as a scan would tell it.) */
	if (!axis_db_conn_exec(conn, "SELECT x.root_id, x.root_name, x.movies, x.rel, x.kind FROM ("
	        " (SELECT DISTINCT ON (ir.id) r.id AS root_id, r.name AS root_name, r.media_type = 'movies' AS movies,"
	        "  CASE WHEN r.rel_path = '' THEN ir.original_path"
	        "  ELSE substr(ir.original_path, length(r.rel_path) + 2) END AS rel, 'recycled' AS kind,"
	        "  ir.retired_at AS at, ir.id AS ord"
	        " FROM import_recycle ir JOIN library_root r ON r.volume_id = ir.volume_id"
	        "  AND (r.rel_path = '' OR starts_with(ir.original_path, r.rel_path || '/'))"
	        " WHERE (ir.owner_module = '" AXIS_MOVIES_MODULE_ID "' AND ir.owner_id = $1::bigint)"
	        "  OR ir.import_id IN (SELECT i.id FROM import i WHERE i.module = '" AXIS_MOVIES_MODULE_ID "'"
	        "  AND i.owner_id = $1::bigint)"
	        " ORDER BY ir.id, length(r.rel_path) DESC)"
	        " UNION ALL"
	        " (SELECT lf.root_id, r.name, r.media_type = 'movies', lf.rel_path, 'missing',"
	        "  coalesce(lf.missing_at, lf.suspected_at), lf.id"
	        " FROM movie_file mf JOIN library_file lf ON lf.id = mf.file_id JOIN library_root r ON r.id = lf.root_id"
	        " WHERE mf.movie_id = $1::bigint AND lf.state <> 'present' AND lf.kind = 'video')"
	        ") x ORDER BY x.at DESC NULLS LAST, x.ord DESC LIMIT " G_STRINGIFY(LAST_FILES_MAX), 1, params, &last,
	        error))
		return FALSE;
	for (i = 0; i < axis_db_result_get_n_rows(last) && at < 0; i++) {
		const gchar *path = axis_db_result_get_text(last, i, 3);
		const gchar *base;

		kind = axis_db_result_get_text(last, i, 4);
		if (path == NULL || kind == NULL)
			continue;
		base = strrchr(path, '/');
		base = base != NULL ? base + 1 : path;
		if (strcmp(kind, "missing") == 0 || axis_file_kind_from_name(base, strlen(base)) == AXIS_FILE_KIND_VIDEO)
			at = (gint)i;
	}
	if (at < 0) {
		g_clear_pointer(&last, axis_db_result_free);
		at = 0;
		if (!axis_db_conn_exec(conn, "SELECT li.root_id, r.name, r.media_type = 'movies', li.rel_path, 'identified'"
		        " FROM library_identity li JOIN library_root r ON r.id = li.root_id WHERE li.title_id = $1::bigint"
		        " AND li.state = 'linked' AND li.unit_kind = 'folder' ORDER BY li.id DESC LIMIT 1", 1, params + 1,
		        &last, error))
			return FALSE;
	}
	if (axis_db_result_get_n_rows(last) == 0)
		return TRUE;
	rel = axis_db_result_get_text(last, (guint)at, 3);
	kind = axis_db_result_get_text(last, (guint)at, 4);
	if (rel == NULL || rel[0] == '\0' || kind == NULL)
		return TRUE;
	target->folder_from = strcmp(kind, "recycled") == 0 ? AXIS_IMPORT_FOLDER_FROM_RECYCLED :
		strcmp(kind, "missing") == 0 ? AXIS_IMPORT_FOLDER_FROM_MISSING : AXIS_IMPORT_FOLDER_FROM_IDENTIFIED;
	subject = target->folder_from == AXIS_IMPORT_FOLDER_FROM_IDENTIFIED ?
		"the folder identification linked to the movie" : "the folder its last file was in";
	g = g_new0(FilmFolder, 1);
	g_ptr_array_add(one, g);
	g->root_id = row_int(last, (guint)at, 0, 0);
	g->root_name = row_text(last, (guint)at, 1);
	axis_db_result_get_boolean(last, (guint)at, 2, &g->movies);
	if (target->folder_from == AXIS_IMPORT_FOLDER_FROM_IDENTIFIED) {
		g->dir = g_strdup(rel);
	} else {
		slash = strrchr(rel, '/');
		/* Directly in the library folder: no folder of its own. */
		if (slash == NULL || slash == rel) {
			target->folder_refused = g_strdup("its last file lay directly in the library folder, in no folder of its "
				"own");
			return TRUE;
		}
		g->dir = g_strndup(rel, (gsize)(slash - rel));
	}
	film_axis_names(target, names);
	film_folder_read(target, g, (const gchar *const *)names, G_N_ELEMENTS(names));
	for (k = 0; k < G_N_ELEMENTS(names); k++)
		g_free(names[k]);
	if (g->movies && film_folder_direct(g) && !film_folders_shared(conn, target, one, error))
		return FALSE;
	why = film_folder_refusal(g, subject);
	if (why != NULL) {
		film_folder_refused(target, g, why);
		return TRUE;
	}
	target->folder_root_id = g->root_id;
	target->folder = g_strdup(g->dir);
	return TRUE;
}

static gboolean
own_folder(
	gpointer           data,
	AxisDbConn        *conn,
	AxisImportTarget  *target,
	GError           **error
){
	g_autoptr(AxisDbResult) files = NULL;
	g_autoptr(GPtrArray) groups = g_ptr_array_new_with_free_func((GDestroyNotify)film_folder_free);
	g_autoptr(GPtrArray) order = NULL;
	g_autoptr(GHashTable) by_place = g_hash_table_new_full(g_str_hash, g_str_equal, g_free, NULL);
	g_autofree gchar *movie = axis_movies_int_text(target->owner_id);
	gchar *names[3];
	const FilmFolder *chosen = NULL;
	const FilmFolder *one_not = NULL;
	const FilmFolder *biggest = NULL;
	const gchar *params[1];
	gboolean pinned = target->folder != NULL && target->folder_root_id > 0;
	guint n_rows;
	guint loose = 0;
	guint total = 0;
	guint not_axis = 0;
	guint best_files = 0;
	guint i;

	(void)data;
	params[0] = movie;
	/* Every present video of the film, in any library folder: one more than
	 * are counted, to know that there are more. */
	if (!axis_db_conn_exec(conn, "SELECT lf.root_id, r.name, r.media_type = 'movies', lf.rel_path, lf.mtime_sec,"
	        " lf.mtime_nsec FROM movie_file mf JOIN library_file lf ON lf.id = mf.file_id"
	        " JOIN library_root r ON r.id = lf.root_id"
	        " WHERE mf.movie_id = $1::bigint AND lf.state = 'present' AND lf.kind = 'video'"
	        " ORDER BY lf.id LIMIT " G_STRINGIFY(FOLDER_FILES_MAX) " + 1", 1, params, &files, error))
		return FALSE;
	n_rows = axis_db_result_get_n_rows(files);
	if (n_rows > FOLDER_FILES_MAX) {
		target->folder_capped = TRUE;
		n_rows = FOLDER_FILES_MAX;
	}
	for (i = 0; i < n_rows; i++) {
		const gchar *rel = axis_db_result_get_text(files, i, 3);
		const gchar *slash = rel != NULL ? strrchr(rel, '/') : NULL;
		gint64 root_id = row_int(files, i, 0, 0);
		gint64 sec = row_int(files, i, 4, 0);
		gint64 nsec = row_int(files, i, 5, 0);
		g_autofree gchar *dir = NULL;
		g_autofree gchar *key = NULL;
		FilmFolder *g;

		if (rel == NULL)
			continue;
		total++;
		/* Directly in the library folder: no folder of its own. */
		if (slash == NULL || slash == rel) {
			loose++;
			continue;
		}
		dir = g_strndup(rel, (gsize)(slash - rel));
		key = g_strdup_printf("%" G_GINT64_FORMAT "/%s", root_id, dir);
		g = g_hash_table_lookup(by_place, key);
		if (g == NULL) {
			g = g_new0(FilmFolder, 1);
			g->root_id = root_id;
			g->root_name = row_text(files, i, 1);
			axis_db_result_get_boolean(files, i, 2, &g->movies);
			g->dir = g_strdup(dir);
			g->newest_sec = G_MININT64;
			g_ptr_array_add(groups, g);
			g_hash_table_insert(by_place, g_steal_pointer(&key), g);
		}
		g->files++;
		if (sec > g->newest_sec || (sec == g->newest_sec && nsec > g->newest_nsec)) {
			g->newest_sec = sec;
			g->newest_nsec = nsec;
		}
	}
	/* The folder an earlier run of the import used: kept, with the counts
	 * (no choice is made). */
	if (pinned) {
		g_autofree gchar *key = g_strdup_printf("%" G_GINT64_FORMAT "/%s", target->folder_root_id, target->folder);
		const FilmFolder *g = g_hash_table_lookup(by_place, key);

		target->folder_files = g != NULL ? g->files : 0;
		target->folder_others = total - target->folder_files;
		target->folder_places = groups->len - (g != NULL ? 1 : 0) + (loose > 0 ? 1 : 0);
		return TRUE;
	}
	/* No file on disk: the folder of its last one. */
	if (total == 0)
		return last_folder(conn, target, error);
	if (!film_folders_shared(conn, target, groups, error))
		return FALSE;
	film_axis_names(target, names);
	order = g_ptr_array_new();
	for (i = 0; i < groups->len; i++) {
		FilmFolder *g = g_ptr_array_index(groups, i);

		if (biggest == NULL || film_folder_before(g, biggest, NULL))
			biggest = g;
		film_folder_read(target, g, (const gchar *const *)names, G_N_ELEMENTS(names));
		if (!film_folder_candidate(g))
			continue;
		g_ptr_array_add(order, g);
		best_files = MAX(best_files, g->files);
	}
	for (i = 0; i < G_N_ELEMENTS(names); i++)
		g_free(names[i]);
	/* The tie on the most files: the one not in Axis's own form, when exactly
	 * one of the tied is not. */
	for (i = 0; i < order->len; i++) {
		const FilmFolder *g = g_ptr_array_index(order, i);

		if (g->files == best_files && !g->axis_form) {
			not_axis++;
			one_not = g;
		}
	}
	if (not_axis != 1)
		one_not = NULL;
	/* The first by the rule whose name Axis can write exactly. */
	g_ptr_array_sort_with_data(order, film_folder_order, (gpointer)one_not);
	for (i = 0; i < order->len && chosen == NULL; i++) {
		const FilmFolder *g = g_ptr_array_index(order, i);

		if (g->problem == NULL)
			chosen = g;
	}
	if (chosen == NULL) {
		/* Files, but no folder of theirs that can be used: Axis's own name, and
		 * why, of the folder that holds the most of them. */
		const FilmFolder *g = order->len > 0 ? g_ptr_array_index(order, 0) : biggest;

		if (g != NULL)
			film_folder_refused(target, g, film_folder_refusal(g, g->files == 1 ? "the folder its file is in" :
				"the folder its files are in"));
		else if (loose > 0)
			target->folder_refused = g_strdup(loose == 1 ? "its file lies directly in the library folder, in no folder "
				"of its own" : "its files lie directly in the library folder, in no folder of their own");
		return TRUE;
	}
	target->folder_root_id = chosen->root_id;
	target->folder = g_strdup(chosen->dir);
	target->folder_files = chosen->files;
	target->folder_others = total - chosen->files;
	target->folder_places = groups->len - 1 + (loose > 0 ? 1 : 0);
	return TRUE;
}

/* Whether the grab's release is on the film's blocklist (the import's page). */
static gboolean
block_state(
	gpointer                data,
	AxisDbConn             *conn,
	const AxisImportTarget *target,
	AxisImportBlockState   *state,
	GError                **error
){
	AxisMovies *self = data;
	AxisAcquireBlockState got;

	if (self->acquire == NULL)
		return TRUE;
	if (!axis_acquire_grab_block_state(self->acquire, conn, target->owner_id, target->grab_id, &got, error))
		return FALSE;
	state->blocked = got.blocked;
	state->reason = g_steal_pointer(&got.reason);
	state->by = g_steal_pointer(&got.by);
	state->since_us = got.since_us;
	axis_acquire_block_state_clear(&got);
	return TRUE;
}

static const AxisImportOwnerInfo owner_info = {
	AXIS_MOVIES_MODULE_ID,
	"movie",
	resolve,
	name_matches,
	link_file,
	note_event,
	dismissed,
	list_films,
	NULL,	/* match: a film's download is one file */
	NULL,
	stuck,
	NULL,	/* assign_read, assigned: one file is the movie */
	NULL,
	assign_lock,
	assign_claimed,
	dup_list,
	dup_guard,
	download_deleted,
	file_link,
	file_title,
	search_now,
	own_folder,
	NULL,	/* book_judge: not books */
	block_state,
	NULL,	/* album_decide: the Music module's */
	NULL	/* album_tag: the Music module's */
};

void
axis_movies_set_import(
	AxisMovies *self,
	AxisImport *import
){
	g_return_if_fail(self != NULL);

	self->import = import;
	if (import != NULL)
		axis_import_add_owner(import, &owner_info, self);
}

/* The follow-up's part: an import for every completed grab, and another
 * look at those that wait. */
gboolean
axis_movies_request_imports(
	AxisMovies             *self,
	AxisMovieFollowReport  *report,
	GError                **error
){
	g_autoptr(AxisDbResult) rows = NULL;
	AxisDbConn *conn;
	gboolean ok = TRUE;
	guint i;

	if (self->import == NULL)
		return TRUE;
	if (!axis_db_pool_exec(self->pool, "SELECT g.download_id FROM movie_grab g JOIN download d ON d.id = g.download_id"
	        " WHERE g.closed_at IS NULL AND g.completed_at IS NOT NULL AND d.state = 'completed' ORDER BY g.id LIMIT 200",
	        0, NULL, &rows, error))
		return FALSE;
	conn = axis_db_pool_acquire(self->pool, error);
	if (conn == NULL)
		return FALSE;
	/* Imports with no open grab (manual ones) are looked at again too. */
	ok = axis_import_requeue_due(self->import, conn, NULL, error);
	for (i = 0; ok && i < axis_db_result_get_n_rows(rows); i++) {
		gboolean created = FALSE;

		ok = axis_import_request(self->import, conn, AXIS_MOVIES_MODULE_ID, row_int(rows, i, 0, 0), NULL, &created,
			error);
		if (ok && created && report != NULL)
			report->imports++;
	}
	axis_db_pool_release(self->pool, conn);
	return ok;
}
