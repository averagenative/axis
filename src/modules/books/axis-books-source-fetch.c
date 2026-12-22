/*
 * axis-books-source-fetch.c - the second built-in download client: fetching
 * a book's file from a direct source, and leaving it for its import
 * SPDX-License-Identifier: AGPL-3.0-or-later
 *
 * A release of a direct source is sent to the built-in client "direct" by
 * the module's name for it ("book-<release id>").  The client writes a row
 * of book_source_fetch and queues the job books.fetch, and lists its rows to
 * the downloads layer as any client lists its downloads.  One job, one file
 * at a time:
 *
 *  1. The volume is one of a downloads folder, chosen when the release was
 *     sent (the book's own disk when it has one), and is proven through the
 *     write guard before anything is asked of the source.  The file goes
 *     into ".axis-work/direct-<id>", a folder of the fetch's own.
 *  2. The way: when the release's MD5 is known and a source that fetches by
 *     it is on and can now, through that one first; then through the source
 *     that listed it.  Each way is one use of its source, counted.
 *  3. The steps of the definition, each a request within the source's wait,
 *     the last one answering the file, which is written under a temporary
 *     name while its first bytes, its type, its size and its checksums are
 *     looked at.
 *  4. The file gets its name, and the download is completed at the folder:
 *     the book's import takes it from there.  The folder is removed once the
 *     download is done with (axis_books_sources_tidy()).
 *
 * What fails says whose fault it is.  A file that is not the one listed, too
 * small, too large, no book by its type or its first bytes, unknown to the
 * source, or behind another host, is the release's: it goes on the book's
 * blocklist.  A source that rests, does not answer or has nothing left
 * today, and a disk that cannot take the file, is not: the release goes on
 * no blocklist.
 */

#include "modules/books/axis-books-source-private.h"

#include <errno.h>
#include <fcntl.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/statvfs.h>
#include <unistd.h>

#include "core/axis-size.h"
#include "import/axis-book-file.h"
#include "import/axis-import.h"
#include "import/axis-import-name.h"
#include "jobs/axis-job-error.h"
#include "jobs/axis-job-lifecycle.h"
#include "storage/axis-storage-error.h"
#include "storage/axis-volume-guard.h"
#include "storage/axis-volume-write.h"

/* A file that broke off this many times in a week is given up on. */
#define MAX_BROKEN 3

/* How often a fetch's progress is written. */
#define PROGRESS_US (2 * G_USEC_PER_SEC)

static gchar *
int_text(gint64 value)
{
	return g_strdup_printf("%" G_GINT64_FORMAT, value);
}

static gint64
row_int(
	AxisDbResult *result,
	guint         row,
	guint         column,
	gint64        fallback
){
	gint64 value = fallback;

	if (axis_db_result_get_text(result, row, column) == NULL)
		return fallback;
	(void)axis_db_result_get_int64(result, row, column, &value);
	return value;
}

static gchar *
folder_name(gint64 id)
{
	return g_strdup_printf(AXIS_VOLUME_DIRECT_PREFIX "%" G_GINT64_FORMAT, id);
}

/* The work area of the guard's volume, made when @make; -1 when it is not
 * there or cannot be opened. */
static gint
work_area(
	AxisVolumeGuard  *guard,
	gboolean          make,
	GError          **error
){
	struct stat st;
	gint fd;

	if (make)
		return axis_volume_write_mkdir(guard, axis_volume_guard_get_fd(guard), AXIS_VOLUME_WORK_DIR, 0700, NULL, NULL,
			error);
	fd = openat(axis_volume_guard_get_fd(guard), AXIS_VOLUME_WORK_DIR, O_RDONLY | O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC);
	if (fd >= 0 && (fstat(fd, &st) != 0 || (guint64)st.st_dev != axis_volume_guard_get_dev(guard))) {
		close(fd);
		fd = -1;
	}
	if (fd < 0)
		g_set_error_literal(error, G_IO_ERROR, G_IO_ERROR_NOT_FOUND, "the disk has no work area");
	return fd;
}

/* ── The disk ───────────────────────────────────────────────────── */

/* Whether @fd's filesystem has room for @need bytes and the free space that
 * imports keep; if not, why. */
static gchar *
no_room(
	AxisBooks   *books,
	gint         fd,
	guint64      need,
	const gchar *disk
){
	struct statvfs space;
	guint64 floor = 100 * 1024 * 1024;
	guint64 available;

	if (books->settings != NULL && axis_settings_lookup(books->settings, AXIS_IMPORT_SETTING_FREE_FLOOR, NULL) != NULL)
		floor = (guint64)MAX(axis_settings_get_byte_size(books->settings, AXIS_IMPORT_SETTING_FREE_FLOOR), 0);
	if (fstatvfs(fd, &space) != 0)
		return NULL;
	available = (guint64)space.f_bavail * (guint64)space.f_frsize;
	if (available < need + floor) {
		g_autofree gchar *have = axis_size_format(available);
		g_autofree gchar *want = axis_size_format(need + floor);

		return g_strdup_printf("The disk %s has %s free, and the file needs %s (with the free space Axis keeps, "
			"import.free_space_floor).", disk, have, want);
	}
	return NULL;
}

/* The guard of @volume_id for writing; %NULL with why not. */
static AxisVolumeGuard *
guard_for(
	AxisBooks  *books,
	gint64      volume_id,
	gchar     **disk,
	gchar     **why
){
	g_autoptr(AxisVolumeInfo) volume = axis_storage_get_volume(books->storage, volume_id);
	g_autoptr(GError) error = NULL;
	AxisVolumeGuard *guard;

	*why = NULL;
	*disk = g_strdup(volume != NULL ? volume->name : "of the downloads folder");
	guard = axis_volume_guard_acquire(books->storage, volume_id, AXIS_VOLUME_INTENT_WRITE, &error);
	if (guard != NULL)
		return guard;
	if (axis_storage_is_read_only_mode(books->storage))
		*why = g_strdup("Storage is read-only (the setting storage.read_only is on), so no file is fetched.");
	else if (g_error_matches(error, AXIS_STORAGE_ERROR, AXIS_STORAGE_ERROR_READ_ONLY))
		*why = g_strdup_printf("The disk %s is mounted read-only, so no file is fetched to it.", *disk);
	else
		*why = g_strdup_printf("The disk %s is not online, so no file is fetched to it.", *disk);
	return NULL;
}

/* The volume that a fetch of @need bytes works on: a downloads folder's, the
 * book's own disk (@prefer) when it has one; 0 with why not. */
