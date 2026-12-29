/*
 * axis-books.c - the Books module: its lifetime, settings and jobs, a
 * book's state, and adding, changing, removing and reading books
 * SPDX-License-Identifier: AGPL-3.0-or-later
 */

#include "modules/books/axis-books-private.h"

#include <string.h>

#include <stdio.h>

#include <json-glib/json-glib.h>

#include "core/axis-region.h"
#include "core/axis-setting.h"
#include "jobs/axis-job-builtin.h"
#include "jobs/axis-job-context.h"
#include "jobs/axis-job-error.h"
#include "jobs/axis-job-registry.h"
#include "library/axis-library-name.h"
#include "modules/books/axis-books-calibre.h"
#include "modules/books/axis-books-convert.h"
#include "modules/books/axis-books-follows.h"
#include "modules/books/axis-books-import-folder.h"
#include "modules/books/axis-books-irc.h"
#include "modules/books/axis-books-mail.h"
#include "modules/books/axis-books-source.h"
#include "modules/books/axis-books-read.h"
#include "download/axis-download.h"
#include "indexer/axis-indexer.h"
#include "quality/axis-quality-store.h"

G_DEFINE_QUARK(axis-books-error-quark, axis_books_error)

/* ── Settings ───────────────────────────────────────────────────── */

static gboolean
contact_validate(
	const gchar  *text,
	gchar       **reason
){
	if (axis_meta_contact_valid(text))
		return TRUE;
	*reason = g_strdup("must be an e-mail address of printable characters, without spaces, quotes, brackets, "
		"commas or semicolons");
	return FALSE;
}

/* The converter's folder: an absolute path, with no "." or ".." in it. */
static gboolean
converter_dir_validate(
	const gchar  *text,
	gchar       **reason
){
	g_auto(GStrv) parts = NULL;
	guint i;

	if (text == NULL || text[0] != '/' || !g_utf8_validate(text, -1, NULL)) {
		*reason = g_strdup("must be an absolute path, such as " AXIS_BOOKS_CONVERTER_DIR_DEFAULT);
		return FALSE;
	}
	parts = g_strsplit(text, "/", 0);
	for (i = 0; parts[i] != NULL; i++) {
		const gchar *p;

		if (strcmp(parts[i], ".") == 0 || strcmp(parts[i], "..") == 0) {
			*reason = g_strdup("must not have . or .. in it");
			return FALSE;
		}
		for (p = parts[i]; *p != '\0'; p++) {
			if ((guchar)*p < 0x20 || *p == 0x7f) {
				*reason = g_strdup("must be printable characters");
				return FALSE;
			}
		}
	}
	return TRUE;
}

/* A client id goes in a request to Hardcover: printable, no space. */
static gboolean
client_validate(
	const gchar  *text,
	gchar       **reason
){
	const gchar *p;

	for (p = text; *p != '\0'; p++) {
		if (!g_ascii_isgraph(*p) || *p == '"' || *p == '\\') {
			*reason = g_strdup("must be printable characters without spaces or quotes");
			return FALSE;
		}
	}
	return TRUE;
}

/* The kinds of source in their order (axis_acquire_kind_order_read()).
 * "usenet" and "torrent" are what the setting held when it named one kind. */
static const gchar *const protocol_choices[] = { "any", "usenet", "torrent", "usenet-direct-torrent",
	"torrent-direct-usenet", "direct", "direct-torrent-usenet", NULL };

/* The words the Settings page shows for the values above, in the same order. */
static const gchar *const protocol_labels[] = { "No preference", "Usenet, then torrent, then direct",
	"Torrent, then Usenet, then direct", "Usenet, then direct, then torrent", "Torrent, then direct, then Usenet",
	"Direct, then Usenet, then torrent", "Direct, then torrent, then Usenet", NULL };

static const AxisSettingInfo settings_table[] = {
	{ AXIS_BOOKS_SETTING_PER_RUN, AXIS_SETTING_INTEGER, "Book searches per 15-minute run",
	  "At most this many books are searched for each time the scheduler runs (every 15 minutes), the least "
	  "recently searched first, so that the indexers are not hammered.", 0, "5", 1, 100, 0, 0, NULL },
	{ AXIS_BOOKS_SETTING_FLOOR, AXIS_SETTING_DURATION, "Shortest time between two searches of a book",
	  "The scheduler does not search one book again sooner than this. Each search that grabs nothing doubles it, "
	  "up to the limit below. A book searched 20 times without an acceptable release needs attention and is "
	  "searched once a week.", 0, "6h", 3600, 7 * 86400, 0, 0, NULL },
	{ AXIS_BOOKS_SETTING_FLOOR_MAX, AXIS_SETTING_DURATION, "Longest time between two searches of a book",
	  "Where the doubling stops.", 0, "7d", 3600, 90 * 86400, 0, 0, NULL },
	{ AXIS_BOOKS_SETTING_GIVE_UP, AXIS_SETTING_DURATION, "Give up on a stalled book download after",
	  "A download that has not grown for this long is put on the book's blocklist, removed from its download client "
	  "with its data, and the next best release is sought. (The download client's own stall mark comes earlier.)", 0,
	  "6h", 600, 30 * 86400, 0, 0, NULL },
	{ AXIS_BOOKS_SETTING_PROTOCOL, AXIS_SETTING_CHOICE, "Prefer book releases from",
	  "Between two releases the format profile ranks equal (the same format, both retail or neither), the one from "
	  "the kind of source that comes first here is taken. Direct is a direct source, which Axis fetches from itself; "
	  "without one, only the order of the other two matters.", 0, "any", 0, 0, 0, 0, protocol_choices },
	{ AXIS_BOOKS_SETTING_RETENTION, AXIS_SETTING_INTEGER, "Usenet retention for book searches, in days",
	  "How long your Usenet provider keeps articles; an older Usenet release is rejected. 0: not known, nothing is "
	  "too old.", 0, "0", 0, 100000, 0, 0, NULL },
	{ AXIS_BOOKS_SETTING_CONTACT, AXIS_SETTING_STRING, "Contact address for book services that ask for one",
	  "An e-mail address by which a service can reach the person who runs this Axis. Axis sends it with each request "
	  "to Open Library, and then asks it up to three times a second; without one, at most once a second. Axis also "
	  "sends it to each direct source that asks programs for one, while that source is switched on: of those that come "
	  "with Axis, Project Gutenberg, which is asked nothing without it. A source's card on Book sources says when it "
	  "asks for the address. The address goes nowhere else.", 0, "", 0, 100, 0, 0, NULL },
	{ AXIS_BOOKS_SETTING_HARDCOVER_CLIENT, AXIS_SETTING_STRING, "Hardcover client id",
	  "Leave empty to use the Axis project's own client at Hardcover. Set it only to sign in through a client "
	  "of your own. The sign-in itself is on the Book details page.", 0, "", 0, 200, 0, 0, NULL },
	{ AXIS_BOOKS_SETTING_PROVIDER_BUDGET, AXIS_SETTING_INTEGER, "Hardcover questions a day for followed series and authors",
	  "The refresh of the series and authors you follow asks Hardcover at most this many questions a UTC day; the "
	  "follows left wait for the next day. It caps the refresh only: nothing is kept back for your own searches, "
	  "adds and follows, which are not held to it, so keep it well below Hardcover's day (5,000 questions on its "
	  "free plan). Reading a series is one question, and a page of 100 of an author's books is one.",
	  0, "2000", 1, 5000, 0, 0, NULL },
	{ AXIS_BOOKS_SETTING_REFRESH_FOLLOWS, AXIS_SETTING_DURATION, "Read each followed series and author again every",
	  "How often Axis asks Hardcover whether a followed series or author has a new book. A book it finds is added "
	  "with the follow's format profile and library folder.", 0, "1d", 6 * 3600, 30 * 86400, 0, 0, NULL },
	{ AXIS_BOOKS_SETTING_HANDOVER_WAIT, AXIS_SETTING_DURATION, "Notice when a book handed over is not taken after",
	  "A book handed to an ingest folder is looked for there once a minute, and once an hour after its first hour. "
	  "When its file is still there after this long, the book needs attention, and its page offers to take the file "
	  "back.", 0, "1h", 600, 30 * 86400, 0, 0, NULL },
	{ AXIS_BOOKS_SETTING_IMPORT_SETTLE, AXIS_SETTING_DURATION, "Take a file from an import folder after it is unchanged for",
	  "Axis takes a file put into an import folder of Books once two looks at least this far apart, the last this "
	  "long after the file last changed by the system's clock, found it the same. Make it longer for an import "
	  "folder on a network share, which a copy may leave unchanged for a while.", 0, "2m", 30, 86400, 0, 0, NULL },
	{ AXIS_BOOKS_SETTING_CONVERT, AXIS_SETTING_BOOLEAN, "Make an EPUB copy of each MOBI, AZW and AZW3 book",
	  "Axis makes the copy in the background when the book's file is filed, in a folder of its own on the same disk "
	  "(.axis-converted), so that the book can be read in the browser and downloaded as EPUB. The book's own file "
	  "stays as it is. Off: a copy is made only when someone opens Read, or when an administrator asks for one on "
	  "the book's page.", 0, "true", 0, 0, 0, 0, NULL },
	{ AXIS_BOOKS_SETTING_CONVERTER_DIR, AXIS_SETTING_STRING, "Folder of the book converter's programs",
	  "The folder that holds axis-book-convert and axis-book-normalise, which must be of this build of Axis. The "
	  "image installs them in " AXIS_BOOKS_CONVERTER_DIR_DEFAULT "; change it only for an installation of your own.",
	  AXIS_SETTING_DEPLOYMENT, AXIS_BOOKS_CONVERTER_DIR_DEFAULT, 1, 1000, 0, 0, NULL },
	{ AXIS_BOOKS_SETTING_REMAKES, AXIS_SETTING_INTEGER, "EPUB copies made again per hour",
	  "When a new Axis has a newer converter, Axis makes the books' EPUB copies again, and tries again the books "
	  "that it could not convert, at most this many an hour, in the background. A copy that someone waits for goes "
	  "first.", 0, "20", 1, 1000, 0, 0, NULL },
	{ NULL, 0, NULL, NULL, 0, NULL, 0, 0, 0, 0, NULL }
};

static gboolean
declared(
	AxisBooks   *self,
	const gchar *key
){
	return self->settings != NULL && axis_settings_lookup(self->settings, key, NULL) != NULL;
}

/* The table above with Send to Kindle's settings after it (axis-books-mail.c),
 * made once. */
static gpointer
make_table(gpointer data)
{
	GArray *all = g_array_new(TRUE, TRUE, sizeof(AxisSettingInfo));
	guint i;

	for (i = 0; settings_table[i].key != NULL; i++)
		g_array_append_val(all, settings_table[i]);
	for (i = 0; axis_books_mail_settings[i].key != NULL; i++)
		g_array_append_val(all, axis_books_mail_settings[i]);
	return g_array_free(all, FALSE);
}

const AxisSettingInfo *
axis_books_setting_table(void)
{
	static GOnce once = G_ONCE_INIT;

	axis_setting_set_choice_labels(AXIS_BOOKS_SETTING_PROTOCOL, protocol_labels);
	axis_books_mail_register_checks();
	return g_once(&once, make_table, NULL);
}

gchar *
axis_books_hardcover_client_id(AxisBooks *self)
{
	g_autofree gchar *set = declared(self, AXIS_BOOKS_SETTING_HARDCOVER_CLIENT) ?
		axis_settings_get_string(self->settings, AXIS_BOOKS_SETTING_HARDCOVER_CLIENT) : NULL;

	return axis_books_hardcover_client_choose(set, AXIS_BOOKS_HARDCOVER_CLIENT_ID);
}

gchar *
axis_books_hardcover_client_choose(
	const gchar *set,
	const gchar *built_in
){
	if (set != NULL && set[0] != '\0')
		return g_strdup(set);
	return built_in != NULL && built_in[0] != '\0' ? g_strdup(built_in) : NULL;
}

gchar *
axis_books_contact(AxisBooks *self)
{
	g_autofree gchar *contact = declared(self, AXIS_BOOKS_SETTING_CONTACT) ?
		axis_settings_get_string(self->settings, AXIS_BOOKS_SETTING_CONTACT) : NULL;

	return axis_meta_contact_valid(contact) ? g_steal_pointer(&contact) : NULL;
}

/* ── States ─────────────────────────────────────────────────────── */

