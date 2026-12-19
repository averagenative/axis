/*
 * axis-books-calibre.c - a Calibre library that Axis only reads
 * SPDX-License-Identifier: AGPL-3.0-or-later
 *
 * (add-books-module, stage 3, task 5.3; axis-books-calibre.h says what is
 * read and what never is.)  Read-only on the library: every folder and file
 * is opened read-only, without following a link, through the volume's read
 * guard, and without updating its access time where the kernel allows; the
 * only files opened are a book folder's metadata.opf and, without one, one
 * of its book files.  metadata.db is never opened: a name at the library's
 * top is only looked at for whether it is a folder.
 */

#include "modules/books/axis-books-calibre.h"

#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <json-glib/json-glib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#include "import/axis-book-file.h"
#include "jobs/axis-job-builtin.h"
#include "jobs/axis-job-lifecycle.h"
#include "library/axis-library-name.h"
#include "modules/books/axis-books-private.h"
#include "storage/axis-storage-fs.h"
#include "storage/axis-storage-open.h"
#include "storage/axis-volume-guard.h"

/* The one file of a book folder that says what it is. */
#define OPF_NAME "metadata.opf"

/* The longest path kept (book_calibre_book_form). */
#define PATH_MAX_BYTES 2048

/* A wait for the provider: 5 minutes, doubled at each, a day at most. */
#define RETRY_FIRST_S 300
#define RETRY_MAX_S   86400

static gchar *
int_text(gint64 value)
{
	return g_strdup_printf("%" G_GINT64_FORMAT, value);
}

static gint64
row_int(
	AxisDbResult *result,
	guint         row,
	guint         column
){
	gint64 value = 0;

	(void)axis_db_result_get_int64(result, row, column, &value);
	return value;
}

static gboolean
past(
	gint64        deadline_us,
	GCancellable *cancellable
){
	return g_get_monotonic_time() > deadline_us || g_cancellable_is_cancelled(cancellable);
}

/* ── A folder's entries ─────────────────────────────────────────── */

typedef struct
{
	gchar   *name;	/* the bytes, as the folder has them */
	gchar   *stored;	/* its stored form (axis-library-name.h) */
	gboolean dir;
	gint64   size;
	gint64   mtime_ns;
} Entry;

static void
entry_free(Entry *entry)
{
	g_free(entry->name);
	g_free(entry->stored);
	g_free(entry);
}

static gint
entry_compare(
	gconstpointer a,
	gconstpointer b
){
	const Entry *x = *(const Entry *const *)a;
	const Entry *y = *(const Entry *const *)b;

	return strcmp(x->stored, y->stored);
}

/*
 * The folders (@dirs) or the regular files of @fd, sorted by their stored
 * form; a name that begins with a dot, a link and anything else are left
 * out.  A file's size and time come from fstatat() without following a link,
 * which opens nothing.  At most AXIS_BOOKS_CALIBRE_MAX_ENTRIES are read.
 */
static GPtrArray *
list_dir(
	gint      fd,
	gboolean  dirs,
	gint     *saved_errno
){
	GPtrArray *out = g_ptr_array_new_with_free_func((GDestroyNotify)entry_free);
	gint copy = fcntl(fd, F_DUPFD_CLOEXEC, 0);
	DIR *stream = copy >= 0 ? fdopendir(copy) : NULL;
	struct dirent *ent;
	guint seen = 0;

	*saved_errno = 0;
	if (stream == NULL) {
		*saved_errno = errno;
		if (copy >= 0)
			close(copy);
		return out;
	}
	errno = 0;
	while ((ent = readdir(stream)) != NULL && seen < AXIS_BOOKS_CALIBRE_MAX_ENTRIES) {
		struct stat st;
		gboolean is_dir;
		GString *stored;
		Entry *entry;

		seen++;
		if (ent->d_name[0] == '.')
			continue;
		/* (A name of the folder's kind is all a library's top needs: a
		 * file there, metadata.db among them, is passed by unstated.) */
		if (ent->d_type == DT_LNK || (ent->d_type != DT_UNKNOWN && ent->d_type != DT_DIR && ent->d_type != DT_REG))
			continue;
		if (dirs && ent->d_type == DT_REG)
			continue;
		if (!dirs && ent->d_type == DT_DIR)
			continue;
		memset(&st, 0, sizeof(st));
		if (fstatat(fd, ent->d_name, &st, AT_SYMLINK_NOFOLLOW) != 0)
			continue;
		is_dir = S_ISDIR(st.st_mode);
		if (dirs ? !is_dir : !S_ISREG(st.st_mode))
			continue;
		stored = g_string_new(NULL);
		axis_library_name_encode(stored, ent->d_name, strlen(ent->d_name));
		entry = g_new0(Entry, 1);
		entry->name = g_strdup(ent->d_name);
		entry->stored = g_string_free(stored, FALSE);
		entry->dir = is_dir;
		entry->size = (gint64)st.st_size;
		entry->mtime_ns = (gint64)st.st_mtim.tv_sec * G_GINT64_CONSTANT(1000000000) + st.st_mtim.tv_nsec;
		g_ptr_array_add(out, entry);
		errno = 0;
	}
	if (ent == NULL && errno != 0)
		*saved_errno = errno;
	closedir(stream);
	g_ptr_array_sort(out, entry_compare);
	return out;
}

/* A folder in @parent, open read-only: never through a link, never onto
 * another filesystem (@dev). */
static gint
open_folder(
	gint         parent,
	const gchar *name,
	dev_t        dev
){
	struct stat st;
	gint fd = axis_storage_fs_openat_noatime(parent, name, O_RDONLY | O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC);

	if (fd < 0)
		return -1;
	if (fstat(fd, &st) != 0 || !S_ISDIR(st.st_mode) || st.st_dev != dev) {
		close(fd);
		return -1;
	}
	return fd;
}

/* ── One book folder ────────────────────────────────────────────── */

typedef struct
{
	gboolean            from_opf;
	AxisBookFileState   state;	/* or no_book: has_book FALSE */
	gboolean            has_book;
	gchar              *problem;
	AxisBookFileStored  stored;
	GPtrArray          *isbns;	/* utf8 */
	GPtrArray          *identifiers;	/* scheme, value, ... */
} Read;