static gint64
choose_volume(
	AxisBooks  *books,
	gint64      prefer,
	guint64     need,
	gchar     **why,
	GError    **error
){
	g_autoptr(GPtrArray) roots = NULL;
	guint pass;
	guint i;

	*why = NULL;
	if (!axis_storage_list_roots(books->storage, 0, &roots, error))
		return 0;
	for (pass = 0; pass < 2; pass++) {
		for (i = 0; i < roots->len; i++) {
			const AxisRootInfo *root = g_ptr_array_index(roots, i);
			g_autoptr(AxisVolumeGuard) guard = NULL;
			g_autofree gchar *disk = NULL;
			g_autofree gchar *said = NULL;

			if (root->media_type != AXIS_MEDIA_DOWNLOADS || (pass == 0) != (root->volume_id == prefer))
				continue;
			guard = guard_for(books, root->volume_id, &disk, &said);
			if (guard != NULL)
				said = no_room(books, axis_volume_guard_get_fd(guard), need, disk);
			if (said == NULL) {
				g_clear_pointer(why, g_free);
				return root->volume_id;
			}
			if (*why == NULL)
				*why = g_steal_pointer(&said);
		}
	}
	if (*why == NULL)
		*why = g_strdup("There is no downloads folder: a direct source's file is fetched to the disk of one. Add one "
			"under Library folders.");
	return 0;
}

/* ── The built-in client ────────────────────────────────────────── */

static gboolean
kind_test(
	const AxisDownloadKindInfo *kind,
	AxisDownloadConn           *conn,
	const gchar                *category,
	AxisDownloadTestResult     *result,
	GError                    **error
){
	result->category_exists = -1;
	return TRUE;
}

static gboolean
refused(
	GError      **error,
	const gchar  *text
){
	g_set_error_literal(error, AXIS_DOWNLOAD_ERROR, AXIS_DOWNLOAD_ERROR_REFUSED, text);
	return FALSE;
}

/* The number after @prefix, or 0. */
static gint64
number_after(
	const gchar *text,
	const gchar *prefix
){
	const gchar *digits = text != NULL && g_str_has_prefix(text, prefix) ? text + strlen(prefix) : NULL;

	if (digits == NULL || digits[0] < '1' || digits[0] > '9' || strlen(digits) > 18 ||
	    strspn(digits, "0123456789") != strlen(digits))
		return 0;
	return g_ascii_strtoll(digits, NULL, 10);
}

/* Queues the fetch of one release: its row and its job in one transaction. */
static gboolean
kind_add(
	const AxisDownloadKindInfo *kind,
	AxisDownloadConn           *conn,
	const AxisDownloadRelease  *release,
	const gchar                *category,
	AxisDownloadPriority        priority,
	gchar                     **client_ref,
	GError                    **error
){
	AxisBooks *books = kind->data;
	g_autoptr(AxisDbResult) row = NULL;
	g_autoptr(AxisDbResult) made = NULL;
	g_autoptr(JsonObject) payload = json_object_new();
	g_autoptr(GError) local = NULL;
	g_autofree gchar *id = NULL;
	g_autofree gchar *max = NULL;
	g_autofree gchar *volume_text = NULL;
	g_autofree gchar *reference = NULL;
	g_autofree gchar *why = NULL;
	gint64 release_id = number_after(release->address, "book-");
	const gchar *params[5];
	gboolean expired = FALSE;
	AxisJobSpec spec;
	AxisDbConn *db;
	gint64 volume_id;
	gint64 fetch_id = 0;
	gint64 job_id = 0;
	gint64 max_bytes;
	gint64 size;
	gboolean ok;

	*client_ref = NULL;
	if (release_id == 0) {
		g_set_error_literal(error, AXIS_DOWNLOAD_ERROR, AXIS_DOWNLOAD_ERROR_INVALID,
			"that is not a release of a direct source");
		return FALSE;
	}
	/* Its source as it is now: on, and able to give it. */
	if (!axis_books_sources_reference(books, release_id, &reference, &expired, &why, &local))
		goto broken;
	if (reference == NULL)
		return refused(error, why != NULL ? why : "its direct source cannot give it now");
	id = int_text(release_id);
	params[0] = id;
	if (!axis_db_pool_exec(books->pool, "SELECT r.size_bytes, coalesce(p.max_bytes, 0), coalesce(lr.volume_id, 0)"
	        " FROM book_source_release r JOIN book_source_use u ON u.id = r.use_id LEFT JOIN book b ON b.id = u.book_id"
	        " LEFT JOIN book_profile p ON p.id = b.profile_id LEFT JOIN library_root lr ON lr.id = b.root_id"
	        " WHERE r.id = $1::bigint", 1, params, &row, &local))
		goto broken;
	if (axis_db_result_get_n_rows(row) == 0)
		return refused(error, "its search has expired: search again");
	size = row_int(row, 0, 0, -1);
	max_bytes = row_int(row, 0, 1, 0);
	if (max_bytes <= 0 || max_bytes > AXIS_BOOKS_FETCH_MAX_BYTES)
		max_bytes = AXIS_BOOKS_FETCH_MAX_BYTES;
	volume_id = choose_volume(books, row_int(row, 0, 2, 0), (guint64)(size > 0 ? MIN(size, max_bytes) : max_bytes), &why,
		&local);
	if (local != NULL)
		goto broken;
	if (volume_id == 0)
		return refused(error, why);
	max = int_text(max_bytes);
	volume_text = int_text(volume_id);
	params[1] = max;
	params[2] = volume_text;
	params[3] = release->name;
	db = axis_db_pool_acquire(books->pool, &local);
	if (db == NULL)
		goto broken;
	ok = axis_db_conn_begin(db, &local) &&
		axis_db_conn_exec(db, "INSERT INTO book_source_fetch (source_id, source_name, release_name, format, size_bytes,"
			" max_bytes, md5, sha1, sha256, fields, volume_id) SELECT r.source_id, s.name, $4::text, r.format, r.size_bytes,"
			" $2::bigint, r.md5, r.sha1, r.sha256, r.fields, $3::bigint FROM book_source_release r"
			" JOIN book_source s ON s.id = r.source_id WHERE r.id = $1::bigint RETURNING id", 4, params, &made, &local);
	if (ok && axis_db_result_get_n_rows(made) == 0) {
		g_set_error_literal(&local, AXIS_DOWNLOAD_ERROR, AXIS_DOWNLOAD_ERROR_REFUSED, "its search has expired: search "
			"again");
		ok = FALSE;
	}
	if (ok) {
		fetch_id = row_int(made, 0, 0, 0);
		json_object_set_int_member(payload, "fetch", fetch_id);
		memset(&spec, 0, sizeof(spec));
		spec.kind = AXIS_BOOKS_FETCH_KIND;
		spec.queue = AXIS_BOOKS_FETCH_QUEUE;
		spec.payload = payload;
		spec.max_attempts = AXIS_BOOKS_FETCH_MAX_ATTEMPTS;
		ok = axis_job_enqueue(db, &spec, &job_id, NULL, &local);
	}
	if (ok) {
		g_autofree gchar *fetch = int_text(fetch_id);
		g_autofree gchar *job = int_text(job_id);
		const gchar *more[2];

		more[0] = fetch;
		more[1] = job;
		ok = axis_db_conn_exec(db, "UPDATE book_source_fetch SET job_id = $2::bigint WHERE id = $1::bigint", 2, more, NULL,
			&local);
	}
	ok = ok && axis_db_conn_commit(db, &local);
	if (!ok)
		axis_db_conn_rollback(db, NULL);
	axis_db_pool_release(books->pool, db);
	if (!ok)
		goto broken;
	*client_ref = int_text(fetch_id);
	return TRUE;

broken:
	if (local->domain == AXIS_DOWNLOAD_ERROR)
		g_propagate_error(error, g_steal_pointer(&local));
	else
		g_set_error(error, AXIS_DOWNLOAD_ERROR, AXIS_DOWNLOAD_ERROR_FAILED, "the fetch could not be queued: %s",
			local->message);
	return FALSE;
}