static const gchar *const state_names[AXIS_BOOK_N_STATES] = {
	"not_out_yet", "wanted", "searching", "downloading", "to_import", "in_library", "handed_over", "attention",
	"not_monitored"
};
static const gchar *const state_labels[AXIS_BOOK_N_STATES] = {
	"Not out yet", "Wanted", "Searching", "Downloading", "To import", "In library", "Handed over", "Needs attention",
	"Not monitored"
};

const gchar *
axis_book_state_name(AxisBookState state)
{
	return (guint)state < AXIS_BOOK_N_STATES ? state_names[state] : "wanted";
}

const gchar *
axis_book_state_label(AxisBookState state)
{
	return (guint)state < AXIS_BOOK_N_STATES ? state_labels[state] : "Wanted";
}

gboolean
axis_book_state_from_name(
	const gchar   *name,
	AxisBookState *state
){
	guint i;

	for (i = 0; name != NULL && i < AXIS_BOOK_N_STATES; i++) {
		if (strcmp(name, state_names[i]) == 0) {
			*state = (AxisBookState)i;
			return TRUE;
		}
	}
	return FALSE;
}

static const gchar *const month_names[] = {
	"January", "February", "March", "April", "May", "June", "July", "August", "September", "October", "November",
	"December"
};

gchar *
axis_book_date_text(
	const gchar           *date,
	AxisMetaDatePrecision  precision
){
	guint year;
	guint month;
	guint day;

	if (date == NULL || sscanf(date, "%4u-%2u-%2u", &year, &month, &day) != 3 || month < 1 || month > 12)
		return NULL;
	switch (precision) {
	case AXIS_META_DATE_YEAR:
		return g_strdup_printf("%u", year);
	case AXIS_META_DATE_MONTH:
		return g_strdup_printf("%s %u", month_names[month - 1], year);
	default:
		return g_strdup_printf("%s %u, %u", month_names[month - 1], day, year);
	}
}

gchar *
axis_book_time_text(gint64 us)
{
	g_autoptr(GDateTime) when = NULL;

	if (us <= 0)
		return g_strdup("an unknown date");
	when = g_date_time_new_from_unix_utc(us / G_USEC_PER_SEC);
	return when != NULL ? g_date_time_format(when, "%Y-%m-%d %H:%M UTC") : g_strdup("an unknown date");
}

AxisBookState
axis_book_derive(
	const AxisBookFacts  *facts,
	gchar               **reason
){
	g_autofree gchar *when = NULL;

	/* A file of it in the library: that is what it is, whatever else. */
	if (facts->has_file) {
		if (reason != NULL)
			*reason = g_strdup_printf("Its file is in %s: %s. Axis does not search for it again.",
				facts->file_root != NULL ? facts->file_root : "its library folder", facts->file_path != NULL ?
				facts->file_path : "?");
		return AXIS_BOOK_IN_LIBRARY;
	}
	/* In a Calibre library that Axis reads (stage 3): the library
	 * application has it. */
	if (facts->calibre_library != NULL) {
		if (reason != NULL)
			*reason = g_strdup_printf("It is in the Calibre library %s, at %s (found %s). Axis does not search for it "
				"or hand it over.", facts->calibre_library, facts->calibre_path != NULL ? facts->calibre_path : "?",
				g_strcmp0(facts->calibre_how, "isbn") == 0 ? "by its ISBN" : g_strcmp0(facts->calibre_how,
				"identifier") == 0 ? "by an identifier it gives" : "by its title and authors");
		return AXIS_BOOK_IN_LIBRARY;
	}
	/* Its file in an ingest folder, waiting to be taken (stage 2). */
	if (facts->handover_id != 0 && g_strcmp0(facts->handover_state, "taken") != 0) {
		g_autofree gchar *at = axis_book_time_text(facts->handover_us);

		if (g_strcmp0(facts->handover_state, "not_taken") == 0) {
			if (reason != NULL)
				*reason = g_strdup_printf("Its file was handed to the ingest folder %s as %s on %s, and the library "
					"application has not taken it. Check that the application watches that folder and may delete "
					"files in it, or take the file back.", facts->handover_folder != NULL ? facts->handover_folder :
					"?", facts->handover_name != NULL ? facts->handover_name : "?", at);
			return AXIS_BOOK_ATTENTION;
		}
		if (reason != NULL)
			*reason = g_strdup_printf("Its file was handed to the ingest folder %s as %s on %s. Axis looks for the "
				"library application to take it.", facts->handover_folder != NULL ? facts->handover_folder : "?",
				facts->handover_name != NULL ? facts->handover_name : "?", at);
		return AXIS_BOOK_TO_IMPORT;
	}
	/* What is in flight first: a download goes on whatever else changed. */
	if (facts->grab_id != 0 && facts->grab_completed) {
		if (facts->import_id != 0 && facts->import_of_grab) {
			if (reason != NULL)
				*reason = g_strdup_printf("The import of %s is blocked: %s", facts->grab_release != NULL ?
					facts->grab_release : "its release", facts->import_reason != NULL ? facts->import_reason :
					"see the import.");
			return AXIS_BOOK_ATTENTION;
		}
		if (reason != NULL && facts->import_id != 0)
			*reason = g_strdup_printf("%s has downloaded. Its import waits: an earlier import of the book is blocked, "
				"and a book has one import at a time. Dismiss that one, and this one goes on.",
				facts->grab_release != NULL ? facts->grab_release : "Its release");
		else if (reason != NULL && facts->grab_gone)
			*reason = g_strdup_printf("%s has downloaded, and its download client no longer has it: its import "
				"finds what is left of it, and the book is wanted again when nothing is.", facts->grab_release != NULL ?
				facts->grab_release : "Its release");
		else if (reason != NULL)
			*reason = g_strdup_printf("%s has downloaded. Its import checks the file from inside and files it in the "
				"book's library folder.", facts->grab_release != NULL ? facts->grab_release : "Its release");
		return AXIS_BOOK_TO_IMPORT;
	}
	if (facts->grab_id != 0) {
		if (reason != NULL)
			*reason = g_strdup_printf("%s is at a download client. Axis follows it until it has arrived, and tries "
				"the next best release if it fails.", facts->grab_release != NULL ? facts->grab_release :
				"Its release");
		return AXIS_BOOK_DOWNLOADING;
	}
	/* Handed over and taken: the library application has it. */
	if (facts->handover_id != 0) {
		if (reason != NULL) {
			g_autofree gchar *at = axis_book_time_text(facts->handover_us);
			g_autofree gchar *taken = axis_book_time_text(facts->handover_taken_us);

			*reason = g_strdup_printf("Its file was handed to the ingest folder %s as %s on %s, and the library "
				"application took it on %s: the book is read there. Axis does not search for it again.",
				facts->handover_folder != NULL ? facts->handover_folder : "?", facts->handover_name != NULL ?
				facts->handover_name : "?", at, taken);
		}
		return AXIS_BOOK_HANDED_OVER;
	}
	if (!facts->monitored) {
		if (reason != NULL)
			*reason = g_strdup("A person stopped it: Axis does not look for it.");
		return AXIS_BOOK_NOT_MONITORED;
	}
	if (facts->future) {
		when = axis_book_date_text(facts->published, facts->precision);
		if (reason != NULL)
			*reason = g_strdup_printf("It is out %s %s. Nothing is searched for it before then.",
				facts->precision == AXIS_META_DATE_DAY ? "on" : "in", when != NULL ? when : "later");
		return AXIS_BOOK_NOT_OUT_YET;
	}
	if (facts->searching) {
		if (reason != NULL)
			*reason = g_strdup("A search for it is queued or running.");
		return AXIS_BOOK_SEARCHING;
	}
	if (facts->attention != NULL) {
		if (reason != NULL)
			*reason = g_strdup(facts->attention);
		return AXIS_BOOK_ATTENTION;
	}
	if (reason != NULL) {
		if (facts->root_id == 0)
			*reason = g_strdup("Axis has no file of it, and it has no library folder: nothing is searched for it "
				"until it has one.");
		else if (facts->last_outcome_text != NULL)
			*reason = g_strdup_printf("Axis has no file of it. Its last search: %s", facts->last_outcome_text);
		else
			*reason = g_strdup("Axis has no file of it. It is searched for automatically, the books never searched "
				"first.");
	}
	return AXIS_BOOK_WANTED;
}

void
axis_book_facts_free(AxisBookFacts *facts)
{
	if (facts == NULL)
		return;
	g_free(facts->title);
	g_free(facts->subtitle);
	g_free(facts->authors);
	g_free(facts->published);
	g_free(facts->provider);
	g_free(facts->poster_ref);
	g_free(facts->profile);
	g_free(facts->root);
	g_free(facts->added_how);
	g_free(facts->added_by);
	g_free(facts->poster_provider);
	g_free(facts->grab_release);
	g_free(facts->attention);
	g_free(facts->last_outcome);
	g_free(facts->last_outcome_text);
	g_free(facts->file_root);
	g_free(facts->file_path);
	g_free(facts->import_reason);
	g_free(facts->handover_state);
	g_free(facts->handover_folder);
	g_free(facts->handover_name);
	g_free(facts->calibre_library);
	g_free(facts->calibre_path);
	g_free(facts->calibre_how);
	g_free(facts);
}

void
axis_book_event_free(AxisBookEvent *event)
{
	if (event == NULL)
		return;
	g_free(event->title);
	g_free(event->kind);
	g_free(event->text);
	g_free(event->by_user);
	g_free(event);
}

gchar **
axis_books_profile_languages(
	AxisBooks  *self,
	gchar     **stored
){
	if (stored != NULL && stored[0] != NULL)
		return stored;
	g_strfreev(stored);
	return axis_region_languages(self != NULL ? self->settings : NULL);
}

void
axis_book_profile_free(AxisBookProfile *profile)
{
	if (profile == NULL)
		return;
	g_free(profile->name);
	g_strfreev(profile->formats);
	g_strfreev(profile->languages);
	g_strfreev(profile->refused_words);
	g_free(profile);
}

void
axis_books_folder_free(AxisBooksFolder *folder)
{
	if (folder == NULL)
		return;
	g_free(folder->label);
	g_free(folder);
}

/* ── Lifetime ───────────────────────────────────────────────────── */

AxisBooks *
axis_books_new(
	AxisDbPool    *pool,
	AxisSettings  *settings,
	AxisMeta      *meta,
	AxisIndexers  *indexers,
	AxisDownloads *downloads,
	AxisStorage   *storage
){
	AxisBooks *self;

	g_return_val_if_fail(pool != NULL && meta != NULL && storage != NULL, NULL);

	self = g_new0(AxisBooks, 1);
	self->refs = 1;
	self->pool = pool;
	self->settings = settings != NULL ? axis_settings_ref(settings) : NULL;
	self->meta = axis_meta_ref(meta);
	self->storage = axis_storage_ref(storage);
	self->reader = axis_books_reader_new();
	self->convert = axis_books_convert_new();
	self->sources = axis_books_sources_new(self, downloads);
	self->mail = axis_books_mail_new();
	/* Not counted yet: listed. */
	self->import_folders = -1;
	self->calibre_libraries = -1;
	/* The searches: only with indexers and download clients to search and
	 * send with. */
	if (indexers != NULL && downloads != NULL)
		self->acquire = axis_acquire_new(pool, settings, indexers, downloads, storage, axis_books_acquire_info(),
			self);
	/* Off until it is started: no books provider is asked. */
	axis_meta_set_kind_enabled(meta, AXIS_META_KIND_BOOK, FALSE);
	/* The books are kept fresh. */
	axis_meta_add_reference(meta, "books", "SELECT title_id FROM book");
	axis_setting_set_validator(AXIS_BOOKS_SETTING_CONTACT, contact_validate);
	axis_setting_set_validator(AXIS_BOOKS_SETTING_HARDCOVER_CLIENT, client_validate);
	axis_setting_set_validator(AXIS_BOOKS_SETTING_CONVERTER_DIR, converter_dir_validate);
	return self;
}

AxisBooks *
axis_books_ref(AxisBooks *self)
{
	g_return_val_if_fail(self != NULL, NULL);
	g_atomic_int_inc(&self->refs);
	return self;
}

void
axis_books_unref(AxisBooks *self)
{
	if (self == NULL || !g_atomic_int_dec_and_test(&self->refs))
		return;
	g_clear_pointer(&self->acquire, axis_acquire_free);
	axis_books_sources_free(self->sources);
	axis_books_mail_free(self->mail);
	g_clear_pointer(&self->preview, axis_web_preview_unref);
	axis_books_reader_free(self->reader);
	axis_books_convert_free(self->convert);
	axis_meta_unref(self->meta);
	axis_storage_unref(self->storage);
	if (self->settings != NULL)
		axis_settings_unref(self->settings);
	g_free(self);
}

