/*
 * axis-books-identify.c - the books' side of identification (add-books-module,
 * stage 3, task 5.1): a book file of a Books folder that Axis keeps, read
 * from inside and matched to its work; a managed book's links to the files
 * identified as it, made when a unit is linked or the book is added, dropped
 * when the link is undone; and adding every identified book of a folder at
 * once
 * SPDX-License-Identifier: AGPL-3.0-or-later
 *
 * The identification layer opens the file (read-only, through the read
 * guard) and hands its descriptor here; the file is read as the import reads
 * it (axis_book_file_read_fd(): bounded, nothing in it run), what it says is
 * kept in book_disk_file for the Duplicates page, and the shared matcher
 * (axis-books-match.c, the import folder's own) finds its work.  A match by
 * an ISBN of the work that fits the file's title, by another identifier the
 * store knows, or by a title and authors that only one work fits, is sure;
 * a work its folders' names alone name is likely (a person confirms); the
 * rest wait for a person with what the file says.  Nothing on disk changes.
 *
 * A link made from an identity is a book_file row with came
 * 'identification' and its identity_id.  A link an import, the import folder
 * or a person made (came 'import', 'import_folder', 'hand') always wins:
 * identification never replaces it, and the file is linked by itself
 * ("imported").
 */

#include "modules/books/axis-books-private.h"

#include <string.h>

#include "identify/axis-identify.h"
#include "import/axis-book-file.h"
#include "library/axis-library-name.h"
#include "modules/books/axis-books-calibre.h"

static gchar *
int_text(gint64 value)
{
	return g_strdup_printf("%" G_GINT64_FORMAT, value);
}

/* ── Examining a file ───────────────────────────────────────────── */

/* The file's name: the last part of @rel_path. */
static const gchar *
base_of(const gchar *rel_path)
{
	const gchar *slash = rel_path != NULL ? strrchr(rel_path, '/') : NULL;

	return slash != NULL ? slash + 1 : rel_path != NULL ? rel_path : "";
}

/* Whether @rel_path is filed as Axis files a book, Author/Title/file, at the
 * folder's top: only then are its folders' names a book's (design.md section
 * 7).  A loose file (at the top, or in a folder of any other shape) is never
 * matched by its folders. */
static gboolean
filed_as_author_title(const gchar *rel_path)
{
	const gchar *p;
	guint slashes = 0;

	for (p = rel_path; p != NULL && *p != '\0'; p++)
		slashes += *p == '/';
	return slashes == 2;
}

static const gchar *
state_name(AxisBookFileState state)
{
	switch (state) {
	case AXIS_BOOK_FILE_OK:        return "ok";
	case AXIS_BOOK_FILE_LOCKED:    return "locked";
	case AXIS_BOOK_FILE_NOT_FORMAT: return "not_format";
	default:                       return "unreadable";
	}
}

/* What the file says, kept for the Duplicates page (book_disk_file). */
static gboolean
store_disk_file(
	AxisDbConn               *conn,
	const AxisIdentifyBookFile *file,
	AxisBookFormat            format,
	AxisBookFileState         state,
	const gchar              *problem,
	const AxisBookFileStored *stored,
	GError                  **error
){
	g_autofree gchar *id = int_text(file->file_id);
	g_autofree gchar *size = int_text(MAX(file->size, 0));
	g_autofree gchar *cleaned = axis_books_clean_title(stored->title, stored->authors);
	/* (A file's own title: without a note of its edition.) */
	g_autofree gchar *bare = axis_books_bare_title(cleaned);
	g_autofree gchar *title_key = axis_books_title_key(bare);
	g_autofree gchar *subtitle_key = axis_books_subtitle_key(bare);
	g_autofree gchar *author_key = axis_books_author_key(stored->authors);
	g_autofree gchar *why = problem != NULL ? axis_books_cut_text(problem, 1000) : NULL;
	gboolean title_kept = title_key != NULL && strlen(title_key) <= 1000;
	const gchar *params[12];

	params[0] = id;
	params[1] = format != AXIS_BOOK_FORMAT_NONE ? axis_book_format_name(format) : "epub";
	params[2] = size;
	params[3] = state_name(state);
	params[4] = why != NULL && why[0] != '\0' ? why : NULL;
	params[5] = stored->title;
	params[6] = stored->authors;
	params[7] = stored->language;
	params[8] = stored->isbn;
	params[9] = title_kept ? title_key : NULL;
	params[10] = author_key != NULL && strlen(author_key) <= 1000 ? author_key : NULL;
	params[11] = title_kept && subtitle_key != NULL && strlen(subtitle_key) <= 1000 ? subtitle_key : NULL;
	return axis_db_conn_exec(conn, "INSERT INTO book_disk_file (file_id, format, size_bytes, state, problem, said_title,"
		" said_authors, said_language, said_isbn, title_key, author_key, subtitle_key) SELECT $1::bigint, $2, $3::bigint,"
		" $4, $5, $6, $7, $8, $9, $10, $11, $12 WHERE EXISTS (SELECT 1 FROM library_file WHERE id = $1::bigint)"
		" ON CONFLICT (file_id) DO UPDATE SET format = EXCLUDED.format, size_bytes = EXCLUDED.size_bytes,"
		" state = EXCLUDED.state, problem = EXCLUDED.problem, said_title = EXCLUDED.said_title,"
		" said_authors = EXCLUDED.said_authors, said_language = EXCLUDED.said_language, said_isbn = EXCLUDED.said_isbn,"
		" title_key = EXCLUDED.title_key, author_key = EXCLUDED.author_key, subtitle_key = EXCLUDED.subtitle_key,"
		" read_at = now()", 12, params, NULL, error);
}