/* Fetches whose job is neither queued nor running: nothing will finish
 * them. */
static void
fail_orphans(AxisBooks *books)
{
	g_autoptr(AxisDbResult) rows = NULL;
	g_autoptr(GError) error = NULL;

	if (!axis_db_pool_exec(books->pool, "UPDATE book_source_fetch f SET state = 'failed', fault = 'source',"
	        " message = 'Axis stopped while it was fetching the file.', finished_at = now(), updated_at = now()"
	        " WHERE f.state IN ('queued', 'fetching') AND NOT EXISTS (SELECT 1 FROM job j WHERE j.id = f.job_id"
	        " AND j.state IN ('queued', 'running')) RETURNING f.id", 0, NULL, &rows, &error))
		g_debug("books: the fetches that nothing will finish could not be looked for: %s", error->message);
	else if (axis_db_result_get_n_rows(rows) > 0)
		g_message("books: %u fetch(es) from a direct source were cut short", axis_db_result_get_n_rows(rows));
}

/* The fetches in hand, those whose file waits for its import, and those
 * that ended within a day. */
static gboolean
kind_list(
	const AxisDownloadKindInfo *kind,
	AxisDownloadConn           *conn,
	const gchar                *category,
	GPtrArray                 **items,
	GError                    **error
){
	AxisBooks *books = kind->data;
	g_autoptr(AxisDbResult) rows = NULL;
	g_autoptr(GError) local = NULL;
	guint i;

	*items = NULL;
	fail_orphans(books);
	if (!axis_db_pool_exec(books->pool, "SELECT id, release_name, state, size_bytes, done_bytes, message,"
	        " coalesce(fault = 'source', false), coalesce(volume_id, 0), folder FROM book_source_fetch"
	        " WHERE state <> 'removed' AND (state IN ('queued', 'fetching') OR folder"
	        " OR updated_at > now() - interval '1 day') ORDER BY id DESC LIMIT 1000", 0, NULL, &rows, &local)) {
		g_set_error(error, AXIS_DOWNLOAD_ERROR, AXIS_DOWNLOAD_ERROR_UNREACHABLE,
			"the fetches of the direct sources could not be read: %s", local->message);
		return FALSE;
	}
	*items = g_ptr_array_new_with_free_func((GDestroyNotify)axis_download_item_free);
	for (i = 0; i < axis_db_result_get_n_rows(rows); i++) {
		AxisDownloadItem *item = axis_download_item_new();
		const gchar *state = axis_db_result_get_text(rows, i, 2);
		gint64 id = row_int(rows, i, 0, 0);
		gint64 volume = row_int(rows, i, 7, 0);
		gboolean folder = FALSE;

		axis_db_result_get_boolean(rows, i, 8, &folder);
		item->client_ref = int_text(id);
		item->name = g_strdup(axis_db_result_get_text(rows, i, 1));
		/* What a download left 'sending' is adopted by. */
		item->own_name = g_strdup(item->name);
		item->category = g_strdup(category != NULL ? category : AXIS_DOWNLOAD_DEFAULT_CATEGORY);
		item->size_bytes = row_int(rows, i, 3, -1);
		item->done_bytes = row_int(rows, i, 4, -1);
		item->rate_bps = -1;
		item->eta_s = -1;
		if (strcmp(state, "queued") == 0) {
			item->state = AXIS_DOWNLOAD_ITEM_QUEUED;
		} else if (strcmp(state, "fetching") == 0) {
			item->state = AXIS_DOWNLOAD_ITEM_DOWNLOADING;
		} else if (strcmp(state, "fetched") == 0) {
			g_autofree gchar *name = folder_name(id);

			item->state = AXIS_DOWNLOAD_ITEM_COMPLETED;
			if (volume > 0 && folder)
				item->path = g_strdup_printf("/%" G_GINT64_FORMAT "/%s/%s", volume, AXIS_VOLUME_WORK_DIR, name);
			/* In Axis's own folder, for the book's import to take. */
			item->awaits_import = TRUE;
		} else {
			item->state = AXIS_DOWNLOAD_ITEM_FAILED;
			item->message = g_strdup(axis_db_result_get_text(rows, i, 5));
			axis_db_result_get_boolean(rows, i, 6, &item->source_fault);
		}
		g_ptr_array_add(*items, item);
	}
	return TRUE;
}

/* The folder of the fetch @id on @volume_id goes, with what is in it.
 * %TRUE when it is not there any more. */
static gboolean
remove_folder(
	AxisBooks *books,
	gint64     id,
	gint64     volume_id
){
	g_autoptr(AxisVolumeGuard) guard = NULL;
	g_autoptr(GError) error = NULL;
	g_autofree gchar *name = folder_name(id);
	g_autofree gchar *text = int_text(id);
	AxisVolumeFolderOutcome outcome = AXIS_VOLUME_FOLDER_GONE;
	const gchar *params[1];
	gint work;

	guard = axis_volume_guard_acquire(books->storage, volume_id, AXIS_VOLUME_INTENT_WRITE, NULL);
	if (guard == NULL)
		return FALSE;
	work = work_area(guard, FALSE, NULL);
	if (work >= 0) {
		gboolean ok = axis_volume_write_remove_folder(guard, work, name, 0, &outcome, NULL, &error);

		close(work);
		if (!ok || (outcome != AXIS_VOLUME_FOLDER_REMOVED && outcome != AXIS_VOLUME_FOLDER_GONE)) {
			g_warning("books: the folder of a file fetched from a direct source (%s/%s) could not be removed%s%s",
				AXIS_VOLUME_WORK_DIR, name, error != NULL ? ": " : "", error != NULL ? error->message : "");
			return FALSE;
		}
	}
	params[0] = text;
	(void)axis_db_pool_exec(books->pool, "UPDATE book_source_fetch SET folder = false WHERE id = $1::bigint", 1, params,
		NULL, NULL);
	return TRUE;
}

