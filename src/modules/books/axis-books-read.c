/*
 * axis-books-read.c - reading a book in the browser, and its Download
 * SPDX-License-Identifier: AGPL-3.0-or-later
 *
 * design.md, section 6d.  Every route checks, in order: the module is on
 * (the shell: a module's routes answer 404 while it is off); the person is
 * signed in and may (handle_* below, on the main loop: 403 with one sentence
 * otherwise; a requester is no one here, as everywhere in the engine's
 * pages); the book exists, with a present file in a Books folder Axis keeps,
 * of a readable format (open_book(), on a thread); for an image, that the
 * file's number in the address is that file.  Anything else is the answer
 * of an address that does not exist.
 *
 * The book's text reaches the page only as text: each run of it is an
 * HtmxFragment whose text is set (build_node()), which htmx-glib escapes;
 * no raw markup call is made in this file (make check-book-markup).
 */

#include "modules/books/axis-books-read.h"

#include <errno.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#include "import/axis-book-epub.h"
#include "import/axis-book-image.h"
#include "modules/books/axis-books-private.h"
#include "storage/axis-storage-error.h"
#include "storage/axis-storage-open.h"
#include "storage/axis-volume-guard.h"
#include "web/axis-web-auth-private.h"
#include "web/axis-web-storage-private.h"

#define NOT_FOUND_TEXT   "There is nothing at this address."
#define MAY_NOT_TEXT     "You may not read or download books: an administrator can allow it under Users."
#define READ_MEDIA_TYPE  "application/xhtml+xml"

/* ── Waiting for a turn ─────────────────────────────────────────── */

typedef struct _Job Job;

typedef void (*JobWork)(AxisBooks *self, gpointer data);
typedef HtmxResponse *(*JobDone)(AxisBooks *self, HtmxRequest *request, gpointer data);

typedef struct
{
	guint  limit;
	guint  wait_limit;
	guint  running;
	GQueue waiting;		/* Job */
} Gate;

struct _Job
{
	AxisBooks      *owner;
	Gate           *gate;
	HtmxRequest    *request;
	HtmxResponse   *deferred;
	JobWork         work;
	JobDone         done;
	gpointer        data;
	GDestroyNotify  free_data;
	guint           timeout_id;
};

struct _AxisBooksReader
{
	AxisBookEpubCache *cache;
	Gate               renders;
	Gate               images;
	GMutex             hold_lock;
	GCond              hold_cond;
	gboolean           hold;
	gint               head_reads;	/* image headers read, for tests */
};

static gpointer prepare_container(AxisBookEpub *epub, const AxisBookSource *src, AxisBookFileState *state,
	const gchar **problem, gpointer user_data);
static void prepared_free(gpointer data);

AxisBooksReader *
axis_books_reader_new(void)
{
	AxisBooksReader *self = g_new0(AxisBooksReader, 1);

	self->cache = axis_book_epub_cache_new(prepare_container, prepared_free, NULL);
	self->renders.limit = AXIS_BOOKS_READ_RENDERS;
	self->renders.wait_limit = AXIS_BOOKS_READ_RENDERS_WAITING;
	g_queue_init(&self->renders.waiting);
	self->images.limit = AXIS_BOOKS_READ_IMAGES;
	self->images.wait_limit = AXIS_BOOKS_READ_IMAGES_WAITING;
	g_queue_init(&self->images.waiting);
	g_mutex_init(&self->hold_lock);
	g_cond_init(&self->hold_cond);
	return self;
}

void
axis_books_reader_free(AxisBooksReader *self)
{
	if (self == NULL)
		return;
	axis_book_epub_cache_free(self->cache);
	g_mutex_clear(&self->hold_lock);
	g_cond_clear(&self->hold_cond);
	g_free(self);
}

static void
job_free(Job *job)
{
	if (job->timeout_id != 0)
		g_source_remove(job->timeout_id);
	if (job->free_data != NULL)
		job->free_data(job->data);
	g_clear_object(&job->request);
	g_clear_object(&job->deferred);
	job->owner->pending--;
	axis_books_unref(job->owner);
	g_free(job);
}

static HtmxResponse *
busy(HtmxRequest *request)
{
	HtmxResponse *response = axis_web_error_respond(request, 503, "Busy", AXIS_BOOKS_READ_BUSY_TEXT);

	htmx_response_add_header(response, "Retry-After", "5");
	return response;
}

static void job_start(Job *job);

static void
job_thread(
	GTask        *gtask,
	gpointer      source,
	gpointer      task_data,
	GCancellable *cancellable
){
	Job *job = task_data;
	AxisBooksReader *reader = job->owner->reader;

	g_mutex_lock(&reader->hold_lock);
	while (reader->hold)
		g_cond_wait(&reader->hold_cond, &reader->hold_lock);
	g_mutex_unlock(&reader->hold_lock);
	job->work(job->owner, job->data);
	g_task_return_boolean(gtask, TRUE);
}

/* The next that waits takes the place. */
static void
gate_next(Gate *gate)
{
	while (gate->running < gate->limit && !g_queue_is_empty(&gate->waiting)) {
		Job *next = g_queue_pop_head(&gate->waiting);

		g_source_remove(next->timeout_id);
		next->timeout_id = 0;
		job_start(next);
	}
}

static void
job_finished(
	GObject      *source,
	GAsyncResult *result,
	gpointer      user_data
){
	Job *job = user_data;
	Gate *gate = job->gate;
	HtmxResponse *response;

	gate->running--;
	response = job->done(job->owner, job->request, job->data);
	htmx_response_complete(job->deferred, response);
	g_object_unref(response);
	job_free(job);
	gate_next(gate);
}

static void
job_start(Job *job)
{
	GTask *gtask;

	job->gate->running++;
	gtask = g_task_new(NULL, NULL, job_finished, job);
	g_task_set_task_data(gtask, job, NULL);
	g_task_run_in_thread(gtask, job_thread);
	g_object_unref(gtask);
}

/* A request that waited its time: 503, and it is no longer waiting. */
static gboolean
job_waited(gpointer user_data)
{
	Job *job = user_data;
	HtmxResponse *response = busy(job->request);

	job->timeout_id = 0;
	g_queue_remove(&job->gate->waiting, job);
	htmx_response_complete(job->deferred, response);
	g_object_unref(response);
	job_free(job);
	return G_SOURCE_REMOVE;
}

/* Runs @work on a thread, at most the gate's limit at once and its
 * waiting limit more waiting, each up to AXIS_BOOKS_READ_WAIT_S. */
static HtmxResponse *
gate_enter(
	AxisBooks      *self,
	Gate           *gate,
	HtmxRequest    *request,
	JobWork         work,
	JobDone         done,
	gpointer        data,
	GDestroyNotify  free_data
){
	Job *job;

	if (self->stopping || (gate->running >= gate->limit && g_queue_get_length(&gate->waiting) >= gate->wait_limit)) {
		if (free_data != NULL)
			free_data(data);
		return busy(request);
	}
	job = g_new0(Job, 1);
	job->owner = axis_books_ref(self);
	job->gate = gate;
	job->request = g_object_ref(request);
	job->deferred = htmx_response_new_deferred();
	job->work = work;
	job->done = done;
	job->data = data;
	job->free_data = free_data;
	self->pending++;
	if (gate->running < gate->limit) {
		job_start(job);
	} else {
		g_queue_push_tail(&gate->waiting, job);
		job->timeout_id = g_timeout_add_seconds(AXIS_BOOKS_READ_WAIT_S, job_waited, job);
	}
	return g_object_ref(job->deferred);
}

static void
gate_expire(Gate *gate)
{
	while (!g_queue_is_empty(&gate->waiting)) {
		Job *job = g_queue_peek_head(&gate->waiting);

		g_source_remove(job->timeout_id);
		job_waited(job);
	}
}

void
axis_books_read_stop(AxisBooks *self)
{
	axis_books_read_set_test_hold(self, FALSE);
	gate_expire(&self->reader->renders);
	gate_expire(&self->reader->images);
}

