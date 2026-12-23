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
 * which opens nothing.  At most AXIS_BOOKS_CALIBRE_MAX_ENTRIES are read:
 * *@cut when the folder holds more.  *@saved_errno: why the folder, or one
 * of its entries, could not be listed (0: all of it was).
 */
static GPtrArray *
list_dir(
	gint      fd,
	gboolean  dirs,
	gint     *saved_errno,
	gboolean *cut
){
	GPtrArray *out = g_ptr_array_new_with_free_func((GDestroyNotify)entry_free);
	gint copy = fcntl(fd, F_DUPFD_CLOEXEC, 0);
	DIR *stream = copy >= 0 ? fdopendir(copy) : NULL;
	struct dirent *ent;
	guint seen = 0;

	*saved_errno = 0;
	if (cut != NULL)
		*cut = FALSE;
	if (stream == NULL) {
		*saved_errno = errno != 0 ? errno : EIO;
		if (copy >= 0)
			close(copy);
		return out;
	}
	for (;;) {
		struct stat st;
		gboolean is_dir;
		GString *stored;
		Entry *entry;

		errno = 0;
		ent = readdir(stream);
		if (ent == NULL) {
			if (errno != 0)
				*saved_errno = errno;
			break;
		}
		if (seen >= AXIS_BOOKS_CALIBRE_MAX_ENTRIES) {
			if (cut != NULL)
				*cut = TRUE;
			break;
		}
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
		if (fstatat(fd, ent->d_name, &st, AT_SYMLINK_NOFOLLOW) != 0) {
			/* (Gone meanwhile: passed by; anything else is a folder Axis
			 * did not see whole.) */
			if (errno != ENOENT)
				*saved_errno = errno;
			continue;
		}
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
	}
	closedir(stream);
	g_ptr_array_sort(out, entry_compare);
	return out;
}

/* A folder in @parent, open read-only: never through a link, never onto
 * another filesystem (@dev).  -1 with *@missed 0 for a folder passed by
 * (gone meanwhile, a link, not a folder, another filesystem); with
 * *@missed an errno for one that is there and could not be opened. */