static void
read_clear(Read *read)
{
	g_free(read->problem);
	axis_book_file_stored_clear(&read->stored);
	g_clear_pointer(&read->isbns, g_ptr_array_unref);
	g_clear_pointer(&read->identifiers, g_ptr_array_unref);
}

static void
read_from(
	Read               *read,
	const AxisBookFile *file
){
	guint i;

	read->state = file->state;
	read->problem = g_strdup(file->problem);
	axis_book_file_stored(file, &read->stored);
	for (i = 0; file->isbns != NULL && i < file->isbns->len && read->isbns->len < AXIS_BOOK_FILE_MAX_ISBNS; i++) {
		const gchar *isbn = g_ptr_array_index(file->isbns, i);

		if (axis_book_file_isbn13_valid(isbn))
			g_ptr_array_add(read->isbns, g_strdup(isbn));
	}
}

/* The book file read when there is no metadata.opf: EPUB first. */
static const Entry *
book_file_of(
	GPtrArray       *files,
	AxisBookFormat  *format
){
	static const AxisBookFormat order[] = {
		AXIS_BOOK_FORMAT_EPUB, AXIS_BOOK_FORMAT_KEPUB, AXIS_BOOK_FORMAT_AZW3, AXIS_BOOK_FORMAT_AZW,
		AXIS_BOOK_FORMAT_MOBI, AXIS_BOOK_FORMAT_PDF
	};
	guint k;
	guint i;

	for (k = 0; k < G_N_ELEMENTS(order); k++) {
		for (i = 0; i < files->len; i++) {
			const Entry *entry = g_ptr_array_index(files, i);

			if (axis_book_file_format_of_name(entry->name, strlen(entry->name)) == order[k]) {
				*format = order[k];
				return entry;
			}
		}
	}
	return NULL;
}

/* A regular file of @dir, open read-only (no link). */
static gint
open_file(
	gint         dir,
	const gchar *name,
	struct stat *st
){
	gint fd = axis_storage_fs_openat_noatime(dir, name, O_RDONLY | O_NOFOLLOW | O_CLOEXEC | O_NONBLOCK);

	if (fd < 0)
		return -1;
	if (fstat(fd, st) != 0 || !S_ISREG(st->st_mode)) {
		close(fd);
		return -1;
	}
	return fd;
}

/* What a book folder says: its metadata.opf, or else its first book file. */
static void
read_book(
	gint       dir,
	GPtrArray *files,
	Read      *read
){
	const Entry *opf = NULL;
	const Entry *book;
	AxisBookFormat format = AXIS_BOOK_FORMAT_NONE;
	struct stat st;
	guint i;
	gint fd;

	read->isbns = g_ptr_array_new_with_free_func(g_free);
	read->identifiers = g_ptr_array_new_with_free_func(g_free);
	read->has_book = TRUE;
	for (i = 0; i < files->len && opf == NULL; i++) {
		const Entry *entry = g_ptr_array_index(files, i);

		if (strcmp(entry->name, OPF_NAME) == 0)
			opf = entry;
	}
	if (opf != NULL && opf->size > (gint64)AXIS_BOOK_FILE_MAX_XML) {
		/* Refused by its size, unopened. */
		read->from_opf = TRUE;
		read->state = AXIS_BOOK_FILE_UNREADABLE;
		read->problem = g_strdup("its metadata.opf is larger than 1 MiB, the most Axis reads of one");
		return;
	}
	if (opf != NULL) {
		read->from_opf = TRUE;
		fd = open_file(dir, OPF_NAME, &st);
		if (fd < 0) {
			read->state = AXIS_BOOK_FILE_UNREADABLE;
			read->problem = g_strdup("its metadata.opf could not be opened");
			return;
		}
		{
			/* At most one byte more than is read: a longer file is refused
			 * by its length, unread. */
			gsize want = (gsize)MIN((guint64)st.st_size, (guint64)AXIS_BOOK_FILE_MAX_XML + 1);
			g_autofree guint8 *bytes = g_malloc(MAX(want, 1));
			gsize got = 0;

			while (got < want) {
				gssize n = pread(fd, bytes + got, want - got, (off_t)got);

				if (n < 0 && errno == EINTR)
					continue;
				if (n <= 0)
					break;
				got += (gsize)n;
			}
			close(fd);
			if ((guint64)st.st_size > AXIS_BOOK_FILE_MAX_XML)
				got = (gsize)AXIS_BOOK_FILE_MAX_XML + 1;
			{
				g_autoptr(AxisBookFile) file = axis_book_file_read_opf(bytes, got, read->identifiers);

				read_from(read, file);
			}
		}
		return;
	}
	book = book_file_of(files, &format);
	if (book == NULL) {
		read->has_book = FALSE;
		read->problem = g_strdup("the folder holds no metadata.opf and no book file Axis reads");
		return;
	}
	fd = open_file(dir, book->name, &st);
	if (fd < 0) {
		read->state = AXIS_BOOK_FILE_UNREADABLE;
		read->problem = g_strdup("its book file could not be opened");
		return;
	}
	{
		g_autoptr(AxisBookFile) file = axis_book_file_read_fd(format, fd, (guint64)st.st_size);

		read_from(read, file);
	}
	close(fd);
}

/* The id Calibre gives a book folder: "Title (12)". */
static gint64
calibre_id_of(const gchar *name)
{
	gsize n = strlen(name);
	const gchar *open;
	guint64 value = 0;
	g_autofree gchar *digits = NULL;

	if (n < 4 || name[n - 1] != ')')
		return 0;
	open = g_strrstr(name, " (");
	if (open == NULL)
		return 0;
	digits = g_strndup(open + 2, (gsize)(name + n - 1 - (open + 2)));
	if (digits[0] == '\0' || strlen(digits) > 9 ||
	    !g_ascii_string_to_unsigned(digits, 10, 1, G_MAXINT32, &value, NULL))
		return 0;
	return (gint64)value;
}