/* Stops a fetch, or gives up the file that one left for an import that has
 * not taken it. */
static gboolean
kind_remove(
	const AxisDownloadKindInfo *kind,
	AxisDownloadConn           *conn,
	const gchar                *client_ref,
	gboolean                    delete_data,
	GError                    **error
){
	AxisBooks *books = kind->data;
	g_autoptr(AxisDbResult) row = NULL;
	g_autoptr(GError) local = NULL;
	gint64 id = number_after(client_ref, "");
	g_autofree gchar *text = int_text(id);
	const gchar *params[1];
	AxisDbConn *db;
	gboolean folder = FALSE;
	gboolean busy = FALSE;
	gint64 job_id;
	gboolean ok;

	params[0] = text;
	db = id > 0 ? axis_db_pool_acquire(books->pool, &local) : NULL;
	ok = db != NULL && axis_db_conn_exec(db, "WITH was AS (SELECT id, state, job_id, folder, volume_id"
		" FROM book_source_fetch WHERE id = $1::bigint FOR UPDATE), ended AS (UPDATE book_source_fetch f"
		" SET state = 'removed', fault = NULL, message = 'Stopped by a person.', finished_at = now(), updated_at = now()"
		" FROM was WHERE f.id = was.id AND was.state IN ('queued', 'fetching') RETURNING f.id)"
		" SELECT was.job_id, was.folder, coalesce(was.volume_id, 0), EXISTS (SELECT 1 FROM ended),"
		" EXISTS (SELECT 1 FROM download d JOIN import i ON i.download_id = d.id WHERE d.protocol = 'direct'"
		"  AND d.client_ref = $1::bigint::text AND i.state = 'running') FROM was", 1, params, &row, &local);
	if (id > 0 && !ok) {
		if (db != NULL)
			axis_db_pool_release(books->pool, db);
		g_set_error(error, AXIS_DOWNLOAD_ERROR, AXIS_DOWNLOAD_ERROR_UNREACHABLE, "the fetch could not be stopped: %s",
			local->message);
		return FALSE;
	}
	if (id == 0 || axis_db_result_get_n_rows(row) == 0) {
		if (db != NULL)
			axis_db_pool_release(books->pool, db);
		g_set_error_literal(error, AXIS_DOWNLOAD_ERROR, AXIS_DOWNLOAD_ERROR_GONE, "there is no such fetch");
		return FALSE;
	}
	job_id = row_int(row, 0, 0, 0);
	axis_db_result_get_boolean(row, 0, 1, &folder);
	{
		gboolean ended = FALSE;

		axis_db_result_get_boolean(row, 0, 3, &ended);
		axis_db_result_get_boolean(row, 0, 4, &busy);
		/* Its job removes the folder it works in. */
		if (ended) {
			if (job_id > 0 && !axis_job_cancel(db, job_id, NULL, &local))
				g_warning("books: the job of a fetch that was stopped could not be cancelled: %s", local->message);
			folder = FALSE;
		}
	}
	axis_db_pool_release(books->pool, db);
	if (delete_data && folder && !busy)
		(void)remove_folder(books, id, row_int(row, 0, 2, 0));
	return TRUE;
}

void
axis_books_source_kind_fill(
	AxisDownloadKindInfo *kind,
	AxisBooks            *books
){
	memset(kind, 0, sizeof(*kind));
	kind->name = AXIS_BOOKS_DIRECT_KIND_NAME;
	kind->label = AXIS_BOOKS_DIRECT_KIND_LABEL;
	kind->protocol = AXIS_DOWNLOAD_DIRECT;
	kind->test = kind_test;
	kind->add = kind_add;
	kind->list = kind_list;
	kind->remove = kind_remove;
	kind->data = books;
	kind->builtin = TRUE;
	kind->own_folder = AXIS_VOLUME_WORK_DIR;
	kind->own_prefix = AXIS_VOLUME_DIRECT_PREFIX;
}

/* ── One fetch ──────────────────────────────────────────────────── */

typedef struct
{
	AxisBooks           *books;
	AxisJobContext      *context;
	GCancellable        *cancellable;	/* the job's and the daemon's, linked; borrowed */
	gint64               id;
	gchar               *id_text;
	gchar               *job_text;
	gchar               *release_name;
	gint64               source_id;	/* 0: removed since */
	gchar               *source_name;
	AxisBookFormat       format;	/* as the source states it */
	gint64               size_bytes;	/* -1: not stated */
	gint64               max_bytes;
	gchar               *md5;
	gchar               *sha1;
	gchar               *sha256;
	GHashTable          *fields;
	gint64               volume_id;
	gchar               *disk;
	AxisVolumeGuard     *guard;
	gint                 work;
	gint                 dir;	/* its folder */
	gint64               got;	/* what was written of the file */
	AxisBooksSourceFault fault;	/* why it failed */
} Fetch;

static void
fetch_clear(Fetch *f)
{
	if (f->dir >= 0)
		close(f->dir);
	if (f->work >= 0)
		close(f->work);
	g_clear_pointer(&f->guard, axis_volume_guard_release);
	g_clear_pointer(&f->fields, g_hash_table_unref);
	g_free(f->id_text);
	g_free(f->job_text);
	g_free(f->release_name);
	g_free(f->source_name);
	g_free(f->md5);
	g_free(f->sha1);
	g_free(f->sha256);
	g_free(f->disk);
	axis_books_source_fault_clear(&f->fault);
}

/* The fetch failed for a reason that is nobody's but the disk's or the
 * moment's: held against neither the release nor the source. */
static void
fault_here(
	Fetch *f,
	gchar *text
){
	axis_books_source_fault_clear(&f->fault);
	f->fault.text = text;
}

static void
fault_release(
	Fetch *f,
	gchar *text
){
	fault_here(f, text);
	f->fault.release = TRUE;
}

/* The row, taken by this job: *@mine %FALSE when it was removed, or is
 * another job's. */