void
axis_books_read_set_test_hold(
	AxisBooks *self,
	gboolean   hold
){
	AxisBooksReader *reader = self->reader;

	g_mutex_lock(&reader->hold_lock);
	reader->hold = hold;
	g_cond_broadcast(&reader->hold_cond);
	g_mutex_unlock(&reader->hold_lock);
}

void
axis_books_read_test_expire_waits(AxisBooks *self)
{
	gate_expire(&self->reader->renders);
	gate_expire(&self->reader->images);
}

void
axis_books_read_get_test_counts(
	AxisBooks *self,
	guint     *renders,
	guint     *renders_waiting,
	guint     *images,
	guint     *images_waiting
){
	*renders = self->reader->renders.running;
	*renders_waiting = g_queue_get_length(&self->reader->renders.waiting);
	*images = self->reader->images.running;
	*images_waiting = g_queue_get_length(&self->reader->images.waiting);
}

guint
axis_books_read_get_head_reads(AxisBooks *self)
{
	return (guint)g_atomic_int_get(&self->reader->head_reads);
}

guint
axis_books_read_get_container_reads(AxisBooks *self)
{
	return axis_book_epub_cache_get_reads(self->reader->cache);
}

void
axis_books_set_preview(
	AxisBooks      *self,
	AxisWebPreview *preview
){
	g_clear_pointer(&self->preview, axis_web_preview_unref);
	if (preview != NULL)
		self->preview = axis_web_preview_ref(preview);
}

/* ── The container and its contents, kept in memory ─────────────── */

typedef struct
{
	GPtrArray *contents;	/* AxisBookContentsEntry, or NULL: the spine */
	gchar     *contents_problem;
} Prepared;

static void
prepared_free(gpointer data)
{
	Prepared *prepared = data;

	if (prepared == NULL)
		return;
	g_clear_pointer(&prepared->contents, g_ptr_array_unref);
	g_free(prepared->contents_problem);
	g_free(prepared);
}

/* The navigation document's contents, else the NCX's. */
static gpointer
prepare_container(
	AxisBookEpub          *epub,
	const AxisBookSource  *src,
	AxisBookFileState     *state,
	const gchar          **problem,
	gpointer               user_data
){
	Prepared *prepared;
	gint nav;
	gint ncx;

	*state = axis_book_epub_read_structure(epub, problem);
	if (*state != AXIS_BOOK_FILE_OK)
		return NULL;
	prepared = g_new0(Prepared, 1);
	nav = axis_book_epub_get_nav(epub);
	ncx = axis_book_epub_get_ncx(epub);
	if (nav >= 0) {
		g_autofree gchar *bytes = NULL;
		gsize length = 0;
		const gchar *why = NULL;

		if (axis_book_epub_read_item(epub, src, (guint)nav, AXIS_BOOK_CHAPTER_MAX_BYTES, &bytes, &length, &why) ==
		    AXIS_BOOK_FILE_OK)
			axis_book_contents_read(AXIS_BOOK_CONTENTS_NAV, bytes, length, axis_book_epub_get_item(epub,
				(guint)nav)->name, &prepared->contents, &why);
		if (prepared->contents == NULL)
			prepared->contents_problem = g_strdup(why);
	}
	if ((prepared->contents == NULL || prepared->contents->len == 0) && ncx >= 0) {
		g_autofree gchar *bytes = NULL;
		gsize length = 0;
		const gchar *why = NULL;

		g_clear_pointer(&prepared->contents, g_ptr_array_unref);
		if (axis_book_epub_read_item(epub, src, (guint)ncx, AXIS_BOOK_CHAPTER_MAX_BYTES, &bytes, &length, &why) ==
		    AXIS_BOOK_FILE_OK)
			axis_book_contents_read(AXIS_BOOK_CONTENTS_NCX, bytes, length, axis_book_epub_get_item(epub,
				(guint)ncx)->name, &prepared->contents, &why);
	}
	if (prepared->contents != NULL && prepared->contents->len == 0)
		g_clear_pointer(&prepared->contents, g_ptr_array_unref);
	return prepared;
}

/* ── The book and its file ──────────────────────────────────────── */

typedef struct
{
	gboolean  exists;
	gchar    *title;
	gchar    *authors;
	gint64    book_file_id;	/* 0: no file in a folder Axis keeps */
	gchar    *format;
	gint64    file_id;
	gchar    *rel_path;
	gint64    root_id;
	gint64    volume_id;
	gchar    *language;
} BookRow;

static void
book_row_clear(BookRow *row)
{
	g_free(row->title);
	g_free(row->authors);
	g_free(row->format);
	g_free(row->rel_path);
	g_free(row->language);
	memset(row, 0, sizeof(*row));
}

/* The book's file that is read and downloaded: a present one in a Books
 * folder Axis keeps (never an ingest folder's), an EPUB or a KEPUB first. */
#define BOOK_FILE_SQL \
	"SELECT t.title," \
	" (SELECT string_agg(a.name, ', ' ORDER BY c.position) FROM meta_book_credit c" \
	"   JOIN meta_book_author a ON a.id = c.author_id WHERE c.title_id = t.id AND c.role = 'author')," \
	" coalesce(bf.id, 0), bf.format, coalesce(bf.file_id, 0), bf.rel_path, coalesce(bf.root_id, 0)," \
	" coalesce(bf.volume_id, 0), bf.language" \
	" FROM book b JOIN meta_title t ON t.id = b.title_id" \
	" LEFT JOIN LATERAL (SELECT f.id, f.format, f.file_id, lf.rel_path, lf.root_id, fr.volume_id, f.language" \
	"  FROM book_file f JOIN library_file lf ON lf.id = f.file_id JOIN library_root fr ON fr.id = lf.root_id" \
	"  WHERE f.book_id = b.id AND lf.state = 'present' AND fr.mode = 'keep' AND fr.media_type = 'books'" \
	"  ORDER BY f.format IN ('epub', 'kepub') DESC, f.id LIMIT 1) bf ON true" \
	" WHERE b.id = $1"

static gboolean
read_book_row(
	AxisBooks  *self,
	gint64      book_id,
	BookRow    *row,
	GError    **error
){
	g_autoptr(AxisDbResult) result = NULL;
	g_autofree gchar *id = g_strdup_printf("%" G_GINT64_FORMAT, book_id);
	const gchar *params[1];

	memset(row, 0, sizeof(*row));
	params[0] = id;
	if (!axis_db_pool_exec(self->pool, BOOK_FILE_SQL, 1, params, &result, error))
		return FALSE;
	if (axis_db_result_get_n_rows(result) == 0)
		return TRUE;
	row->exists = TRUE;
	row->title = g_strdup(axis_db_result_get_text(result, 0, 0));
	if (!axis_db_result_is_null(result, 0, 1))
		row->authors = g_strdup(axis_db_result_get_text(result, 0, 1));
	axis_db_result_get_int64(result, 0, 2, &row->book_file_id);
	if (row->book_file_id != 0) {
		row->format = g_strdup(axis_db_result_get_text(result, 0, 3));
		axis_db_result_get_int64(result, 0, 4, &row->file_id);
		row->rel_path = g_strdup(axis_db_result_get_text(result, 0, 5));
		axis_db_result_get_int64(result, 0, 6, &row->root_id);
		axis_db_result_get_int64(result, 0, 7, &row->volume_id);
		if (!axis_db_result_is_null(result, 0, 8))
			row->language = g_strdup(axis_db_result_get_text(result, 0, 8));
	}
	return TRUE;
}

static gboolean
readable_format(const gchar *format)
{
	return g_strcmp0(format, "epub") == 0 || g_strcmp0(format, "kepub") == 0;
}

/* The type a file of @format is sent with. */
static const gchar *
format_type(const gchar *format)
{
	if (readable_format(format))
		return "application/epub+zip";
	if (g_strcmp0(format, "pdf") == 0)
		return "application/pdf";
	return "application/x-mobipocket-ebook";
}

/* The file of @row opened through the volume guard, read only: its library
 * folder, on the file's own volume, then the path beneath the volume's
 * proven top.  -1 with *@status (404 or 503) when it cannot be. */