void
axis_books_stop(AxisBooks *self)
{
	if (self == NULL)
		return;
	self->stopping = TRUE;
	axis_books_read_stop(self);
	axis_books_sources_stop(self);
	while (self->pending > 0)
		g_main_context_iteration(NULL, TRUE);
}

AxisMeta *
axis_books_get_meta(AxisBooks *self)
{
	return self->meta;
}

AxisDbPool *
axis_books_get_pool(AxisBooks *self)
{
	return self->pool;
}

const AxisMetaProviderInfo *
axis_books_provider(AxisBooks *self)
{
	return axis_meta_provider_for_kind(self->meta, AXIS_META_KIND_BOOK, NULL);
}

const AxisMetaProviderInfo *
axis_books_fallback(
	AxisBooks                  *self,
	const AxisMetaProviderInfo *provider
){
	return provider != NULL && provider->signin != NULL ?
		axis_meta_provider_for_kind(self->meta, AXIS_META_KIND_BOOK, provider) : NULL;
}

const AxisMetaProviderInfo *
axis_books_signin_provider(AxisBooks *self)
{
	guint i;

	for (i = 0; i < axis_meta_n_providers(self->meta); i++) {
		const AxisMetaProviderInfo *info = axis_meta_provider_at(self->meta, i);

		if (info->signin != NULL && (info->kinds & AXIS_META_KIND_BIT(AXIS_META_KIND_BOOK)) != 0)
			return info;
	}
	return NULL;
}

const AxisMetaProviderInfo *
axis_books_cover_provider(AxisBooks *self)
{
	guint i;

	for (i = 0; i < axis_meta_n_providers(self->meta); i++) {
		const AxisMetaProviderInfo *info = axis_meta_provider_at(self->meta, i);

		if (info->signin == NULL && !info->secondary && (info->kinds & AXIS_META_KIND_BIT(AXIS_META_KIND_BOOK)) != 0)
			return info;
	}
	return NULL;
}

/* ── The module ─────────────────────────────────────────────────── */

static gboolean
start(
	gpointer   user_data,
	GError   **error
){
	AxisBooks *self = user_data;

	self->stopping = FALSE;
	axis_meta_set_kind_enabled(self->meta, AXIS_META_KIND_BOOK, TRUE);
	g_atomic_int_set(&self->started, 1);
	/* The EPUB copies' check, at each start (stage 2c). */
	axis_books_convert_started(self);
	/* The import folders' hint (stage 3). */
	axis_books_import_folder_started(self);
	axis_books_sources_started(self);
	/* The sends to a Kindle that a stop left behind (stage 2b). */
	axis_books_mail_started(self);
	return TRUE;
}

static void
stop(gpointer user_data)
{
	AxisBooks *self = user_data;

	g_atomic_int_set(&self->started, 0);
	axis_meta_set_kind_enabled(self->meta, AXIS_META_KIND_BOOK, FALSE);
	axis_books_import_folder_stopped(self);
	/* Requests to a direct source end with the module. */
	axis_books_sources_stop(self);
}

static void
register_routes(
	AxisWeb  *web,
	gpointer  user_data
){
	axis_books_web_register(user_data, web);
}

/* ── Jobs ───────────────────────────────────────────────────────── */

static gint64
payload_int(
	JsonObject  *payload,
	const gchar *name
){
	JsonNode *node = payload != NULL ? json_object_get_member(payload, name) : NULL;

	if (node == NULL || !JSON_NODE_HOLDS_VALUE(node) || json_node_get_value_type(node) != G_TYPE_INT64)
		return 0;
	return json_node_get_int(node);
}

static const gchar *
payload_text(
	JsonObject  *payload,
	const gchar *name
){
	JsonNode *node = payload != NULL ? json_object_get_member(payload, name) : NULL;

	if (node == NULL || !JSON_NODE_HOLDS_VALUE(node) || json_node_get_value_type(node) != G_TYPE_STRING)
		return NULL;
	return json_node_get_string(node);
}

static gboolean
search_handler(
	AxisJobContext  *context,
	gpointer         user_data,
	GError         **error
){
	AxisBooks *self = user_data;
	JsonObject *payload = axis_job_context_get_payload(context);
	gint64 book_id = payload_int(payload, "book");
	const gchar *cause = payload_text(payload, "cause");
	const gchar *user = payload_text(payload, "user");
	AxisAcquireSearchReport report;

	if (book_id <= 0 || !axis_acquire_cause_valid(cause)) {
		g_set_error_literal(error, AXIS_JOB_ERROR, AXIS_JOB_ERROR_PERMANENT, "the job does not name a book and a cause");
		return FALSE;
	}
	if (self->acquire == NULL) {
		g_set_error_literal(error, AXIS_JOB_ERROR, AXIS_JOB_ERROR_PERMANENT, "this Axis does not search for books");
		return FALSE;
	}
	if (user != NULL && (strlen(user) > 200 || !g_utf8_validate(user, -1, NULL)))
		user = NULL;
	if (!axis_books_run_search(self, book_id, cause, user, axis_job_context_get_cancellable(context), &report,
	        error))
		return FALSE;
	if (report.skipped != NULL)
		axis_job_context_set_progress(context, 1.0, report.skipped);
	else if (report.outcome != NULL)
		axis_job_context_set_progress(context, 1.0, report.outcome);
	return TRUE;
}

static gboolean
follow_handler(
	AxisJobContext  *context,
	gpointer         user_data,
	GError         **error
){
	AxisAcquireFollowReport report;

	memset(&report, 0, sizeof(report));
	if (!axis_books_run_follow(user_data, &report, error))
		return FALSE;
	if (report.failed + report.settled + report.completed > 0)
		g_info("books: %u grabs dealt with after a failure, %u claims settled, %u completions recorded, %u searches "
			"for the next best", report.failed, report.settled, report.completed, report.retries);
	return axis_books_sources_tidy(user_data, error);
}

static gboolean
fetch_handler(
	AxisJobContext  *context,
	gpointer         user_data,
	GError         **error
){
	return axis_books_sources_run_fetch(user_data, context, error);
}

/* One visit to the channel of the IRC source (axis-books-irc-visit.c). */
static gboolean
irc_handler(
	AxisJobContext  *context,
	gpointer         user_data,
	GError         **error
){
	return axis_books_irc_run(user_data, context, error);
}

static gboolean
schedule_handler(
	AxisJobContext  *context,
	gpointer         user_data,
	GError         **error
){
	AxisBooksScheduleReport report;

	if (!axis_books_run_schedule(user_data, &report, error))
		return FALSE;
	if (report.queued > 0)
		g_info("books: the scheduler queued %u searches (%u books due)", report.queued, report.due);
	return TRUE;
}

static gboolean
handover_handler(
	AxisJobContext  *context,
	gpointer         user_data,
	GError         **error
){
	AxisBooksHandoverReport report;

	(void)context;
	if (!axis_books_watch_handovers(user_data, &report, error))
		return FALSE;
	if (report.taken > 0 || report.not_taken > 0 || report.taken_back > 0)
		g_info("books: of %u hand-overs looked at, %u were taken, %u are not taken yet and %u were found taken back",
			report.looked, report.taken, report.not_taken, report.taken_back);
	return TRUE;
}

/* The import folders (stage 3): looked at, and their files checked,
 * identified and filed. */
static gboolean
import_folder_handler(
	AxisJobContext  *context,
	gpointer         user_data,
	GError         **error
){
	AxisBooksImportFolderReport report;

	if (!axis_books_import_folder_run(user_data, axis_job_context_get_cancellable(context), &report, error))
		return FALSE;
	if (report.filed > 0)
		g_info("books: %u %s filed from %u import %s; %u %s for a person", report.filed,
			report.filed == 1 ? "file" : "files", report.folders, report.folders == 1 ? "folder" : "folders",
			report.waiting, report.waiting == 1 ? "waits" : "wait");
	return TRUE;
}

/* One conversion of a book's file to an EPUB copy (axis-books-convert.c).
 * It succeeds whenever the row records the run's outcome. */
static gboolean
convert_handler(
	AxisJobContext  *context,
	gpointer         user_data,
	GError         **error
){
	JsonObject *payload = axis_job_context_get_payload(context);
	AxisBooksConvertReport report;
	gint64 id;
	gboolean ok;

	if (payload == NULL || !json_object_has_member(payload, "conversion")) {
		g_set_error_literal(error, AXIS_JOB_ERROR, AXIS_JOB_ERROR_PERMANENT, "the job names no conversion");
		return FALSE;
	}
	id = json_object_get_int_member(payload, "conversion");
	memset(&report, 0, sizeof(report));
	ok = axis_books_convert_run(user_data, id, axis_job_context_get_id(context),
		json_object_has_member(payload, "now") && json_object_get_boolean_member(payload, "now"),
		axis_job_context_get_cancellable(context), &report, error);
	if (ok && report.outcome != NULL)
		g_debug("books: conversion %" G_GINT64_FORMAT ": %s", id, report.outcome);
	axis_books_convert_report_clear(&report);
	return ok;
}

static gboolean
convert_check_handler(
	AxisJobContext  *context,
	gpointer         user_data,
	GError         **error
){
	AxisBooksConvertCheckReport report;

	(void)context;
	if (!axis_books_convert_check(user_data, &report, error))
		return FALSE;
	if (report.made > 0 || report.queued > 0 || report.remakes > 0 || report.deleted > 0 || report.removed > 0)
		g_info("books: the EPUB copies: %u conversions made, %u queued, %u made again, %u old rows deleted, %u "
			"copies of no conversion removed", report.made, report.queued, report.remakes, report.deleted,
			report.removed);
	return TRUE;
}

/* The followed series and authors that are due (stages 4 and 5). */
static gboolean
follows_handler(
	AxisJobContext  *context,
	gpointer         user_data,
	GError         **error
){
	AxisBooksFollowsReport report;

	if (!axis_books_follows_refresh(user_data, axis_job_context_get_cancellable(context), &report, error))
		return FALSE;
	if (report.refreshed > 0 || report.failed > 0 || report.waiting > 0)
		g_info("books: the follows: %u read, %u failed, %u books added, %u wait for the next day", report.refreshed,
			report.failed, report.added, report.waiting);
	return TRUE;
}

/* The Calibre libraries' reads and the matches that wait (stage 3). */
static gboolean
calibre_handler(
	AxisJobContext  *context,
	gpointer         user_data,
	GError         **error
){
	AxisBooksCalibreReport report;

	if (!axis_books_calibre_run(user_data, axis_job_context_get_cancellable(context), &report, error))
		return FALSE;
	if (report.read > 0 || report.gone > 0 || report.matched > 0 || report.confirmed > 0)
		g_info("books: the Calibre libraries: %u book folders read, %u unchanged, %u gone, %u matched, %u hand-overs "
			"confirmed", report.read, report.unchanged, report.gone, report.matched, report.confirmed);
	return TRUE;
}

static gboolean
send_handler(
	AxisJobContext  *context,
	gpointer         user_data,
	GError         **error
){
	return axis_books_send_run(user_data, context, error);
}

static gboolean
send_check_handler(
	AxisJobContext  *context,
	gpointer         user_data,
	GError         **error
){
	AxisBooksSendCheckReport report;

	if (!axis_books_send_check(user_data, &report, error))
		return FALSE;
	if (report.ended > 0 || report.made > 0)
		g_info("books: the sends to a Kindle: %u left behind ended, %u made for books that arrived", report.ended,
			report.made);
	return TRUE;
}