static gboolean
claim(
	Fetch     *f,
	gboolean  *mine,
	GError   **error
){
	g_autoptr(AxisDbResult) row = NULL;
	const gchar *params[2];

	*mine = FALSE;
	params[0] = f->id_text;
	params[1] = f->job_text;
	if (!axis_db_pool_exec(f->books->pool, "UPDATE book_source_fetch SET state = 'fetching', done_bytes = 0,"
	        " message = NULL, folder = true, updated_at = now() WHERE id = $1::bigint AND job_id = $2::bigint"
	        " AND state IN ('queued', 'fetching') RETURNING release_name, coalesce(source_id, 0), source_name, format,"
	        " size_bytes, max_bytes, md5, sha1, sha256, fields::text, coalesce(volume_id, 0)", 2, params, &row, error))
		return FALSE;
	if (axis_db_result_get_n_rows(row) == 0)
		return TRUE;
	*mine = TRUE;
	f->release_name = g_strdup(axis_db_result_get_text(row, 0, 0));
	f->source_id = row_int(row, 0, 1, 0);
	f->source_name = g_strdup(axis_db_result_get_text(row, 0, 2));
	(void)axis_book_format_from_name(axis_db_result_get_text(row, 0, 3) != NULL ? axis_db_result_get_text(row, 0, 3) :
		"", &f->format);
	f->size_bytes = row_int(row, 0, 4, -1);
	f->max_bytes = row_int(row, 0, 5, AXIS_BOOKS_FETCH_MAX_BYTES);
	f->md5 = g_strdup(axis_db_result_get_text(row, 0, 6));
	f->sha1 = g_strdup(axis_db_result_get_text(row, 0, 7));
	f->sha256 = g_strdup(axis_db_result_get_text(row, 0, 8));
	f->fields = axis_books_source_fields_read(axis_db_result_get_text(row, 0, 9));
	f->volume_id = row_int(row, 0, 10, 0);
	return TRUE;
}

/* The disk, and a new folder of the fetch's own in its work area, before
 * anything is asked of a source.  %FALSE with the fault said. */
static gboolean
prepare(Fetch *f)
{
	g_autoptr(GError) error = NULL;
	g_autofree gchar *name = folder_name(f->id);
	g_autofree gchar *why = NULL;
	AxisVolumeFolderOutcome outcome = AXIS_VOLUME_FOLDER_GONE;

	if (f->volume_id == 0) {
		fault_here(f, g_strdup("The disk that the file was to be fetched to is not known any more."));
		return FALSE;
	}
	f->guard = guard_for(f->books, f->volume_id, &f->disk, &why);
	if (f->guard != NULL)
		why = no_room(f->books, axis_volume_guard_get_fd(f->guard), (guint64)(f->size_bytes > 0 ?
			MIN(f->size_bytes, f->max_bytes) : f->max_bytes), f->disk);
	if (why != NULL) {
		fault_here(f, g_steal_pointer(&why));
		return FALSE;
	}
	f->work = work_area(f->guard, TRUE, &error);
	/* What a run that was cut short left. */
	if (f->work >= 0 && !axis_volume_write_remove_folder(f->guard, f->work, name, 0, &outcome, NULL, &error)) {
		close(f->work);
		f->work = -1;
	}
	if (f->work >= 0)
		f->dir = axis_volume_write_mkdir(f->guard, f->work, name, 0700, NULL, NULL, &error);
	if (f->dir < 0) {
		fault_here(f, g_strdup_printf("The folder for the file could not be made on the disk %s: %s", f->disk,
			error != NULL ? error->message : "it could not be opened."));
		return FALSE;
	}
	return TRUE;
}

/* What takes the file's body as it comes. */
typedef struct
{
	Fetch                  *f;
	const AxisHttpResponse *response;
	const gchar            *source;	/* whose answer it is */
	gint                    fd;
	guint8                  first[AXIS_BOOK_FILE_FIRST_BYTES];
	gsize                   n_first;
	gboolean                looked;
	AxisBookFormat          format;	/* what it is taken for */
	GChecksum              *md5;
	GChecksum              *sha1;
	GChecksum              *sha256;
	gint64                  bytes;
	gint64                  noted_us;
	gboolean                challenge;
	gchar                  *problem;	/* the release's fault */
	gchar                  *disk_problem;
} Sink;

/* Whether a server's word for the file's type is one a book's file has. */
static gboolean
type_ok(const gchar *type)
{
	static const gchar *const types[] = { "application/octet-stream", "binary/octet-stream", "application/epub+zip",
		"application/epub", "application/kepub+zip", "application/zip", "application/x-zip-compressed",
		"application/x-zip", "application/x-mobipocket-ebook", "application/vnd.amazon.ebook",
		"application/vnd.amazon.mobi8-ebook", "application/x-mobi8-ebook", "application/mobi", "application/pdf",
		"application/x-pdf", "application/download", "application/x-download", "application/force-download", NULL };
	guint i;

	if (type == NULL)
		return TRUE;
	for (i = 0; types[i] != NULL; i++) {
		if (strcmp(types[i], type) == 0)
			return TRUE;
	}
	return FALSE;
}

/* The look at a file's type and its first bytes. */
static gboolean
sink_look(Sink *sink)
{
	const gchar *type = sink->response->content_type;

	sink->looked = TRUE;
	if (!type_ok(type)) {
		g_autofree gchar *start = g_utf8_make_valid((const gchar *)sink->first, (gssize)sink->n_first);

		if (axis_def_is_challenge(start)) {
			sink->challenge = TRUE;
			return FALSE;
		}
	}
	sink->format = axis_book_file_first_bytes(sink->first, sink->n_first, sink->f->format);
	if (type_ok(type) && sink->format != AXIS_BOOK_FORMAT_NONE)
		return TRUE;
	if (sink->f->format != AXIS_BOOK_FORMAT_NONE)
		sink->problem = g_strdup_printf("What %s gave does not begin as %s does.", sink->source,
			axis_book_format_label(sink->f->format));
	else
		sink->problem = g_strdup_printf("What %s gave is not a book's file.", sink->source);
	return FALSE;
}

static gboolean
sink_take(
	const guint8 *data,
	gsize         length,
	gpointer      user_data
){
	Sink *sink = user_data;
	gsize written = 0;
	gint64 now;

	if (sink->n_first < sizeof(sink->first)) {
		gsize n = MIN(length, sizeof(sink->first) - sink->n_first);

		memcpy(sink->first + sink->n_first, data, n);
		sink->n_first += n;
	}
	if (!sink->looked && sink->n_first == sizeof(sink->first) && !sink_look(sink))
		return FALSE;
	while (written < length) {
		gssize n = write(sink->fd, data + written, length - written);

		if (n < 0 && errno == EINTR)
			continue;
		if (n <= 0) {
			sink->disk_problem = g_strdup_printf("The file could not be written to the disk %s: %s.", sink->f->disk,
				n < 0 ? g_strerror(errno) : "nothing was taken");
			return FALSE;
		}
		written += (gsize)n;
	}
	g_checksum_update(sink->md5, data, (gssize)length);
	g_checksum_update(sink->sha1, data, (gssize)length);
	g_checksum_update(sink->sha256, data, (gssize)length);
	sink->bytes += (gint64)length;
	sink->f->got = sink->bytes;
	now = g_get_monotonic_time();
	if (now - sink->noted_us >= PROGRESS_US) {
		g_autofree gchar *done = int_text(sink->bytes);
		const gchar *params[2];

		sink->noted_us = now;
		params[0] = sink->f->id_text;
		params[1] = done;
		(void)axis_db_pool_exec(sink->f->books->pool, "UPDATE book_source_fetch SET done_bytes = $2::bigint,"
			" updated_at = now() WHERE id = $1::bigint AND state = 'fetching'", 2, params, NULL, NULL);
		if (sink->f->size_bytes > 0)
			axis_job_context_set_progress(sink->f->context, CLAMP((gdouble)sink->bytes / (gdouble)sink->f->size_bytes, 0.0,
				1.0), "Fetching the file");
	}
	return TRUE;
}