static gchar *
fingerprint_of(GPtrArray *files)
{
	g_autoptr(GChecksum) sum = g_checksum_new(G_CHECKSUM_MD5);
	guint i;

	for (i = 0; i < files->len; i++) {
		const Entry *entry = g_ptr_array_index(files, i);
		g_autofree gchar *line = g_strdup_printf("%s\n%" G_GINT64_FORMAT "\n%" G_GINT64_FORMAT "\n", entry->stored,
			entry->size, entry->mtime_ns);

		g_checksum_update(sum, (const guchar *)line, (gssize)strlen(line));
	}
	return g_strdup(g_checksum_get_string(sum));
}

static gchar *
json_text(JsonNode *node)
{
	g_autoptr(JsonGenerator) generator = json_generator_new();

	json_generator_set_root(generator, node);
	return json_generator_to_data(generator, NULL);
}

/* Its book files, for the page: their names, formats and sizes. */
static gchar *
files_json(GPtrArray *files)
{
	g_autoptr(JsonBuilder) builder = json_builder_new();
	g_autoptr(JsonNode) root = NULL;
	guint kept = 0;
	guint i;

	json_builder_begin_array(builder);
	for (i = 0; i < files->len && kept < AXIS_BOOKS_CALIBRE_MAX_FILES; i++) {
		const Entry *entry = g_ptr_array_index(files, i);
		AxisBookFormat format = axis_book_file_format_of_name(entry->name, strlen(entry->name));

		if (format == AXIS_BOOK_FORMAT_NONE || strlen(entry->stored) > 1024)
			continue;
		json_builder_begin_object(builder);
		json_builder_set_member_name(builder, "name");
		json_builder_add_string_value(builder, entry->stored);
		json_builder_set_member_name(builder, "format");
		json_builder_add_string_value(builder, axis_book_format_name(format));
		json_builder_set_member_name(builder, "size");
		json_builder_add_int_value(builder, entry->size);
		json_builder_end_object(builder);
		kept++;
	}
	json_builder_end_array(builder);
	root = json_builder_get_root(builder);
	return json_text(root);
}

static gchar *
identifiers_json(const GPtrArray *pairs)
{
	g_autoptr(JsonBuilder) builder = json_builder_new();
	g_autoptr(JsonNode) root = NULL;
	guint i;

	json_builder_begin_object(builder);
	for (i = 0; pairs != NULL && i + 1 < pairs->len; i += 2) {
		json_builder_set_member_name(builder, g_ptr_array_index(pairs, i));
		json_builder_add_string_value(builder, g_ptr_array_index(pairs, i + 1));
	}
	json_builder_end_object(builder);
	root = json_builder_get_root(builder);
	return json_text(root);
}

static gchar *
strings_json(const GPtrArray *strings)
{
	g_autoptr(JsonBuilder) builder = json_builder_new();
	g_autoptr(JsonNode) root = NULL;
	guint i;

	json_builder_begin_array(builder);
	for (i = 0; strings != NULL && i < strings->len; i++)
		json_builder_add_string_value(builder, g_ptr_array_index(strings, i));
	json_builder_end_array(builder);
	root = json_builder_get_root(builder);
	return json_text(root);
}

static const gchar *
state_name(const Read *read)
{
	if (!read->has_book)
		return "no_book";
	switch (read->state) {
	case AXIS_BOOK_FILE_OK:         return "ok";
	case AXIS_BOOK_FILE_LOCKED:     return "locked";
	case AXIS_BOOK_FILE_NOT_FORMAT: return "not_format";
	default:                        return "unreadable";
	}
}

/* A book folder read: its row, waiting to be matched again. */
static gboolean
store_book(
	AxisDbConn   *conn,
	gint64        root_id,
	const gchar  *path,
	const gchar  *folder_name,
	GPtrArray    *files,
	const gchar  *fingerprint,
	const Read   *read,
	GError      **error
){
	g_autofree gchar *root = int_text(root_id);
	gint64 calibre = calibre_id_of(folder_name);
	g_autofree gchar *calibre_text = calibre > 0 ? int_text(calibre) : NULL;
	g_autofree gchar *problem = read->problem != NULL ? g_utf8_make_valid(read->problem, -1) : NULL;
	g_autofree gchar *problem_cut = problem != NULL && problem[0] != '\0' ? g_utf8_substring(problem, 0, 1000) : NULL;
	g_autofree gchar *isbns = strings_json(read->isbns);
	g_autofree gchar *identifiers = identifiers_json(read->identifiers);
	g_autofree gchar *file_list = files_json(files);
	g_autofree gchar *title_key = axis_books_title_key(read->stored.title);
	g_autofree gchar *author_key = axis_books_author_key(read->stored.authors);
	const gchar *params[16];

	params[0] = root;
	params[1] = path;
	params[2] = calibre_text;
	params[3] = read->from_opf ? "true" : "false";
	params[4] = state_name(read);
	params[5] = read->has_book && read->state == AXIS_BOOK_FILE_OK ? NULL : problem_cut;
	params[6] = read->stored.title;
	params[7] = read->stored.authors;
	params[8] = read->stored.language;
	params[9] = read->isbns->len > 0 ? g_ptr_array_index(read->isbns, 0) : NULL;
	params[10] = isbns;
	params[11] = identifiers;
	params[12] = file_list;
	params[13] = title_key != NULL && strlen(title_key) <= 1000 ? title_key : NULL;
	params[14] = author_key != NULL && strlen(author_key) <= 1000 ? author_key : NULL;
	params[15] = fingerprint;
	return axis_db_conn_exec(conn, "INSERT INTO book_calibre_book (root_id, path, calibre_id, from_opf, state, problem,"
		" said_title, said_authors, said_language, said_isbn, isbns, identifiers, files, title_key, author_key,"
		" fingerprint) VALUES ($1::bigint, $2, $3::integer, $4::boolean, $5, $6, $7, $8, $9, $10,"
		" ARRAY(SELECT jsonb_array_elements_text($11::jsonb)), $12::jsonb, $13::jsonb, $14, $15, $16)"
		" ON CONFLICT (root_id, path) DO UPDATE SET calibre_id = EXCLUDED.calibre_id, from_opf = EXCLUDED.from_opf,"
		" state = EXCLUDED.state, problem = EXCLUDED.problem, said_title = EXCLUDED.said_title,"
		" said_authors = EXCLUDED.said_authors, said_language = EXCLUDED.said_language,"
		" said_isbn = EXCLUDED.said_isbn, isbns = EXCLUDED.isbns, identifiers = EXCLUDED.identifiers,"
		" files = EXCLUDED.files, title_key = EXCLUDED.title_key, author_key = EXCLUDED.author_key,"
		" fingerprint = EXCLUDED.fingerprint, title_id = NULL, matched_how = NULL, match_state = 'pending',"
		" match_text = NULL, retry_at = NULL, tries = 0, seen_at = now(), read_at = now()", 16, params, NULL, error);
}