static gint
open_row_file(
	AxisBooks    *self,
	BookRow      *row,
	struct stat  *st,
	guint        *status,
	GError      **error
){
	g_autoptr(AxisRootInfo) root = NULL;
	g_autoptr(AxisVolumeGuard) guard = NULL;
	g_autoptr(GError) local = NULL;
	gint fd = -1;
	gint saved = 0;

	*status = 404;
	if (!axis_storage_get_root(self->storage, row->root_id, &root, &local) || root->volume_id != row->volume_id ||
	    root->mode != AXIS_ROOT_MODE_KEEP) {
		if (local != NULL && !g_error_matches(local, AXIS_STORAGE_ERROR, AXIS_STORAGE_ERROR_NOT_FOUND))
			g_propagate_error(error, g_steal_pointer(&local));
		return -1;
	}
	guard = axis_volume_guard_acquire(self->storage, row->volume_id, AXIS_VOLUME_INTENT_READ, &local);
	if (guard == NULL) {
		if (g_error_matches(local, AXIS_STORAGE_ERROR, AXIS_STORAGE_ERROR_UNAVAILABLE))
			*status = 503;
		return -1;
	}
	switch (axis_storage_open_file_beneath(axis_volume_guard_get_fd(guard), root->rel_path, row->rel_path, &fd, st,
		&saved)) {
	case AXIS_STORAGE_OPEN_OK:
		return fd;
	case AXIS_STORAGE_OPEN_MISSING:
		if (!axis_volume_guard_check(guard, NULL))
			*status = 503;
		return -1;
	case AXIS_STORAGE_OPEN_INVALID:
	case AXIS_STORAGE_OPEN_NOT_CONTAINED:
		return -1;
	default:
		g_set_error(error, G_IO_ERROR, g_io_error_from_errno(saved), "the file of book file %" G_GINT64_FORMAT
			" could not be opened to be read: %s", row->book_file_id, g_strerror(saved));
		return -1;
	}
}

/* What a request of the reader found, on its thread. */
typedef struct
{
	/* Asked. */
	gint64             book_id;
	gint64             user_id;
	gboolean           may_download;
	/* Found. */
	BookRow            row;
	guint              status;	/* 0: shown; else a refusal's */
	gint               fd;
	AxisBookSource     src;
	AxisBookEpub      *epub;
	gchar             *problem;	/* the book cannot be read: why */
	GError            *error;
} Opened;

static void
opened_clear(Opened *o)
{
	if (o->fd >= 0)
		close(o->fd);
	o->fd = -1;
	g_clear_pointer(&o->epub, axis_book_epub_unref);
	g_clear_pointer(&o->problem, g_free);
	g_clear_error(&o->error);
	book_row_clear(&o->row);
}

/* The book, its readable file and its container: o->status 404 when there
 * is no such book or file, 503 when its disk is not there; o->problem when
 * its container cannot be read. */
static gboolean
open_book(
	AxisBooks *self,
	Opened    *o
){
	struct stat st;
	AxisBookFileState state = AXIS_BOOK_FILE_OK;
	const gchar *why = NULL;
	guint status = 404;

	o->fd = -1;
	if (!read_book_row(self, o->book_id, &o->row, &o->error))
		return FALSE;
	if (!o->row.exists || o->row.book_file_id == 0 || !readable_format(o->row.format)) {
		o->status = 404;
		return FALSE;
	}
	o->fd = open_row_file(self, &o->row, &st, &status, &o->error);
	if (o->fd < 0) {
		o->status = status;
		return FALSE;
	}
	axis_book_source_init_fd(&o->src, o->fd, (guint64)st.st_size);
	o->epub = axis_book_epub_cache_open(self->reader->cache, o->fd, g_get_monotonic_time(), &state, &why);
	if (o->epub == NULL) {
		o->problem = g_strdup(why != NULL ? why : "it cannot be read");
		return FALSE;
	}
	return TRUE;
}

/* The spine's index (0-based) of the first linear XHTML item at @from or
 * after it (@step 1), or at or before it (@step -1); -1 for none. */
static gint
linear_from(
	AxisBookEpub *epub,
	gint          from,
	gint          step
){
	gint n = (gint)axis_book_epub_get_n_spine(epub);
	gint i;

	for (i = from; i >= 0 && i < n; i += step) {
		const AxisBookEpubSpine *s = axis_book_epub_get_spine(epub, (guint)i);
		const AxisBookEpubItem *item = axis_book_epub_get_item(epub, s->item);

		if (s->linear && g_strcmp0(item->media_type, READ_MEDIA_TYPE) == 0)
			return i;
	}
	return -1;
}

/* ── The page's nodes ───────────────────────────────────────────── */

/* @child added to @parent, which takes it. */
static void
add(
	HtmxNode *parent,
	HtmxNode *child
){
	htmx_node_add_child(parent, child);
	g_object_unref(child);
}

static HtmxNode *
text_run(const gchar *text)
{
	HtmxNode *run = HTMX_NODE(htmx_fragment_new());

	htmx_node_set_text_content(run, text);
	return run;
}

static HtmxNode *
note_node(const gchar *text)
{
	HtmxNode *span = htmx_node_new("span");

	htmx_element_add_class(HTMX_ELEMENT(span), AXIS_BOOK_NOTE_CLASS);
	add(span, text_run(text));
	return span;
}

/* The address of an outside link, in an element of Axis's that isolates it
 * from the text around it. */
static HtmxNode *
address_node(const gchar *text)
{
	HtmxNode *bdi = htmx_node_new("bdi");

	htmx_element_add_class(HTMX_ELEMENT(bdi), AXIS_BOOK_ADDRESS_CLASS);
	htmx_element_set_attribute(HTMX_ELEMENT(bdi), "dir", "ltr");
	add(bdi, text_run(text));
	return bdi;
}

typedef struct
{
	AxisBookChapter           *chapter;
	const AxisBookPageContext *ctx;
	GHashTable                *as_alt;
} Views;

/* An element of Axis's table, its attributes as Axis wrote them. */
static HtmxNode *
open_node(
	Views              *v,
	const AxisBookNode *node,
	gboolean            with_id
){
	HtmxNode *element = htmx_node_new(axis_book_tag_name(node->tag));
	guint i;

	for (i = 0; i < node->n_attributes; i++) {
		if (!with_id && strcmp(node->attribute_names[i], "id") == 0)
			continue;
		htmx_element_set_attribute(HTMX_ELEMENT(element), node->attribute_names[i], node->attribute_values[i]);
	}
	if (node->tag == AXIS_BOOK_TAG_A) {
		g_autofree gchar *href = axis_book_chapter_link_href(v->chapter, node, v->ctx);

		if (href != NULL)
			htmx_element_set_attribute(HTMX_ELEMENT(element), "href", href);
	} else if (node->tag == AXIS_BOOK_TAG_IMG) {
		g_autofree gchar *src = axis_book_chapter_image_src(node, v->ctx);

		htmx_element_set_attribute(HTMX_ELEMENT(element), "src", src);
		htmx_element_set_attribute(HTMX_ELEMENT(element), "loading", "lazy");
		htmx_element_set_attribute(HTMX_ELEMENT(element), "decoding", "async");
	}
	if (axis_book_tag_is_void(node->tag))
		htmx_node_set_void_element(element, TRUE);
	return element;
}

/* @node as htmx-glib nodes, added to @parent. */
static void
build_node(
	Views              *v,
	HtmxNode           *parent,
	const AxisBookNode *node
){
	HtmxNode *element;
	guint i;

	if (node->tag == AXIS_BOOK_TAG_TEXT) {
		add(parent, text_run(node->text));
		return;
	}
	if (node->tag == AXIS_BOOK_TAG_NOTE) {
		add(parent, node->address ? address_node(node->text) : note_node(node->text));
		return;
	}
	if (node->tag == AXIS_BOOK_TAG_IMG && g_hash_table_contains(v->as_alt, node)) {
		const gchar *alt = axis_book_chapter_image_alt(node);

		if (alt != NULL)
			add(parent, text_run(alt));
		else
			add(parent, note_node("[A picture that Axis does not show]"));
		return;
	}
	element = open_node(v, node, TRUE);
	for (i = 0; node->children != NULL && i < node->children->len; i++)
		build_node(v, element, g_ptr_array_index(node->children, i));
	add(parent, element);
}