static const AxisJobHandlerInfo handlers[] = {
	/* On the downloads queue, beside the films' and the series'. */
	{ AXIS_BOOKS_SEARCH_KIND, AXIS_ACQUIRE_SEARCH_QUEUE, 2, search_handler,
	  "Searching for a book", AXIS_JOB_CLASS_WORK },
	{ AXIS_BOOKS_FOLLOW_KIND, AXIS_JOB_MAINTENANCE_QUEUE, 1, follow_handler,
	  "Following the books' downloads", AXIS_JOB_CLASS_UPKEEP },
	{ AXIS_BOOKS_SCHEDULE_KIND, AXIS_JOB_MAINTENANCE_QUEUE, 1, schedule_handler,
	  "Choosing books to search for", AXIS_JOB_CLASS_UPKEEP },
	{ AXIS_BOOKS_HANDOVER_KIND, AXIS_JOB_MAINTENANCE_QUEUE, 1, handover_handler,
	  "Looking whether the books handed over were taken", AXIS_JOB_CLASS_UPKEEP },
	/* On a queue of its own, so that an import never waits for one. */
	{ AXIS_BOOKS_CONVERT_KIND, AXIS_BOOKS_CONVERT_QUEUE, AXIS_BOOKS_CONVERT_MAX_ATTEMPTS, convert_handler,
	  "Making an EPUB copy of a book", AXIS_JOB_CLASS_WORK },
	{ AXIS_BOOKS_CONVERT_CHECK_KIND, AXIS_JOB_MAINTENANCE_QUEUE, 1, convert_check_handler,
	  "Looking after the books' EPUB copies", AXIS_JOB_CLASS_UPKEEP },
	{ AXIS_BOOKS_IMPORT_FOLDER_KIND, AXIS_JOB_MAINTENANCE_QUEUE, 1, import_folder_handler,
	  "Filing the books put into the import folders", AXIS_JOB_CLASS_UPKEEP },
	{ AXIS_BOOKS_CALIBRE_KIND, AXIS_JOB_MAINTENANCE_QUEUE, 1, calibre_handler,
	  "Reading the Calibre libraries", AXIS_JOB_CLASS_UPKEEP },
	{ AXIS_BOOKS_FOLLOWS_KIND, AXIS_JOB_MAINTENANCE_QUEUE, 1, follows_handler,
	  "Looking for new books of the followed series and authors", AXIS_JOB_CLASS_UPKEEP },
	/* On a queue of its own: a fetch waits for its source's limits. */
	{ AXIS_BOOKS_FETCH_KIND, AXIS_BOOKS_FETCH_QUEUE, AXIS_BOOKS_FETCH_MAX_ATTEMPTS, fetch_handler,
	  "Fetching a book from a direct source", AXIS_JOB_CLASS_WORK },
	/* On a queue of its own: a visit may wait for hours in a bot's queue. */
	{ AXIS_BOOKS_IRC_KIND, AXIS_BOOKS_IRC_QUEUE, AXIS_BOOKS_IRC_MAX_ATTEMPTS, irc_handler,
	  "Asking for books in the IRC channel", AXIS_JOB_CLASS_WORK },
	/* On a queue of its own with one at a time: sends to a Kindle run one
	 * after the other, in the daemon only (not a remote kind). */
	{ AXIS_BOOKS_SEND_KIND, AXIS_BOOKS_SEND_QUEUE, AXIS_BOOKS_SEND_MAX_ATTEMPTS, send_handler,
	  "Sending a book to a Kindle", AXIS_JOB_CLASS_WORK },
	{ AXIS_BOOKS_SEND_CHECK_KIND, AXIS_JOB_MAINTENANCE_QUEUE, 1, send_check_handler,
	  "Looking after the sends to a Kindle", AXIS_JOB_CLASS_UPKEEP },
	{ NULL, NULL, 0, NULL, NULL, AXIS_JOB_CLASS_UNSET }
};

/* The Jobs page refuses Retry of a send: Send again on the book's page says
 * first whether the mail server may already have taken it.  (The Jobs page
 * says first that the job cannot be retried there.) */
static const gchar *const retry_elsewhere[] = {
	AXIS_BOOKS_SEND_KIND, "Open the book's page and use Send again, which says first whether the mail server may "
	"already have taken the book.",
	NULL
};

static const AxisJobScheduleInfo schedules[] = {
	{ AXIS_BOOKS_FOLLOW_SCHEDULE, AXIS_BOOKS_FOLLOW_KIND, NULL, AXIS_BOOKS_FOLLOW_INTERVAL_S },
	{ AXIS_BOOKS_SCHEDULE_SCHEDULE, AXIS_BOOKS_SCHEDULE_KIND, NULL, AXIS_BOOKS_SCHEDULE_INTERVAL_S },
	{ AXIS_BOOKS_HANDOVER_SCHEDULE, AXIS_BOOKS_HANDOVER_KIND, NULL, AXIS_BOOKS_HANDOVER_INTERVAL_S },
	{ AXIS_BOOKS_CONVERT_CHECK_SCHEDULE, AXIS_BOOKS_CONVERT_CHECK_KIND, NULL, AXIS_BOOKS_CONVERT_CHECK_INTERVAL_S },
	{ AXIS_BOOKS_IMPORT_FOLDER_SCHEDULE, AXIS_BOOKS_IMPORT_FOLDER_KIND, NULL, AXIS_BOOKS_IMPORT_FOLDER_INTERVAL_S },
	{ AXIS_BOOKS_CALIBRE_SCHEDULE, AXIS_BOOKS_CALIBRE_KIND, NULL, AXIS_BOOKS_CALIBRE_INTERVAL_S },
	{ AXIS_BOOKS_FOLLOWS_SCHEDULE, AXIS_BOOKS_FOLLOWS_KIND, NULL, AXIS_BOOKS_FOLLOWS_INTERVAL_S },
	{ AXIS_BOOKS_SEND_CHECK_SCHEDULE, AXIS_BOOKS_SEND_CHECK_KIND, NULL, AXIS_BOOKS_SEND_CHECK_INTERVAL_S },
	{ NULL, NULL, NULL, 0 }
};

/* Media -> Books, after Movies and TV: Series and Authors (stages 4 and 5)
 * between Wanted and History, Book sources (stage 6) last. */
static const AxisNavEntry nav_entries[] = {
	{ "All", "/books", 150, AXIS_NAV_GROUP_MEDIA, FALSE, "Books", 0 },
	{ "Wanted", "/books/wanted", 155, AXIS_NAV_GROUP_MEDIA, FALSE, "Books", 0 },
	{ "Series", AXIS_BOOKS_SERIES_PATH, 160, AXIS_NAV_GROUP_MEDIA, FALSE, "Books", 0 },
	{ "Authors", AXIS_BOOKS_AUTHORS_PATH, 165, AXIS_NAV_GROUP_MEDIA, FALSE, "Books", 0 },
	{ "History", "/books/history", 170, AXIS_NAV_GROUP_MEDIA, FALSE, "Books", 0 },
	/* While an import folder exists (nav_shown()). */
	{ "Import folder", AXIS_BOOKS_IMPORT_FOLDER_PATH, 175, AXIS_NAV_GROUP_MEDIA, TRUE, "Books", 1 },
	/* While a Calibre library exists (nav_shown()). */
	{ "Calibre library", AXIS_BOOKS_CALIBRE_PATH, 176, AXIS_NAV_GROUP_MEDIA, TRUE, "Books", 1 },
	{ "Format profiles", "/books/profiles", 180, AXIS_NAV_GROUP_MEDIA, TRUE, "Books", 1 },
	{ "Book sources", AXIS_BOOKS_SOURCES_PATH, 185, AXIS_NAV_GROUP_MEDIA, TRUE, "Books", 1 },
	{ "Sending books", AXIS_BOOKS_SENDING_PATH, 182, AXIS_NAV_GROUP_MEDIA, TRUE, "Books", 1 },
	{ "Book details", "/books/details", 35, AXIS_NAV_GROUP_SYSTEM, TRUE, AXIS_NAV_SYSTEM_SOURCES, 0 },
	{ NULL, NULL, 0, 0, FALSE, NULL, 0 }
};

static gboolean
nav_shown(
	const AxisNavEntry *entry,
	gpointer            user_data
){
	if (g_strcmp0(entry->path, AXIS_BOOKS_IMPORT_FOLDER_PATH) == 0)
		return user_data == NULL || axis_books_import_folder_listed(user_data);
	if (g_strcmp0(entry->path, AXIS_BOOKS_CALIBRE_PATH) == 0)
		return user_data == NULL || axis_books_calibre_listed(user_data);
	return TRUE;
}

static const gchar *const depends[] = {
	AXIS_META_MODULE_ID, AXIS_INDEXER_MODULE_ID, AXIS_DOWNLOAD_MODULE_ID, AXIS_QUALITY_MODULE_ID, NULL
};

const AxisModuleInfo *
axis_books_get_module(void)
{
	static AxisModuleInfo info;

	if (info.id == NULL) {
		info.id = AXIS_BOOKS_MODULE_ID;
		info.name = "Books";
		info.start = start;
		info.stop = stop;
		info.register_routes = register_routes;
		info.job_handlers = handlers;
		info.job_retry_elsewhere = retry_elsewhere;
		info.job_schedules = schedules;
		info.nav_entries = nav_entries;
		info.nav_shown = nav_shown;
		info.description = "The ebooks Axis looks after: find a book by its title, its author or an ISBN, with "
			"details and covers from Hardcover once Axis is signed in to it and from Open Library otherwise, and "
			"Axis searches the indexers for it, takes the best release its format profile accepts, hands it to a "
			"download client, follows it until it has arrived, checks the book's file from inside and files it in "
			"the book's library folder as Author/Title, or hands it to the ingest folder of a library application "
			"such as Calibre-Web-Automated in one step and watches until that application takes it. A followed "
			"series or author adds its books, and each new one that Hardcover lists. Axis can also search a site for "
			"books and fetch them from it itself, once an administrator switches it on under Book sources.";
		info.settings = axis_books_setting_table();
		info.flags = AXIS_MODULE_DISABLED_BY_DEFAULT;
		info.depends_on = depends;
	}
	return &info;
}

/* ── Reading ────────────────────────────────────────────────────── */

#define FACTS_COLUMNS \
	"SELECT b.id, b.title_id, t.title, t.subtitle," \
	" (SELECT string_agg(a.name, ', ' ORDER BY c.position) FROM meta_book_credit c" \
	"   JOIN meta_book_author a ON a.id = c.author_id WHERE c.title_id = t.id AND c.role = 'author')," \
	" t.year, t.release_date::text, t.date_precision, coalesce(t.release_date > current_date, false)," \
	" t.provider, t.poster_ref, b.monitored, b.profile_id, p.name, coalesce(b.root_id, 0), r.name, b.added_how," \
	" b.added_by, floor(extract(epoch FROM b.added_at))::bigint, coalesce(t.poster_provider, t.provider)," \
	" EXISTS (SELECT 1 FROM job j WHERE j.dedupe_key = '" AXIS_BOOKS_SEARCH_KEY_PREFIX "' || b.id::text" \
	"  AND j.state IN ('queued', 'running'))," \
	" coalesce(g.id, 0), g.release_name, g.completed_at IS NOT NULL, b.attention, b.searches_unfound, ls.outcome," \
	" ls.outcome_text, coalesce(floor(extract(epoch FROM ls.finished_at))::bigint, 0)," \
	" g.id IS NOT NULL AND coalesce(gd.state IN ('gone', 'removed'), true)," \
	" bf.file_id IS NOT NULL, bf.root, bf.rel_path, coalesce(bi.id, 0), bi.reason_text," \
	" coalesce(bi.download_id = g.download_id, false)," \
	" coalesce(ho.id, 0), ho.state, ho.folder_name, ho.name," \
	" coalesce(floor(extract(epoch FROM ho.handed_at))::bigint, 0)," \
	" coalesce(floor(extract(epoch FROM ho.taken_at))::bigint, 0), coalesce(r.mode = 'handover', false)," \
	" cal.name, cal.path, cal.matched_how" \
	" FROM book b JOIN meta_title t ON t.id = b.title_id JOIN book_profile p ON p.id = b.profile_id" \
	" LEFT JOIN library_root r ON r.id = b.root_id" \
	" LEFT JOIN book_grab g ON g.book_id = b.id AND g.closed_at IS NULL" \
	" LEFT JOIN download gd ON gd.id = g.download_id" \
	" LEFT JOIN LATERAL (SELECT f.file_id, fr.name AS root, lf.rel_path FROM book_file f" \
	"  JOIN library_file lf ON lf.id = f.file_id JOIN library_root fr ON fr.id = lf.root_id" \
	"  WHERE f.book_id = b.id AND lf.state = 'present' ORDER BY f.id LIMIT 1) bf ON true" \
	" LEFT JOIN LATERAL (SELECT i.id, i.reason_text, i.download_id FROM import i" \
	"  WHERE i.module = '" AXIS_BOOKS_MODULE_ID "' AND i.owner_id = b.id AND i.state = 'blocked'" \
	"  ORDER BY i.id DESC LIMIT 1) bi ON true" \
	" LEFT JOIN LATERAL (SELECT s.outcome, s.outcome_text, s.finished_at FROM book_search s" \
	"  WHERE s.book_id = b.id AND s.cause <> 'list' AND s.finished_at IS NOT NULL ORDER BY s.id DESC LIMIT 1) ls" \
	"  ON true" \
	" LEFT JOIN LATERAL (SELECT h.id, h.state, h.folder_name, h.name, h.handed_at, h.taken_at FROM book_handover h" \
	"  WHERE h.book_id = b.id AND h.state IN ('handed', 'not_taken', 'taken')" \
	"  ORDER BY h.state = 'taken', h.id DESC LIMIT 1) ho ON true" \
	" LEFT JOIN LATERAL (SELECT cr.name, cb.path, cb.matched_how FROM book_calibre_book cb" \
	"  JOIN library_root cr ON cr.id = cb.root_id WHERE cb.title_id = b.title_id AND cb.match_state = 'matched'" \
	"  ORDER BY cb.id LIMIT 1) cal ON true"