/* ── One library ────────────────────────────────────────────────── */

typedef struct
{
	gint64  root_id;
	gint64  volume_id;
	gchar  *rel_path;
	gchar  *name;
	gchar  *cursor;
	gboolean going_on;	/* a read began before this run */
	gint64  folders;	/* book folders seen by this read so far */
} Library;

static void
library_clear(Library *lib)
{
	g_free(lib->rel_path);
	g_free(lib->name);
	g_free(lib->cursor);
}

static gboolean
set_problem(
	AxisBooks    *self,
	gint64        root_id,
	const gchar  *text,
	GError      **error
){
	g_autofree gchar *root = int_text(root_id);
	g_autofree gchar *cut = g_utf8_substring(text, 0, 1000);
	const gchar *params[2];

	params[0] = root;
	params[1] = cut;
	return axis_db_pool_exec(self->pool, "UPDATE book_calibre_library SET problem = $2,"
		" retry_at = now() + interval '1 hour' WHERE root_id = $1::bigint", 2, params, NULL, error);
}

/* One author folder: its book folders read, or seen unchanged. */
static gboolean
read_author(
	AxisBooks               *self,
	AxisDbConn              *conn,
	Library                 *lib,
	gint                     top,
	dev_t                    dev,
	const Entry             *author,
	gint64                   deadline_us,
	GCancellable            *cancellable,
	AxisBooksCalibreReport  *report,
	gboolean                *done,
	GError                 **error
){
	g_autoptr(GPtrArray) books = NULL;
	g_autoptr(AxisDbResult) known = NULL;
	g_autoptr(GHashTable) prints = g_hash_table_new(g_str_hash, g_str_equal);
	g_autoptr(JsonBuilder) unchanged = json_builder_new();
	g_autoptr(JsonNode) unchanged_root = NULL;
	g_autofree gchar *root = int_text(lib->root_id);
	g_autofree gchar *unchanged_text = NULL;
	const gchar *params[2];
	gint saved = 0;
	guint n_unchanged = 0;
	guint i;
	gint fd;

	*done = FALSE;
	fd = open_folder(top, author->name, dev);
	if (fd < 0) {
		/* Gone meanwhile, a link, or another filesystem: passed by. */
		*done = TRUE;
		return TRUE;
	}
	books = list_dir(fd, TRUE, &saved);
	params[0] = root;
	params[1] = author->stored;
	if (!axis_db_conn_exec(conn, "SELECT path, fingerprint FROM book_calibre_book WHERE root_id = $1::bigint"
	        " AND starts_with(path, $2 || '/')", 2, params, &known, error)) {
		close(fd);
		return FALSE;
	}
	for (i = 0; i < axis_db_result_get_n_rows(known); i++)
		g_hash_table_insert(prints, (gpointer)axis_db_result_get_text(known, i, 0),
			(gpointer)axis_db_result_get_text(known, i, 1));
	json_builder_begin_array(unchanged);
	for (i = 0; i < books->len; i++) {
		const Entry *book = g_ptr_array_index(books, i);
		g_autofree gchar *path = g_strdup_printf("%s/%s", author->stored, book->stored);
		g_autoptr(GPtrArray) files = NULL;
		g_autofree gchar *print = NULL;
		const gchar *was;
		Read read;
		gint book_fd;
		gint file_errno = 0;

		if (past(deadline_us, cancellable))
			break;
		if (lib->folders >= AXIS_BOOKS_CALIBRE_MAX_FOLDERS)
			break;
		if (strlen(path) > PATH_MAX_BYTES)
			continue;
		book_fd = open_folder(fd, book->name, dev);
		if (book_fd < 0)
			continue;
		lib->folders++;
		files = list_dir(book_fd, FALSE, &file_errno);
		print = fingerprint_of(files);
		was = g_hash_table_lookup(prints, path);
		if (was != NULL && strcmp(was, print) == 0) {
			json_builder_add_string_value(unchanged, path);
			n_unchanged++;
			report->unchanged++;
			close(book_fd);
			continue;
		}
		memset(&read, 0, sizeof(read));
		read_book(book_fd, files, &read);
		close(book_fd);
		if (!store_book(conn, lib->root_id, path, book->name, files, print, &read, error)) {
			read_clear(&read);
			close(fd);
			return FALSE;
		}
		read_clear(&read);
		report->read++;
	}
	close(fd);
	json_builder_end_array(unchanged);
	unchanged_root = json_builder_get_root(unchanged);
	unchanged_text = json_text(unchanged_root);
	if (n_unchanged > 0) {
		params[1] = unchanged_text;
		if (!axis_db_conn_exec(conn, "UPDATE book_calibre_book SET seen_at = now() WHERE root_id = $1::bigint"
		        " AND path IN (SELECT jsonb_array_elements_text($2::jsonb))", 2, params, NULL, error))
			return FALSE;
	}
	*done = i >= books->len;
	(void)self;
	return TRUE;
}