/* The work an import, the import folder or a person linked the file to;
 * 0 for none. */
static gboolean
linked_before(
	AxisDbConn   *conn,
	gint64        file_id,
	gint64       *title_id,
	gchar       **came,
	GError      **error
){
	g_autoptr(AxisDbResult) rows = NULL;
	g_autofree gchar *id = int_text(file_id);
	const gchar *params[1];

	*title_id = 0;
	*came = NULL;
	params[0] = id;
	if (!axis_db_conn_exec(conn, "SELECT b.title_id, f.came FROM book_file f JOIN book b ON b.id = f.book_id"
	        " WHERE f.file_id = $1::bigint AND f.came <> 'identification'", 1, params, &rows, error))
		return FALSE;
	if (axis_db_result_get_n_rows(rows) == 1) {
		axis_db_result_get_int64(rows, 0, 0, title_id);
		*came = g_strdup(axis_db_result_get_text(rows, 0, 1));
	}
	return TRUE;
}

static void
add_fit(
	AxisIdentifyBookVerdict *verdict,
	const GArray            *fit
){
	guint i;

	for (i = 0; i < fit->len && verdict->candidates->len < AXIS_IDENTIFY_MAX_CANDIDATES; i++)
		g_array_append_val(verdict->candidates, g_array_index(fit, gint64, i));
}