static gchar *
text_at(
	AxisDbResult *result,
	guint         row,
	guint         column
){
	return g_strdup(axis_db_result_get_text(result, row, column));
}

static AxisBookFacts *
facts_from_row(
	AxisDbResult *result,
	guint         row
){
	AxisBookFacts *facts = g_new0(AxisBookFacts, 1);
	gint64 number = 0;

	axis_db_result_get_int64(result, row, 0, &facts->id);
	axis_db_result_get_int64(result, row, 1, &facts->title_id);
	facts->title = text_at(result, row, 2);
	facts->subtitle = text_at(result, row, 3);
	facts->authors = text_at(result, row, 4);
	if (axis_db_result_get_int64(result, row, 5, &number))
		facts->year = (gint)number;
	facts->published = text_at(result, row, 6);
	facts->precision = axis_meta_date_precision_from_string(axis_db_result_get_text(result, row, 7));
	if (facts->published != NULL && facts->precision == AXIS_META_DATE_UNKNOWN)
		facts->precision = AXIS_META_DATE_DAY;
	axis_db_result_get_boolean(result, row, 8, &facts->future);
	facts->provider = text_at(result, row, 9);
	facts->poster_ref = text_at(result, row, 10);
	axis_db_result_get_boolean(result, row, 11, &facts->monitored);
	axis_db_result_get_int64(result, row, 12, &facts->profile_id);
	facts->profile = text_at(result, row, 13);
	axis_db_result_get_int64(result, row, 14, &facts->root_id);
	facts->root = text_at(result, row, 15);
	facts->added_how = text_at(result, row, 16);
	facts->added_by = text_at(result, row, 17);
	if (axis_db_result_get_int64(result, row, 18, &number))
		facts->added_us = number * G_USEC_PER_SEC;
	facts->poster_provider = text_at(result, row, 19);
	axis_db_result_get_boolean(result, row, 20, &facts->searching);
	axis_db_result_get_int64(result, row, 21, &facts->grab_id);
	facts->grab_release = text_at(result, row, 22);
	axis_db_result_get_boolean(result, row, 23, &facts->grab_completed);
	facts->attention = text_at(result, row, 24);
	if (axis_db_result_get_int64(result, row, 25, &number))
		facts->searches_unfound = (gint)number;
	facts->last_outcome = text_at(result, row, 26);
	facts->last_outcome_text = text_at(result, row, 27);
	if (axis_db_result_get_int64(result, row, 28, &number))
		facts->last_search_us = number * G_USEC_PER_SEC;
	axis_db_result_get_boolean(result, row, 29, &facts->grab_gone);
	axis_db_result_get_boolean(result, row, 30, &facts->has_file);
	facts->file_root = text_at(result, row, 31);
	if (!axis_db_result_is_null(result, row, 32))
		facts->file_path = axis_library_name_display(axis_db_result_get_text(result, row, 32));
	axis_db_result_get_int64(result, row, 33, &facts->import_id);
	facts->import_reason = text_at(result, row, 34);
	axis_db_result_get_boolean(result, row, 35, &facts->import_of_grab);
	axis_db_result_get_int64(result, row, 36, &facts->handover_id);
	facts->handover_state = text_at(result, row, 37);
	facts->handover_folder = text_at(result, row, 38);
	if (!axis_db_result_is_null(result, row, 39))
		facts->handover_name = axis_library_name_display(axis_db_result_get_text(result, row, 39));
	if (axis_db_result_get_int64(result, row, 40, &number))
		facts->handover_us = number * G_USEC_PER_SEC;
	if (axis_db_result_get_int64(result, row, 41, &number))
		facts->handover_taken_us = number * G_USEC_PER_SEC;
	axis_db_result_get_boolean(result, row, 42, &facts->root_ingest);
	facts->calibre_library = text_at(result, row, 43);
	if (!axis_db_result_is_null(result, row, 44))
		facts->calibre_path = axis_library_name_display(axis_db_result_get_text(result, row, 44));
	facts->calibre_how = text_at(result, row, 45);
	return facts;
}

gboolean
axis_books_get(
	AxisBooks      *self,
	gint64          book_id,
	AxisBookFacts **facts,
	GError        **error
){
	g_autofree gchar *id = g_strdup_printf("%" G_GINT64_FORMAT, book_id);
	g_autoptr(AxisDbResult) result = NULL;
	const gchar *params[1];
	AxisDbConn *conn;
	gboolean ok;

	*facts = NULL;
	conn = axis_db_pool_acquire(self->pool, error);
	if (conn == NULL)
		return FALSE;
	params[0] = id;
	ok = axis_db_conn_exec(conn, FACTS_COLUMNS " WHERE b.id = $1::bigint", 1, params, &result, error);
	axis_db_pool_release(self->pool, conn);
	if (ok && axis_db_result_get_n_rows(result) == 1)
		*facts = facts_from_row(result, 0);
	return ok;
}

/* What was typed, as a pattern for ILIKE: its wildcards are matched as they
 * are.  %NULL for nothing typed. */
static gchar *
name_pattern(const gchar *name)
{
	GString *escaped;
	const gchar *p;

	if (name == NULL || name[0] == '\0')
		return NULL;
	escaped = g_string_new("%");
	for (p = name; *p != '\0'; p++) {
		if (*p == '%' || *p == '_' || *p == '\\')
			g_string_append_c(escaped, '\\');
		g_string_append_c(escaped, *p);
	}
	g_string_append_c(escaped, '%');
	return g_string_free(escaped, FALSE);
}

/* The condition that a book has the name $1 (a pattern). */
#define NAMED_SQL \
	"(t.title ILIKE $1 OR t.subtitle ILIKE $1 OR EXISTS (SELECT 1 FROM meta_book_credit c" \
	" JOIN meta_book_author a ON a.id = c.author_id WHERE c.title_id = t.id AND a.name ILIKE $1))"

gboolean
axis_books_list(
	AxisBooks    *self,
	const gchar  *name,
	GPtrArray   **facts,
	GError      **error
){
	g_autoptr(AxisDbResult) result = NULL;
	g_autofree gchar *pattern = NULL;
	const gchar *params[1];
	AxisDbConn *conn;
	gboolean ok;
	guint i;

	*facts = NULL;
	conn = axis_db_pool_acquire(self->pool, error);
	if (conn == NULL)
		return FALSE;
	pattern = name_pattern(name);
	params[0] = pattern;
	if (pattern != NULL)
		ok = axis_db_conn_exec(conn, FACTS_COLUMNS " WHERE " NAMED_SQL " ORDER BY lower(t.title), b.id", 1, params,
			&result, error);
	else
		ok = axis_db_conn_exec(conn, FACTS_COLUMNS " ORDER BY lower(t.title), b.id", 0, NULL, &result, error);
	axis_db_pool_release(self->pool, conn);
	if (!ok)
		return FALSE;
	*facts = g_ptr_array_new_with_free_func((GDestroyNotify)axis_book_facts_free);
	for (i = 0; i < axis_db_result_get_n_rows(result); i++)
		g_ptr_array_add(*facts, facts_from_row(result, i));
	return TRUE;
}

/* ── A page of the books ────────────────────────────────────────── */

/*
 * The state axis_book_derive() gives a book, in the same order, worked out
 * from the tables of list_entries.  Keep the two in step: tests/test-books.c
 * and tests/test-web-books.c hold the one against the other.
 */
#define LIST_STATE_SQL \
	"CASE WHEN bf.book_id IS NOT NULL OR cal.title_id IS NOT NULL THEN 'in_library'" \
	" WHEN ho.state = 'not_taken' THEN 'attention'" \
	" WHEN ho.state <> 'taken' THEN 'to_import'" \
	" WHEN g.completed_at IS NOT NULL AND bi.download_id = g.download_id THEN 'attention'" \
	" WHEN g.completed_at IS NOT NULL THEN 'to_import'" \
	" WHEN g.id IS NOT NULL THEN 'downloading'" \
	" WHEN ho.book_id IS NOT NULL THEN 'handed_over'" \
	" WHEN NOT b.monitored THEN 'not_monitored'" \
	" WHEN t.release_date > current_date THEN 'not_out_yet'" \
	" WHEN sj.dedupe_key IS NOT NULL THEN 'searching'" \
	" WHEN b.attention IS NOT NULL THEN 'attention'" \
	" ELSE 'wanted' END"

/*
 * Every managed book of the name $1, for axis_meta_list_cut().  Each kind of
 * fact is read once for every book and joined, never looked up a book at a
 * time.  A book came into the library when the first of its files was
 * linked; in a Calibre library, by the time of its files there; handed over,
 * when the library application took it.  Its author is the first credited,
 * by the name its record sorts by, where it has one.
 */
static const gchar list_entries[] =
	"SELECT b.id, " LIST_STATE_SQL " AS st, t.title, t.year,"
	" " AXIS_META_RELEASED_SQL("t.release_date", "t.year") " AS released,"
	" least(bf.came, cal.came, CASE WHEN ho.state = 'taken' THEN ho.taken_at END) AS came, b.added_at AS added,"
	" bf.size, au.name AS made_by"
	" FROM book b JOIN meta_title t ON t.id = b.title_id"
	" LEFT JOIN book_grab g ON g.book_id = b.id AND g.closed_at IS NULL"
	" LEFT JOIN (SELECT f.book_id, min(f.linked_at) AS came, sum(lf.size)::bigint AS size FROM book_file f"
	"  JOIN library_file lf ON lf.id = f.file_id AND lf.state = 'present' GROUP BY f.book_id) bf ON bf.book_id = b.id"
	" LEFT JOIN (SELECT DISTINCT ON (i.owner_id) i.owner_id, i.download_id FROM import i"
	"  WHERE i.module = '" AXIS_BOOKS_MODULE_ID "' AND i.state = 'blocked' ORDER BY i.owner_id, i.id DESC) bi"
	"  ON bi.owner_id = b.id"
	" LEFT JOIN (SELECT DISTINCT ON (h.book_id) h.book_id, h.state, h.taken_at FROM book_handover h"
	"  WHERE h.state IN ('handed', 'not_taken', 'taken') ORDER BY h.book_id, h.state = 'taken', h.id DESC) ho"
	"  ON ho.book_id = b.id"
	" LEFT JOIN (SELECT cb.title_id, min(cb.grown_at) AS came FROM book_calibre_book cb"
	"  WHERE cb.match_state = 'matched' AND cb.title_id IS NOT NULL GROUP BY cb.title_id) cal"
	"  ON cal.title_id = b.title_id"
	" LEFT JOIN (SELECT DISTINCT j.dedupe_key FROM job j WHERE j.dedupe_key LIKE '" AXIS_BOOKS_SEARCH_KEY_PREFIX "%'"
	"  AND j.state IN ('queued', 'running')) sj ON sj.dedupe_key = '" AXIS_BOOKS_SEARCH_KEY_PREFIX "' || b.id::text"
	" LEFT JOIN (SELECT DISTINCT ON (c.title_id) c.title_id, coalesce(a.sort_name, a.name) AS name"
	"  FROM meta_book_credit c JOIN meta_book_author a ON a.id = c.author_id WHERE c.role = 'author'"
	"  ORDER BY c.title_id, c.position) au ON au.title_id = b.title_id"
	" WHERE ($1::text IS NULL OR " NAMED_SQL ")";

void
axis_books_list_page_clear(AxisBooksListPage *page)
{
	if (page == NULL)
		return;
	g_clear_pointer(&page->facts, g_ptr_array_unref);
	g_clear_pointer(&page->sizes, g_array_unref);
	memset(page, 0, sizeof(*page));
}