/* A run's part of a library's read; *@finished when the read is over. */
static gboolean
read_library(
	AxisBooks               *self,
	Library                 *lib,
	gint64                   deadline_us,
	GCancellable            *cancellable,
	AxisBooksCalibreReport  *report,
	GError                 **error
){
	g_autoptr(GError) local = NULL;
	g_autoptr(GPtrArray) authors = NULL;
	g_autoptr(AxisDbResult) counted = NULL;
	g_autofree gchar *root = int_text(lib->root_id);
	AxisVolumeGuard *guard;
	AxisStorageOpenStatus status;
	const gchar *params[3];
	struct stat st;
	AxisDbConn *conn;
	gboolean ok = TRUE;
	gboolean finished = TRUE;
	gint saved = 0;
	gint top = -1;
	guint i;

	params[0] = root;
	if (!lib->going_on) {
		if (!axis_db_pool_exec(self->pool, "UPDATE book_calibre_library SET started_at = now(), cursor = NULL"
		        " WHERE root_id = $1::bigint", 1, params, NULL, error))
			return FALSE;
		g_clear_pointer(&lib->cursor, g_free);
	}
	guard = axis_volume_guard_acquire(self->storage, lib->volume_id, AXIS_VOLUME_INTENT_READ, &local);
	if (guard == NULL)
		return set_problem(self, lib->root_id, "Its disk is not online: the read waits for it.", error);
	status = axis_storage_open_dir_beneath(axis_volume_guard_get_fd(guard), lib->rel_path, "", &top, &saved);
	if (status != AXIS_STORAGE_OPEN_OK || fstat(top, &st) != 0) {
		g_autofree gchar *text = g_strdup_printf("Axis could not open the library: %s.",
			status != AXIS_STORAGE_OPEN_OK ? axis_storage_open_status_describe(status) : g_strerror(errno));

		if (top >= 0)
			close(top);
		axis_volume_guard_release(guard);
		return set_problem(self, lib->root_id, text, error);
	}
	report->libraries++;
	conn = axis_db_pool_acquire(self->pool, error);
	if (conn == NULL) {
		close(top);
		axis_volume_guard_release(guard);
		return FALSE;
	}
	/* The book folders this read saw before this run, for the bound. */
	ok = axis_db_conn_exec(conn, "SELECT count(*) FROM book_calibre_book c JOIN book_calibre_library l"
		" ON l.root_id = c.root_id WHERE c.root_id = $1::bigint AND c.seen_at >= l.started_at", 1, params, &counted,
		error);
	if (ok)
		lib->folders = row_int(counted, 0, 0);
	authors = list_dir(top, TRUE, &saved);
	for (i = 0; ok && i < authors->len; i++) {
		const Entry *author = g_ptr_array_index(authors, i);
		gboolean done = FALSE;

		if (lib->cursor != NULL && strcmp(author->stored, lib->cursor) <= 0)
			continue;
		if (strlen(author->stored) > 1024)
			continue;
		/* (The bound reached: the read is over, cut.) */
		if (lib->folders >= AXIS_BOOKS_CALIBRE_MAX_FOLDERS)
			break;
		if (past(deadline_us, cancellable)) {
			finished = FALSE;
			break;
		}
		ok = read_author(self, conn, lib, top, st.st_dev, author, deadline_us, cancellable, report, &done, error);
		if (!ok)
			break;
		if (!done) {
			finished = lib->folders >= AXIS_BOOKS_CALIBRE_MAX_FOLDERS;
			break;
		}
		params[1] = author->stored;
		ok = axis_db_conn_exec(conn, "UPDATE book_calibre_library SET cursor = $2 WHERE root_id = $1::bigint", 2,
			params, NULL, error);
	}
	close(top);
	if (!axis_volume_guard_check(guard, NULL))
		finished = FALSE;
	axis_volume_guard_release(guard);
	if (ok && finished) {
		g_autoptr(AxisDbResult) gone = NULL;
		g_autoptr(AxisDbResult) total = NULL;
		g_autofree gchar *text = NULL;
		gboolean cut = lib->folders >= AXIS_BOOKS_CALIBRE_MAX_FOLDERS;

		/* A book folder this read did not see is gone; with the bound
		 * reached, what was not looked at is not said to be gone. */
		ok = (cut || axis_db_conn_exec(conn, "DELETE FROM book_calibre_book c USING book_calibre_library l"
			" WHERE c.root_id = $1::bigint AND l.root_id = c.root_id AND c.seen_at < l.started_at RETURNING c.id", 1,
			params, &gone, error)) &&
			axis_db_conn_exec(conn, "SELECT count(*) FROM book_calibre_book WHERE root_id = $1::bigint", 1, params,
				&total, error);
		if (ok) {
			guint n_gone = gone != NULL ? axis_db_result_get_n_rows(gone) : 0;

			report->gone += n_gone;
			text = g_strdup_printf("Read %" G_GINT64_FORMAT " book %s%s; %u no longer there.", row_int(total, 0, 0),
				row_int(total, 0, 0) == 1 ? "folder" : "folders", cut ? ", the most Axis reads of a library" : "",
				n_gone);
			params[1] = text;
			params[2] = cut ? "The library has more than 100,000 book folders: Axis read the first 100,000 by their "
				"authors' names." : NULL;
			ok = axis_db_conn_exec(conn, "UPDATE book_calibre_library SET read_at = now(), read_text = $2,"
				" problem = $3, retry_at = NULL, cursor = NULL, started_at = NULL WHERE root_id = $1::bigint", 3, params,
				NULL, error);
		}
	} else if (ok) {
		ok = axis_db_conn_exec(conn, "UPDATE book_calibre_library SET problem = NULL, retry_at = NULL"
			" WHERE root_id = $1::bigint", 1, params, NULL, error);
	}
	axis_db_pool_release(self->pool, conn);
	return ok;
}

/* ── Matching ───────────────────────────────────────────────────── */

static GPtrArray *
identifiers_from(const gchar *json)
{
	g_autoptr(JsonParser) parser = json_parser_new();
	GPtrArray *pairs = g_ptr_array_new_with_free_func(g_free);
	JsonObject *object;
	GList *members;
	GList *l;

	if (json == NULL || !json_parser_load_from_data(parser, json, -1, NULL) ||
	    !JSON_NODE_HOLDS_OBJECT(json_parser_get_root(parser)))
		return pairs;
	object = json_node_get_object(json_parser_get_root(parser));
	members = json_object_get_members(object);
	for (l = members; l != NULL && pairs->len < 2 * AXIS_BOOK_FILE_MAX_IDENTIFIERS; l = l->next) {
		JsonNode *value = json_object_get_member(object, l->data);

		if (value == NULL || !JSON_NODE_HOLDS_VALUE(value) || json_node_get_value_type(value) != G_TYPE_STRING)
			continue;
		g_ptr_array_add(pairs, g_strdup(l->data));
		g_ptr_array_add(pairs, g_strdup(json_node_get_string(value)));
	}
	g_list_free(members);
	return pairs;
}