static gboolean
on_examine(
	gpointer                     data,
	const AxisIdentifyBookFile  *file,
	AxisIdentifyBookVerdict     *verdict,
	GError                     **error
){
	AxisBooks *self = data;
	g_autoptr(AxisBookFile) book = NULL;
	g_autoptr(GArray) fit = g_array_new(FALSE, FALSE, sizeof(gint64));
	g_autofree gchar *came = NULL;
	g_autofree gchar *label = NULL;
	const AxisMetaProviderInfo *provider;
	const gchar *name = base_of(file->rel_path);
	AxisBookFileStored stored;
	AxisBookFormat format;
	AxisBookFileState state;
	const gchar *problem;
	AxisBooksSaid said;
	AxisBooksFound found = AXIS_BOOKS_FOUND_NONE;
	AxisBooksMatchHow how = AXIS_BOOKS_BY_NONE;
	AxisDbConn *conn;
	gint64 title_id = 0;
	gint64 before = 0;
	gboolean ok;

	if (!g_atomic_int_get(&self->started)) {
		g_set_error_literal(error, AXIS_IDENTIFY_ERROR, AXIS_IDENTIFY_ERROR_UNAVAILABLE, "The Books module is off: "
			"identification of its folders waits for it.");
		return FALSE;
	}
	/* Read as the import reads it: bounded, and nothing in it is run. */
	format = axis_book_file_format_of_name(name, strlen(name));
	if (file->fd < 0) {
		state = AXIS_BOOK_FILE_UNREADABLE;
		problem = file->open_problem != NULL ? file->open_problem : "it could not be opened";
	} else if (format == AXIS_BOOK_FORMAT_NONE) {
		state = AXIS_BOOK_FILE_NOT_FORMAT;
		problem = "its name states no book format Axis reads";
	} else {
		book = axis_book_file_read_fd(format, file->fd, (guint64)MAX(file->size, 0));
		state = book->state;
		problem = book->problem;
	}
	axis_book_file_stored(book, &stored);
	conn = axis_db_pool_acquire(self->pool, error);
	if (conn == NULL) {
		axis_book_file_stored_clear(&stored);
		return FALSE;
	}
	ok = store_disk_file(conn, file, format, state, problem, &stored, error) &&
		linked_before(conn, file->file_id, &before, &came, error);
	if (!ok)
		goto out;

	/* What it says, in words, for a person and a search. */
	if (state == AXIS_BOOK_FILE_OK && book != NULL)
		verdict->read_text = axis_book_file_describe(book);
	else if (stored.title != NULL || stored.authors != NULL) {
		g_autofree gchar *said_label = axis_books_said_label(stored.title, stored.authors);

		verdict->read_text = g_strdup_printf("%s; and %s", said_label, problem != NULL ? problem : "it is not readable");
	} else {
		verdict->read_text = g_strdup_printf("nothing Axis could read (%s)", problem != NULL ? problem :
			"it is not readable");
	}
	verdict->read_title = g_strdup(stored.title);

	/* 1. A file an import of Axis filed, or a person linked by hand: it is
	 * that book's. */
	if (before > 0) {
		verdict->confidence = AXIS_IDENTIFY_SURE;
		verdict->title_id = before;
		axis_identify_add_reason(verdict->reasons, "imported", "%s", g_strcmp0(came, "hand") == 0 ?
			"A person linked it to this book by hand" : g_strcmp0(came, "import_folder") == 0 ?
			"The import folder filed it as this book" : "An import of Axis filed it as this book");
		goto out;
	}
	if (state == AXIS_BOOK_FILE_LOCKED)
		axis_identify_add_reason(verdict->reasons, "locked", "It is locked by DRM: %s", problem != NULL ? problem :
			"Axis cannot read it");
	else if (state != AXIS_BOOK_FILE_OK)
		axis_identify_add_reason(verdict->reasons, "unreadable", "Axis could not read it from inside: %s",
			problem != NULL ? problem : "it is not readable");

	/* 2. Its work, by the import folder's own matcher. */
	provider = axis_books_provider(self);
	if (provider == NULL) {
		g_set_error_literal(error, AXIS_IDENTIFY_ERROR, AXIS_IDENTIFY_ERROR_UNAVAILABLE, "No books provider can be "
			"asked now: identification of Books folders waits for one.");
		ok = FALSE;
		goto out;
	}
	memset(&said, 0, sizeof(said));
	said.title = stored.title;
	said.authors = stored.authors;
	said.isbn = stored.isbn;
	said.path = file->rel_path;
	said.use_folders = filed_as_author_title(file->rel_path);
	if (!axis_books_match(self, conn, provider, &said, &title_id, fit, &found, &how, error)) {
		ok = FALSE;
		goto out;
	}
	label = axis_books_said_label(stored.title, stored.authors);
	switch (found) {
	case AXIS_BOOKS_FOUND_ONE:
		verdict->title_id = title_id;
		g_array_append_val(verdict->candidates, title_id);
		if (how == AXIS_BOOKS_BY_ISBN) {
			verdict->confidence = AXIS_IDENTIFY_SURE;
			axis_identify_add_reason(verdict->reasons, "isbn", "Its ISBN %s is an edition of this book, whose title "
				"is the one it gives", stored.isbn);
		} else if (how == AXIS_BOOKS_BY_IDENTIFIER) {
			verdict->confidence = AXIS_IDENTIFY_SURE;
			axis_identify_add_reason(verdict->reasons, "identifier", "An identifier it gives is this book's");
		} else if (how == AXIS_BOOKS_BY_TITLE) {
			verdict->confidence = AXIS_IDENTIFY_SURE;
			axis_identify_add_reason(verdict->reasons, "title", "Only this book fits its title and authors (%s)",
				label);
		} else if (how == AXIS_BOOKS_BY_NAME) {
			/* Its name alone: never sure. */
			verdict->confidence = AXIS_IDENTIFY_LIKELY;
			axis_identify_add_reason(verdict->reasons, "name", "The file gives no title of the book, and exactly this "
				"book has the title and the author that its name gives; a person confirms it");
		} else {
			/* Its folders' names alone: never sure. */
			verdict->confidence = AXIS_IDENTIFY_LIKELY;
			axis_identify_add_reason(verdict->reasons, "folders", "The file says nothing of its title, and only this "
				"book fits the names of its folders; a person confirms it");
		}
		break;
	case AXIS_BOOKS_FOUND_SEVERAL:
		verdict->confidence = AXIS_IDENTIFY_UNKNOWN;
		add_fit(verdict, fit);
		axis_identify_add_reason(verdict->reasons, "several", "%u books fit what it says (%s); a person chooses",
			fit->len, label);
		break;
	case AXIS_BOOKS_FOUND_NEAR:
		verdict->confidence = AXIS_IDENTIFY_UNKNOWN;
		add_fit(verdict, fit);
		axis_identify_add_reason(verdict->reasons, "near", "No book is exactly what it says (%s), and what is offered "
			"comes close; a person chooses", label);
		break;
	case AXIS_BOOKS_FOUND_ISBN_DIFFERS:
		verdict->confidence = AXIS_IDENTIFY_UNKNOWN;
		add_fit(verdict, fit);
		axis_identify_add_reason(verdict->reasons, "isbn_differs", "Its ISBN %s is an edition of another book than "
			"it says it is (%s); a person chooses", stored.isbn != NULL ? stored.isbn : "", label);
		break;
	case AXIS_BOOKS_FOUND_FOLDER_DIFFERS:
		verdict->confidence = AXIS_IDENTIFY_UNKNOWN;
		add_fit(verdict, fit);
		axis_identify_add_reason(verdict->reasons, "folder_differs", "No book fits what it says (%s), and its "
			"folders name another book; a person chooses", label);
		break;
	case AXIS_BOOKS_FOUND_NO_ANSWER:
		verdict->waiting = TRUE;
		break;
	default:
		verdict->confidence = AXIS_IDENTIFY_UNKNOWN;
		if (stored.title == NULL && stored.isbn == NULL)
			axis_identify_add_reason(verdict->reasons, "none", "It says nothing of its title or ISBN, and its "
				"folders name no book; a person searches for it");
		else
			axis_identify_add_reason(verdict->reasons, "none", "No book fits what it says (%s); a person searches "
				"for it", label);
		break;
	}

out:
	axis_db_pool_release(self->pool, conn);
	axis_book_file_stored_clear(&stored);
	return ok;
}