HtmxNode *
axis_books_read_page_content(
	AxisBookChapter           *chapter,
	const AxisBookPageContext *ctx
){
	const AxisBookPageBlocks *page = axis_book_chapter_get_page(chapter, ctx->page);
	HtmxNode *root = HTMX_NODE(htmx_fragment_new());
	HtmxNode *stack[AXIS_BOOK_CHAPTER_MAX_NESTING + 2];
	GPtrArray *open = NULL;
	guint depth = 0;
	Views v;
	guint i;

	v.chapter = chapter;
	v.ctx = ctx;
	v.as_alt = axis_book_chapter_page_images_as_alt(chapter, ctx);
	stack[0] = root;
	for (i = 0; page != NULL && i < page->blocks->len; i++) {
		AxisBookBlock *block = g_ptr_array_index(page->blocks, i);
		guint want = block->wrappers != NULL ? MIN(block->wrappers->len, AXIS_BOOK_CHAPTER_MAX_NESTING) : 0;
		guint same = 0;

		while (same < depth && same < want && g_ptr_array_index(open, same) == g_ptr_array_index(block->wrappers, same))
			same++;
		while (depth > same) {
			add(stack[depth - 1], stack[depth]);
			depth--;
		}
		while (depth < want) {
			AxisBookNode *wrapper = g_ptr_array_index(block->wrappers, depth);
			const gchar *id = axis_book_node_attribute(wrapper, "id");
			guint n = id != NULL ? (guint)g_ascii_strtoull(id + 3, NULL, 10) : 0;

			stack[depth + 1] = open_node(&v, wrapper, n > 0 && axis_book_chapter_page_of_id(chapter, n) == ctx->page);
			depth++;
		}
		open = block->wrappers;
		build_node(&v, stack[depth], block->node);
		if (block->cut)
			add(stack[depth], note_node("[" AXIS_BOOK_CHAPTER_BLOCK_CUT_NOTE "]"));
	}
	while (depth > 0) {
		add(stack[depth - 1], stack[depth]);
		depth--;
	}
	g_hash_table_unref(v.as_alt);
	return root;
}

/* ── Numbers in addresses ───────────────────────────────────────── */

/* ASCII digits only, 1 to 9 of them, no leading zero, not 0. */
static gboolean
address_number(
	const gchar *text,
	guint       *value
){
	guint n = 0;
	guint i;

	if (text == NULL || text[0] < '1' || text[0] > '9')
		return FALSE;
	for (i = 0; text[i] != '\0'; i++) {
		if (i >= 9 || text[i] < '0' || text[i] > '9')
			return FALSE;
		n = n * 10 + (guint)(text[i] - '0');
	}
	*value = n;
	return TRUE;
}

static gboolean
param_number(
	GHashTable  *params,
	const gchar *name,
	guint       *value
){
	return address_number(params != NULL ? g_hash_table_lookup(params, name) : NULL, value);
}

/* ?to=: at most 256 bytes as written, its value percent-decoded valid
 * UTF-8 with no NUL; NULL otherwise (the item's first page). */
static gchar *
to_fragment(HtmxRequest *request)
{
	const gchar *query = htmx_request_get_query(request);
	g_auto(GStrv) parts = NULL;
	guint i;

	if (query == NULL)
		return NULL;
	parts = g_strsplit(query, "&", 0);
	for (i = 0; parts[i] != NULL; i++) {
		gchar *value;

		if (!g_str_has_prefix(parts[i], "to="))
			continue;
		if (strlen(parts[i] + 3) == 0 || strlen(parts[i] + 3) > AXIS_BOOK_CHAPTER_MAX_TO)
			return NULL;
		value = g_uri_unescape_string(parts[i] + 3, NULL);
		if (value == NULL || !g_utf8_validate(value, -1, NULL)) {
			g_free(value);
			return NULL;
		}
		return value;
	}
	return NULL;
}

static HtmxResponse *
not_found(HtmxRequest *request)
{
	return axis_web_error_respond(request, 404, "Not found", NOT_FOUND_TEXT);
}

static HtmxResponse *
may_not(HtmxRequest *request)
{
	return axis_web_error_respond(request, 403, "Not allowed", MAY_NOT_TEXT);
}

static HtmxResponse *
refused(
	HtmxRequest *request,
	guint        status
){
	if (status == 503) {
		HtmxResponse *response = axis_web_error_respond(request, 503, "The disk is not there", "The disk that holds "
			"this book's file is offline or does not answer. Try again when it is back.");

		htmx_response_add_header(response, "Retry-After", "5");
		return response;
	}
	return not_found(request);
}

static gchar *
read_href(
	gint64 book_id,
	guint  n,
	guint  p
){
	if (p == 0)
		return g_strdup_printf("/books/%" G_GINT64_FORMAT "/read/%u", book_id, n);
	return g_strdup_printf("/books/%" G_GINT64_FORMAT "/read/%u/%u", book_id, n, p);
}

/* A lang taken from the book's file: letters, digits and hyphens. */
static gboolean
lang_ok(const gchar *lang)
{
	gsize i;

	if (lang == NULL || lang[0] == '\0' || strlen(lang) > AXIS_BOOK_CHAPTER_MAX_LANG || !g_ascii_isalpha(lang[0]))
		return FALSE;
	for (i = 0; lang[i] != '\0'; i++) {
		if (!g_ascii_isalnum(lang[i]) && lang[i] != '-')
			return FALSE;
	}
	return TRUE;
}

static HtmxNode *
link_node(
	const gchar *href,
	const gchar *label,
	const gchar *css
){
	HtmxNode *a = htmx_node_new("a");

	htmx_element_set_attribute(HTMX_ELEMENT(a), "href", href);
	if (css != NULL)
		htmx_element_add_class(HTMX_ELEMENT(a), css);
	add(a, text_run(label));
	return a;
}

static HtmxNode *
para(
	const gchar *css,
	const gchar *text
){
	HtmxNode *p = htmx_node_new("p");

	if (css != NULL)
		htmx_element_add_class(HTMX_ELEMENT(p), css);
	add(p, text_run(text));
	return p;
}

/* The reader's wrapper: out of htmx's history (section 6d, "Nothing kept
 * in the browser"). */
static HtmxNode *
reader_wrapper(void)
{
	HtmxNode *div = htmx_node_new("div");

	htmx_element_add_class(HTMX_ELEMENT(div), "book-reader");
	htmx_element_set_attribute(HTMX_ELEMENT(div), "hx-history", "false");
	return div;
}

static HtmxNode *
heading(
	const gchar *title,
	const gchar *authors
){
	HtmxNode *head = htmx_node_new("div");
	HtmxNode *h1 = htmx_node_new("h1");
	HtmxNode *bdi = htmx_node_new("bdi");

	htmx_element_add_class(HTMX_ELEMENT(head), "book-reader-head");
	add(bdi, text_run(title));
	add(h1, bdi);
	add(head, h1);
	if (authors != NULL) {
		g_autofree gchar *by = g_strdup_printf("by %s", authors);

		add(head, para("book-reader-by", by));
	}
	return head;
}

static HtmxNode *
download_link(gint64 book_id)
{
	g_autofree gchar *href = g_strdup_printf("/books/%" G_GINT64_FORMAT "/file", book_id);
	HtmxNode *a = link_node(href, "Download", "button");

	htmx_element_set_attribute(HTMX_ELEMENT(a), "download", "");
	/* A file, not a page: htmx does not boost it. */
	htmx_element_set_attribute(HTMX_ELEMENT(a), "hx-boost", "false");
	return a;
}

/* ── The contents ───────────────────────────────────────────────── */

typedef struct
{
	Opened    o;
	gboolean  write_place;
	/* The place. */
	gint64    place_file;
	guint     place_item;
	guint     place_page;
	gboolean  place_elsewhere;	/* kept in another file of the book */
	HtmxNode *content;	/* built on the thread */
} ContentsWork;