static const gchar *
how_name(AxisBooksMatchHow how)
{
	return how == AXIS_BOOKS_BY_ISBN ? "isbn" : how == AXIS_BOOKS_BY_IDENTIFIER ? "identifier" : "title";
}

static const gchar *
how_words(const gchar *how)
{
	return g_strcmp0(how, "isbn") == 0 ? "by its ISBN" : g_strcmp0(how, "identifier") == 0 ?
		"by an identifier it gives" : "by its title and authors";
}

/* A book matched: its managed book's history, and a hand-over that the
 * library's application took, confirmed. */
static gboolean
matched_effects(
	AxisDbConn              *conn,
	gint64                   root_id,
	const gchar             *library,
	const gchar             *path,
	gint64                   title_id,
	const gchar             *how,
	AxisBooksCalibreReport  *report,
	GError                 **error
){
	g_autoptr(AxisDbResult) book = NULL;
	g_autoptr(AxisDbResult) confirmed = NULL;
	g_autofree gchar *title = int_text(title_id);
	g_autofree gchar *root = int_text(root_id);
	g_autofree gchar *shown = axis_library_name_display(path);
	g_autofree gchar *label = NULL;
	const gchar *params[2];
	guint i;

	params[0] = title;
	params[1] = root;
	if (!axis_db_conn_exec(conn, "SELECT b.id FROM book b WHERE b.title_id = $1::bigint AND NOT EXISTS"
	        " (SELECT 1 FROM book_event e WHERE e.book_id = b.id AND e.kind = 'in_calibre')", 1, params, &book, error) ||
	    !axis_db_conn_exec(conn, "UPDATE book_handover h SET found_at = now() FROM book b, book_ingest_calibre ic"
	        " WHERE b.title_id = $1::bigint AND h.book_id = b.id AND h.state = 'taken' AND h.found_at IS NULL"
	        " AND ic.ingest_root_id = h.root_id AND ic.calibre_root_id = $2::bigint"
	        " RETURNING b.id, h.folder_name, h.name", 2, params, &confirmed, error))
		return FALSE;
	if (axis_db_result_get_n_rows(book) == 0 && axis_db_result_get_n_rows(confirmed) == 0)
		return TRUE;
	label = axis_books_label_of(conn, title_id, error);
	if (label == NULL)
		return FALSE;
	if (axis_db_result_get_n_rows(book) == 1) {
		g_autofree gchar *text = g_strdup_printf("Found in the Calibre library %s, at %s, %s: it is In library there, "
			"so Axis does not search for it or hand it over.", library, shown, how_words(how));

		if (!axis_books_store_event(conn, row_int(book, 0, 0), title_id, label, "in_calibre", text, NULL, 0, 0, error))
			return FALSE;
	}
	for (i = 0; i < axis_db_result_get_n_rows(confirmed); i++) {
		g_autofree gchar *name = axis_library_name_display(axis_db_result_get_text(confirmed, i, 2));
		g_autofree gchar *text = g_strdup_printf("The library application imported the file handed to %s as %s: it is "
			"in the Calibre library %s, at %s.", axis_db_result_get_text(confirmed, i, 1), name, library, shown);

		if (!axis_books_store_event(conn, row_int(confirmed, i, 0), title_id, label, "handover_imported", text, NULL, 0,
		        0, error))
			return FALSE;
		report->confirmed++;
	}
	return TRUE;
}

static gboolean
match_one(
	AxisBooks                  *self,
	AxisDbConn                 *conn,
	const AxisMetaProviderInfo *provider,
	AxisDbResult               *rows,
	guint                       row,
	AxisBooksCalibreReport     *report,
	GError                    **error
){
	g_autoptr(GPtrArray) identifiers = identifiers_from(axis_db_result_get_text(rows, row, 7));
	g_autoptr(GArray) fit = g_array_new(FALSE, FALSE, sizeof(gint64));
	g_autofree gchar *id = int_text(row_int(rows, row, 0));
	g_autofree gchar *title_text = NULL;
	g_autofree gchar *text = NULL;
	g_autofree gchar *wait = NULL;
	g_autofree gchar *tries_text = NULL;
	const gchar *state;
	const gchar *how = NULL;
	const gchar *params[6];
	AxisBooksSaid said;
	AxisBooksFound found = AXIS_BOOKS_FOUND_NONE;
	AxisBooksMatchHow by = AXIS_BOOKS_BY_NONE;
	gint64 title_id = 0;
	gint64 tries = row_int(rows, row, 8);
	gboolean ok;

	memset(&said, 0, sizeof(said));
	said.title = axis_db_result_get_text(rows, row, 4);
	said.authors = axis_db_result_get_text(rows, row, 5);
	said.isbn = axis_db_result_get_text(rows, row, 6);
	said.identifiers = identifiers;
	said.use_folders = FALSE;
	if (g_strcmp0(axis_db_result_get_text(rows, row, 9), "no_book") != 0 &&
	    (said.title != NULL || said.isbn != NULL || identifiers->len > 0) &&
	    !axis_books_match(self, conn, provider, &said, &title_id, fit, &found, &by, error))
		return FALSE;
	switch (found) {
	case AXIS_BOOKS_FOUND_ONE:
		state = "matched";
		how = how_name(by);
		title_text = int_text(title_id);
		text = g_strdup_printf("Matched %s.", how_words(how));
		break;
	case AXIS_BOOKS_FOUND_SEVERAL:
		state = "unsure";
		text = g_strdup_printf("%u books fit its title and authors: Axis does not guess.", fit->len);
		break;
	case AXIS_BOOKS_FOUND_ISBN_DIFFERS:
		state = "unsure";
		text = g_strdup("Its ISBN is an edition of another book than its title says: Axis does not guess.");
		break;
	case AXIS_BOOKS_FOUND_NO_ANSWER:
		state = "waiting";
		text = g_strdup("The books provider did not answer: Axis tries again later.");
		tries = MIN(tries + 1, 30);
		wait = g_strdup_printf("%d", (gint)MIN((gint64)RETRY_FIRST_S << MIN(tries - 1, 10), (gint64)RETRY_MAX_S));
		break;
	default:
		state = "none";
		text = g_strdup(said.title == NULL && said.isbn == NULL ? "It says nothing of its title or ISBN." :
			"No book that the provider knows fits what it says.");
		break;
	}
	tries_text = g_strdup_printf("%" G_GINT64_FORMAT, tries);
	params[0] = id;
	params[1] = state;
	params[2] = title_text;
	params[3] = how;
	params[4] = text;
	params[5] = wait;
	ok = axis_db_conn_begin(conn, error);
	if (ok) {
		const gchar *p[7];

		p[0] = params[0];
		p[1] = params[1];
		p[2] = params[2];
		p[3] = params[3];
		p[4] = params[4];
		p[5] = params[5];
		p[6] = tries_text;
		ok = axis_db_conn_exec(conn, "UPDATE book_calibre_book SET match_state = $2, title_id = $3::bigint,"
			" matched_how = $4, match_text = $5, retry_at = CASE WHEN $6::integer IS NULL THEN NULL"
			" ELSE now() + make_interval(secs => $6::integer) END, tries = $7::smallint WHERE id = $1::bigint", 7, p,
			NULL, error);
	}
	if (ok && found == AXIS_BOOKS_FOUND_ONE) {
		report->matched++;
		ok = matched_effects(conn, row_int(rows, row, 1), axis_db_result_get_text(rows, row, 2),
			axis_db_result_get_text(rows, row, 3), title_id, how, report, error);
	}
	ok = ok && axis_db_conn_commit(conn, error);
	if (!ok)
		axis_db_conn_rollback(conn, NULL);
	return ok;
}