static gint
open_folder(
	gint         parent,
	const gchar *name,
	dev_t        dev,
	gint        *missed
){
	struct stat st;
	gint fd = axis_storage_fs_openat_noatime(parent, name, O_RDONLY | O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC);

	*missed = 0;
	if (fd < 0) {
		if (errno != ENOENT && errno != ELOOP && errno != ENOTDIR)
			*missed = errno != 0 ? errno : EIO;
		return -1;
	}
	if (fstat(fd, &st) != 0) {
		*missed = errno != 0 ? errno : EIO;
		close(fd);
		return -1;
	}
	if (!S_ISDIR(st.st_mode) || st.st_dev != dev) {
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

/* The newest modification time of @files' book files, in microseconds
 * since 1970 (0: none). */
static gint64
newest_book_file(GPtrArray *files)
{
	gint64 newest = 0;
	guint i;

	for (i = 0; i < files->len; i++) {
		const Entry *entry = g_ptr_array_index(files, i);

		if (axis_book_file_format_of_name(entry->name, strlen(entry->name)) != AXIS_BOOK_FORMAT_NONE)
			newest = MAX(newest, entry->mtime_ns / 1000);
	}
	return newest;
}

/*
 * A book folder read: its row, waiting to be matched again.  A match is
 * kept until the folder is matched again (rematch); a person's choice is
 * kept as it is.  grown_at: when Axis saw it gain a book file it did not
 * have, or first saw it (during a library's first read, the newest time of
 * its book files, for a folder that was there before).  *@chosen_grown: a
 * folder that a person matched gained a book file (its hand-overs are
 * looked at); *@row_id and *@title_id say which.
 */
static gboolean
store_book(
	AxisDbConn   *conn,
	gint64        root_id,
	const gchar  *path,
	const gchar  *folder_name,
	GPtrArray    *files,
	const gchar  *fingerprint,
	const Read   *read,
	gboolean      first_read,
	gint64       *row_id,
	gint64       *title_id,
	gboolean     *chosen_grown,
	GError      **error
){
	g_autoptr(AxisDbResult) stored = NULL;
	g_autofree gchar *cleaned = axis_books_clean_title(read->stored.title, read->stored.authors);
	/* (A file's own title: without a note of its edition.) */
	g_autofree gchar *bare = axis_books_bare_title(cleaned);
	g_autofree gchar *subtitle_key = axis_books_subtitle_key(bare);
	g_autofree gchar *newest = first_read && newest_book_file(files) > 0 ?
		g_strdup_printf("%" G_GINT64_FORMAT, newest_book_file(files)) : NULL;
	g_autofree gchar *root = int_text(root_id);
	gint64 calibre = calibre_id_of(folder_name);
	g_autofree gchar *calibre_text = calibre > 0 ? int_text(calibre) : NULL;
	g_autofree gchar *problem = read->problem != NULL ? g_utf8_make_valid(read->problem, -1) : NULL;
	g_autofree gchar *problem_cut = problem != NULL && problem[0] != '\0' ? axis_books_cut_text(problem, 1000) : NULL;
	g_autofree gchar *isbns = strings_json(read->isbns);
	g_autofree gchar *identifiers = identifiers_json(read->identifiers);
	g_autofree gchar *file_list = files_json(files);
	g_autofree gchar *title_key = axis_books_title_key(bare);
	g_autofree gchar *author_key = axis_books_author_key(read->stored.authors);
	gboolean title_kept = title_key != NULL && strlen(title_key) <= 1000;
	const gchar *params[18];

	*row_id = 0;
	*title_id = 0;
	*chosen_grown = FALSE;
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
	params[13] = title_kept ? title_key : NULL;
	params[14] = author_key != NULL && strlen(author_key) <= 1000 ? author_key : NULL;
	params[15] = fingerprint;
	params[16] = title_kept && subtitle_key != NULL && strlen(subtitle_key) <= 1000 ? subtitle_key : NULL;
	params[17] = newest;
	/* (The old row's values, book_calibre_book.*, are what it was before
	 * this read: a match held, a person's choice or none.) */
	if (!axis_db_conn_exec(conn, "INSERT INTO book_calibre_book AS old (root_id, path, calibre_id, from_opf, state,"
	        " problem, said_title, said_authors, said_language, said_isbn, isbns, identifiers, files, title_key,"
	        " author_key, fingerprint, subtitle_key, grown_at) VALUES ($1::bigint, $2, $3::integer, $4::boolean, $5, $6,"
	        " $7, $8, $9, $10, ARRAY(SELECT jsonb_array_elements_text($11::jsonb)), $12::jsonb, $13::jsonb, $14, $15, $16,"
	        " $17, CASE WHEN $13::jsonb = '[]'::jsonb THEN NULL WHEN $18::bigint IS NULL THEN now()"
	        "  ELSE least(now(), to_timestamp($18::bigint / 1000000.0)) END)"
	        " ON CONFLICT (root_id, path) DO UPDATE SET calibre_id = EXCLUDED.calibre_id, from_opf = EXCLUDED.from_opf,"
	        " state = EXCLUDED.state, problem = EXCLUDED.problem, said_title = EXCLUDED.said_title,"
	        " said_authors = EXCLUDED.said_authors, said_language = EXCLUDED.said_language,"
	        " said_isbn = EXCLUDED.said_isbn, isbns = EXCLUDED.isbns, identifiers = EXCLUDED.identifiers,"
	        " files = EXCLUDED.files, title_key = EXCLUDED.title_key, author_key = EXCLUDED.author_key,"
	        " subtitle_key = EXCLUDED.subtitle_key, fingerprint = EXCLUDED.fingerprint,"
	        " grown_at = CASE WHEN EXISTS (SELECT 1 FROM jsonb_array_elements(EXCLUDED.files) f"
	        "  WHERE NOT old.files @> jsonb_build_array(jsonb_build_object('name', f->'name'))) THEN now()"
	        "  ELSE old.grown_at END,"
	        " rematch = old.match_state = 'matched' AND old.title_id IS NOT NULL AND old.matched_how <> 'person',"
	        " title_id = CASE WHEN old.match_state = 'matched' THEN old.title_id END,"
	        " matched_how = CASE WHEN old.match_state = 'matched' AND old.title_id IS NOT NULL THEN old.matched_how END,"
	        " match_state = CASE WHEN old.match_state = 'matched' AND old.title_id IS NOT NULL THEN 'matched'"
	        "  ELSE 'pending' END,"
	        " match_text = CASE WHEN old.match_state = 'matched' AND old.title_id IS NOT NULL THEN old.match_text END,"
	        " retry_at = NULL, tries = 0, seen_at = now(), read_at = now()"
	        " RETURNING id, coalesce(title_id, 0), coalesce(matched_how = 'person' AND grown_at = now(), false)", 18,
	        params, &stored, error))
		return FALSE;
	if (axis_db_result_get_n_rows(stored) == 1) {
		(void)axis_db_result_get_int64(stored, 0, 0, row_id);
		(void)axis_db_result_get_int64(stored, 0, 1, title_id);
		(void)axis_db_result_get_boolean(stored, 0, 2, chosen_grown);
	}
	return TRUE;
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
	gboolean first;		/* no read of it finished yet */
	gint64  folders;	/* book folders seen by this read so far */
	/* What this run could not see: folders not opened or not listed (the
	 * first with why), and a folder cut at the most entries read. */
	guint   missed;
	gchar  *missed_text;
	gchar  *cut_text;
} Library;

static void
library_clear(Library *lib)
{
	g_free(lib->rel_path);
	g_free(lib->name);
	g_free(lib->cursor);
	g_free(lib->missed_text);
	g_free(lib->cut_text);
}

/* A folder this read could not see (@stored: its path in the stored form,
 * %NULL for the library's top), and why. */
static void
note_missed(
	Library     *lib,
	const gchar *stored,
	gint         saved_errno
){
	lib->missed++;
	if (lib->missed_text == NULL) {
		g_autofree gchar *shown = stored != NULL ? axis_library_name_display(stored) : NULL;

		lib->missed_text = shown != NULL ? g_strdup_printf("the folder %s (%s)", shown, g_strerror(saved_errno)) :
			g_strdup_printf("the library's top folder (%s)", g_strerror(saved_errno));
	}
}

/* A folder this read saw only the first AXIS_BOOKS_CALIBRE_MAX_ENTRIES
 * entries of. */
static void
note_cut(
	Library     *lib,
	const gchar *stored
){
	if (lib->cut_text == NULL) {
		g_autofree gchar *shown = stored != NULL ? axis_library_name_display(stored) : NULL;

		lib->cut_text = shown != NULL ? g_strdup_printf("the folder %s", shown) : g_strdup("the library's top folder");
	}
}

static gboolean
set_problem(
	AxisBooks    *self,
	gint64        root_id,
	const gchar  *text,
	GError      **error
){
	g_autofree gchar *root = int_text(root_id);
	g_autofree gchar *cut = axis_books_cut_text(text, 1000);
	const gchar *params[2];

	params[0] = root;
	params[1] = cut;
	return axis_db_pool_exec(self->pool, "UPDATE book_calibre_library SET problem = $2,"
		" retry_at = now() + interval '1 hour' WHERE root_id = $1::bigint", 2, params, NULL, error);
}

static gboolean
matched_effects(
	AxisDbConn              *conn,
	gint64                   root_id,
	const gchar             *library,
	gint64                   row_id,
	const gchar             *path,
	gint64                   title_id,
	const gchar             *how,
	AxisBooksCalibreReport  *report,
	GError                 **error
);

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
	gboolean cut = FALSE;
	gint saved = 0;
	guint n_unchanged = 0;
	guint i;
	gint fd;

	*done = FALSE;
	fd = open_folder(top, author->name, dev, &saved);
	if (fd < 0) {
		/* Gone meanwhile, a link, or another filesystem: passed by; one
		 * that would not open: this read did not see it. */
		if (saved != 0)
			note_missed(lib, author->stored, saved);
		*done = TRUE;
		return TRUE;
	}
	books = list_dir(fd, TRUE, &saved, &cut);
	if (saved != 0)
		note_missed(lib, author->stored, saved);
	if (cut)
		note_cut(lib, author->stored);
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
		gint64 row_id = 0;
		gint64 title_id = 0;
		gboolean chosen_grown = FALSE;
		gint book_fd;
		gint file_errno = 0;

		if (past(deadline_us, cancellable))
			break;
		if (lib->folders >= AXIS_BOOKS_CALIBRE_MAX_FOLDERS)
			break;
		if (strlen(path) > PATH_MAX_BYTES)
			continue;
		book_fd = open_folder(fd, book->name, dev, &file_errno);
		if (book_fd < 0) {
			if (file_errno != 0)
				note_missed(lib, path, file_errno);
			continue;
		}
		lib->folders++;
		files = list_dir(book_fd, FALSE, &file_errno, NULL);
		if (file_errno != 0) {
			/* Not listed whole: left as it was, and this read removes
			 * nothing. */
			note_missed(lib, path, file_errno);
			close(book_fd);
			continue;
		}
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
		if (!store_book(conn, lib->root_id, path, book->name, files, print, &read, lib->first, &row_id, &title_id,
		        &chosen_grown, error)) {
			read_clear(&read);
			close(fd);
			return FALSE;
		}
		read_clear(&read);
		report->read++;
		/* A book folder a person matched gained a book file: a hand-over
		 * of its work may be in it (the matcher looks at no other). */
		if (chosen_grown && title_id > 0) {
			gboolean ok = axis_db_conn_begin(conn, error) &&
				matched_effects(conn, lib->root_id, lib->name, row_id, path, title_id, "person", report, error) &&
				axis_db_conn_commit(conn, error);

			if (!ok) {
				axis_db_conn_rollback(conn, NULL);
				close(fd);
				return FALSE;
			}
		}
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
	gboolean cut = FALSE;
	gint saved = 0;
	gint top = -1;
	guint i;

	params[0] = root;
	if (!lib->going_on) {
		if (!axis_db_pool_exec(self->pool, "UPDATE book_calibre_library SET started_at = now(), cursor = NULL,"
		        " missed = 0, missed_text = NULL, cut_text = NULL WHERE root_id = $1::bigint", 1, params, NULL, error))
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
	authors = list_dir(top, TRUE, &saved, &cut);
	if (saved != 0)
		note_missed(lib, NULL, saved);
	if (cut)
		note_cut(lib, NULL);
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
	/* What this run could not see, added to what the read could not see
	 * so far. */
	if (ok) {
		g_autofree gchar *missed = g_strdup_printf("%u", lib->missed);
		g_autofree gchar *missed_cut = lib->missed_text != NULL ? axis_books_cut_text(lib->missed_text, 1000) : NULL;
		g_autofree gchar *cut_cut = lib->cut_text != NULL ? axis_books_cut_text(lib->cut_text, 1000) : NULL;
		const gchar *p[4];

		p[0] = root;
		p[1] = missed;
		p[2] = missed_cut;
		p[3] = cut_cut;
		ok = axis_db_conn_exec(conn, "UPDATE book_calibre_library SET missed = missed + $2::integer,"
			" missed_text = coalesce(missed_text, $3), cut_text = coalesce(cut_text, $4)"
			" WHERE root_id = $1::bigint", 4, p, NULL, error);
	}
	if (ok && finished) {
		g_autoptr(AxisDbResult) seen = NULL;
		g_autoptr(AxisDbResult) gone = NULL;
		g_autoptr(AxisDbResult) total = NULL;
		g_autofree gchar *text = NULL;
		g_autofree gchar *problem = NULL;
		gboolean bound = lib->folders >= AXIS_BOOKS_CALIBRE_MAX_FOLDERS;
		gint64 n_missed = 0;
		gint64 n_known = 0;

		ok = axis_db_conn_exec(conn, "SELECT l.missed, l.missed_text, l.cut_text,"
			" (SELECT count(*) FROM book_calibre_book c WHERE c.root_id = l.root_id),"
			" (SELECT count(*) FROM book_calibre_book c WHERE c.root_id = l.root_id AND c.seen_at >= l.started_at)"
			" FROM book_calibre_library l WHERE l.root_id = $1::bigint", 1, params, &seen, error);
		if (ok) {
			const gchar *cut_where = axis_db_result_get_text(seen, 0, 2);

			n_missed = row_int(seen, 0, 0);
			n_known = row_int(seen, 0, 3);
			if (n_missed > 0) {
				/* A folder that would not open or list: nothing is said to
				 * be gone, and the library is read again in an hour. */
				problem = g_strdup_printf("The last read did not finish: Axis could not read %" G_GINT64_FORMAT
					" %s of the library, %s. It removed no book folder from the list, and reads the library again in an "
					"hour.", n_missed, n_missed == 1 ? "folder" : "folders", axis_db_result_get_text(seen, 0, 1));
			} else if (cut_where != NULL || bound) {
				/* Cut: the read is over, and what it did not look at is not
				 * said to be gone. */
				bound = TRUE;
				problem = cut_where != NULL ? g_strdup_printf("The last read was cut: %s holds more than 10,000 entries, "
					"and Axis read 10,000 of them. It removed no book folder from the list.", cut_where) :
					g_strdup("The library has more than 100,000 book folders: Axis read the first 100,000 by their "
					"authors' names, and removed no book folder from the list.");
			} else if (row_int(seen, 0, 4) == 0 && n_known > 0) {
				/* A library that lists empty while Axis knew its books: a
				 * disk not ready, not an empty library. */
				problem = g_strdup_printf("The last read did not finish: the library listed no book folder, though "
					"Axis knew %" G_GINT64_FORMAT " of them. It removed none of them from the list, and reads the "
					"library again in an hour.", n_known);
			}
		}
		if (ok && problem != NULL && !bound) {
			g_autofree gchar *cut_problem = axis_books_cut_text(problem, 1000);

			/* (The read begins again, from the top.) */
			params[1] = cut_problem;
			ok = axis_db_conn_exec(conn, "UPDATE book_calibre_library SET problem = $2,"
				" retry_at = now() + interval '1 hour', cursor = NULL, started_at = NULL WHERE root_id = $1::bigint", 2,
				params, NULL, error);
		} else if (ok) {
			/* A book folder this read did not see is gone; with the read
			 * cut, what was not looked at is not said to be gone. */
			ok = (bound || axis_db_conn_exec(conn, "DELETE FROM book_calibre_book c USING book_calibre_library l"
				" WHERE c.root_id = $1::bigint AND l.root_id = c.root_id AND c.seen_at < l.started_at RETURNING c.id",
				1, params, &gone, error)) &&
				axis_db_conn_exec(conn, "SELECT count(*) FROM book_calibre_book WHERE root_id = $1::bigint", 1, params,
					&total, error);
			if (ok) {
				guint n_gone = gone != NULL ? axis_db_result_get_n_rows(gone) : 0;
				g_autofree gchar *cut_problem = problem != NULL ? axis_books_cut_text(problem, 1000) : NULL;

				report->gone += n_gone;
				text = bound ? g_strdup_printf("Read %" G_GINT64_FORMAT " book %s; the read was cut, so none was "
					"removed from the list.", row_int(total, 0, 0), row_int(total, 0, 0) == 1 ? "folder" : "folders") :
					g_strdup_printf("Read %" G_GINT64_FORMAT " book %s; %u no longer there.", row_int(total, 0, 0),
					row_int(total, 0, 0) == 1 ? "folder" : "folders", n_gone);
				params[1] = text;
				params[2] = cut_problem;
				ok = axis_db_conn_exec(conn, "UPDATE book_calibre_library SET read_at = now(), read_text = $2,"
					" problem = $3, retry_at = NULL, cursor = NULL, started_at = NULL WHERE root_id = $1::bigint", 3,
					params, NULL, error);
			}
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

const gchar *
axis_books_calibre_how_words(const gchar *how)
{
	return g_strcmp0(how, "isbn") == 0 ? "by its ISBN" : g_strcmp0(how, "identifier") == 0 ?
		"by an identifier it gives" : g_strcmp0(how, "person") == 0 ? "as a person chose" : "by its title and authors";
}

#define how_words axis_books_calibre_how_words

/* A book matched: its managed book's history, and a hand-over that the
 * library's application took, confirmed, when the book folder (@row_id)
 * appeared or gained a book file since the hand-over: an older copy of the
 * work, or a metadata edit, confirms none. */
static gboolean
matched_effects(
	AxisDbConn              *conn,
	gint64                   root_id,
	const gchar             *library,
	gint64                   row_id,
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
	g_autofree gchar *row = int_text(row_id);
	g_autofree gchar *shown = axis_library_name_display(path);
	g_autofree gchar *label = NULL;
	const gchar *params[3];
	guint i;

	params[0] = title;
	params[1] = root;
	params[2] = row;
	if (!axis_db_conn_exec(conn, "SELECT b.id FROM book b WHERE b.title_id = $1::bigint AND NOT EXISTS"
	        " (SELECT 1 FROM book_event e WHERE e.book_id = b.id AND e.kind = 'in_calibre')", 1, params, &book, error) ||
	    !axis_db_conn_exec(conn, "UPDATE book_handover h SET found_at = now()"
	        " FROM book b, book_ingest_calibre ic, book_calibre_book cb"
	        " WHERE b.title_id = $1::bigint AND h.book_id = b.id AND h.state = 'taken' AND h.found_at IS NULL"
	        " AND ic.ingest_root_id = h.root_id AND ic.calibre_root_id = $2::bigint"
	        " AND cb.id = $3::bigint AND cb.root_id = $2::bigint AND cb.grown_at >= h.handed_at"
	        " RETURNING b.id, h.folder_name, h.name", 3, params, &confirmed, error))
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
	g_autoptr(AxisDbResult) updated = NULL;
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
	gboolean rematch = FALSE;
	gboolean ok;

	(void)axis_db_result_get_boolean(rows, row, 10, &rematch);
	memset(&said, 0, sizeof(said));
	said.title = axis_db_result_get_text(rows, row, 4);
	said.authors = axis_db_result_get_text(rows, row, 5);
	said.isbn = axis_db_result_get_text(rows, row, 6);
	said.identifiers = identifiers;
	said.use_folders = FALSE;
	said.only_certain = TRUE;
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
	/* Matched before and read again since: the match holds until an answer
	 * decides (one book, several, none); while the provider does not
	 * answer, it stays, so that the book is not searched for meanwhile. */
	if (rematch && found == AXIS_BOOKS_FOUND_NO_ANSWER) {
		const gchar *p[3];

		p[0] = id;
		p[1] = wait;
		p[2] = tries_text;
		return axis_db_conn_exec(conn, "UPDATE book_calibre_book SET retry_at = now() + make_interval(secs =>"
			" $2::integer), tries = $3::smallint WHERE id = $1::bigint AND rematch", 3, p, NULL, error);
	}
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
		/* (Not a book a person chose meanwhile: that stands.) */
		ok = axis_db_conn_exec(conn, "UPDATE book_calibre_book SET match_state = $2, title_id = $3::bigint,"
			" matched_how = $4, match_text = $5, rematch = false, retry_at = CASE WHEN $6::integer IS NULL THEN NULL"
			" ELSE now() + make_interval(secs => $6::integer) END, tries = $7::smallint WHERE id = $1::bigint"
			" AND matched_how IS DISTINCT FROM 'person' RETURNING id", 7, p, &updated, error);
	}
	if (ok && found == AXIS_BOOKS_FOUND_ONE && axis_db_result_get_n_rows(updated) == 1) {
		report->matched++;
		ok = matched_effects(conn, row_int(rows, row, 1), axis_db_result_get_text(rows, row, 2), row_int(rows, row, 0),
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
	        " c.said_isbn, c.identifiers::text, c.tries, c.state, c.rematch FROM book_calibre_book c"
	        " JOIN library_root r ON r.id = c.root_id WHERE r.mode = 'calibre'"
	        " AND (c.match_state = 'pending' OR (c.match_state = 'waiting' AND c.retry_at <= now())"
	        "  OR (c.rematch AND (c.retry_at IS NULL OR c.retry_at <= now())))"
	        " ORDER BY c.retry_at IS NOT NULL, c.id LIMIT " G_STRINGIFY(AXIS_BOOKS_CALIBRE_MATCHES), 0, NULL, &rows,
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
	/* (A read that did not finish waits its hour too, then begins again.) */
	if (!axis_db_pool_exec(self->pool, "SELECT r.id, r.volume_id, r.rel_path, r.name, l.cursor, l.started_at IS NOT NULL,"
	        " l.read_at IS NULL FROM library_root r JOIN book_calibre_library l ON l.root_id = r.id"
	        " WHERE r.media_type = 'books' AND r.mode = 'calibre' AND (l.retry_at IS NULL OR l.retry_at <= now()"
	        "  OR l.asked_at > l.retry_at - interval '1 hour')"
	        " AND (l.started_at IS NOT NULL OR l.read_at IS NULL OR l.read_at < now() - interval '1 day'"
	        "  OR l.asked_at > l.read_at OR l.retry_at IS NOT NULL) ORDER BY l.asked_at DESC NULLS LAST, r.id", 0, NULL,
	        &due, error))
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
		(void)axis_db_result_get_boolean(due, i, 6, &lib.first);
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
	g_autofree gchar *by = user != NULL && g_utf8_validate(user, -1, NULL) ? axis_books_cut_text(user, 200) : NULL;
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
	/* Its books that Axis did not match are matched again (the store may
	 * know their works by now), and one that waits for the provider is
	 * asked for again now. */
	if (ok)
		ok = axis_db_conn_exec(conn, "UPDATE book_calibre_book SET match_state = 'pending', match_text = NULL,"
			" retry_at = NULL, tries = 0 WHERE root_id = $1::bigint AND match_state IN ('none', 'unsure', 'waiting')", 1,
			params, NULL, error) &&
			axis_db_conn_exec(conn, "UPDATE book_calibre_book SET retry_at = NULL, tries = 0 WHERE root_id = $1::bigint"
			" AND rematch", 1, params, NULL, error);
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
axis_books_calibre_recheck(
	AxisDbConn    *conn,
	const GArray  *title_ids,
	GError       **error
){
	g_autoptr(AxisDbResult) titles = NULL;
	g_autoptr(JsonBuilder) ids = json_builder_new();
	g_autoptr(JsonBuilder) keys = json_builder_new();
	g_autoptr(JsonNode) ids_root = NULL;
	g_autoptr(JsonNode) keys_root = NULL;
	g_autofree gchar *ids_text = NULL;
	g_autofree gchar *keys_text = NULL;
	const gchar *params[2];
	guint i;

	if (title_ids == NULL || title_ids->len == 0)
		return TRUE;
	json_builder_begin_array(ids);
	for (i = 0; i < title_ids->len; i++)
		json_builder_add_int_value(ids, g_array_index(title_ids, gint64, i));
	json_builder_end_array(ids);
	ids_root = json_builder_get_root(ids);
	ids_text = json_text(ids_root);
	params[0] = ids_text;
	if (!axis_db_conn_exec(conn, "SELECT title FROM meta_title WHERE id IN"
	        " (SELECT jsonb_array_elements_text($1::jsonb)::bigint) AND kind = 'book'", 1, params, &titles, error))
		return FALSE;
	json_builder_begin_array(keys);
	for (i = 0; i < axis_db_result_get_n_rows(titles); i++) {
		g_autofree gchar *key = axis_books_title_key(axis_db_result_get_text(titles, i, 0));

		if (key != NULL)
			json_builder_add_string_value(keys, key);
	}
	json_builder_end_array(keys);
	keys_root = json_builder_get_root(keys);
	keys_text = json_text(keys_root);
	params[1] = keys_text;
	/* Its title folded as a book folder's is, or an ISBN of one of its
	 * editions: those book folders are matched again by the next run. */
	return axis_db_conn_exec(conn, "UPDATE book_calibre_book c SET match_state = 'pending', match_text = NULL,"
		" retry_at = NULL, tries = 0 FROM library_root r WHERE r.id = c.root_id AND r.mode = 'calibre'"
		" AND c.match_state IN ('none', 'unsure')"
		" AND (c.title_key IN (SELECT jsonb_array_elements_text($2::jsonb))"
		"  OR c.isbns && ARRAY(SELECT e.isbn13 FROM meta_book_edition e WHERE e.isbn13 IS NOT NULL"
		"   AND e.title_id IN (SELECT jsonb_array_elements_text($1::jsonb)::bigint)))", 2, params, NULL, error);
}

gboolean
axis_books_calibre_choose(
	AxisBooks    *self,
	gint64        book_row_id,
	gint64        title_id,
	const gchar  *user,
	GError      **error
){
	g_autoptr(AxisDbResult) row = NULL;
	g_autoptr(GError) local = NULL;
	g_autofree gchar *id = int_text(book_row_id);
	g_autofree gchar *title = int_text(title_id);
	g_autofree gchar *by = user != NULL && g_utf8_validate(user, -1, NULL) ? axis_books_cut_text(user, 200) : NULL;
	g_autofree gchar *text = NULL;
	AxisBooksCalibreReport report;
	AxisMetaTitleAnswer answer;
	const gchar *params[4];
	AxisDbConn *conn;
	gboolean ok;
	gboolean book;

	/* The work, as the store has it (its provider asked when it answers in
	 * time). */
	memset(&answer, 0, sizeof(answer));
	if (!axis_meta_get_title(self->meta, title_id, AXIS_BOOKS_META_WAIT_MS, &answer, &local)) {
		if (g_error_matches(local, AXIS_META_ERROR, AXIS_META_ERROR_NOT_FOUND))
			return refuse(error, AXIS_BOOKS_ERROR_NOT_FOUND, "there is no such title");
		g_propagate_error(error, g_steal_pointer(&local));
		return FALSE;
	}
	book = answer.title != NULL && answer.title->kind == AXIS_META_KIND_BOOK;
	axis_meta_title_answer_clear(&answer);
	if (!book)
		return refuse(error, AXIS_BOOKS_ERROR_INVALID, "that title is not a book");
	text = g_strdup_printf("Chosen by %s.", by != NULL && by[0] != '\0' ? by : "a person");
	params[0] = id;
	params[1] = title;
	params[2] = text;
	conn = axis_db_pool_acquire(self->pool, error);
	if (conn == NULL)
		return FALSE;
	memset(&report, 0, sizeof(report));
	/* A book folder that Axis did not match (or waits to): a matched one is
	 * not chosen over. */
	ok = axis_db_conn_begin(conn, error) &&
		axis_db_conn_exec(conn, "UPDATE book_calibre_book c SET match_state = 'matched', title_id = $2::bigint,"
			" matched_how = 'person', match_text = $3, rematch = false, retry_at = NULL, tries = 0"
			" FROM library_root r WHERE c.id = $1::bigint AND r.id = c.root_id AND r.mode = 'calibre'"
			" AND c.match_state IN ('none', 'unsure', 'waiting', 'pending') RETURNING c.root_id, r.name, c.path", 3,
			params, &row, error);
	if (ok && axis_db_result_get_n_rows(row) == 0)
		ok = refuse(error, AXIS_BOOKS_ERROR_NOT_FOUND, "that book folder is not one Axis did not match");
	if (ok)
		ok = matched_effects(conn, row_int(row, 0, 0), axis_db_result_get_text(row, 0, 1), book_row_id,
			axis_db_result_get_text(row, 0, 2), title_id, "person", &report, error);
	/* (The library's counts, now.) */
	if (ok) {
		params[3] = axis_db_result_get_text(row, 0, 0);
		ok = axis_db_conn_exec(conn, "UPDATE book_calibre_library l SET books = c.books, matched = c.matched,"
			" pending = c.pending FROM (SELECT count(*) AS books, count(*) FILTER (WHERE match_state = 'matched')"
			"  AS matched, count(*) FILTER (WHERE match_state IN ('pending', 'waiting')) AS pending"
			"  FROM book_calibre_book WHERE root_id = $1::bigint) c WHERE l.root_id = $1::bigint", 1, &params[3], NULL,
			error);
	}
	ok = ok && axis_db_conn_commit(conn, error);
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
	g_autofree gchar *by = user != NULL && g_utf8_validate(user, -1, NULL) ? axis_books_cut_text(user, 200) : NULL;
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