/* The file as a whole, once it is there: its size, and the checksum the
 * source stated. */
static gboolean
sink_check(Sink *sink)
{
	Fetch *f = sink->f;
	gboolean summed = f->md5 != NULL || f->sha1 != NULL || f->sha256 != NULL;

	if (!sink->looked && !sink_look(sink))
		return FALSE;
	if (sink->bytes < AXIS_BOOKS_FETCH_MIN_BYTES) {
		g_autofree gchar *size = axis_size_format((guint64)sink->bytes);

		sink->problem = g_strdup_printf("What %s gave is too small to be a book (%s).", sink->source, size);
		return FALSE;
	}
	if ((f->md5 != NULL && strcmp(f->md5, g_checksum_get_string(sink->md5)) != 0) ||
	    (f->sha1 != NULL && strcmp(f->sha1, g_checksum_get_string(sink->sha1)) != 0) ||
	    (f->sha256 != NULL && strcmp(f->sha256, g_checksum_get_string(sink->sha256)) != 0)) {
		sink->problem = g_strdup(AXIS_BOOKS_FETCH_NOT_LISTED);
		return FALSE;
	}
	/* A checksum settles it.  Without one its size must be about the size
	 * listed, which sources round. */
	if (!summed && f->size_bytes > 0 && (sink->bytes < f->size_bytes / 2 || sink->bytes / 2 > f->size_bytes)) {
		g_autofree gchar *size = axis_size_format((guint64)sink->bytes);
		g_autofree gchar *listed = axis_size_format((guint64)f->size_bytes);

		sink->problem = g_strdup_printf("%s It is %s, and it listed %s.", AXIS_BOOKS_FETCH_NOT_LISTED, size, listed);
		return FALSE;
	}
	return TRUE;
}

/* "The Saltmere Ledger - Ann Example.epub", from what the source says. */
static gchar *
final_name(
	Fetch          *f,
	AxisBookFormat  format
){
	const gchar *title = g_hash_table_lookup(f->fields, "title");
	const gchar *authors = g_hash_table_lookup(f->fields, "authors");
	g_autofree gchar *stem = authors != NULL && authors[0] != '\0' ? g_strdup_printf("%.300s - %.100s",
		title != NULL ? title : "Book", authors) : g_strdup_printf("%.300s", title != NULL ? title : "Book");
	g_autofree gchar *valid = g_utf8_make_valid(stem, -1);
	g_autofree gchar *clean = NULL;
	const gchar *extension = format == AXIS_BOOK_FORMAT_KEPUB ? "kepub.epub" : axis_book_format_name(format);

	/* (The import names the file it files by the book; this name only holds
	 * it until then.) */
	while (strlen(valid) > 180)
		*g_utf8_prev_char(valid + strlen(valid)) = '\0';
	clean = axis_import_name_clean(valid, -1);
	if (clean[0] == '\0' || clean[0] == '.' || !axis_import_name_valid(clean))
		return g_strdup_printf("Book.%s", extension);
	return g_strdup_printf("%s.%s", clean, extension);
}

typedef enum
{
	WAY_DONE,	/* the file is there, under its name */
	WAY_FAILED,	/* the fetch's fault says why */
	WAY_STOPPED,	/* the job or the daemon stops */
	WAY_BROKEN	/* the database failed */
} Way;

static gboolean
was_cancelled(const GError *error)
{
	return g_error_matches(error, AXIS_HTTP_ERROR, AXIS_HTTP_ERROR_CANCELLED) ||
		g_error_matches(error, G_IO_ERROR, G_IO_ERROR_CANCELLED);
}

/* The last step: the file, written, checked and named. */
static Way
fetch_file(
	Fetch                       *f,
	const AxisBooksSource       *source,
	const AxisDefSourceRequest  *request,
	GError                     **error
){
	g_autofree gchar *temp = g_strdup_printf(AXIS_VOLUME_TEMP_PREFIX "%" G_GUINT64_FORMAT,
		((guint64)g_random_int() << 20) ^ (guint64)g_get_real_time());
	g_autoptr(GError) failure = NULL;
	g_autoptr(GBytes) empty = NULL;
	AxisHttpResponse response;
	AxisBooksSourceAsk ask;
	struct stat st;
	Way way = WAY_FAILED;
	Sink sink;
	gboolean got;

	memset(&sink, 0, sizeof(sink));
	sink.f = f;
	sink.source = source->name;
	sink.response = &response;
	sink.noted_us = g_get_monotonic_time();
	f->got = 0;
	sink.fd = axis_volume_write_direct_create(f->guard, f->dir, temp, &failure);
	if (sink.fd < 0 || fstat(sink.fd, &st) != 0) {
		fault_here(f, g_strdup_printf("The file could not be made on the disk %s: %s", f->disk, failure != NULL ?
			failure->message : g_strerror(errno)));
		if (sink.fd >= 0)
			close(sink.fd);
		return WAY_FAILED;
	}
	sink.md5 = g_checksum_new(G_CHECKSUM_MD5);
	sink.sha1 = g_checksum_new(G_CHECKSUM_SHA1);
	sink.sha256 = g_checksum_new(G_CHECKSUM_SHA256);
	memset(&ask, 0, sizeof(ask));
	ask.host = request->host;
	ask.path = request->path;
	ask.bare = request->bare;
	ask.file = TRUE;
	ask.max_bytes = (gsize)f->max_bytes;
	ask.take = sink_take;
	ask.take_data = &sink;
	got = axis_books_source_ask(f->books, source, &ask, f->cancellable, &empty, &response, &failure);
	if (got && sink_check(&sink)) {
		g_autofree gchar *name = final_name(f, sink.format);

		if (fsync(sink.fd) != 0 || !axis_volume_write_publish(f->guard, f->dir, temp, (guint64)st.st_ino, name, &failure)) {
			fault_here(f, g_strdup_printf("The file could not be kept on the disk %s: %s", f->disk, failure != NULL ?
				failure->message : g_strerror(errno)));
		} else {
			f->format = sink.format;
			way = WAY_DONE;
		}
	} else if (sink.challenge) {
		(void)axis_books_source_fault_of_answer(source, request->host, AXIS_DEF_ANSWER_CHALLENGE, AXIS_DEF_MEANS_NOTHING,
			&f->fault);
	} else if (sink.problem != NULL) {
		fault_release(f, g_steal_pointer(&sink.problem));
	} else if (sink.disk_problem != NULL) {
		fault_here(f, g_steal_pointer(&sink.disk_problem));
	} else if (was_cancelled(failure)) {
		way = WAY_STOPPED;
	} else if (failure != NULL && failure->domain != AXIS_HTTP_ERROR) {
		g_propagate_error(error, g_steal_pointer(&failure));
		way = WAY_BROKEN;
	} else {
		axis_books_source_fault_clear(&f->fault);
		axis_books_source_fault_of(source, request->host, &response, failure, FALSE, &f->fault);
	}
	close(sink.fd);
	/* A file that did not pass goes: nothing else has it. */
	if (way != WAY_DONE && !axis_volume_write_unlink_temp(f->guard, f->dir, temp, (guint64)st.st_ino, TRUE, NULL, NULL))
		g_debug("books: a file that was not kept goes with its folder");
	g_checksum_free(sink.md5);
	g_checksum_free(sink.sha1);
	g_checksum_free(sink.sha256);
	g_free(sink.problem);
	g_free(sink.disk_problem);
	axis_http_response_clear(&response);
	return way;
}