gboolean
axis_books_list_page(
	AxisBooks          *self,
	const gchar        *name,
	const AxisMetaListFilter *filter,
	guint               states,
	AxisMetaListSort    sort,
	guint               skip,
	guint               limit,
	AxisBooksListPage  *page,
	GError            **error
){
	g_autoptr(AxisDbResult) result = NULL;
	g_autofree gchar *pattern = name_pattern(name);
	g_autofree gchar *ids = NULL;
	g_autoptr(GString) wanted = g_string_new("{");
	g_autoptr(GPtrArray) values = g_ptr_array_new();
	g_autoptr(GPtrArray) owned = g_ptr_array_new_with_free_func(g_free);
	g_autofree gchar *filters = NULL;
	g_autofree gchar *entries = NULL;
	AxisMetaListQuery query;
	AxisMetaListCut cut;
	const gchar *params[1];
	AxisDbConn *conn;
	gboolean ok;
	guint i;

	memset(page, 0, sizeof(*page));
	memset(&query, 0, sizeof(query));
	for (i = 0; i < AXIS_BOOK_N_STATES; i++) {
		if ((states & (1u << i)) != 0)
			g_string_append_printf(wanted, "%s%s", wanted->len > 1 ? "," : "", axis_book_state_name(i));
	}
	g_string_append_c(wanted, '}');
	query.states = states != 0 ? wanted->str : NULL;
	query.sort = sort;
	query.skip = skip;
	query.limit = limit;
	conn = axis_db_pool_acquire(self->pool, error);
	if (conn == NULL)
		return FALSE;
	g_ptr_array_add(values, pattern);
	filters = axis_meta_list_filter_sql(filter, values, owned);
	entries = g_strconcat(list_entries, filters, NULL);
	ok = axis_meta_list_cut(conn, entries, (const gchar *const *)values->pdata, values->len, &query, &cut, error);
	if (ok) {
		/* The page's books, in its order; one removed between the two
		 * statements is not shown. */
		ids = axis_meta_list_ids(cut.ids);
		params[0] = ids;
		ok = axis_db_conn_exec(conn, FACTS_COLUMNS " WHERE b.id = ANY ($1::bigint[])"
			" ORDER BY array_position($1::bigint[], b.id)", 1, params, &result, error);
	}
	axis_db_pool_release(self->pool, conn);
	if (!ok) {
		axis_meta_list_cut_clear(&cut);
		return FALSE;
	}
	page->facts = g_ptr_array_new_with_free_func((GDestroyNotify)axis_book_facts_free);
	page->sizes = g_array_new(FALSE, FALSE, sizeof(gint64));
	for (i = 0; i < axis_db_result_get_n_rows(result); i++) {
		AxisBookFacts *facts = facts_from_row(result, i);
		guint k;

		for (k = 0; k < cut.ids->len && g_array_index(cut.ids, gint64, k) != facts->id; k++)
			;
		g_ptr_array_add(page->facts, facts);
		g_array_append_val(page->sizes, g_array_index(cut.sizes, gint64, k));
	}
	for (i = 0; i < AXIS_BOOK_N_STATES; i++)
		page->counts[i] = GPOINTER_TO_UINT(g_hash_table_lookup(cut.counts, axis_book_state_name(i)));
	page->matching = cut.matching;
	page->letters = cut.letters;
	axis_meta_list_cut_clear(&cut);
	return TRUE;
}

gboolean
axis_books_find_held(
	AxisBooks    *self,
	const gchar  *words,
	guint         most,
	GArray      **title_ids,
	GError      **error
){
	g_autofree gchar *pattern = name_pattern(words);
	g_autofree gchar *limit = g_strdup_printf("%u", MIN(most, (guint)G_MAXINT));
	const gchar *params[3];

	*title_ids = NULL;
	if (pattern == NULL) {
		*title_ids = g_array_new(FALSE, FALSE, sizeof(gint64));
		return TRUE;
	}
	params[0] = pattern;
	params[1] = words;
	params[2] = limit;
	return axis_meta_list_read_ids(self->pool, "SELECT t.id FROM book b JOIN meta_title t ON t.id = b.title_id WHERE "
		NAMED_SQL " AND (EXISTS (SELECT 1 FROM book_file f JOIN library_file lf ON lf.id = f.file_id"
		"  AND lf.state = 'present' WHERE f.book_id = b.id)"
		" OR EXISTS (SELECT 1 FROM book_calibre_book cb WHERE cb.title_id = b.title_id AND cb.match_state = 'matched')"
		" OR EXISTS (SELECT 1 FROM book_handover h WHERE h.book_id = b.id AND h.state = 'taken'))"
		" ORDER BY lower(t.title) = lower($2::text) DESC, lower(t.title), t.id LIMIT $3::integer", 3, params, title_ids,
		error);
}

gboolean
axis_books_find_titles(
	AxisBooks    *self,
	GArray       *title_ids,
	GHashTable  **books,
	GError      **error
){
	g_autoptr(AxisDbResult) result = NULL;
	g_autoptr(GString) list = g_string_new("{");
	const gchar *params[1];
	AxisDbConn *conn;
	gboolean ok;
	guint i;

	*books = g_hash_table_new_full(g_int64_hash, g_int64_equal, g_free, (GDestroyNotify)axis_book_facts_free);
	if (title_ids == NULL || title_ids->len == 0)
		return TRUE;
	for (i = 0; i < title_ids->len; i++)
		g_string_append_printf(list, "%s%" G_GINT64_FORMAT, i > 0 ? "," : "", g_array_index(title_ids, gint64, i));
	g_string_append_c(list, '}');
	conn = axis_db_pool_acquire(self->pool, error);
	if (conn == NULL) {
		g_clear_pointer(books, g_hash_table_unref);
		return FALSE;
	}
	params[0] = list->str;
	ok = axis_db_conn_exec(conn, FACTS_COLUMNS " WHERE b.title_id = ANY ($1::bigint[])", 1, params, &result, error);
	axis_db_pool_release(self->pool, conn);
	if (!ok) {
		g_clear_pointer(books, g_hash_table_unref);
		return FALSE;
	}
	for (i = 0; i < axis_db_result_get_n_rows(result); i++) {
		AxisBookFacts *facts = facts_from_row(result, i);
		gint64 *title = g_new0(gint64, 1);

		*title = facts->title_id;
		g_hash_table_insert(*books, title, facts);
	}
	return TRUE;
}

gboolean
axis_books_history(
	AxisBooks    *self,
	gint64        book_id,
	gint64        before,
	guint         limit,
	GPtrArray   **events,
	GError      **error
){
	g_autofree gchar *book = g_strdup_printf("%" G_GINT64_FORMAT, book_id);
	g_autofree gchar *cursor = g_strdup_printf("%" G_GINT64_FORMAT, before > 0 ? before : G_MAXINT64);
	g_autofree gchar *count = g_strdup_printf("%u", CLAMP(limit, 1, 500));
	g_autoptr(AxisDbResult) result = NULL;
	const gchar *params[3];
	AxisDbConn *conn;
	gboolean ok;
	guint i;

	*events = NULL;
	conn = axis_db_pool_acquire(self->pool, error);
	if (conn == NULL)
		return FALSE;
	params[0] = book;
	params[1] = cursor;
	params[2] = count;
	ok = axis_db_conn_exec(conn, "SELECT id, coalesce(book_id, 0), title_label, kind, text, by_user,"
		" floor(extract(epoch FROM created_at))::bigint FROM book_event"
		" WHERE ($1::bigint = 0 OR book_id = $1::bigint) AND id < $2::bigint ORDER BY id DESC LIMIT $3::integer",
		3, params, &result, error);
	axis_db_pool_release(self->pool, conn);
	if (!ok)
		return FALSE;
	*events = g_ptr_array_new_with_free_func((GDestroyNotify)axis_book_event_free);
	for (i = 0; i < axis_db_result_get_n_rows(result); i++) {
		AxisBookEvent *event = g_new0(AxisBookEvent, 1);
		gint64 at = 0;

		axis_db_result_get_int64(result, i, 0, &event->id);
		axis_db_result_get_int64(result, i, 1, &event->book_id);
		event->title = text_at(result, i, 2);
		event->kind = text_at(result, i, 3);
		event->text = text_at(result, i, 4);
		event->by_user = text_at(result, i, 5);
		axis_db_result_get_int64(result, i, 6, &at);
		event->created_us = at * G_USEC_PER_SEC;
		g_ptr_array_add(*events, event);
	}
	return TRUE;
}

/* "{epub,azw3}" (text[] in text form, of plain words) as a vector. */
static gchar **
words_of(const gchar *array)
{
	g_autofree gchar *inner = NULL;
	gsize n;

	if (array == NULL || array[0] != '{')
		return g_new0(gchar *, 1);
	n = strlen(array);
	if (n < 2 || array[n - 1] != '}' || n == 2)
		return g_new0(gchar *, 1);
	inner = g_strndup(array + 1, n - 2);
	return g_strsplit(inner, ",", -1);
}

gboolean
axis_books_profiles(
	AxisBooks    *self,
	GPtrArray   **profiles,
	GError      **error
){
	g_autoptr(AxisDbResult) result = NULL;
	AxisDbConn *conn;
	gboolean ok;
	guint i;

	*profiles = NULL;
	conn = axis_db_pool_acquire(self->pool, error);
	if (conn == NULL)
		return FALSE;
	ok = axis_db_conn_exec(conn, "SELECT p.id, p.name, p.formats::text, p.unstated_ok, p.languages::text,"
		" p.max_bytes, p.prefer_retail, p.refused_words::text, p.built_in,"
		" (SELECT count(*) FROM book b WHERE b.profile_id = p.id) FROM book_profile p ORDER BY p.id", 0, NULL,
		&result, error);
	axis_db_pool_release(self->pool, conn);
	if (!ok)
		return FALSE;
	*profiles = g_ptr_array_new_with_free_func((GDestroyNotify)axis_book_profile_free);
	for (i = 0; i < axis_db_result_get_n_rows(result); i++) {
		AxisBookProfile *profile = g_new0(AxisBookProfile, 1);

		axis_db_result_get_int64(result, i, 0, &profile->id);
		profile->name = text_at(result, i, 1);
		profile->formats = words_of(axis_db_result_get_text(result, i, 2));
		axis_db_result_get_boolean(result, i, 3, &profile->unstated_ok);
		profile->languages = words_of(axis_db_result_get_text(result, i, 4));
		profile->languages_follow = profile->languages == NULL || profile->languages[0] == NULL;
		profile->languages = axis_books_profile_languages(self, profile->languages);
		axis_db_result_get_int64(result, i, 5, &profile->max_bytes);
		axis_db_result_get_boolean(result, i, 6, &profile->prefer_retail);
		profile->refused_words = words_of(axis_db_result_get_text(result, i, 7));
		axis_db_result_get_boolean(result, i, 8, &profile->built_in);
		axis_db_result_get_int64(result, i, 9, &profile->books);
		g_ptr_array_add(*profiles, profile);
	}
	return TRUE;
}

gboolean
axis_books_folders(
	AxisBooks    *self,
	GPtrArray   **folders,
	GError      **error
){
	g_autoptr(GPtrArray) roots = NULL;
	guint i;

	*folders = NULL;
	if (!axis_storage_list_roots(self->storage, 0, &roots, error))
		return FALSE;
	*folders = g_ptr_array_new_with_free_func((GDestroyNotify)axis_books_folder_free);
	for (i = 0; i < roots->len; i++) {
		const AxisRootInfo *root = g_ptr_array_index(roots, i);
		g_autoptr(AxisVolumeInfo) volume = NULL;
		AxisBooksFolder *folder;

		/* (An import folder and a Calibre library are no book's folder: stage 3.) */
		if (root->media_type != AXIS_MEDIA_BOOKS || root->mode == AXIS_ROOT_MODE_IMPORT ||
		    root->mode == AXIS_ROOT_MODE_CALIBRE)
			continue;
		volume = axis_storage_get_volume(self->storage, root->volume_id);
		folder = g_new0(AxisBooksFolder, 1);
		folder->id = root->id;
		folder->label = volume != NULL ? g_strdup_printf("%s, on %s", root->name, volume->name) :
			g_strdup(root->name);
		g_ptr_array_add(*folders, folder);
	}
	return TRUE;
}

gboolean
axis_books_count(
	AxisBooks  *self,
	guint       counts[AXIS_BOOK_N_STATES],
	GError    **error
){
	g_autoptr(GPtrArray) facts = NULL;
	guint i;

	memset(counts, 0, sizeof(guint) * AXIS_BOOK_N_STATES);
	/* As axis_book_derive() decides, book by book. */
	if (!axis_books_list(self, NULL, &facts, error))
		return FALSE;
	for (i = 0; i < facts->len; i++)
		counts[axis_book_derive(g_ptr_array_index(facts, i), NULL)]++;
	return TRUE;
}