static void
contents_work_free(gpointer data)
{
	ContentsWork *work = data;

	opened_clear(&work->o);
	g_clear_object(&work->content);
	g_free(work);
}

static gboolean
read_place(
	AxisBooks  *self,
	gint64      user_id,
	gint64      book_id,
	gint64     *file,
	guint      *item,
	guint      *page,
	gboolean   *found,
	GError    **error
){
	g_autoptr(AxisDbResult) result = NULL;
	g_autofree gchar *user = g_strdup_printf("%" G_GINT64_FORMAT, user_id);
	g_autofree gchar *book = g_strdup_printf("%" G_GINT64_FORMAT, book_id);
	const gchar *params[2];
	gint64 n = 0;

	*found = FALSE;
	*file = 0;
	params[0] = user;
	params[1] = book;
	if (!axis_db_pool_exec(self->pool, "SELECT coalesce(book_file_id, 0), item, page FROM book_place"
	    " WHERE user_id = $1 AND book_id = $2", 2, params, &result, error))
		return FALSE;
	if (axis_db_result_get_n_rows(result) == 0)
		return TRUE;
	*found = TRUE;
	axis_db_result_get_int64(result, 0, 0, file);
	axis_db_result_get_int64(result, 0, 1, &n);
	*item = (guint)n;
	axis_db_result_get_int64(result, 0, 2, &n);
	*page = (guint)n;
	return TRUE;
}

/* Where "Continue reading" or "Start reading" leads; *@continues when the
 * place kept is in this file and at an item that is there. */
static gchar *
start_href(
	AxisBooks  *self,
	Opened     *o,
	gboolean   *continues,
	gboolean   *elsewhere,
	GError    **error
){
	gint64 file = 0;
	guint item = 0;
	guint page = 0;
	gboolean found = FALSE;
	gint first;

	*continues = FALSE;
	*elsewhere = FALSE;
	if (!read_place(self, o->user_id, o->book_id, &file, &item, &page, &found, error))
		return NULL;
	if (found && file == o->row.book_file_id && item >= 1 && item <= axis_book_epub_get_n_spine(o->epub)) {
		*continues = TRUE;
		return read_href(o->book_id, item, page);
	}
	*elsewhere = found;
	first = linear_from(o->epub, 0, 1);
	return read_href(o->book_id, first >= 0 ? (guint)first + 1 : 1, 0);
}

/* An entry's target: the spine's item of its name, with ?to= for a
 * fragment; NULL when it is not an item of the spine. */
static gchar *
entry_href(
	Opened                      *o,
	const AxisBookContentsEntry *entry
){
	gint item;
	gint spine;

	if (entry->name == NULL || (item = axis_book_epub_find_item(o->epub, entry->name)) < 0 ||
	    (spine = axis_book_epub_spine_of_item(o->epub, (guint)item)) < 0)
		return NULL;
	if (entry->fragment != NULL) {
		g_autofree gchar *to = axis_book_percent_encode(entry->fragment);

		return g_strdup_printf("/books/%" G_GINT64_FORMAT "/read/%d?to=%s", o->book_id, spine + 1, to);
	}
	return read_href(o->book_id, (guint)spine + 1, 0);
}

/* The contents' list, levels nested as ol within li. */
static HtmxNode *
contents_list(Opened *o)
{
	Prepared *prepared = axis_book_epub_get_data(o->epub);
	HtmxNode *lists[AXIS_BOOK_CONTENTS_MAX_LEVELS + 1];
	HtmxNode *items[AXIS_BOOK_CONTENTS_MAX_LEVELS + 1];
	guint level = 1;
	guint i;

	memset(items, 0, sizeof(items));
	lists[1] = htmx_node_new("ol");
	htmx_element_add_class(HTMX_ELEMENT(lists[1]), "book-contents");
	if (prepared == NULL || prepared->contents == NULL) {
		/* The spine in order, each item named "Part N". */
		guint n = axis_book_epub_get_n_spine(o->epub);

		for (i = 0; i < n; i++) {
			const AxisBookEpubSpine *s = axis_book_epub_get_spine(o->epub, i);
			const AxisBookEpubItem *it = axis_book_epub_get_item(o->epub, s->item);
			g_autofree gchar *label = g_strdup_printf("Part %u", i + 1);
			HtmxNode *li = htmx_node_new("li");

			if (s->linear && g_strcmp0(it->media_type, READ_MEDIA_TYPE) == 0) {
				g_autofree gchar *href = read_href(o->book_id, i + 1, 0);

				add(li, link_node(href, label, NULL));
			} else {
				add(li, text_run(label));
			}
			add(lists[1], li);
		}
		return lists[1];
	}
	for (i = 0; i < prepared->contents->len; i++) {
		const AxisBookContentsEntry *entry = g_ptr_array_index(prepared->contents, i);
		g_autofree gchar *href = entry_href(o, entry);
		guint want = CLAMP(entry->level, 1, AXIS_BOOK_CONTENTS_MAX_LEVELS);
		HtmxNode *li = htmx_node_new("li");

		/* A deeper level opens an ol in the item before; a shallower one
		 * closes them. */
		while (level < want && items[level] != NULL) {
			lists[level + 1] = htmx_node_new("ol");
			items[level + 1] = NULL;
			level++;
		}
		while (level > want) {
			if (items[level] != NULL)
				add(lists[level], items[level]);
			items[level] = NULL;
			add(items[level - 1], lists[level]);
			level--;
		}
		if (href != NULL)
			add(li, link_node(href, entry->label, NULL));
		else
			add(li, text_run(entry->label));
		if (items[level] != NULL)
			add(lists[level], items[level]);
		items[level] = li;
	}
	while (level > 1) {
		if (items[level] != NULL)
			add(lists[level], items[level]);
		add(items[level - 1], lists[level]);
		level--;
	}
	if (items[1] != NULL)
		add(lists[1], items[1]);
	return lists[1];
}

static void
contents_run(
	AxisBooks *self,
	gpointer   data
){
	ContentsWork *work = data;
	Opened *o = &work->o;
	HtmxNode *wrapper;
	HtmxNode *actions;
	g_autofree gchar *start = NULL;
	gboolean continues = FALSE;
	gboolean elsewhere = FALSE;

	if (!open_book(self, o)) {
		if (o->error != NULL || o->problem == NULL)
			return;
	}
	wrapper = reader_wrapper();
	add(wrapper, heading(o->row.title, o->row.authors));
	if (o->problem != NULL) {
		g_autofree gchar *why = g_strdup_printf("Axis cannot show this book: %s.", o->problem);

		add(wrapper, para(NULL, why));
		if (o->may_download)
			add(wrapper, download_link(o->book_id));
		work->content = wrapper;
		return;
	}
	start = start_href(self, o, &continues, &elsewhere, &o->error);
	if (start == NULL) {
		g_object_unref(wrapper);
		return;
	}
	actions = htmx_node_new("p");
	htmx_element_add_class(HTMX_ELEMENT(actions), "book-reader-actions");
	add(actions, link_node(start, continues ? "Continue reading" : "Start reading", "button button-primary"));
	if (o->may_download)
		add(actions, download_link(o->book_id));
	add(wrapper, actions);
	if (elsewhere)
		add(wrapper, para("book-reader-note", "Your place was in another file of this book, which Axis no longer "
			"has, so reading starts again."));
	if (axis_book_epub_get_pre_paginated(o->epub))
		add(wrapper, para("book-reader-note", "This book is laid out page by page, such as a picture book. Axis shows "
			"its text and pictures in one column, and it may read better downloaded."));
	{
		HtmxNode *nav = htmx_node_new("nav");
		HtmxNode *h2 = htmx_node_new("h2");

		htmx_element_set_attribute(HTMX_ELEMENT(nav), "aria-label", "Contents");
		add(h2, text_run("Contents"));
		add(nav, h2);
		add(nav, contents_list(o));
		add(wrapper, nav);
	}
	work->content = wrapper;
}