static gboolean
match_waiting(
	AxisBooks               *self,
	gint64                   deadline_us,
	GCancellable            *cancellable,
	AxisBooksCalibreReport  *report,
	GError                 **error
){
	g_autoptr(AxisDbResult) rows = NULL;
	const AxisMetaProviderInfo *provider = axis_books_provider(self);
	AxisDbConn *conn;
	gboolean ok = TRUE;
	guint i;

	if (!axis_db_pool_exec(self->pool, "SELECT c.id, c.root_id, r.name, c.path, c.said_title, c.said_authors,"
	        " c.said_isbn, c.identifiers::text, c.tries, c.state FROM book_calibre_book c"
	        " JOIN library_root r ON r.id = c.root_id WHERE r.mode = 'calibre'"
	        " AND (c.match_state = 'pending' OR (c.match_state = 'waiting' AND c.retry_at <= now()))"
	        " ORDER BY c.match_state = 'waiting', c.id LIMIT " G_STRINGIFY(AXIS_BOOKS_CALIBRE_MATCHES), 0, NULL, &rows,
	        error))
		return FALSE;
	if (axis_db_result_get_n_rows(rows) == 0)
		return TRUE;
	conn = axis_db_pool_acquire(self->pool, error);
	if (conn == NULL)
		return FALSE;
	for (i = 0; ok && i < axis_db_result_get_n_rows(rows); i++) {
		if (past(deadline_us, cancellable))
			break;
		ok = match_one(self, conn, provider, rows, i, report, error);
	}
	axis_db_pool_release(self->pool, conn);
	return ok;
}

/* ── The run ────────────────────────────────────────────────────── */

gboolean
axis_books_calibre_run(
	AxisBooks               *self,
	GCancellable            *cancellable,
	AxisBooksCalibreReport  *report,
	GError                 **error
){
	g_autoptr(AxisDbResult) due = NULL;
	g_autoptr(AxisDbResult) count = NULL;
	gint64 deadline_us = g_get_monotonic_time() + (gint64)AXIS_BOOKS_CALIBRE_BUDGET_S * G_USEC_PER_SEC;
	guint i;

	memset(report, 0, sizeof(*report));
	if (!axis_db_pool_exec(self->pool, "INSERT INTO book_calibre_library (root_id) SELECT id FROM library_root"
	        " WHERE media_type = 'books' AND mode = 'calibre' ON CONFLICT (root_id) DO NOTHING", 0, NULL, NULL, error) ||
	    !axis_db_pool_exec(self->pool, "SELECT count(*) FROM library_root WHERE media_type = 'books'"
	        " AND mode = 'calibre'", 0, NULL, &count, error))
		return FALSE;
	g_atomic_int_set(&self->calibre_libraries, (gint)MIN(row_int(count, 0, 0), 1000));
	/* Due: a read that goes on, one asked for, none for a day; not while
	 * a problem waits its hour. */
	if (!axis_db_pool_exec(self->pool, "SELECT r.id, r.volume_id, r.rel_path, r.name, l.cursor, l.started_at IS NOT NULL"
	        " FROM library_root r JOIN book_calibre_library l ON l.root_id = r.id"
	        " WHERE r.media_type = 'books' AND r.mode = 'calibre' AND (l.retry_at IS NULL OR l.retry_at <= now()"
	        "  OR l.asked_at > l.retry_at - interval '1 hour')"
	        " AND (l.started_at IS NOT NULL OR l.read_at IS NULL OR l.read_at < now() - interval '1 day'"
	        "  OR l.asked_at > l.read_at) ORDER BY l.asked_at DESC NULLS LAST, r.id", 0, NULL, &due, error))
		return FALSE;
	for (i = 0; i < axis_db_result_get_n_rows(due); i++) {
		Library lib;
		gboolean ok;

		if (past(deadline_us, cancellable))
			break;
		memset(&lib, 0, sizeof(lib));
		lib.root_id = row_int(due, i, 0);
		lib.volume_id = row_int(due, i, 1);
		lib.rel_path = g_strdup(axis_db_result_get_text(due, i, 2));
		lib.name = g_strdup(axis_db_result_get_text(due, i, 3));
		lib.cursor = g_strdup(axis_db_result_get_text(due, i, 4));
		(void)axis_db_result_get_boolean(due, i, 5, &lib.going_on);
		ok = read_library(self, &lib, deadline_us, cancellable, report, error);
		library_clear(&lib);
		if (!ok)
			return FALSE;
	}
	if (!match_waiting(self, deadline_us, cancellable, report, error))
		return FALSE;
	return axis_db_pool_exec(self->pool, "UPDATE book_calibre_library l SET books = c.books, matched = c.matched,"
		" pending = c.pending FROM (SELECT r.id, count(b.id) AS books,"
		"  count(b.id) FILTER (WHERE b.match_state = 'matched') AS matched,"
		"  count(b.id) FILTER (WHERE b.match_state IN ('pending', 'waiting')) AS pending"
		"  FROM library_root r LEFT JOIN book_calibre_book b ON b.root_id = r.id WHERE r.mode = 'calibre'"
		"  GROUP BY r.id) c WHERE l.root_id = c.id", 0, NULL, NULL, error);
}