/* ── Links ──────────────────────────────────────────────────────── */

/* The managed book of @title_id: its id, 0 for none. */
static gboolean
book_of_title(
	AxisDbConn  *conn,
	gint64       title_id,
	gint64      *book_id,
	GError     **error
){
	g_autoptr(AxisDbResult) rows = NULL;
	g_autofree gchar *title = int_text(title_id);
	const gchar *params[1];

	*book_id = 0;
	params[0] = title;
	if (!axis_db_conn_exec(conn, "SELECT id FROM book WHERE title_id = $1::bigint", 1, params, &rows, error))
		return FALSE;
	if (axis_db_result_get_n_rows(rows) == 1)
		axis_db_result_get_int64(rows, 0, 0, book_id);
	return TRUE;
}

/* "Books on the Shelf disk: Ann Example/The Saltmere Ledger/x.epub". */
static gboolean
identity_where(
	AxisDbConn  *conn,
	gint64       identity_id,
	gchar      **where,
	GError     **error
){
	g_autoptr(AxisDbResult) rows = NULL;
	g_autofree gchar *identity = int_text(identity_id);
	const gchar *params[1];

	*where = NULL;
	params[0] = identity;
	if (!axis_db_conn_exec(conn, "SELECT r.name, i.rel_path FROM library_identity i JOIN library_root r ON r.id ="
	        " i.root_id WHERE i.id = $1::bigint", 1, params, &rows, error))
		return FALSE;
	if (axis_db_result_get_n_rows(rows) > 0) {
		g_autofree gchar *shown = axis_library_name_display(axis_db_result_get_text(rows, 0, 1));

		*where = g_strdup_printf("%s: %s", axis_db_result_get_text(rows, 0, 0), shown);
	}
	return TRUE;
}

/* What identification links to a book: the identity's files, as they were
 * read.  A file linked otherwise stands. */