/* ── Adding, changing, removing ─────────────────────────────────── */

static gboolean
invalid(
	GError      **error,
	const gchar  *message
){
	g_set_error_literal(error, AXIS_BOOKS_ERROR, AXIS_BOOKS_ERROR_INVALID, message);
	return FALSE;
}

/* "The Saltmere Ledger by Ann Example", for the history. */
gchar *
axis_books_label_of(
	AxisDbConn  *conn,
	gint64       title_id,
	GError     **error
){
	g_autofree gchar *id = g_strdup_printf("%" G_GINT64_FORMAT, title_id);
	g_autoptr(AxisDbResult) result = NULL;
	const gchar *params[1];
	const gchar *title;
	const gchar *by;

	params[0] = id;
	if (!axis_db_conn_exec(conn, "SELECT t.title, (SELECT a.name FROM meta_book_credit c JOIN meta_book_author a"
	        " ON a.id = c.author_id WHERE c.title_id = t.id ORDER BY c.position LIMIT 1) FROM meta_title t"
	        " WHERE t.id = $1::bigint", 1, params, &result, error))
		return NULL;
	if (axis_db_result_get_n_rows(result) != 1)
		return g_strdup("A book");
	title = axis_db_result_get_text(result, 0, 0);
	by = axis_db_result_get_text(result, 0, 1);
	return by != NULL ? g_strdup_printf("%s by %s", title, by) : g_strdup(title);
}

gboolean
axis_books_store_event(
	AxisDbConn   *conn,
	gint64        book_id,
	gint64        title_id,
	const gchar  *label,
	const gchar  *kind,
	const gchar  *text,
	const gchar  *user,
	gint64        search_id,
	gint64        grab_id,
	GError      **error
){
	g_autofree gchar *book = g_strdup_printf("%" G_GINT64_FORMAT, book_id);
	g_autofree gchar *title = g_strdup_printf("%" G_GINT64_FORMAT, title_id);
	g_autofree gchar *search = g_strdup_printf("%" G_GINT64_FORMAT, search_id);
	g_autofree gchar *grab = g_strdup_printf("%" G_GINT64_FORMAT, grab_id);
	g_autofree gchar *who = user != NULL ? g_utf8_make_valid(user, MIN(strlen(user), 200)) : NULL;
	g_autofree gchar *name = g_utf8_substring(label, 0, MIN(g_utf8_strlen(label, -1), 600));
	/* The history's text is never empty. */
	g_autofree gchar *said = axis_acquire_text_cut(text != NULL && text[0] != '\0' ? text : kind, 4000);
	const gchar *params[8];

	params[0] = book;
	params[1] = title;
	params[2] = name;
	params[3] = kind;
	params[4] = said;
	params[5] = who != NULL && who[0] != '\0' ? who : NULL;
	params[6] = search;
	params[7] = grab;
	return axis_db_conn_exec(conn, "INSERT INTO book_event (book_id, title_id, title_label, kind, text, by_user,"
		" search_id, grab_id) VALUES (nullif($1::bigint, 0), nullif($2::bigint, 0), $3, $4, $5, $6, nullif($7::bigint, 0),"
		" nullif($8::bigint, 0))", 8, params, NULL, error);
}

/* The profile and the folder a book may have: *@profile_id becomes the
 * first built-in one when it is 0. */
static gboolean
check_choices(
	AxisBooks    *self,
	AxisDbConn   *conn,
	gint64       *profile_id,
	gint64        root_id,
	GError      **error
){
	g_autofree gchar *profile = g_strdup_printf("%" G_GINT64_FORMAT, *profile_id);
	g_autofree gchar *root = g_strdup_printf("%" G_GINT64_FORMAT, root_id);
	g_autoptr(AxisDbResult) result = NULL;
	const gchar *params[2];
	gint64 found = 0;

	params[0] = profile;
	params[1] = root;
	if (!axis_db_conn_exec(conn, "SELECT (SELECT id FROM book_profile WHERE ($1::bigint = 0 AND built_in)"
	        "  OR id = $1::bigint ORDER BY id LIMIT 1),"
	        " $2::bigint = 0 OR EXISTS (SELECT 1 FROM library_root WHERE id = $2::bigint AND media_type = 'books'"
	        "  AND mode IN ('keep', 'handover'))", 2,
	        params, &result, error))
		return FALSE;
	if (!axis_db_result_get_int64(result, 0, 0, &found) || found <= 0)
		return invalid(error, "there is no such format profile");
	*profile_id = found;
	{
		gboolean ok = FALSE;

		axis_db_result_get_boolean(result, 0, 1, &ok);
		if (!ok)
			return invalid(error, "that is not a library folder for Books");
	}
	return TRUE;
}

/* A work whose record is Hardcover's has no cover of its own (no image of
 * Hardcover's is fetched): Open Library is asked for the work of one of its
 * ISBNs, whose answer joins the same stored work (found twice) and gives it
 * Open Library's cover.  Nothing is lost when it does not answer. */
static void
find_cover(
	AxisBooks           *self,
	const AxisMetaTitle *title
){
	const AxisMetaProviderInfo *record = axis_meta_provider_find(self->meta, title->provider);
	const AxisMetaProviderInfo *covers = axis_books_cover_provider(self);
	g_autoptr(GError) local = NULL;
	AxisMetaSearchAnswer found;
	const gchar *isbn = NULL;
	guint i;

	if (title->poster_ref != NULL || record == NULL || record->signin == NULL || covers == NULL ||
	    title->book == NULL || title->book->editions == NULL)
		return;
	for (i = 0; isbn == NULL && i < title->book->editions->len; i++)
		isbn = ((const AxisMetaBookEdition *)g_ptr_array_index(title->book->editions, i))->isbn13;
	if (isbn == NULL)
		return;
	memset(&found, 0, sizeof(found));
	if (!axis_meta_find(self->meta, covers->name, AXIS_META_KIND_BOOK, AXIS_META_ISBN_SCHEME, isbn,
	        AXIS_BOOKS_META_WAIT_MS, &found, &local))
		g_debug("books: %s was not asked for a cover: %s", covers->label, local->message);
	axis_meta_search_answer_clear(&found);
}

gboolean
axis_books_add_prepare(
	AxisBooks  *self,
	gint64      asker,
	gint64      title_id,
	GError    **error
){
	g_autoptr(GError) local = NULL;
	AxisMetaTitleAnswer answer;
	gboolean ok;

	/* Its whole record (its people and its editions), when its provider
	 * answers in time; what is stored is enough when it does not. */
	if (!axis_meta_get_title_for(self->meta, asker, title_id, AXIS_BOOKS_META_WAIT_MS, &answer, &local)) {
		if (g_error_matches(local, AXIS_META_ERROR, AXIS_META_ERROR_NOT_FOUND)) {
			g_set_error_literal(error, AXIS_BOOKS_ERROR, AXIS_BOOKS_ERROR_NOT_FOUND, "there is no such title");
			return FALSE;
		}
		g_propagate_error(error, g_steal_pointer(&local));
		return FALSE;
	}
	ok = answer.title != NULL && answer.title->kind == AXIS_META_KIND_BOOK;
	/* (Not for a person beyond their share of look-ups: nothing more is asked
	 * for them.) */
	if (ok && !answer.held)
		find_cover(self, answer.title);
	axis_meta_title_answer_clear(&answer);
	if (!ok)
		return invalid(error, "that title is not a book");
	return TRUE;
}

gboolean
axis_books_add_on(
	AxisBooks           *self,
	AxisDbConn          *conn,
	const AxisBooksAdd  *add,
	const gchar         *user,
	gint64              *book_id,
	GError             **error
){
	g_autofree gchar *title = NULL;
	g_autofree gchar *profile = NULL;
	g_autofree gchar *root = NULL;
	g_autofree gchar *follow = NULL;
	g_autofree gchar *label = NULL;
	g_autofree gchar *text = NULL;
	g_autoptr(AxisDbResult) result = NULL;
	g_autoptr(AxisDbResult) followed = NULL;
	const gchar *params[7];
	gint64 profile_id = add->profile_id;
	gboolean ok;

	g_return_val_if_fail(self != NULL && conn != NULL && add != NULL && book_id != NULL, FALSE);

	*book_id = 0;
	title = g_strdup_printf("%" G_GINT64_FORMAT, add->title_id);
	params[0] = title;
	ok = check_choices(self, conn, &profile_id, add->root_id, error);
	/* A follow's book: the follow is locked until the book and its record
	 * are kept, so that a follow that ends meanwhile either waits for them
	 * or has ended before, and then adds nothing. */
	if (ok && add->follow_id != 0) {
		const gchar *one[1];

		follow = g_strdup_printf("%" G_GINT64_FORMAT, add->follow_id);
		one[0] = follow;
		ok = axis_db_conn_exec(conn, "SELECT kind FROM book_follow WHERE id = $1::bigint FOR SHARE", 1, one,
			&followed, error);
		if (ok && axis_db_result_get_n_rows(followed) == 0) {
			g_set_error_literal(error, AXIS_BOOKS_ERROR, AXIS_BOOKS_ERROR_NOT_FOUND, "the follow has ended");
			return FALSE;
		}
	}
	if (ok) {
		profile = g_strdup_printf("%" G_GINT64_FORMAT, profile_id);
		root = g_strdup_printf("%" G_GINT64_FORMAT, add->root_id);
		if (follow == NULL)
			follow = g_strdup("0");
		params[1] = profile;
		params[2] = root;
		params[3] = add->monitored ? "true" : "false";
		params[4] = user != NULL && user[0] != '\0' && strlen(user) <= 200 && g_utf8_validate(user, -1, NULL) ?
			user : NULL;
		params[5] = follow;
		/* A follow's book is added as its kind ('series', 'author'). */
		params[6] = followed != NULL ? axis_db_result_get_text(followed, 0, 0) : add->by_request ? "request" : "hand";
		ok = axis_db_conn_exec(conn, "INSERT INTO book (title_id, profile_id, root_id, monitored, added_by, follow_id,"
			" added_how) VALUES ($1::bigint, $2::bigint, nullif($3::bigint, 0), $4::boolean, $5,"
			" nullif($6::bigint, 0), $7) ON CONFLICT (title_id) DO NOTHING RETURNING id", 7, params, &result, error);
	}
	if (ok && axis_db_result_get_n_rows(result) == 0) {
		g_autoptr(AxisDbResult) existing = NULL;

		if (!axis_db_conn_exec(conn, "SELECT id FROM book WHERE title_id = $1::bigint", 1, params, &existing, error))
			return FALSE;
		if (axis_db_result_get_n_rows(existing) == 1)
			axis_db_result_get_int64(existing, 0, 0, book_id);
		g_set_error_literal(error, AXIS_BOOKS_ERROR, AXIS_BOOKS_ERROR_EXISTS, "Axis manages that book already");
		return FALSE;
	}
	if (ok) {
		axis_db_result_get_int64(result, 0, 0, book_id);
		label = axis_books_label_of(conn, add->title_id, error);
		ok = label != NULL;
	}
	if (ok) {
		text = add->how != NULL ? g_strdup(add->how) : g_strdup_printf("Added%s.", add->monitored ? "" :
			", not monitored");
		ok = axis_books_store_event(conn, *book_id, add->title_id, label, "added", text, user, 0, 0, error);
	}
	/* The follow's record of the work, with the book (stages 4 and 5). */
	if (ok && add->follow_id != 0) {
		const gchar *two[2];

		two[0] = follow;
		two[1] = title;
		ok = axis_db_conn_exec(conn, "INSERT INTO book_follow_work (follow_id, title_id, state) VALUES ($1::bigint,"
			" $2::bigint, 'added') ON CONFLICT (follow_id, title_id) DO UPDATE SET state = 'added', reason = NULL", 2,
			two, NULL, error);
	}
	/* Its files identification found on disk are its now (stage 3). */
	if (ok) {
		guint linked = 0;

		ok = axis_books_link_identified(conn, *book_id, add->title_id, &linked, error);
		if (ok && linked > 0) {
			g_autofree gchar *found = g_strdup_printf("Found on disk by identification: %s linked, so it is in the "
				"library.", linked == 1 ? "its file is" : "its files are");

			ok = axis_books_store_event(conn, *book_id, add->title_id, label, "identified", found, NULL, 0, 0, error);
		}
	}
	/* Already in a Calibre library that Axis reads (stage 3): said once. */
	if (ok) {
		g_autoptr(AxisDbResult) calibre = NULL;

		ok = axis_db_conn_exec(conn, "SELECT r.name, cb.path, cb.matched_how FROM book_calibre_book cb"
			" JOIN library_root r ON r.id = cb.root_id WHERE cb.title_id = $1::bigint AND cb.match_state = 'matched'"
			" ORDER BY cb.id LIMIT 1", 1, params, &calibre, error);
		if (ok && axis_db_result_get_n_rows(calibre) == 1) {
			g_autofree gchar *shown = axis_library_name_display(axis_db_result_get_text(calibre, 0, 1));
			g_autofree gchar *found = g_strdup_printf("Found in the Calibre library %s, at %s, %s: it is In library "
				"there, so Axis does not search for it or hand it over.", axis_db_result_get_text(calibre, 0, 0), shown,
				axis_books_calibre_how_words(axis_db_result_get_text(calibre, 0, 2)));

			ok = axis_books_store_event(conn, *book_id, add->title_id, label, "in_calibre", found, NULL, 0, 0, error);
		} else if (ok) {
			/* Not matched there: a book folder Axis could not match may be
			 * this one, now that the store knows the work. */
			g_autoptr(GArray) ids = g_array_new(FALSE, FALSE, sizeof(gint64));

			g_array_append_val(ids, add->title_id);
			ok = axis_books_calibre_recheck(conn, ids, error);
		}
	}
	if (!ok)
		*book_id = 0;
	return ok;
}