/* The fetch through one source: a use of it, its steps, and the file. */
static Way
fetch_through(
	Fetch            *f,
	AxisBooksSource  *source,
	GError          **error
){
	g_autoptr(AxisDefSourceFetch) steps = NULL;
	g_autofree gchar *why = NULL;
	AxisDefSourceSite site;
	gint64 until = 0;
	gint64 use_id = 0;
	Way way = WAY_FAILED;

	axis_books_source_fault_clear(&f->fault);
	f->got = 0;
	if (!axis_books_source_ready(source, TRUE, &why, &until)) {
		/* (It says why already: nothing new to keep of it.) */
		fault_here(f, g_steal_pointer(&why));
		return WAY_FAILED;
	}
	if (!axis_books_source_reserve(f->books, source, TRUE, 0, f->cancellable, &use_id, &why, error))
		return g_cancellable_is_cancelled(f->cancellable) ? WAY_STOPPED : WAY_BROKEN;
	if (why != NULL) {
		fault_here(f, g_steal_pointer(&why));
		return WAY_FAILED;
	}
	axis_books_source_site(source, f->cancellable, &site);
	steps = axis_def_source_fetch_new(&site, f->fields, &why);
	while (steps != NULL) {
		g_autofree gchar *elsewhere = NULL;
		g_autofree gchar *problem = NULL;
		g_autoptr(GBytes) body = NULL;
		g_autoptr(GError) failure = NULL;
		AxisDefSourceRequest request;
		AxisDefMeaning means = AXIS_DEF_MEANS_NOTHING;
		AxisHttpResponse response;
		AxisBooksSourceAsk ask;
		AxisDefVerdict verdict;
		gboolean bad;
		gint64 left = -1;
		gint64 day = -1;

		if (!axis_def_source_fetch_next(steps, &request, &elsewhere, &problem)) {
			fault_release(f, elsewhere != NULL ? g_strdup_printf("%s leads to %s, which is not one of its hosts. Nothing was "
				"fetched from there.", source->name, elsewhere) : g_strdup_printf("%s cannot give it: %s.", source->name,
				problem != NULL ? problem : "its definition has no way to it"));
			return WAY_FAILED;
		}
		if (request.file) {
			way = fetch_file(f, source, &request, error);
			axis_def_source_request_clear(&request);
			break;
		}
		memset(&ask, 0, sizeof(ask));
		ask.host = request.host;
		ask.path = request.path;
		ask.max_bytes = AXIS_HTTP_DEFAULT_MAX_BYTES;
		if (!axis_books_source_ask(f->books, source, &ask, f->cancellable, &body, &response, &failure)) {
			if (was_cancelled(failure)) {
				way = WAY_STOPPED;
			} else if (failure->domain != AXIS_HTTP_ERROR) {
				g_propagate_error(error, g_steal_pointer(&failure));
				way = WAY_BROKEN;
			} else {
				axis_books_source_fault_of(source, request.host, &response, failure, FALSE, &f->fault);
			}
			axis_http_response_clear(&response);
			axis_def_source_request_clear(&request);
			break;
		}
		axis_http_response_clear(&response);
		verdict = axis_def_source_fetch_read(steps, g_bytes_get_data(body, NULL), g_bytes_get_size(body), &means, &problem);
		if (problem != NULL)
			g_debug("books: %s: %s", source->name, problem);
		bad = axis_books_source_fault_of_answer(source, request.host, verdict, means, &f->fault);
		axis_def_source_request_clear(&request);
		axis_def_source_fetch_quota(steps, &left, &day);
		if (!axis_books_source_note_quota(f->books, source, left, day, error))
			return WAY_BROKEN;
		if (bad)
			break;
	}
	if (steps == NULL)
		fault_here(f, g_strdup_printf("%s cannot give it: %s.", source->name, why != NULL ? why :
			"its definition cannot be used"));
	/* What the source did, for its row; and that it answers again. */
	if (way == WAY_FAILED && !axis_books_source_note(f->books, source->id, &f->fault, error))
		return WAY_BROKEN;
	return way;
}

/* A file that breaks off again and again is held against the release after
 * all, so that it is not tried for ever. */
static void
count_broken(Fetch *f)
{
	g_autoptr(AxisDbResult) row = NULL;
	const gchar *params[1];
	gint64 before = 0;

	if (f->fault.release || f->got == 0)
		return;
	params[0] = f->id_text;
	if (!axis_db_pool_exec(f->books->pool, "SELECT count(*) FROM book_source_fetch o JOIN book_source_fetch f"
	        " ON f.id = $1::bigint WHERE o.id <> f.id AND o.source_id = f.source_id AND o.release_name = f.release_name"
	        " AND o.state = 'failed' AND o.fault = 'source' AND o.done_bytes > 0"
	        " AND o.updated_at > now() - interval '7 days'", 1, params, &row, NULL))
		return;
	before = row_int(row, 0, 0, 0);
	if (before + 1 >= MAX_BROKEN) {
		g_autofree gchar *text = g_steal_pointer(&f->fault.text);

		f->fault.text = g_strdup_printf("%s The file broke off %d times.", text, MAX_BROKEN);
		f->fault.release = TRUE;
	}
}

/* How it ended, on its row, while it is still this job's. */
static gboolean
record(
	Fetch     *f,
	gboolean   fetched,
	GError   **error
){
	g_autofree gchar *done = int_text(f->got);
	g_autofree gchar *text = fetched ? NULL : axis_download_text_clean(f->fault.text, AXIS_DOWNLOAD_MESSAGE_MAX_CHARS);
	const gchar *params[7];

	params[0] = f->id_text;
	params[1] = f->job_text;
	params[2] = fetched ? "fetched" : "failed";
	params[3] = done;
	params[4] = fetched ? NULL : text != NULL ? text : "The file could not be fetched.";
	params[5] = fetched ? NULL : f->fault.release ? "release" : "source";
	params[6] = fetched && f->format != AXIS_BOOK_FORMAT_NONE ? axis_book_format_name(f->format) : NULL;
	return axis_db_pool_exec(f->books->pool, "UPDATE book_source_fetch SET state = $3, done_bytes = $4::bigint,"
		" size_bytes = CASE WHEN $3 = 'fetched' THEN $4::bigint ELSE size_bytes END, message = $5, fault = $6,"
		" format = coalesce($7, format), finished_at = now(), updated_at = now()"
		" WHERE id = $1::bigint AND job_id = $2::bigint AND state = 'fetching'", 7, params, NULL, error);
}