#define LINK_COLUMNS \
	"INSERT INTO book_file (book_id, file_id, format, size_bytes, said_title, said_authors, said_language, said_isbn," \
	" came, identity_id) "
#define LINK_FROM \
	" lif.file_id, d.format, d.size_bytes, d.said_title, d.said_authors, d.said_language, d.said_isbn," \
	" 'identification', lif.identity_id FROM library_identity_file lif" \
	" JOIN book_disk_file d ON d.file_id = lif.file_id"

static gboolean
on_link(
	gpointer      data,
	AxisDbConn   *conn,
	gint64        identity_id,
	gint64        title_id,
	const gchar  *user,
	GError      **error
){
	g_autoptr(AxisDbResult) made = NULL;
	g_autofree gchar *identity = int_text(identity_id);
	g_autofree gchar *book = NULL;
	g_autofree gchar *label = NULL;
	g_autofree gchar *where = NULL;
	g_autofree gchar *text = NULL;
	const gchar *params[2];
	gint64 book_id = 0;

	/* What this identity linked before goes first (it may have been another
	 * book's). */
	params[0] = identity;
	if (!axis_db_conn_exec(conn, "DELETE FROM book_file WHERE identity_id = $1::bigint", 1, params, NULL, error) ||
	    !book_of_title(conn, title_id, &book_id, error))
		return FALSE;
	if (book_id <= 0)
		return TRUE;
	book = int_text(book_id);
	params[1] = book;
	if (!axis_db_conn_exec(conn, LINK_COLUMNS "SELECT $2::bigint," LINK_FROM " WHERE lif.identity_id = $1::bigint"
	        " ON CONFLICT (file_id) DO NOTHING RETURNING file_id", 2, params, &made, error))
		return FALSE;
	/* A file an import linked already: nothing new to say. */
	if (axis_db_result_get_n_rows(made) == 0)
		return TRUE;
	label = axis_books_label_of(conn, title_id, error);
	if (label == NULL || !identity_where(conn, identity_id, &where, error))
		return FALSE;
	text = g_strdup_printf("Found on disk%s%s%s%s: its file is linked, so it is in the library.", user != NULL ?
		", confirmed by " : " (sure)", user != NULL ? user : "", where != NULL ? ", at " : "", where != NULL ? where : "");
	return axis_books_store_event(conn, book_id, title_id, label, "identified", text, user, 0, 0, error);
}

static gboolean
on_unlink(
	gpointer      data,
	AxisDbConn   *conn,
	gint64        identity_id,
	const gchar  *user,
	GError      **error
){
	g_autoptr(AxisDbResult) gone = NULL;
	g_autofree gchar *identity = int_text(identity_id);
	g_autofree gchar *label = NULL;
	g_autofree gchar *where = NULL;
	g_autofree gchar *text = NULL;
	const gchar *params[1];
	gint64 book_id = 0;
	gint64 title_id = 0;

	params[0] = identity;
	if (!axis_db_conn_exec(conn, "DELETE FROM book_file f USING book b WHERE f.identity_id = $1::bigint"
	        " AND b.id = f.book_id RETURNING b.id, b.title_id", 1, params, &gone, error))
		return FALSE;
	if (axis_db_result_get_n_rows(gone) == 0)
		return TRUE;
	axis_db_result_get_int64(gone, 0, 0, &book_id);
	axis_db_result_get_int64(gone, 0, 1, &title_id);
	label = axis_books_label_of(conn, title_id, error);
	if (label == NULL || !identity_where(conn, identity_id, &where, error))
		return FALSE;
	text = g_strdup_printf("The link to the file on disk%s%s was undone%s%s: the book no longer counts it. Nothing on "
		"the disk changed.", where != NULL ? " at " : "", where != NULL ? where : "", user != NULL ? " by " : "",
		user != NULL ? user : "");
	return axis_books_store_event(conn, book_id, title_id, label, "unlinked", text, user, 0, 0, error);
}

static gboolean
on_managed(
	gpointer      data,
	AxisDbConn   *conn,
	gint64        title_id,
	gboolean     *managed,
	GError      **error
){
	gint64 book_id = 0;

	*managed = FALSE;
	if (!book_of_title(conn, title_id, &book_id, error))
		return FALSE;
	*managed = book_id > 0;
	return TRUE;
}