static HtmxResponse *
contents_done(
	AxisBooks   *self,
	HtmxRequest *request,
	gpointer     data
){
	ContentsWork *work = data;
	g_autofree gchar *title = NULL;

	if (work->o.error != NULL)
		return axis_web_internal_error(request, work->o.error);
	if (work->content == NULL)
		return refused(request, work->o.status != 0 ? work->o.status : 404);
	title = g_strdup_printf("%s: contents", work->o.row.title);
	return axis_web_page_respond(request, title, work->content);
}

static HtmxResponse *
handle_contents(
	HtmxRequest *request,
	GHashTable  *params,
	gpointer     user_data
){
	AxisBooks *self = user_data;
	ContentsWork *work;
	guint id = 0;

	if (!param_number(params, "id", &id))
		return not_found(request);
	if (!axis_web_request_may_handle_books(request))
		return may_not(request);
	work = g_new0(ContentsWork, 1);
	work->o.fd = -1;
	work->o.book_id = id;
	work->o.user_id = axis_web_request_get_user_id(request);
	work->o.may_download = TRUE;
	return gate_enter(self, &self->reader->renders, request, contents_run, contents_done, work, contents_work_free);
}

/* ── A page of a chapter ────────────────────────────────────────── */

typedef struct
{
	Opened           o;
	guint            n;	/* the spine's item, 1-based */
	guint            p;	/* the page, 1-based; 0 with @last */
	gboolean         last;
	gchar           *to;
	gboolean         write_place;
	/* Found. */
	gchar           *redirect;
	gchar           *chapter_problem;
	guint            n_pages;
	gboolean         cut;
	gint             previous;	/* the spine's index of the previous readable item, or -1 */
	gint             next;
	HtmxNode        *content;
	GHashTable      *pixels;	/* the manifest's item -> its pixels */
} PageWork;

static void
page_work_free(gpointer data)
{
	PageWork *work = data;

	opened_clear(&work->o);
	g_free(work->to);
	g_free(work->redirect);
	g_free(work->chapter_problem);
	g_clear_object(&work->content);
	g_clear_pointer(&work->pixels, g_hash_table_unref);
	g_free(work);
}

typedef struct
{
	Opened     *o;
	GHashTable *pixels;
	gint       *reads;
} Pixels;

/* An image's pixels by its header, read from the first bytes of its entry
 * (0 when it cannot be read or is not within the bounds of one). */
static guint64
image_pixels(
	guint    item,
	gpointer data
){
	Pixels *px = data;
	gpointer known;
	g_autofree guint8 *head = NULL;
	gsize length = 0;
	const gchar *why = NULL;
	AxisBookImageInfo info;
	guint64 pixels = 0;

	if (g_hash_table_lookup_extended(px->pixels, GUINT_TO_POINTER(item), NULL, &known))
		return (guint64)GPOINTER_TO_SIZE(known);
	g_atomic_int_inc(px->reads);
	if (axis_book_epub_get_item_size(px->o->epub, item) <= AXIS_BOOK_IMAGE_MAX_BYTES &&
	    axis_book_epub_read_item_head(px->o->epub, &px->o->src, item, AXIS_BOOK_IMAGE_HEAD_BYTES, &head, &length,
	    &why) == AXIS_BOOK_FILE_OK && axis_book_image_read(head, length, FALSE, &info, &why))
		pixels = (guint64)info.width * info.height;
	g_hash_table_insert(px->pixels, GUINT_TO_POINTER(item), GSIZE_TO_POINTER((gsize)pixels));
	return pixels;
}

/* The place, when it changed. */
static gboolean
write_place(
	AxisBooks  *self,
	PageWork   *work,
	GError    **error
){
	g_autofree gchar *user = g_strdup_printf("%" G_GINT64_FORMAT, work->o.user_id);
	g_autofree gchar *book = g_strdup_printf("%" G_GINT64_FORMAT, work->o.book_id);
	g_autofree gchar *file = g_strdup_printf("%" G_GINT64_FORMAT, work->o.row.book_file_id);
	g_autofree gchar *item = g_strdup_printf("%u", work->n);
	g_autofree gchar *page = g_strdup_printf("%u", work->p);
	const gchar *params[5];

	params[0] = user;
	params[1] = book;
	params[2] = file;
	params[3] = item;
	params[4] = page;
	return axis_db_pool_exec(self->pool, "INSERT INTO book_place AS p (user_id, book_id, book_file_id, item, page)"
		" VALUES ($1, $2, $3, $4, $5) ON CONFLICT (user_id, book_id) DO UPDATE SET book_file_id = EXCLUDED.book_file_id,"
		" item = EXCLUDED.item, page = EXCLUDED.page, updated_at = now()"
		" WHERE (p.book_file_id, p.item, p.page) IS DISTINCT FROM (EXCLUDED.book_file_id, EXCLUDED.item, EXCLUDED.page)",
		5, params, NULL, error);
}

/* Previous, Contents and Next. */
static HtmxNode *
page_nav(PageWork *work)
{
	HtmxNode *nav = htmx_node_new("nav");
	gint64 id = work->o.book_id;
	g_autofree gchar *contents = g_strdup_printf("/books/%" G_GINT64_FORMAT "/read", id);

	htmx_element_add_class(HTMX_ELEMENT(nav), "book-reader-nav");
	htmx_element_set_attribute(HTMX_ELEMENT(nav), "aria-label", "Pages");
	if (work->p > 1) {
		g_autofree gchar *href = read_href(id, work->n, work->p - 1);

		add(nav, link_node(href, "Previous", "button"));
	} else if (work->previous >= 0) {
		g_autofree gchar *href = g_strdup_printf("/books/%" G_GINT64_FORMAT "/read/%d/last", id, work->previous + 1);

		add(nav, link_node(href, "Previous", "button"));
	}
	add(nav, link_node(contents, "Contents", "button"));
	if (work->p >= 1 && work->p < work->n_pages) {
		g_autofree gchar *href = read_href(id, work->n, work->p + 1);

		add(nav, link_node(href, "Next", "button"));
	} else if (work->next >= 0) {
		g_autofree gchar *href = read_href(id, (guint)work->next + 1, 0);

		add(nav, link_node(href, "Next", "button"));
	}
	if (work->n_pages > 0) {
		g_autofree gchar *where = g_strdup_printf("Page %u of %u", work->p, work->n_pages);

		add(nav, text_run(" "));
		{
			HtmxNode *span = htmx_node_new("span");

			htmx_element_add_class(HTMX_ELEMENT(span), "book-reader-where");
			add(span, text_run(where));
			add(nav, span);
		}
	}
	return nav;
}