/* ── A person's word ────────────────────────────────────────────── */

static gboolean
refuse(
	GError      **error,
	gint          code,
	const gchar  *text
){
	g_set_error_literal(error, AXIS_BOOKS_ERROR, code, text);
	return FALSE;
}

gboolean
axis_books_calibre_ask(
	AxisBooks    *self,
	gint64        root_id,
	const gchar  *user,
	GError      **error
){
	g_autoptr(AxisDbResult) result = NULL;
	g_autoptr(JsonObject) payload = json_object_new();
	g_autofree gchar *root = int_text(root_id);
	g_autofree gchar *by = user != NULL && g_utf8_validate(user, -1, NULL) ? g_utf8_substring(user, 0, 200) : NULL;
	const gchar *params[2];
	AxisJobSpec spec;
	AxisDbConn *conn;
	gboolean made = FALSE;
	gboolean ok;

	params[0] = root;
	params[1] = by != NULL && by[0] != '\0' ? by : NULL;
	conn = axis_db_pool_acquire(self->pool, error);
	if (conn == NULL)
		return FALSE;
	ok = axis_db_conn_begin(conn, error) &&
		axis_db_conn_exec(conn, "INSERT INTO book_calibre_library (root_id, asked_at, asked_by)"
			" SELECT id, now(), $2 FROM library_root WHERE id = $1::bigint AND media_type = 'books' AND mode = 'calibre'"
			" ON CONFLICT (root_id) DO UPDATE SET asked_at = now(), asked_by = EXCLUDED.asked_by RETURNING root_id", 2,
			params, &result, error);
	if (ok && axis_db_result_get_n_rows(result) == 0)
		ok = refuse(error, AXIS_BOOKS_ERROR_NOT_FOUND, "there is no such Calibre library");
	if (ok) {
		memset(&spec, 0, sizeof(spec));
		spec.kind = AXIS_BOOKS_CALIBRE_KIND;
		spec.queue = AXIS_JOB_MAINTENANCE_QUEUE;
		spec.payload = payload;
		spec.priority = 10;
		spec.dedupe_key = AXIS_BOOKS_CALIBRE_KIND ":asked";
		spec.max_attempts = 1;
		ok = axis_job_enqueue(conn, &spec, NULL, &made, error) && axis_db_conn_commit(conn, error);
	}
	if (!ok)
		axis_db_conn_rollback(conn, NULL);
	axis_db_pool_release(self->pool, conn);
	return ok;
}

gboolean
axis_books_calibre_set_ingest(
	AxisBooks    *self,
	gint64        ingest_id,
	gint64        calibre_id,
	const gchar  *user,
	GError      **error
){
	g_autoptr(AxisDbResult) result = NULL;
	g_autofree gchar *ingest = int_text(ingest_id);
	g_autofree gchar *calibre = int_text(calibre_id);
	g_autofree gchar *by = user != NULL && g_utf8_validate(user, -1, NULL) ? g_utf8_substring(user, 0, 200) : NULL;
	const gchar *params[3];
	AxisDbConn *conn;
	gboolean ok;

	params[0] = ingest;
	params[1] = calibre;
	params[2] = by != NULL && by[0] != '\0' ? by : NULL;
	conn = axis_db_pool_acquire(self->pool, error);
	if (conn == NULL)
		return FALSE;
	/* Both rows held while the choice is written: a change of kind waits. */
	ok = axis_db_conn_begin(conn, error) &&
		axis_db_conn_exec(conn, "SELECT (SELECT mode FROM library_root WHERE id = $1::bigint AND media_type = 'books'"
			" FOR SHARE), (SELECT mode FROM library_root WHERE id = $2::bigint AND media_type = 'books' FOR SHARE)", 2,
			params, &result, error);
	if (ok && g_strcmp0(axis_db_result_get_text(result, 0, 0), "handover") != 0)
		ok = refuse(error, AXIS_BOOKS_ERROR_NOT_FOUND, "there is no such ingest folder");
	else if (ok && calibre_id > 0 && g_strcmp0(axis_db_result_get_text(result, 0, 1), "calibre") != 0)
		ok = refuse(error, AXIS_BOOKS_ERROR_INVALID, "that is not a Calibre library");
	if (ok && calibre_id <= 0)
		ok = axis_db_conn_exec(conn, "DELETE FROM book_ingest_calibre WHERE ingest_root_id = $1::bigint", 1, params,
			NULL, error);
	else if (ok)
		ok = axis_db_conn_exec(conn, "INSERT INTO book_ingest_calibre (ingest_root_id, calibre_root_id, set_by)"
			" VALUES ($1::bigint, $2::bigint, $3) ON CONFLICT (ingest_root_id) DO UPDATE SET"
			" calibre_root_id = EXCLUDED.calibre_root_id, set_by = EXCLUDED.set_by, set_at = now()", 3, params, NULL,
			error);
	ok = ok && axis_db_conn_commit(conn, error);
	if (!ok)
		axis_db_conn_rollback(conn, NULL);
	axis_db_pool_release(self->pool, conn);
	return ok;
}

gboolean
axis_books_calibre_listed(AxisBooks *self)
{
	/* Not known yet: listed, so that the page is never out of reach. */
	return g_atomic_int_get(&self->calibre_libraries) != 0;
}