static gboolean
on_count_managed(
	gpointer      data,
	AxisDbConn   *conn,
	gint64        root_id,
	guint        *managed,
	GError      **error
){
	g_autoptr(AxisDbResult) rows = NULL;
	g_autofree gchar *root = int_text(root_id);
	const gchar *params[1];
	gint64 n = 0;

	*managed = 0;
	params[0] = root;
	if (!axis_db_conn_exec(conn, "SELECT count(DISTINCT i.title_id) FROM library_identity i JOIN book b ON"
	        " b.title_id = i.title_id WHERE i.root_id = $1::bigint AND i.state = 'linked'", 1, params, &rows, error))
		return FALSE;
	axis_db_result_get_int64(rows, 0, 0, &n);
	*managed = (guint)MAX(n, 0);
	return TRUE;
}

gboolean
axis_books_link_identified(
	AxisDbConn   *conn,
	gint64        book_id,
	gint64        title_id,
	guint        *linked,
	GError      **error
){
	g_autoptr(AxisDbResult) rows = NULL;
	g_autofree gchar *book = int_text(book_id);
	g_autofree gchar *title = int_text(title_id);
	const gchar *params[2];

	*linked = 0;
	params[0] = book;
	params[1] = title;
	if (!axis_db_conn_exec(conn, LINK_COLUMNS "SELECT $1::bigint," LINK_FROM
	        " JOIN library_identity i ON i.id = lif.identity_id WHERE i.title_id = $2::bigint AND i.state = 'linked'"
	        " ON CONFLICT (file_id) DO NOTHING RETURNING file_id", 2, params, &rows, error))
		return FALSE;
	*linked = axis_db_result_get_n_rows(rows);
	return TRUE;
}

/* Every book linked in @root_id and not managed yet, managed now: one
 * transaction, whatever their number.  The format profile is the first
 * built-in one when @profile_id is 0 (each book's page changes it). */