static void
page_run(
	AxisBooks *self,
	gpointer   data
){
	PageWork *work = data;
	Opened *o = &work->o;
	const AxisBookEpubSpine *spine;
	const AxisBookEpubItem *item;
	g_autofree gchar *xhtml = NULL;
	gsize length = 0;
	const gchar *why = NULL;
	g_autoptr(AxisBookChapter) chapter = NULL;
	AxisBookChapterContext cctx;
	AxisBookPageContext pctx;
	Pixels px;
	HtmxNode *wrapper;
	HtmxNode *article;

	work->previous = -1;
	work->next = -1;
	if (!open_book(self, o)) {
		if (o->problem != NULL)
			work->chapter_problem = g_strdup(o->problem);
		return;
	}
	if (work->n > axis_book_epub_get_n_spine(o->epub)) {
		o->status = 404;
		return;
	}
	spine = axis_book_epub_get_spine(o->epub, work->n - 1);
	item = axis_book_epub_get_item(o->epub, spine->item);
	work->previous = linear_from(o->epub, (gint)work->n - 2, -1);
	work->next = linear_from(o->epub, (gint)work->n, 1);
	if (g_strcmp0(item->media_type, READ_MEDIA_TYPE) != 0) {
		work->chapter_problem = g_strdup("it is a part of the book that Axis does not show");
	} else if (axis_book_epub_read_item(o->epub, &o->src, spine->item, AXIS_BOOK_CHAPTER_MAX_BYTES, &xhtml, &length,
		&why) != AXIS_BOOK_FILE_OK) {
		work->chapter_problem = g_strdup(why);
	} else {
		axis_book_chapter_context_init(&cctx, o->epub, work->n - 1, o->row.title);
		chapter = axis_book_chapter_read(xhtml, length, &cctx, &why);
		if (chapter == NULL)
			work->chapter_problem = g_strdup(why);
	}
	if (work->last) {
		/* 303 to its last page, or to its first address, which says why. */
		work->redirect = chapter != NULL ? read_href(o->book_id, work->n, axis_book_chapter_get_n_pages(chapter)) :
			read_href(o->book_id, work->n, 0);
		return;
	}
	if (chapter != NULL) {
		work->n_pages = axis_book_chapter_get_n_pages(chapter);
		work->cut = axis_book_chapter_get_cut(chapter);
		if (work->to != NULL) {
			guint id = axis_book_chapter_id_of(chapter, work->to);
			guint page = id > 0 ? axis_book_chapter_page_of_id(chapter, id) : 0;

			if (page > 0) {
				work->redirect = g_strdup_printf("/books/%" G_GINT64_FORMAT "/read/%u/%u#bk-%u", o->book_id, work->n,
					page, id);
				return;
			}
		}
		if (work->p == 0)
			work->p = 1;
		if (work->p > work->n_pages) {
			o->status = 404;
			return;
		}
	} else if (work->p > 1) {
		o->status = 404;
		return;
	}

	wrapper = reader_wrapper();
	add(wrapper, heading(o->row.title, o->row.authors));
	add(wrapper, page_nav(work));
	article = htmx_node_new("article");
	htmx_element_add_class(HTMX_ELEMENT(article), "book-text");
	/* Nothing in the book's content is processed by htmx. */
	htmx_element_set_attribute(HTMX_ELEMENT(article), "hx-disable", "");
	if (lang_ok(o->row.language))
		htmx_element_set_attribute(HTMX_ELEMENT(article), "lang", o->row.language);
	if (chapter != NULL) {
		memset(&pctx, 0, sizeof(pctx));
		pctx.book_id = o->book_id;
		pctx.file_id = o->row.book_file_id;
		pctx.spine = work->n - 1;
		pctx.page = work->p;
		work->pixels = g_hash_table_new(g_direct_hash, g_direct_equal);
		px.o = o;
		px.pixels = work->pixels;
		px.reads = &self->reader->head_reads;
		pctx.image_pixels = image_pixels;
		pctx.data = &px;
		add(article, axis_books_read_page_content(chapter, &pctx));
		if (work->cut && work->p == work->n_pages)
			add(article, para("book-reader-note", AXIS_BOOK_CHAPTER_PAGES_CUT_NOTE));
	} else {
		g_autofree gchar *text = g_strdup_printf("Axis cannot show this chapter: %s.", work->chapter_problem);

		add(article, para(NULL, text));
		if (o->may_download)
			add(article, download_link(o->book_id));
	}
	add(wrapper, article);
	add(wrapper, page_nav(work));
	work->content = wrapper;

	/* A page shown is the person's place, when they came to it themselves. */
	if (chapter != NULL && work->write_place) {
		g_autoptr(GError) local = NULL;

		if (!write_place(self, work, &local))
			g_warning("books: the place in book %" G_GINT64_FORMAT " could not be kept: %s", o->book_id,
				local->message);
	}
}

static HtmxResponse *
page_done(
	AxisBooks   *self,
	HtmxRequest *request,
	gpointer     data
){
	PageWork *work = data;
	g_autofree gchar *title = NULL;

	if (work->o.error != NULL)
		return axis_web_internal_error(request, work->o.error);
	if (work->redirect != NULL)
		return axis_web_auth_redirect(request, work->redirect);
	if (work->content == NULL && work->chapter_problem != NULL && work->o.epub == NULL) {
		/* The book's container cannot be read: its contents say why. */
		g_autofree gchar *contents = g_strdup_printf("/books/%" G_GINT64_FORMAT "/read", work->o.book_id);
		g_autofree gchar *text = g_strdup_printf("Axis cannot show this book: %s.", work->chapter_problem);

		return axis_web_error_respond_link(request, 200, "Not shown", text, contents, "Open the book's contents");
	}
	if (work->content == NULL)
		return refused(request, work->o.status != 0 ? work->o.status : 404);
	title = work->n_pages > 1 ? g_strdup_printf("%s: part %u, page %u", work->o.row.title, work->n, work->p) :
		g_strdup_printf("%s: part %u", work->o.row.title, work->n);
	return axis_web_page_respond(request, title, work->content);
}

/* The place is written only for a page the person came to from Axis's own
 * pages or by an address typed or kept (Sec-Fetch-Site same-origin or
 * none, or a browser that sends none): never for a link from another site. */
static gboolean
own_navigation(HtmxRequest *request)
{
	SoupServerMessage *message = htmx_request_get_message(request);
	SoupMessageHeaders *headers = message != NULL ? soup_server_message_get_request_headers(message) : NULL;
	const gchar *site = headers != NULL ? soup_message_headers_get_one(headers, "Sec-Fetch-Site") : NULL;

	return site == NULL || g_ascii_strcasecmp(site, "same-origin") == 0 || g_ascii_strcasecmp(site, "none") == 0;
}

static HtmxResponse *
page_request(
	HtmxRequest *request,
	GHashTable  *params,
	AxisBooks   *self,
	gboolean     with_page,
	gboolean     last
){
	PageWork *work;
	guint id = 0;
	guint n = 0;
	guint p = 0;

	if (!param_number(params, "id", &id) || !param_number(params, "n", &n) || n > AXIS_BOOK_EPUB_MAX_SPINE ||
	    (with_page && (!param_number(params, "p", &p) || p > AXIS_BOOK_CHAPTER_MAX_PAGES)))
		return not_found(request);
	if (!axis_web_request_may_handle_books(request))
		return may_not(request);
	work = g_new0(PageWork, 1);
	work->o.fd = -1;
	work->o.book_id = id;
	work->o.user_id = axis_web_request_get_user_id(request);
	work->o.may_download = TRUE;
	work->n = n;
	work->p = p;
	work->last = last;
	work->to = with_page || last ? NULL : to_fragment(request);
	/* A ?to= that leads elsewhere, and /last, write nothing; one that is
	 * not followed shows the first page, which is a place. */
	work->write_place = !last && own_navigation(request) && axis_web_request_get_user_id(request) != 0;
	return gate_enter(self, &self->reader->renders, request, page_run, page_done, work, page_work_free);
}

static HtmxResponse *
handle_item(
	HtmxRequest *request,
	GHashTable  *params,
	gpointer     user_data
){
	return page_request(request, params, user_data, FALSE, FALSE);
}

static HtmxResponse *
handle_page(
	HtmxRequest *request,
	GHashTable  *params,
	gpointer     user_data
){
	const gchar *p = params != NULL ? g_hash_table_lookup(params, "p") : NULL;

	if (g_strcmp0(p, "last") == 0)
		return page_request(request, params, user_data, FALSE, TRUE);
	return page_request(request, params, user_data, TRUE, FALSE);
}

/* ── Images ─────────────────────────────────────────────────────── */

typedef struct
{
	Opened   o;
	guint    f;	/* the book's file, as the address says */
	guint    m;	/* the manifest's item, 1-based */
	GBytes  *bytes;
	const gchar *type;
} ImageWork;

static void
image_work_free(gpointer data)
{
	ImageWork *work = data;

	opened_clear(&work->o);
	g_clear_pointer(&work->bytes, g_bytes_unref);
	g_free(work);
}

static void
image_run(
	AxisBooks *self,
	gpointer   data
){
	ImageWork *work = data;
	Opened *o = &work->o;
	g_autofree gchar *bytes = NULL;
	gsize length = 0;
	const gchar *why = NULL;
	AxisBookImageInfo info;

	if (!open_book(self, o))
		return;
	/* f is the book's file; m an item of its manifest. */
	if ((gint64)work->f != o->row.book_file_id || work->m > axis_book_epub_get_n_items(o->epub)) {
		o->status = 404;
		return;
	}
	/* At most 10 MiB inflated (and 16 MiB packed, the container's bound);
	 * then its first bytes, its dimensions and its frames. */
	if (axis_book_epub_read_item(o->epub, &o->src, work->m - 1, AXIS_BOOK_IMAGE_MAX_BYTES, &bytes, &length, &why) !=
	    AXIS_BOOK_FILE_OK || !axis_book_image_read((const guint8 *)bytes, length, TRUE, &info, &why)) {
		o->status = 404;
		return;
	}
	work->type = axis_book_image_content_type(info.type);
	work->bytes = g_bytes_new_take(g_steal_pointer(&bytes), length);
}