/* The downloads layer looks at the built-in client now, not at its next
 * turn. */
static void
poll_now(AxisBooks *books)
{
	g_autoptr(GError) error = NULL;
	gint64 client_id = 0;

	if (!axis_downloads_builtin_client(books->sources->downloads, AXIS_BOOKS_DIRECT_KIND_NAME, &client_id, &error) ||
	    !axis_downloads_poll_client(books->sources->downloads, client_id, NULL, NULL, &error))
		g_debug("books: the downloads layer could not look at once: %s", error->message);
}

gboolean
axis_books_sources_run_fetch(
	AxisBooks       *books,
	AxisJobContext  *context,
	GError         **error
){
	JsonObject *payload = axis_job_context_get_payload(context);
	g_autoptr(AxisBooksSource) by_md5 = NULL;
	g_autoptr(GPtrArray) own = NULL;
	AxisBooksSourceLink link;
	Way way = WAY_FAILED;
	gboolean mine = FALSE;
	gboolean ok = TRUE;
	Fetch f;

	memset(&f, 0, sizeof(f));
	f.books = books;
	f.context = context;
	f.work = f.dir = -1;
	f.id = payload != NULL && json_object_has_member(payload, "fetch") &&
		JSON_NODE_HOLDS_VALUE(json_object_get_member(payload, "fetch")) ? json_object_get_int_member(payload, "fetch") : 0;
	if (f.id <= 0 || books->sources->downloads == NULL) {
		g_set_error_literal(error, AXIS_JOB_ERROR, AXIS_JOB_ERROR_PERMANENT, "The job names no fetch.");
		return FALSE;
	}
	f.id_text = int_text(f.id);
	f.job_text = int_text(axis_job_context_get_id(context));
	if (!claim(&f, &mine, error)) {
		fetch_clear(&f);
		return FALSE;
	}
	/* Its download was removed, or another job has it. */
	if (!mine) {
		fetch_clear(&f);
		return TRUE;
	}
	axis_books_source_link(books, axis_job_context_get_cancellable(context), &link);
	f.cancellable = link.both;
	if (prepare(&f)) {
		if (f.md5 != NULL && !axis_books_source_by_md5(books, &by_md5, error))
			way = WAY_BROKEN;
		else if (by_md5 != NULL)
			way = fetch_through(&f, by_md5, error);
		/* Its own source, when there was no other way or that one failed. */
		if (way == WAY_FAILED) {
			g_autofree gchar *id = int_text(f.source_id);

			if (!axis_books_source_load(books, "s.id = $1::bigint", id, &own, error))
				way = WAY_BROKEN;
			else if (own->len > 0)
				way = fetch_through(&f, g_ptr_array_index(own, 0), error);
			else
				fault_here(&f, g_strdup_printf("%s is not installed any more.", f.source_name));
		}
	}
	axis_books_source_unlink(&link);

	if (way == WAY_STOPPED) {
		/* Stopped by a person: its row says so already.  By the daemon's
		 * end: the queue takes the job up again, from the start. */
		if (axis_job_context_get_stop_reason(context) == AXIS_JOB_STOP_CANCELLED)
			(void)remove_folder(books, f.id, f.volume_id);
		g_clear_error(error);
		g_set_error_literal(error, AXIS_JOB_ERROR, AXIS_JOB_ERROR_CANCELLED, "The fetch was stopped.");
		fetch_clear(&f);
		return FALSE;
	}
	if (way == WAY_BROKEN) {
		fetch_clear(&f);
		return FALSE;
	}
	if (way == WAY_FAILED) {
		count_broken(&f);
		g_message("books: a file could not be fetched from the direct source %s: %s", f.source_name, f.fault.text);
	}
	ok = record(&f, way == WAY_DONE, error);
	if (ok && way != WAY_DONE)
		(void)remove_folder(books, f.id, f.volume_id);
	if (ok) {
		axis_job_context_set_progress(context, 1.0, way == WAY_DONE ? "Waiting for its import" : "Not fetched");
		poll_now(books);
	}
	fetch_clear(&f);
	return ok;
}

/* ── Looking after them ─────────────────────────────────────────── */

gboolean
axis_books_sources_tidy(
	AxisBooks  *books,
	GError    **error
){
	g_autoptr(AxisDbResult) rows = NULL;
	guint i;

	/* The folders of fetches whose download is done with: imported, removed,
	 * failed or gone.  (A file that was fetched just now may have a download
	 * whose record is being written.) */
	if (!axis_db_pool_exec(books->pool, "SELECT f.id, coalesce(f.volume_id, 0) FROM book_source_fetch f WHERE f.folder"
	        " AND f.state NOT IN ('queued', 'fetching') AND f.volume_id IS NOT NULL"
	        " AND (f.state <> 'fetched' OR f.finished_at < now() - interval '10 minutes' OR EXISTS (SELECT 1"
	        "  FROM download d WHERE d.protocol = 'direct' AND d.client_ref = f.id::text AND d.state = 'imported'))"
	        " AND NOT EXISTS (SELECT 1 FROM download d WHERE d.protocol = 'direct' AND d.client_ref = f.id::text"
	        "  AND (d.state IN ('sending', 'queued', 'downloading', 'paused', 'completed') OR EXISTS (SELECT 1"
	        "  FROM import i WHERE i.download_id = d.id AND i.state = 'running'))) ORDER BY f.id LIMIT 100", 0, NULL, &rows,
	        error))
		return FALSE;
	for (i = 0; i < axis_db_result_get_n_rows(rows); i++)
		(void)remove_folder(books, row_int(rows, i, 0, 0), row_int(rows, i, 1, 0));
	return axis_db_pool_exec(books->pool, "DELETE FROM book_source_release WHERE found_at < now() - interval '1 day'", 0,
			NULL, NULL, error) &&
		axis_db_pool_exec(books->pool, "DELETE FROM book_source_use WHERE used_at < now() - interval '8 days'", 0, NULL,
			NULL, error) &&
		axis_db_pool_exec(books->pool, "DELETE FROM book_source_fetch WHERE updated_at < now() - interval '30 days'"
			" AND NOT folder AND state NOT IN ('queued', 'fetching')", 0, NULL, NULL, error);
}