static gboolean
on_manage(
	gpointer      data,
	gint64        root_id,
	gint64        profile_id,
	gboolean      monitored,
	const gchar  *user,
	guint        *added,
	guint        *skipped,
	GError      **error
){
	AxisBooks *self = data;
	g_autoptr(AxisDbResult) checked = NULL;
	g_autoptr(AxisDbResult) total = NULL;
	g_autoptr(AxisDbResult) fresh = NULL;
	g_autofree gchar *root = int_text(root_id);
	g_autofree gchar *profile = int_text(MAX(profile_id, 0));
	g_autofree gchar *text = NULL;
	g_autofree gchar *by = user != NULL && user[0] != '\0' && strlen(user) <= 200 && g_utf8_validate(user, -1, NULL) ?
		g_strdup(user) : NULL;
	const gchar *params[5];
	AxisDbConn *conn;
	gint64 n_titles = 0;
	gint64 n_added = 0;
	gboolean ok;

	*added = 0;
	*skipped = 0;
	conn = axis_db_pool_acquire(self->pool, error);
	if (conn == NULL)
		return FALSE;
	params[0] = root;
	params[1] = profile;
	ok = axis_db_conn_exec(conn, "SELECT r.name, (SELECT p.id FROM book_profile p WHERE ($2::bigint = 0 AND p.built_in)"
		" OR p.id = $2::bigint ORDER BY p.id LIMIT 1) FROM library_root r WHERE r.id = $1::bigint"
		" AND r.media_type = 'books' AND r.mode = 'keep'", 2, params, &checked, error);
	if (ok && (axis_db_result_get_n_rows(checked) == 0 || axis_db_result_is_null(checked, 0, 1))) {
		g_set_error_literal(error, AXIS_BOOKS_ERROR, AXIS_BOOKS_ERROR_INVALID, axis_db_result_get_n_rows(checked) == 0 ?
			"That is not a Books folder that Axis keeps." : "There is no such format profile.");
		ok = FALSE;
	}
	if (!ok) {
		axis_db_pool_release(self->pool, conn);
		return FALSE;
	}
	g_free(profile);
	profile = g_strdup(axis_db_result_get_text(checked, 0, 1));
	text = g_strdup_printf("Added%s%s with every identified book of %s; %s. Its file is in the library, so nothing was "
		"searched for.", by != NULL ? " by " : "", by != NULL ? by : "", axis_db_result_get_text(checked, 0, 0),
		monitored ? "monitored" : "not monitored");
	params[1] = profile;
	params[2] = monitored ? "true" : "false";
	params[3] = by;
	params[4] = text;
	ok = axis_db_conn_begin(conn, error) &&
		axis_db_conn_exec(conn, "SELECT count(DISTINCT i.title_id) FROM library_identity i JOIN meta_title t ON"
			" t.id = i.title_id WHERE i.root_id = $1::bigint AND i.state = 'linked' AND t.kind = 'book'", 1, params,
			&total, error) &&
		axis_db_conn_exec(conn, "WITH titles AS (SELECT DISTINCT i.title_id FROM library_identity i"
			"   JOIN meta_title t ON t.id = i.title_id WHERE i.root_id = $1::bigint AND i.state = 'linked'"
			"   AND t.kind = 'book'),"
			" fresh AS (INSERT INTO book (title_id, profile_id, root_id, monitored, added_by)"
			"   SELECT title_id, $2::bigint, $1::bigint, $3::boolean, $4 FROM titles ORDER BY title_id"
			"   ON CONFLICT (title_id) DO NOTHING RETURNING id, title_id),"
			" files AS (" LINK_COLUMNS "SELECT f.id," LINK_FROM
			"   JOIN library_identity i ON i.id = lif.identity_id JOIN fresh f ON f.title_id = i.title_id"
			"   WHERE i.state = 'linked' ON CONFLICT (file_id) DO NOTHING RETURNING 1),"
			" events AS (INSERT INTO book_event (book_id, title_id, title_label, kind, text, by_user)"
			"   SELECT f.id, f.title_id, left(t.title || coalesce(' by ' || (SELECT a.name FROM meta_book_credit c"
			"   JOIN meta_book_author a ON a.id = c.author_id WHERE c.title_id = t.id ORDER BY c.position LIMIT 1),"
			"   ''), 600), 'added', $5, $4 FROM fresh f JOIN meta_title t ON t.id = f.title_id RETURNING 1)"
			" SELECT (SELECT count(*) FROM fresh), (SELECT count(*) FROM files), (SELECT count(*) FROM events)", 5,
			params, &fresh, error) &&
		axis_db_conn_commit(conn, error);
	if (!ok)
		axis_db_conn_rollback(conn, NULL);
	axis_db_pool_release(self->pool, conn);
	if (!ok)
		return FALSE;
	axis_db_result_get_int64(total, 0, 0, &n_titles);
	axis_db_result_get_int64(fresh, 0, 0, &n_added);
	*added = (guint)MAX(n_added, 0);
	*skipped = (guint)MAX(n_titles - n_added, 0);
	/* The book folders of a Calibre library that Axis could not match and
	 * that may be one of these: matched again by the next run (the books
	 * are managed whatever this says). */
	if (n_added > 0) {
		g_autoptr(AxisDbResult) titles = NULL;
		g_autoptr(GArray) ids = g_array_new(FALSE, FALSE, sizeof(gint64));
		g_autoptr(GError) local = NULL;
		guint i;

		conn = axis_db_pool_acquire(self->pool, &local);
		if (conn != NULL) {
			if (axis_db_conn_exec(conn, "SELECT DISTINCT i.title_id FROM library_identity i JOIN book b"
			        " ON b.title_id = i.title_id WHERE i.root_id = $1::bigint AND i.state = 'linked'", 1, params, &titles,
			        &local)) {
				for (i = 0; i < axis_db_result_get_n_rows(titles); i++) {
					gint64 id = 0;

					axis_db_result_get_int64(titles, i, 0, &id);
					g_array_append_val(ids, id);
				}
				(void)axis_books_calibre_recheck(conn, ids, &local);
			}
			axis_db_pool_release(self->pool, conn);
		}
		if (local != NULL)
			g_warning("books: the Calibre libraries' books were not matched again: %s", local->message);
	}
	return TRUE;
}

static const AxisIdentifyOwnerInfo owner_info = {
	AXIS_BOOKS_MODULE_ID,
	on_link,
	on_unlink,
	on_manage,
	on_managed,
	on_count_managed,
	AXIS_META_KIND_BOOK,
	on_examine
};

void
axis_books_set_identify(
	AxisBooks    *self,
	AxisIdentify *identify
){
	g_return_if_fail(self != NULL);

	if (identify != NULL)
		axis_identify_add_owner(identify, &owner_info, self);
}