static HtmxResponse *
image_done(
	AxisBooks   *self,
	HtmxRequest *request,
	gpointer     data
){
	ImageWork *work = data;
	HtmxResponse *response;

	if (work->o.error != NULL)
		return axis_web_internal_error(request, work->o.error);
	if (work->bytes == NULL)
		return refused(request, work->o.status != 0 ? work->o.status : 404);
	response = htmx_response_new();
	htmx_response_set_content_type(response, work->type);
	htmx_response_set_bytes(response, work->bytes);
	htmx_response_add_header(response, "Content-Disposition", "inline");
	/* The type its first bytes proved, never sniffed; the sandboxing policy
	 * appended after the page's (the shell adds the security headers and
	 * no-store with htmx_response_add_header(), which keeps one value a
	 * name: an appended one is written after them, and both reach the
	 * browser). */
	htmx_response_append_header(response, "Content-Security-Policy", AXIS_WEB_PREVIEW_SANDBOX_CSP);
	return response;
}

static HtmxResponse *
handle_image(
	HtmxRequest *request,
	GHashTable  *params,
	gpointer     user_data
){
	AxisBooks *self = user_data;
	ImageWork *work;
	guint id = 0;
	guint f = 0;
	guint m = 0;

	if (!param_number(params, "id", &id) || !param_number(params, "f", &f) || !param_number(params, "m", &m) ||
	    m > AXIS_BOOK_EPUB_MAX_MANIFEST)
		return not_found(request);
	if (!axis_web_request_may_handle_books(request))
		return may_not(request);
	work = g_new0(ImageWork, 1);
	work->o.fd = -1;
	work->o.book_id = id;
	work->f = f;
	work->m = m;
	return gate_enter(self, &self->reader->images, request, image_run, image_done, work, image_work_free);
}

/* ── Download ───────────────────────────────────────────────────── */

typedef struct
{
	AxisBooks *owner;
	gint64     book_id;
} DownloadWork;

static void
download_work_free(gpointer data)
{
	DownloadWork *work = data;

	axis_books_unref(work->owner);
	g_free(work);
}

/* On the preview's thread: the book's file in a folder Axis keeps, of any
 * format; its name as filed; the type of its format. */
static gboolean
download_resolve(
	gpointer                  data,
	AxisWebPreviewAttachment *attachment,
	GError                  **error
){
	DownloadWork *work = data;
	BookRow row;
	const gchar *slash;

	if (!read_book_row(work->owner, work->book_id, &row, error))
		return FALSE;
	if (row.exists && row.book_file_id != 0) {
		attachment->file_id = row.file_id;
		slash = strrchr(row.rel_path, '/');
		attachment->name = g_strdup(slash != NULL ? slash + 1 : row.rel_path);
		attachment->content_type = format_type(row.format);
	} else {
		attachment->status = 404;
		attachment->heading = "Not found";
		attachment->message = NOT_FOUND_TEXT;
	}
	book_row_clear(&row);
	return TRUE;
}

static HtmxResponse *
handle_file(
	HtmxRequest *request,
	GHashTable  *params,
	gpointer     user_data
){
	AxisBooks *self = user_data;
	DownloadWork *work;
	guint id = 0;

	if (!param_number(params, "id", &id))
		return not_found(request);
	if (!axis_web_request_may_handle_books(request))
		return may_not(request);
	if (self->preview == NULL)
		return not_found(request);
	work = g_new0(DownloadWork, 1);
	work->owner = axis_books_ref(self);
	work->book_id = id;
	return axis_web_preview_serve_attachment(self->preview, request, download_resolve, work, download_work_free);
}

/* ── The book's page ────────────────────────────────────────────── */

void
axis_books_read_offer_clear(AxisBooksReadOffer *offer)
{
	g_free(offer->format);
	g_free(offer->problem);
	g_free(offer->read_href);
	memset(offer, 0, sizeof(*offer));
}

gboolean
axis_books_read_offer(
	AxisBooks           *self,
	gint64               book_id,
	gint64               user_id,
	AxisBooksReadOffer  *offer,
	GError             **error
){
	Opened o;
	gboolean elsewhere = FALSE;

	memset(offer, 0, sizeof(*offer));
	memset(&o, 0, sizeof(o));
	o.fd = -1;
	o.book_id = book_id;
	o.user_id = user_id;
	if (!read_book_row(self, book_id, &o.row, error))
		return FALSE;
	offer->has_file = o.row.exists && o.row.book_file_id != 0;
	offer->format = g_strdup(o.row.format);
	if (!offer->has_file || !readable_format(o.row.format)) {
		opened_clear(&o);
		return TRUE;
	}
	book_row_clear(&o.row);
	if (!open_book(self, &o)) {
		if (o.error != NULL) {
			g_propagate_error(error, g_steal_pointer(&o.error));
			opened_clear(&o);
			return FALSE;
		}
		offer->problem = g_steal_pointer(&o.problem);
		if (offer->problem == NULL && o.status == 503)
			offer->problem = g_strdup("the disk that holds its file is offline");
		opened_clear(&o);
		return TRUE;
	}
	offer->readable = TRUE;
	offer->read_href = start_href(self, &o, &offer->continues, &elsewhere, error);
	opened_clear(&o);
	return offer->read_href != NULL;
}

HtmxNode *
axis_books_read_offer_card(
	gint64                    book_id,
	const AxisBooksReadOffer *offer
){
	HtmxNode *card = axis_web_storage_card("Read");
	HtmxNode *line = htmx_node_new("p");

	htmx_element_set_id(HTMX_ELEMENT(card), "read");
	htmx_element_add_class(HTMX_ELEMENT(line), "book-reader-actions");
	if (offer->readable)
		add(line, link_node(offer->read_href, offer->continues ? "Continue reading" : "Start reading",
			"button button-primary"));
	add(line, download_link(book_id));
	add(card, line);
	if (g_strcmp0(offer->format, "pdf") == 0) {
		add(card, para(NULL, "This book is a PDF. Download it to read it."));
	} else if (g_strcmp0(offer->format, "mobi") == 0 || g_strcmp0(offer->format, "azw") == 0 ||
	           g_strcmp0(offer->format, "azw3") == 0) {
		g_autofree gchar *upper = g_ascii_strup(offer->format, -1);
		/* "a MOBI file", "an AZW3 file". */
		g_autofree gchar *text = g_strdup_printf("This book is %s %s file. Download it to read it.",
			upper[0] == 'A' ? "an" : "a", upper);

		add(card, para(NULL, text));
	} else if (offer->problem != NULL) {
		g_autofree gchar *text = g_strdup_printf("Axis cannot show this book: %s. Download it to read it.",
			offer->problem);

		add(card, para(NULL, text));
	}
	return card;
}

/* ── Routes ─────────────────────────────────────────────────────── */

void
axis_books_read_register(
	AxisBooks *self,
	AxisWeb   *web
){
	axis_web_route_full(web, HTMX_METHOD_GET, "/books/:id/read", AXIS_WEB_ROUTE_DEFAULT, handle_contents, self);
	axis_web_route_full(web, HTMX_METHOD_GET, "/books/:id/read/image/:f/:m", AXIS_WEB_ROUTE_DEFAULT, handle_image,
		self);
	axis_web_route_full(web, HTMX_METHOD_GET, "/books/:id/read/:n", AXIS_WEB_ROUTE_DEFAULT, handle_item, self);
	axis_web_route_full(web, HTMX_METHOD_GET, "/books/:id/read/:n/:p", AXIS_WEB_ROUTE_DEFAULT, handle_page, self);
	axis_web_route_full(web, HTMX_METHOD_GET, "/books/:id/file", AXIS_WEB_ROUTE_DEFAULT, handle_file, self);
}