gboolean
axis_books_add(
	AxisBooks           *self,
	const AxisBooksAdd  *add,
	const gchar         *user,
	gint64              *book_id,
	GError             **error
){
	AxisDbConn *conn;
	gboolean ok;

	g_return_val_if_fail(self != NULL && add != NULL && book_id != NULL, FALSE);

	*book_id = 0;
	/* A follow's: what is stored, of the kind book. */
	if (add->stored_only) {
		g_autoptr(AxisDbResult) kind = NULL;
		g_autofree gchar *title = g_strdup_printf("%" G_GINT64_FORMAT, add->title_id);
		const gchar *params[] = { title };

		if (!axis_db_pool_exec(self->pool, "SELECT kind FROM meta_title WHERE id = $1::bigint", 1, params, &kind,
		        error))
			return FALSE;
		if (axis_db_result_get_n_rows(kind) == 0) {
			g_set_error_literal(error, AXIS_BOOKS_ERROR, AXIS_BOOKS_ERROR_NOT_FOUND, "there is no such title");
			return FALSE;
		}
		if (g_strcmp0(axis_db_result_get_text(kind, 0, 0), "book") != 0)
			return invalid(error, "that title is not a book");
	} else if (!axis_books_add_prepare(self, 0, add->title_id, error)) {
		return FALSE;
	}
	conn = axis_db_pool_acquire(self->pool, error);
	if (conn == NULL)
		return FALSE;
	ok = axis_db_conn_begin(conn, error) && axis_books_add_on(self, conn, add, user, book_id, error);
	if (ok && !axis_db_conn_commit(conn, error)) {
		ok = FALSE;
		*book_id = 0;
	}
	/* (Refused because Axis manages it already: the book is named.) */
	if (!ok)
		axis_db_conn_rollback(conn, NULL);
	axis_db_pool_release(self->pool, conn);
	return ok;
}

gboolean
axis_books_edit(
	AxisBooks    *self,
	gint64        book_id,
	gint64        profile_id,
	gint64        root_id,
	gboolean      monitored,
	const gchar  *user,
	GError      **error
){
	g_autoptr(AxisBookFacts) before = NULL;
	g_autofree gchar *book = g_strdup_printf("%" G_GINT64_FORMAT, book_id);
	g_autofree gchar *profile = NULL;
	g_autofree gchar *root = g_strdup_printf("%" G_GINT64_FORMAT, root_id);
	g_autofree gchar *label = NULL;
	g_autoptr(GString) text = g_string_new(NULL);
	const gchar *params[4];
	AxisDbConn *conn;
	gboolean ok;

	if (!axis_books_get(self, book_id, &before, error))
		return FALSE;
	if (before == NULL) {
		g_set_error_literal(error, AXIS_BOOKS_ERROR, AXIS_BOOKS_ERROR_NOT_FOUND, "there is no such book");
		return FALSE;
	}
	if (profile_id <= 0)
		return invalid(error, "there is no such format profile");
	conn = axis_db_pool_acquire(self->pool, error);
	if (conn == NULL)
		return FALSE;
	ok = axis_db_conn_begin(conn, error) && check_choices(self, conn, &profile_id, root_id, error);
	if (ok) {
		profile = g_strdup_printf("%" G_GINT64_FORMAT, profile_id);
		params[0] = book;
		params[1] = profile;
		params[2] = root;
		params[3] = monitored ? "true" : "false";
		ok = axis_db_conn_exec(conn, "UPDATE book SET profile_id = $2::bigint, root_id = nullif($3::bigint, 0),"
			" monitored = $4::boolean, updated_at = now() WHERE id = $1::bigint", 4, params, NULL, error);
	}
	/* Another format profile may take what the last searches refused: the
	 * count of searches without an acceptable release starts over, and the
	 * book is due at once. */
	if (ok && profile_id != before->profile_id)
		ok = axis_db_conn_exec(conn, "UPDATE book SET searches_unfound = 0, attention = NULL, next_search_at = NULL"
			" WHERE id = $1::bigint", 1, params, NULL, error);
	if (ok && profile_id != before->profile_id)
		g_string_append(text, "Format profile changed. ");
	if (ok && root_id != before->root_id)
		g_string_append(text, root_id != 0 ? "Library folder changed. " : "Library folder taken away. ");
	if (ok && monitored != before->monitored)
		g_string_append(text, monitored ? "Monitored again. " : "Not monitored any more. ");
	if (ok && text->len > 0) {
		g_string_truncate(text, text->len - 1);
		label = axis_books_label_of(conn, before->title_id, error);
		ok = label != NULL && axis_books_store_event(conn, book_id, before->title_id, label, "changed", text->str, user,
			0, 0, error);
	}
	ok = ok && axis_db_conn_commit(conn, error);
	if (!ok)
		axis_db_conn_rollback(conn, NULL);
	axis_db_pool_release(self->pool, conn);
	return ok;
}

gboolean
axis_books_remove(
	AxisBooks    *self,
	gint64        book_id,
	const gchar  *user,
	GError      **error
){
	g_autoptr(AxisBookFacts) before = NULL;
	g_autoptr(AxisDbResult) moving = NULL;
	g_autofree gchar *book = g_strdup_printf("%" G_GINT64_FORMAT, book_id);
	g_autofree gchar *label = NULL;
	const gchar *params[1];
	AxisDbConn *conn;
	gboolean ok;

	if (!axis_books_get(self, book_id, &before, error))
		return FALSE;
	if (before == NULL) {
		g_set_error_literal(error, AXIS_BOOKS_ERROR, AXIS_BOOKS_ERROR_NOT_FOUND, "there is no such book");
		return FALSE;
	}
	conn = axis_db_pool_acquire(self->pool, error);
	if (conn == NULL)
		return FALSE;
	params[0] = book;
	label = axis_books_label_of(conn, before->title_id, error);
	/* Not while Axis moves a file of an import folder to the book, or a file
	 * that one replaced to the recycle folder: what says where the two are
	 * goes with the book.  (The book's row first, which waits for a move that
	 * holds it, and then what is under way, in a statement that sees what the
	 * move recorded.) */
	ok = label != NULL && axis_db_conn_begin(conn, error) &&
		axis_db_conn_exec(conn, "SELECT 1 FROM book WHERE id = $1::bigint FOR UPDATE", 1, params, NULL, error) &&
		axis_db_conn_exec(conn, "SELECT count(*) FILTER (WHERE i.state = 'placing'), count(*) FILTER (WHERE"
			" i.state = 'done' AND EXISTS (SELECT 1 FROM book_import_replace p JOIN import_recycle c"
			"  ON c.id = p.recycle_id WHERE p.item_id = i.id AND p.state = 'asked' AND c.state = 'moving'))"
			" FROM book_import_item i WHERE i.book_id = $1::bigint", 1, params, &moving, error);
	if (ok) {
		gint64 coming = 0;
		gint64 going = 0;

		(void)axis_db_result_get_int64(moving, 0, 0, &coming);
		(void)axis_db_result_get_int64(moving, 0, 1, &going);
		if (coming > 0 || going > 0) {
			/* (Its page ends the sentence.) */
			g_set_error(error, AXIS_BOOKS_ERROR, AXIS_BOOKS_ERROR_IN_FLIGHT, "Axis is moving %s now, and what says where "
				"the files are would go with the book. Axis finishes that within a minute or two, unless the Import "
				"folder page says what it waits for: once it has finished, try again", coming > 0 ?
				"a file of an import folder to this book" : "a replaced file of this book to the recycle folder");
			ok = FALSE;
		}
	}
	ok = ok && axis_books_store_event(conn, book_id, before->title_id, label, "removed", "Removed: Axis does not manage it "
			"any more.", user, 0, 0, error) &&
		axis_db_conn_exec(conn, "DELETE FROM book WHERE id = $1::bigint", 1, params, NULL, error) &&
		axis_db_conn_commit(conn, error);
	if (!ok)
		axis_db_conn_rollback(conn, NULL);
	axis_db_pool_release(self->pool, conn);
	return ok;
}

gboolean
axis_books_remove_bare(
	AxisBooks    *self,
	gint64        book_id,
	const gchar  *user,
	const gchar  *text,
	gboolean     *removed,
	GError      **error
){
	g_autofree gchar *book = g_strdup_printf("%" G_GINT64_FORMAT, book_id);
	g_autofree gchar *label = NULL;
	g_autoptr(AxisDbResult) result = NULL;
	const gchar *params[1];
	gboolean bare = FALSE;
	gint64 title_id = 0;
	AxisDbConn *conn;
	gboolean ok;

	*removed = FALSE;
	conn = axis_db_pool_acquire(self->pool, error);
	if (conn == NULL)
		return FALSE;
	params[0] = book;
	/* The lock a grab's claim takes (axis_acquire_store_lock()), then what
	 * the book has, read under it. */
	ok = axis_db_conn_begin(conn, error) &&
		axis_db_conn_exec(conn, "SELECT id FROM book WHERE id = $1::bigint FOR UPDATE", 1, params, NULL, error) &&
		axis_db_conn_exec(conn, "SELECT b.title_id,"
			" NOT EXISTS (SELECT 1 FROM book_file f WHERE f.book_id = b.id)"
			" AND NOT EXISTS (SELECT 1 FROM book_handover h WHERE h.book_id = b.id)"
			" AND NOT EXISTS (SELECT 1 FROM book_grab g WHERE g.book_id = b.id AND g.closed_at IS NULL)"
			" AND NOT EXISTS (SELECT 1 FROM job j WHERE j.dedupe_key = '" AXIS_BOOKS_SEARCH_KEY_PREFIX "' || b.id::text"
			"  AND j.state IN ('queued', 'running'))"
			" AND NOT EXISTS (SELECT 1 FROM import i WHERE i.module = '" AXIS_BOOKS_MODULE_ID "' AND i.owner_id = b.id"
			"  AND i.state IN ('waiting', 'running', 'blocked'))"
			" AND NOT EXISTS (SELECT 1 FROM book_import_item ii WHERE ii.book_id = b.id"
			"  AND ii.state NOT IN ('done', 'dismissed', 'gone'))"
			" AND NOT EXISTS (SELECT 1 FROM book_calibre_book cb WHERE cb.title_id = b.title_id"
			"  AND cb.match_state = 'matched')"
			" FROM book b WHERE b.id = $1::bigint", 1, params, &result, error);
	if (ok && axis_db_result_get_n_rows(result) == 1) {
		axis_db_result_get_int64(result, 0, 0, &title_id);
		axis_db_result_get_boolean(result, 0, 1, &bare);
	}
	if (ok && bare) {
		label = axis_books_label_of(conn, title_id, error);
		ok = label != NULL &&
			axis_books_store_event(conn, book_id, title_id, label, "removed", text, user, 0, 0, error) &&
			axis_db_conn_exec(conn, "DELETE FROM book WHERE id = $1::bigint", 1, params, NULL, error) &&
			axis_db_conn_commit(conn, error);
		if (ok)
			*removed = TRUE;
	}
	axis_db_conn_rollback(conn, NULL);
	axis_db_pool_release(self->pool, conn);
	return ok;
}
