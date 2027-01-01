/*
 * axis-web-search.c - the title search: the box in the top bar, the results
 * page, the posters that arrive after the text
 * SPDX-License-Identifier: AGPL-3.0-or-later
 *
 *   GET /search?q=&kind=&page=   films, series, books and music that
 *                                match, as cards (books while the Books
 *                                module is on, music while Music is); with
 *                                library=1, those in the library alone
 *   GET /search/section?...      one kind's section of the results, for
 *                                the placeholder that is waiting for it
 *                                (htmx only; see below)
 *   GET /search/music?...        music's artists, for the line that waits for
 *                                MusicBrainz (htmx only, administrators)
 *   GET /search/poster?...       one poster, for the card that is waiting
 *                                for it (htmx only; see below)
 *
 * The box is a plain GET form, so the search works without script and a
 * result can be bookmarked; htmx only makes it quicker: after a pause of
 * 300 ms in typing the results replace the main content, and the address
 * bar follows.  The tabs and "show more" are links that replace only the
 * results region.  Beside the box a select narrows the search to films or
 * series (kind=): part of the form, sent with what is typed, searching
 * again when it changes, and following the tab chosen on the results.
 *
 * The kinds are asked at once, each by a thread of its own, so a search
 * takes as long as its slowest provider and not the sum of them (books
 * come from slower providers than movies and series).  A search narrowed
 * to one kind (Movies, TV or Books) waits for that kind alone: the others
 * are queued in the background, so that the tab clicked next is answered
 * from the store, and their tabs show no count until it is known.  For
 * "All" with htmx, movies and series are shown as soon as they answer and
 * the books come as a section of their own: the results hold a placeholder
 * that asks /search/section for it when it loads (as the posters do), and
 * the answer replaces it.  Books that the store has fresh need no
 * placeholder.  Without htmx the page waits for every kind (asked at once)
 * and shows them together.
 *
 * What the person has comes first: in each kind's results, the titles that a
 * module has a file of are under "In your library", before the others, on
 * every tab.  Which they are is read from the modules' own figures
 * (axis_web_actions_library()); no provider is asked for it.  A card of a
 * book or an album that Axis manages opens its page in Books or Music, with
 * the way back to these results; any other opens the title page.
 *
 * Posters arrive after the text.  A result renders from the store at once;
 * a poster that is not kept yet was queued to be fetched (by the metadata
 * layer's own fetch threads, within the provider's limit), and its card
 * holds a placeholder with the title set in it.  When the card is on
 * screen htmx asks /search/poster: if the image has been kept it answers
 * the image, if not the placeholder again, to ask once more in two
 * seconds, up to five times (a slow image host delays no list and no card
 * but its own).  The first ask also queues the fetch, for the pages whose
 * cards were drawn without one (the Identify pages' candidates), when a
 * stored title shows the image; the fetch queued with the list is the same
 * question, asked once.  An image the provider refused ends the asking: the
 * placeholder stays, with no further request.  Without htmx the
 * placeholder stays.
 *
 * Who may search: anyone logged in, a limited number of times (below).  A
 * search of books by a person who is not an administrator is held to a share
 * of the books providers' budget besides (meta/axis-meta-share.h): beyond it
 * the books are those of the store, with the reason, and the rest of the
 * page is as ever; and no books are asked for behind another kind's tab.
 * What was typed goes to the provider and nowhere else; it is not logged.
 *
 * Music (add-music-module, task 1.1), while its module is on, in "All" and
 * its own tab and never behind another: the artists of that name, each with
 * what tells it from another, and the albums.  Those the store has are shown
 * at once.  MusicBrainz takes one request a second for the whole
 * installation, so a search asks it for one thing, the artists, and only
 * when an administrator sent it: pressed Enter (the plain form), chose a tab
 * or a kind.  No page waits for it: it is asked behind the page
 * (meta/axis-meta-music-ask.h), whose line (web/axis-web-music-ask.h) looks
 * for the artists at /search/music and puts them in when they come.  The
 * albums are the store's (Add music asks for albums by their title).  What is
 * typed, which htmx sends after each pause, asks nothing: the artists and
 * the albums are the store's, and the page says that Enter looks further.
 * Nor does a search of anyone who is not an administrator: what is stored.
 *
 * "In your library only" (library=1) shows what the modules have a file of
 * and nothing else.  The modules find it, each with one statement
 * (axis_web_actions_find()); no provider is asked, queued or waited for, not
 * for a poster either, so that none can be slow or fail, and it works with
 * no provider at all.  The switch is part of the address: the tabs, "show
 * more" and the box keep it, and nothing else remembers it.
 */

#include "web/axis-web-meta-private.h"

#include <string.h>

#include "meta/axis-meta-music.h"
#include "web/axis-web-auth-private.h"
#include "web/axis-web-back.h"
#include "web/axis-web-browser-private.h"
#include "web/axis-web-music-ask.h"
#include "web/axis-web-notice.h"
#include "web/axis-web-place.h"
#include "web/axis-web-private.h"
#include "web/axis-web-storage-private.h"

#define ADD axis_web_meta_add

/* Per user: a burst of this many searches, then one every two seconds.
 * Searches the store answers cost the provider nothing, but a person
 * typing is one request each time they pause, and a script is the same. */
#define SEARCH_BURST        12.0
#define SEARCH_PER_SECOND   0.5

/* The table of users is pruned beyond this many entries... */
#define SEARCHERS_PRUNE_AT  1000

/* ...of those that have been idle this long (their bucket is full again). */
#define SEARCHER_IDLE_US    (10 * G_USEC_PER_SEC * 60)

/* What is shown of each kind at first, and how many more each "more" adds. */
#define PAGE_SIZE           20
#define MAX_PAGES           3

/* The least a search is worth sending to a provider. */
#define MIN_QUERY_CHARS     2

/* The longest query string taken at all; beyond it the search is refused. */
#define MAX_QUERY_BYTES     400

#define RESULTS_ID          "search-results"

/* Where the line of MusicBrainz's answer looks for it. */
#define MUSIC_PART_PATH     "/search/music"

/* ── The rate limit ─────────────────────────────────────────────── */

typedef struct
{
	gdouble tokens;
	gint64  stamp_us;
} Bucket;

static gboolean
prune_idle(
	gpointer key,
	gpointer value,
	gpointer data
){
	const Bucket *bucket = value;
	gint64 now = *(gint64 *)data;

	return now - bucket->stamp_us > SEARCHER_IDLE_US;
}

/*
 * Takes one search from @user's bucket.  Memory only: a restart forgets it,
 * which a person cannot use to search faster and a script gains nothing by.
 * Main loop only.
 */
static gboolean
take_search(
	AxisWebMeta *self,
	gint64       user,
	guint       *retry_seconds
){
	gint64 now = g_get_monotonic_time();
	Bucket *bucket;

	if (self->searchers == NULL)
		self->searchers = g_hash_table_new_full(g_int64_hash, g_int64_equal, g_free, g_free);
	if (g_hash_table_size(self->searchers) > SEARCHERS_PRUNE_AT)
		g_hash_table_foreach_remove(self->searchers, prune_idle, &now);
	bucket = g_hash_table_lookup(self->searchers, &user);
	if (bucket == NULL) {
		gint64 *key = g_new(gint64, 1);

		*key = user;
		bucket = g_new0(Bucket, 1);
		bucket->tokens = SEARCH_BURST;
		bucket->stamp_us = now;
		g_hash_table_insert(self->searchers, key, bucket);
	} else {
		bucket->tokens = MIN(SEARCH_BURST, bucket->tokens +
			(gdouble)(now - bucket->stamp_us) / G_USEC_PER_SEC * SEARCH_PER_SECOND);
		bucket->stamp_us = now;
	}
	if (bucket->tokens < 1.0) {
		*retry_seconds = (guint)((1.0 - bucket->tokens) / SEARCH_PER_SECOND) + 1;
		return FALSE;
	}
	bucket->tokens -= 1.0;
	return TRUE;
}

void
axis_web_search_free(AxisWebMeta *self)
{
	g_clear_pointer(&self->searchers, g_hash_table_unref);
}

/* ── The box ────────────────────────────────────────────────────── */

/* The kinds a search can be narrowed to, as the box's select and the
 * results' tabs name them (kind=); books only while the Books module is
 * on (the last). */
static const gchar *const kind_values[] = { "all", "film", "series", "book", "music", NULL };
static const gchar *const kind_labels[] = { "All", "Movies", "TV", "Books", "Music", NULL };

#define BOOKS_MODULE_ID "books"
#define MUSIC_MODULE_ID "music"

static gboolean
module_on(
	HtmxRequest *request,
	const gchar *id
){
	AxisWeb *web = axis_web_from_request(request);
	AxisModuleRegistry *registry = web != NULL ? axis_web_get_registry(web) : NULL;

	return registry != NULL && axis_module_registry_is_enabled(registry, id);
}

/* Whether the Books module is on, for @request's shell. */
static gboolean
books_on(HtmxRequest *request)
{
	return module_on(request, BOOKS_MODULE_ID);
}

/* Whether the Music module is on, for @request's shell. */
static gboolean
music_on(HtmxRequest *request)
{
	return module_on(request, MUSIC_MODULE_ID);
}

/* Whether @value of kind_values is offered: books and music only while
 * their modules are on. */
static gboolean
kind_offered(
	const gchar *value,
	gboolean     books,
	gboolean     music
){
	return (books || strcmp(value, "book") != 0) && (music || strcmp(value, "music") != 0);
}

/* The box's label: what can be searched. */
static const gchar *
box_label(
	gboolean books,
	gboolean music
){
	return books && music ? "Search movies, series, books and music" : books ? "Search movies, series and books" :
		music ? "Search movies, series and music" : "Search movies and series";
}

/* The results page's heading, when nothing was typed. */
static const gchar *
page_heading(
	gboolean books,
	gboolean music
){
	return books && music ? "Search movies, TV, books and music" : books ? "Search movies, TV and books" : music ?
		"Search movies, TV and music" : "Search movies and TV";
}

#define KIND_ID "search-kind"

/* What the box sends for the switch "In your library only": a hidden field,
 * disabled (and then neither sent nor included) while it is off. */
#define LIBRARY_ID "search-library"

static HtmxNode *
library_field_new(gboolean on)
{
	HtmxInput *input = htmx_input_new(HTMX_INPUT_HIDDEN);

	htmx_element_set_id(HTMX_ELEMENT(input), LIBRARY_ID);
	htmx_input_set_name(input, "library");
	htmx_input_set_value(input, "1");
	if (!on)
		htmx_element_set_attribute(HTMX_ELEMENT(input), "disabled", "disabled");
	return HTMX_NODE(input);
}

/* Whether @request's address has the switch on. */
static gboolean
library_asked(HtmxRequest *request)
{
	return g_strcmp0(htmx_request_get_query_param(request, "library"), "1") == 0;
}

/* @current as one of kind_values, "all" for anything else (and for books
 * without @books, music without @music). */
static const gchar *
kind_value_of(
	const gchar *current,
	gboolean     books,
	gboolean     music
){
	guint i;

	for (i = 0; kind_values[i] != NULL; i++) {
		if (g_strcmp0(current, kind_values[i]) == 0 && kind_offered(kind_values[i], books, music))
			return kind_values[i];
	}
	return kind_values[0];
}

/*
 * The kind searched for, beside the box: part of the plain form, so a search
 * sent without script keeps it.  With htmx, a change searches again at once
 * for what is in the box (nothing, when the box is empty: see
 * handle_search()), and typing sends it with the box.
 */
static HtmxNode *
kind_select_new(
	const gchar *current,
	gboolean     books,
	gboolean     music
){
	HtmxSelect *select = htmx_select_new_with_name("kind");
	const gchar *chosen = kind_value_of(current, books, music);
	guint i;

	htmx_element_set_id(HTMX_ELEMENT(select), KIND_ID);
	htmx_element_add_class(HTMX_ELEMENT(select), "search-kind");
	for (i = 0; kind_values[i] != NULL; i++) {
		HtmxOption *option;

		if (!kind_offered(kind_values[i], books, music))
			continue;
		option = htmx_option_new_with_value(kind_values[i], kind_labels[i]);

		if (strcmp(chosen, kind_values[i]) == 0)
			htmx_option_set_selected(option, TRUE);
		ADD(select, option);
	}
	htmx_element_set_attribute(HTMX_ELEMENT(select), "hx-get", "/search");
	htmx_element_set_attribute(HTMX_ELEMENT(select), "hx-include", "#search-q, #" LIBRARY_ID);
	htmx_element_set_attribute(HTMX_ELEMENT(select), "hx-trigger", "change");
	htmx_element_set_attribute(HTMX_ELEMENT(select), "hx-target", "#content");
	htmx_element_set_attribute(HTMX_ELEMENT(select), "hx-push-url", "true");
	htmx_element_set_attribute(HTMX_ELEMENT(select), "hx-sync", "#search-q:replace");
	return HTMX_NODE(select);
}

/*
 * The x inside the box that empties it, hidden by the style sheet while the
 * box is empty (it follows the input).  With nothing in the input as the page
 * came, a reset empties what was typed, with no request.  A page that came
 * with a query would get that query back from a reset, so there it is a link
 * to the search page without one, which keeps the kind and the library
 * switch that were asked for.  A kind that is not offered is not repeated.
 */
static HtmxNode *
clear_control_new(
	HtmxRequest *request,
	gboolean     filled
){
	HtmxElement *control;

	if (filled) {
		const gchar *asked = htmx_request_get_query_param(request, "kind");
		const gchar *kind = kind_value_of(asked, books_on(request), music_on(request));
		g_autoptr(GString) href = g_string_new("/search");
		gchar separator = '?';

		if (g_strcmp0(asked, kind) == 0) {
			g_string_append_printf(href, "%ckind=%s", separator, kind);
			separator = '&';
		}
		if (library_asked(request))
			g_string_append_printf(href, "%clibrary=1", separator);
		control = HTMX_ELEMENT(htmx_a_new_with_href(href->str));
	} else {
		control = HTMX_ELEMENT(htmx_button_new_reset());
	}
	htmx_element_add_class(control, "search-clear");
	htmx_element_set_attribute(control, "aria-label", "Clear");
	return HTMX_NODE(control);
}

static HtmxNode *
search_box(
	HtmxRequest *request,
	gpointer     user_data
){
	HtmxForm *form = htmx_form_new();
	HtmxLabel *label = htmx_label_new_for("search-q");
	HtmxLabel *kind_label = htmx_label_new_for(KIND_ID);
	HtmxInput *input = htmx_input_new(HTMX_INPUT_SEARCH);
	const gchar *path = htmx_request_get_path(request);
	gboolean on_search = path != NULL && strcmp(path, "/search") == 0;
	g_autofree gchar *typed = NULL;

	htmx_element_set_attribute(HTMX_ELEMENT(form), "action", "/search");
	htmx_element_set_attribute(HTMX_ELEMENT(form), "method", "get");
	htmx_element_set_attribute(HTMX_ELEMENT(form), "role", "search");
	htmx_element_add_class(HTMX_ELEMENT(form), "search-box");

	/* What to search, then the box: one control of two parts. */
	htmx_element_add_class(HTMX_ELEMENT(kind_label), "visually-hidden");
	htmx_node_set_text_content(HTMX_NODE(kind_label), "Search in");
	ADD(form, kind_label);
	/* The kind asked for, on the search page itself. */
	ADD(form, kind_select_new(on_search ? htmx_request_get_query_param(request, "kind") : NULL, books_on(request),
		music_on(request)));
	ADD(form, library_field_new(on_search && library_asked(request)));

	htmx_element_add_class(HTMX_ELEMENT(label), "visually-hidden");
	htmx_node_set_text_content(HTMX_NODE(label), box_label(books_on(request), music_on(request)));
	ADD(form, label);

	htmx_element_set_id(HTMX_ELEMENT(input), "search-q");
	htmx_input_set_name(input, "q");
	/* Short, for the room the row leaves it; the label above says the rest. */
	htmx_input_set_placeholder(input, "Search titles");
	htmx_element_set_attribute(HTMX_ELEMENT(input), "autocomplete", "off");
	htmx_element_set_attribute(HTMX_ELEMENT(input), "maxlength", "100");
	/* What is typed is the query, on the search page itself. */
	if (on_search) {
		typed = axis_web_meta_param(request, "q", MAX_QUERY_BYTES);
		if (typed != NULL)
			htmx_input_set_value(input, typed);
	}
	/* The enhancement: after a pause in typing the results replace the main
	 * content, and the address bar follows; the kind goes with it.  The plain
	 * form above works without any of it. */
	htmx_element_set_attribute(HTMX_ELEMENT(input), "hx-get", "/search");
	htmx_element_set_attribute(HTMX_ELEMENT(input), "hx-include", "#" KIND_ID ", #" LIBRARY_ID);
	htmx_element_set_attribute(HTMX_ELEMENT(input), "hx-trigger", "input changed delay:300ms, search");
	htmx_element_set_attribute(HTMX_ELEMENT(input), "hx-target", "#content");
	htmx_element_set_attribute(HTMX_ELEMENT(input), "hx-push-url", "true");
	htmx_element_set_attribute(HTMX_ELEMENT(input), "hx-sync", "this:replace");
	ADD(form, input);
	ADD(form, clear_control_new(request, typed != NULL));
	if (music_on(request))
		ADD(form, axis_web_music_ask_wait_field());
	return HTMX_NODE(form);
}

/* ── What a search asks and finds ───────────────────────────────── */

typedef enum
{
	TAB_ALL,
	TAB_FILMS,
	TAB_SERIES,
	TAB_BOOKS,
	TAB_MUSIC
} Tab;

/* Films, series, books and albums, in that order (found[] and the tabs). */
#define N_KINDS 4

/* The place of music in found[]. */
#define MUSIC 3

static const AxisMetaKind kinds_searched[N_KINDS] = {
	AXIS_META_KIND_FILM, AXIS_META_KIND_SERIES, AXIS_META_KIND_BOOK, AXIS_META_KIND_ALBUM
};

/* The tab that shows @kind alone. */
static Tab
tab_of(AxisMetaKind kind)
{
	return kind == AXIS_META_KIND_FILM ? TAB_FILMS : kind == AXIS_META_KIND_SERIES ? TAB_SERIES :
		kind == AXIS_META_KIND_ALBUM ? TAB_MUSIC : TAB_BOOKS;
}

typedef struct
{
	AxisMetaKind                kind;
	const AxisMetaProviderInfo *provider;	/* who was asked; %NULL: nobody can be */
	AxisMetaSearchAnswer        answer;
	gchar                      *problem;	/* the question could not be asked */
	guint                       shown;	/* how many of the answer are shown */
	guint                       had;	/* how many of the shown ones the person has: the first ones */
	GPtrArray                  *posters;	/* gchar * (nullable), one per shown title */
	gboolean                    waited;	/* the search waited for the answer; else it was only queued */
	gboolean                    known;	/* its number of titles is known (the tab shows it) */
	gboolean                    deferred;	/* its section comes later, as a placeholder asks for it */
	GError                     *error;	/* the search failed (not "cannot be asked") */
	GPtrArray                  *artists;	/* music: AxisMetaMusicArtist *, borrowed: those shown */
	GPtrArray                  *stored_artists;	/* music: the store's */
	AxisMetaMusicAsk           *ask;	/* music (nullable): MusicBrainz's, asked for behind the page */
	AxisMetaMusicAskState       ask_state;	/* ... and how it stands */
	gboolean                    cut;	/* the library has more that match than are listed */
} Found;

typedef struct
{
	AxisWeb          *web;		/* the shell: borrowed, it outlives requests */
	gchar            *query;	/* cleaned; %NULL when there is nothing to ask */
	gboolean          too_long;
	gboolean          too_short;
	gboolean          region_only;	/* only the results region is wanted */
	gboolean          books;	/* the Books module is on: books are searched too */
	gboolean          music;	/* the Music module is on: music is searched too */
	gboolean          music_asks;	/* an administrator sent the search: MusicBrainz may be asked */
	AxisMetaMusicAskHow music_how;
	gboolean          music_waits;	/* read without script: held for MusicBrainz's answer */
	gboolean          music_part;	/* the request is for music's artists alone */
	gboolean          library;	/* what the library has alone: nobody is asked */
	GPtrArray        *sources;	/* with @library: const AxisMetaProviderInfo *, who supplied what is shown */
	gboolean          may_defer;	/* "All" with htmx: books may come as a section of their own */
	gboolean          section;	/* the request is for one kind's section */
	AxisMetaKind      section_kind;
	gboolean          alone;	/* the section: movies and series found nothing */
	Tab               tab;
	guint             page;
	Found             found[N_KINDS];
	gboolean          any_provider;
	gint64            asker;	/* the account of a person who is not an administrator, 0 for one who is */
	GPtrArray        *shown;	/* AxisMetaTitle *, borrowed from the answers: every title of a
					 * kind that is shown, on this page of it or not */
	AxisWebActionRun *actions;
	GError           *error;
} SearchWork;

static void
search_work_free(gpointer data)
{
	SearchWork *work = data;
	guint i;

	for (i = 0; i < N_KINDS; i++) {
		axis_meta_search_answer_clear(&work->found[i].answer);
		g_free(work->found[i].problem);
		g_clear_error(&work->found[i].error);
		g_clear_pointer(&work->found[i].posters, g_ptr_array_unref);
		g_clear_pointer(&work->found[i].artists, g_ptr_array_unref);
		g_clear_pointer(&work->found[i].stored_artists, g_ptr_array_unref);
		axis_meta_music_ask_unref(work->found[i].ask);
	}
	g_clear_pointer(&work->shown, g_ptr_array_unref);
	g_clear_pointer(&work->sources, g_ptr_array_unref);
	axis_web_actions_run_free(work->actions);
	g_free(work->query);
	g_clear_error(&work->error);
	g_free(work);
}

/* The first provider that serves @kind and is able to answer (has its key). */
static const AxisMetaProviderInfo *
ready_provider(
	AxisMeta     *meta,
	AxisMetaKind  kind
){
	const AxisMetaProviderInfo *found = NULL;
	guint i;

	for (i = 0; found == NULL && i < axis_meta_n_providers(meta); i++) {
		AxisMetaProviderStatus status;

		axis_meta_provider_status(meta, i, &status);
		if ((status.info->kinds & AXIS_META_KIND_BIT(kind)) != 0 && !status.info->secondary &&
		    axis_meta_provider_ready(&status))
			found = status.info;
		axis_meta_provider_status_clear(&status);
	}
	return found;
}

static guint
shown_of(
	const SearchWork *work,
	AxisMetaKind      kind,
	guint             total
){
	guint limit = 0;

	if (work->tab == TAB_ALL)
		limit = PAGE_SIZE;
	else if (work->tab == tab_of(kind))
		limit = PAGE_SIZE * work->page;
	return MIN(limit, total);
}

/* What one kind's thread is to do. */
typedef struct
{
	AxisWebMeta *self;
	SearchWork  *work;
	Found       *found;
	gboolean     wait;	/* wait for the answer; else queue the question and read the store */
} AskJob;

/* Asks @found's provider and waits for the answer (and, for a provider a
 * person signs in to that did not answer, the next one).  Touches @found
 * alone: it runs on a thread of its own. */
static void
ask_waiting(
	AxisWebMeta *self,
	SearchWork  *work,
	Found       *found
){
	g_autoptr(GError) local = NULL;

	found->waited = TRUE;
	found->known = TRUE;
	if (!axis_meta_search_page_for(self->meta, work->asker, found->provider->name, found->kind, work->query, 0, 1,
	        AXIS_META_DEFAULT_WAIT_MS, &found->answer, &local)) {
		if (!g_error_matches(local, AXIS_META_ERROR, AXIS_META_ERROR_INVALID)) {
			found->error = g_steal_pointer(&local);
			return;
		}
		found->problem = g_strdup(local->message);
		memset(&found->answer, 0, sizeof(found->answer));
		return;
	}
	/* A provider a person signs in to (Hardcover) that did not answer:
	 * the next one (Open Library) is asked instead. */
	if (found->answer.saved && !found->answer.held && found->provider->signin != NULL) {
		const AxisMetaProviderInfo *next = axis_meta_provider_for_kind(self->meta, found->kind, found->provider);
		AxisMetaSearchAnswer other;

		memset(&other, 0, sizeof(other));
		if (next != NULL && axis_meta_search_page_for(self->meta, work->asker, next->name, found->kind, work->query, 0,
		        1, AXIS_META_DEFAULT_WAIT_MS, &other, NULL)) {
			axis_meta_search_answer_clear(&found->answer);
			found->answer = other;
			found->provider = next;
		}
	}
}

/* Queues the question without waiting, and reads what the store has: the
 * kind is not shown now, but its tab's number is, when the store has it
 * fresh, and the tab clicked next is answered from the store. */
static void
ask_queued(
	AxisWebMeta *self,
	SearchWork  *work,
	Found       *found
){
	g_autoptr(GError) local = NULL;

	if (!axis_meta_search_page_for(self->meta, work->asker, found->provider->name, found->kind, work->query, 0, 1, 0,
	        &found->answer, &local)) {
		axis_meta_search_answer_clear(&found->answer);
		return;
	}
	found->known = found->answer.fetched_us > 0 && !found->answer.stale && !found->answer.saved;
}

/* The most artists shown of one search (MusicBrainz's answer has ten). */
#define MUSIC_ARTISTS 20

/*
 * Music: the albums and the artists that the store has, at once; and an
 * administrator's search that was sent asks MusicBrainz for the artists
 * behind the page (meta/axis-meta-music-ask.h), whose line says how that
 * stands.  MusicBrainz's artists come first once they are there, then the
 * stored ones it did not name.  Touches @found alone, as ask_waiting().
 */
static void
ask_music(
	AxisWebMeta *self,
	SearchWork  *work,
	Found       *found
){
	g_autoptr(GHashTable) named = g_hash_table_new(g_int64_hash, g_int64_equal);
	g_autoptr(GError) local = NULL;
	guint i;

	found->waited = TRUE;
	found->known = TRUE;
	found->answer.provider = found->provider;
	found->answer.total = -1;
	if (!axis_meta_music_find_stored_albums(self->meta, work->query, PAGE_SIZE * MAX_PAGES, &found->answer.titles,
	        &local)) {
		found->error = g_steal_pointer(&local);
		return;
	}
	if (work->music_asks) {
		found->ask = axis_meta_music_ask(self->meta, AXIS_META_MUSIC_ASK_ARTISTS, work->query, work->music_how,
			work->music_waits ? AXIS_WEB_MUSIC_ASK_WAIT_MS : 0, &found->ask_state);
		/* (How many there are is not known before they came.) */
		found->known = found->ask != NULL && axis_meta_music_ask_ended(found->ask_state);
		/* A part changes nothing but its line until they did. */
		if (work->music_part && (found->ask == NULL || found->ask_state != AXIS_META_MUSIC_ASK_FOUND))
			return;
	}
	if (!axis_meta_music_find_stored_artists(self->meta, work->query, MUSIC_ARTISTS, &found->stored_artists, &local)) {
		found->error = g_steal_pointer(&local);
		return;
	}
	found->artists = g_ptr_array_new();
	if (found->ask != NULL && found->ask_state == AXIS_META_MUSIC_ASK_FOUND)
		g_ptr_array_extend(found->artists, found->ask->artists, NULL, NULL);
	g_ptr_array_extend(found->artists, found->stored_artists, NULL, NULL);
	for (i = 0; i < found->artists->len; ) {
		AxisMetaMusicArtist *artist = g_ptr_array_index(found->artists, i);

		if (artist->id <= 0 || artist->name == NULL || !g_hash_table_add(named, &artist->id))
			g_ptr_array_remove_index(found->artists, i);
		else
			i++;
	}
}

static gpointer
ask_thread(gpointer data)
{
	AskJob *job = data;

	if (job->found->kind == AXIS_META_KIND_ALBUM)
		ask_music(job->self, job->work, job->found);
	else if (job->wait)
		ask_waiting(job->self, job->work, job->found);
	else
		ask_queued(job->self, job->work, job->found);
	return NULL;
}

/*
 * What the person has first, each part in the provider's order: from the
 * modules' figures, which were read for every title of the answer, so that
 * one beyond the first page of cards comes to the front too.  Returns how
 * many there are.
 */
static guint
had_first(
	AxisWebActionRun *run,
	GPtrArray        *titles
){
	g_autoptr(GPtrArray) others = g_ptr_array_new();
	guint had = 0;
	guint i;

	for (i = 0; i < titles->len; i++) {
		AxisMetaTitle *title = g_ptr_array_index(titles, i);

		if (axis_web_actions_library(run, title, NULL))
			titles->pdata[had++] = title;
		else
			g_ptr_array_add(others, title);
	}
	for (i = 0; i < others->len; i++)
		titles->pdata[had + i] = g_ptr_array_index(others, i);
	return had;
}

/* The artists of that name, of those the store has, whom one of @found's
 * albums credits: the library's. */
static gboolean
library_artists(
	AxisWebMeta  *self,
	SearchWork   *work,
	Found        *found,
	GError      **error
){
	g_autoptr(GHashTable) credited = g_hash_table_new(g_str_hash, g_str_equal);
	guint i;
	guint j;

	for (i = 0; i < found->answer.titles->len; i++) {
		const AxisMetaTitle *title = g_ptr_array_index(found->answer.titles, i);
		const GPtrArray *credits = title->album != NULL ? title->album->credits : NULL;

		for (j = 0; credits != NULL && j < credits->len; j++) {
			const AxisMetaMusicCredit *credit = g_ptr_array_index(credits, j);

			if (credit->artist_mbid != NULL)
				g_hash_table_add(credited, credit->artist_mbid);
		}
	}
	if (g_hash_table_size(credited) == 0)
		return TRUE;
	if (!axis_meta_music_find_stored_artists(self->meta, work->query, MUSIC_ARTISTS, &found->stored_artists, error))
		return FALSE;
	found->artists = g_ptr_array_new();
	g_ptr_array_extend(found->artists, found->stored_artists, NULL, NULL);
	for (i = found->artists->len; i > 0; i--) {
		const AxisMetaMusicArtist *artist = g_ptr_array_index(found->artists, i - 1);

		if (artist->mbid == NULL || !g_hash_table_contains(credited, artist->mbid))
			g_ptr_array_remove_index(found->artists, i - 1);
	}
	return TRUE;
}

/*
 * The search of the library alone: each module says which of its titles
 * match, and those that it has are shown, in its order.  The database is all
 * that is read: a poster that is not kept is not fetched for this either (its
 * card asks for it later, as any card does).
 */
static void
library_run(
	AxisWebMeta *self,
	SearchWork  *work
){
	AxisWebActions *actions = axis_web_get_actions(work->web);
	guint k;
	guint i;

	work->shown = g_ptr_array_new();
	work->sources = g_ptr_array_new();
	for (k = 0; k < N_KINDS; k++) {
		Found *found = &work->found[k];
		g_autoptr(GArray) ids = NULL;

		found->kind = kinds_searched[k];
		found->waited = TRUE;
		found->known = TRUE;
		/* (One more than are listed: are there more?) */
		if (!axis_web_actions_find(actions, found->kind, work->query, PAGE_SIZE * MAX_PAGES + 1, &ids, &work->error))
			return;
		if (ids->len > PAGE_SIZE * MAX_PAGES) {
			found->cut = TRUE;
			g_array_set_size(ids, PAGE_SIZE * MAX_PAGES);
		}
		if (!axis_meta_load_titles(self->meta, ids, &found->answer.titles, &work->error))
			return;
		for (i = 0; i < found->answer.titles->len; i++)
			g_ptr_array_add(work->shown, g_ptr_array_index(found->answer.titles, i));
	}
	work->actions = axis_web_actions_collect(actions, work->shown, AXIS_WEB_ACTION_CARD);
	for (k = 0; k < N_KINDS; k++) {
		Found *found = &work->found[k];

		/* Only what the module's own figures say it has.  (The titles go with
		 * the array: @shown is read no more.) */
		g_ptr_array_set_size(found->answer.titles, (gint)had_first(work->actions, found->answer.titles));
		if (found->kind == AXIS_META_KIND_ALBUM && !library_artists(self, work, found, &work->error))
			return;
		found->shown = found->had = shown_of(work, found->kind, found->answer.titles->len);
		found->posters = g_ptr_array_new_with_free_func(g_free);
		for (i = 0; i < found->shown; i++) {
			const AxisMetaTitle *title = g_ptr_array_index(found->answer.titles, i);
			const AxisMetaProviderInfo *info = title->provider != NULL ?
				axis_meta_provider_find(self->meta, title->provider) : NULL;

			g_ptr_array_add(found->posters, axis_meta_artwork_find(self->meta, axis_meta_title_poster_provider(title),
				title->poster_ref, AXIS_META_ART_POSTER_SMALL, FALSE));
			if (info != NULL && !g_ptr_array_find(work->sources, info, NULL))
				g_ptr_array_add(work->sources, (gpointer)info);
		}
	}
	g_clear_pointer(&work->shown, g_ptr_array_unref);
}

static void
search_run(
	AxisWebMeta *self,
	gpointer     data
){
	SearchWork *work = data;
	AskJob jobs[N_KINDS];
	GThread *threads[N_KINDS];
	guint n_jobs = 0;
	guint k;
	guint i;

	if (work->query == NULL)
		return;
	if (work->library) {
		library_run(self, work);
		return;
	}
	for (k = 0; k < N_KINDS; k++) {
		Found *found = &work->found[k];

		found->kind = kinds_searched[k];
		found->known = TRUE;
		/* A section asks for its kind alone. */
		if (work->section && found->kind != work->section_kind)
			continue;
		/* Books only while their module is on. */
		if (found->kind == AXIS_META_KIND_BOOK && !work->books)
			continue;
		/* Music only while its module is on, and only for "All" and its own
		 * tab: never in a section, never queued behind another kind's tab,
		 * whose count of music is then not known. */
		if (found->kind == AXIS_META_KIND_ALBUM) {
			if (!work->music)
				continue;
			if (work->section || (work->tab != TAB_ALL && work->tab != TAB_MUSIC)) {
				found->known = FALSE;
				continue;
			}
		}
		found->provider = ready_provider(self->meta, found->kind);
		if (found->provider == NULL)
			continue;
		work->any_provider = TRUE;
		found->known = FALSE;
		jobs[n_jobs].self = self;
		jobs[n_jobs].work = work;
		jobs[n_jobs].found = found;
		/* The kind shown waits; the others are queued.  Books for "All"
		 * with htmx are queued too, and come as a section when not fresh. */
		jobs[n_jobs].wait = work->section || work->tab == TAB_ALL || work->tab == tab_of(found->kind);
		if (jobs[n_jobs].wait && found->kind == AXIS_META_KIND_BOOK && work->may_defer && !work->section &&
		    work->tab == TAB_ALL) {
			jobs[n_jobs].wait = FALSE;
			found->deferred = TRUE;
		}
		/* Books that nobody asked to see are not looked up at a person's
		 * expense: their tab shows no count. */
		if (!jobs[n_jobs].wait && !found->deferred && found->kind == AXIS_META_KIND_BOOK && work->asker != 0)
			continue;
		n_jobs++;
	}

	/* One thread for each kind but the first, which this one asks itself:
	 * a search takes as long as its slowest provider.  Each thread writes
	 * its own Found; the metadata layer is safe to ask from many threads. */
	for (i = 1; i < n_jobs; i++)
		threads[i] = g_thread_new("search-kind", ask_thread, &jobs[i]);
	if (n_jobs > 0)
		ask_thread(&jobs[0]);
	for (i = 1; i < n_jobs; i++)
		g_thread_join(threads[i]);
	for (k = 0; k < N_KINDS; k++) {
		if (work->found[k].error != NULL && work->error == NULL)
			work->error = g_steal_pointer(&work->found[k].error);
	}
	if (work->error != NULL)
		return;
	/* Books that were fresh in the store need no placeholder. */
	for (k = 0; k < N_KINDS; k++) {
		Found *found = &work->found[k];

		if (found->deferred && found->known) {
			found->deferred = FALSE;
			found->waited = TRUE;
		}
	}

	/* What the modules know of every title of the kinds shown. */
	work->shown = g_ptr_array_new();
	for (k = 0; k < N_KINDS; k++) {
		Found *found = &work->found[k];

		if (found->waited && found->answer.titles != NULL && shown_of(work, found->kind, G_MAXUINT) > 0)
			for (i = 0; i < found->answer.titles->len; i++)
				g_ptr_array_add(work->shown, g_ptr_array_index(found->answer.titles, i));
	}
	work->actions = axis_web_actions_collect(axis_web_get_actions(work->web), work->shown, AXIS_WEB_ACTION_CARD);

	/* Posters: those that are kept are shown, the others are fetched now,
	 * in the background, and arrive on their own. */
	for (k = 0; k < N_KINDS; k++) {
		Found *found = &work->found[k];

		found->posters = g_ptr_array_new_with_free_func(g_free);
		found->shown = found->waited && found->answer.titles != NULL ?
			shown_of(work, found->kind, found->answer.titles->len) : 0;
		if (found->shown > 0)
			found->had = MIN(had_first(work->actions, found->answer.titles), found->shown);
		for (i = 0; i < found->shown; i++) {
			const AxisMetaTitle *title = g_ptr_array_index(found->answer.titles, i);

			g_ptr_array_add(found->posters, axis_meta_artwork_find(self->meta, axis_meta_title_poster_provider(title),
				title->poster_ref, AXIS_META_ART_POSTER_SMALL, TRUE));
		}
	}
}

/* ── Rendering ──────────────────────────────────────────────────── */

static const gchar *
kind_word(AxisMetaKind kind)
{
	return kind == AXIS_META_KIND_FILM ? "movies" : kind == AXIS_META_KIND_BOOK ? "books" :
		kind == AXIS_META_KIND_ALBUM ? "albums" : "series";
}

/* A kind's heading: "Movies", "TV", "Books", "Music". */
static const gchar *
kind_heading(AxisMetaKind kind)
{
	return kind == AXIS_META_KIND_FILM ? "Movies" : kind == AXIS_META_KIND_BOOK ? "Books" :
		kind == AXIS_META_KIND_ALBUM ? "Music" : "TV";
}

static const gchar *
tab_value(Tab tab)
{
	return tab == TAB_FILMS ? "film" : tab == TAB_SERIES ? "series" : tab == TAB_BOOKS ? "book" :
		tab == TAB_MUSIC ? "music" : "all";
}

/* How many of music's results there are: its artists and its albums. */
static guint
music_count(const Found *found)
{
	return (found->artists != NULL ? found->artists->len : 0) +
		(found->answer.titles != NULL ? found->answer.titles->len : 0);
}

/* The address of a page of @tab, in the library only or everywhere. */
static gchar *
search_url_in(
	const SearchWork *work,
	Tab               tab,
	guint             page,
	gboolean          library
){
	g_autofree gchar *q = g_uri_escape_string(work->query, NULL, FALSE);
	g_autofree gchar *number = page > 1 ? g_strdup_printf("&page=%u", page) : g_strdup("");

	return g_strdup_printf("/search?q=%s&kind=%s%s%s%s", q, tab_value(tab), library ? "&library=1" : "", number,
		work->music_waits ? "&wait=1" : "");
}

/* The same, with the switch as it is. */
static gchar *
search_url(
	const SearchWork *work,
	Tab               tab,
	guint             page
){
	return search_url_in(work, tab, page, work->library);
}

/* A link that, with htmx, replaces only the results region. */
static HtmxA *
region_link_new(const gchar *href)
{
	HtmxA *link = htmx_a_new_with_href(href);

	htmx_element_set_attribute(HTMX_ELEMENT(link), "hx-get", href);
	htmx_element_set_attribute(HTMX_ELEMENT(link), "hx-target", "#" RESULTS_ID);
	htmx_element_set_attribute(HTMX_ELEMENT(link), "hx-swap", "outerHTML");
	htmx_element_set_attribute(HTMX_ELEMENT(link), "hx-push-url", "true");
	return link;
}

static HtmxNode *
region_link(
	const gchar *text,
	const gchar *href
){
	HtmxA *link = region_link_new(href);

	htmx_node_set_text_content(HTMX_NODE(link), text);
	return HTMX_NODE(link);
}

/* A label and, set apart, a count: "Films 23"; @known FALSE: the label alone. */
static void
add_label_and_count(
	gpointer     parent,
	const gchar *label,
	guint        count,
	gboolean     known
){
	HtmxSpan *name = htmx_span_new();
	HtmxSpan *figure;
	g_autofree gchar *text = NULL;

	htmx_node_set_text_content(HTMX_NODE(name), label);
	ADD(parent, name);
	if (!known)
		return;
	figure = htmx_span_new();
	text = g_strdup_printf("%u", count);
	htmx_element_add_class(HTMX_ELEMENT(figure), "tab-count");
	htmx_node_set_text_content(HTMX_NODE(figure), text);
	ADD(parent, figure);
}

static HtmxNode *
notice(
	const gchar *css,
	const gchar *text
){
	return axis_web_storage_text(css, text);
}

/* No provider is able to answer: say what is needed, and where, for those who
 * may do it. */
static HtmxNode *
no_provider_notice(HtmxRequest *request)
{
	HtmxDiv *box = htmx_div_new();

	htmx_element_add_class(HTMX_ELEMENT(box), "notice");
	htmx_element_add_class(HTMX_ELEMENT(box), "notice-warning");
	ADD(box, axis_web_storage_text(NULL, "There is nothing to search yet: Axis has no TMDb token. TMDb, the "
		"details provider, tells Axis which movies and series exist. Its token is free from the TMDb website."));
	if (axis_web_request_is_admin(request))
		ADD(box, axis_web_browser_link("/admin/settings#module-metadata", "Add a TMDb token in Settings"));
	else
		ADD(box, axis_web_storage_text("help", "An administrator can add one in Settings."));
	return HTMX_NODE(box);
}

/*
 * What was shown instead of an answer, for every kind whose provider did not
 * answer in time: why (in the provider's words), and when the results shown
 * were saved.  Kinds that failed the same way are one notice.
 */
static void
saved_notices(
	const SearchWork *work,
	HtmxNode         *region
){
	gboolean done[N_KINDS] = { FALSE, FALSE, FALSE, FALSE };
	guint i;
	guint j;

	for (i = 0; i < N_KINDS; i++) {
		const Found *found = &work->found[i];
		g_autoptr(GString) text = NULL;
		g_autofree gchar *when_first = NULL;
		g_autofree gchar *why = NULL;

		if (done[i] || found->provider == NULL || !found->answer.saved)
			continue;
		why = axis_web_meta_why_text(found->provider->label, found->answer.problem);
		text = g_string_new(why);
		for (j = i; j < N_KINDS; j++) {
			const Found *other = &work->found[j];
			g_autofree gchar *when = NULL;
			gboolean same_time;

			if (done[j] || other->provider != found->provider || !other->answer.saved ||
			    g_strcmp0(other->answer.problem, found->answer.problem) != 0)
				continue;
			done[j] = TRUE;
			when = other->answer.fetched_us > 0 ? axis_web_meta_when_text(other->answer.fetched_us) : NULL;
			same_time = j > i && when != NULL && g_strcmp0(when, when_first) == 0;
			if (j == i)
				when_first = g_strdup(when);
			if (same_time) {
				/* The earlier sentence said when; say that this kind is in it. */
				g_string_append_printf(text, " The %s are from that time too.", kind_word(other->kind));
			} else if (when != NULL) {
				g_string_append_printf(text, " The %s shown are the results saved on %s.", kind_word(other->kind),
					when);
			} else {
				g_string_append_printf(text, " Nothing was saved for this search, so no %s are shown.",
					kind_word(other->kind));
			}
		}
		ADD(region, notice("notice notice-warning", text->str));
	}
}

static HtmxNode *
tabs_new(const SearchWork *work)
{
	HtmxNav *nav = htmx_nav_new();
	HtmxUl *list = htmx_ul_new();
	guint films = work->found[0].answer.titles != NULL ? work->found[0].answer.titles->len : 0;
	guint series = work->found[1].answer.titles != NULL ? work->found[1].answer.titles->len : 0;
	guint books = work->found[2].answer.titles != NULL ? work->found[2].answer.titles->len : 0;
	guint music = music_count(&work->found[MUSIC]);
	const struct
	{
		Tab          tab;
		const gchar *label;
		guint        count;
		gboolean     known;
	} tabs[] = {
		{ TAB_ALL, "All", films + series + books + music, work->found[0].known && work->found[1].known &&
			work->found[2].known && work->found[MUSIC].known },
		{ TAB_FILMS, "Movies", films, work->found[0].known },
		{ TAB_SERIES, "TV", series, work->found[1].known },
		{ TAB_BOOKS, "Books", books, work->found[2].known },
		{ TAB_MUSIC, "Music", music, work->found[MUSIC].known }
	};
	guint i;

	htmx_element_add_class(HTMX_ELEMENT(nav), "kind-tabs");
	htmx_element_set_attribute(HTMX_ELEMENT(nav), "aria-label", work->books && work->music ? "Movies, TV, Books or "
		"Music" : work->books ? "Movies, TV or Books" : work->music ? "Movies, TV or Music" : "Movies or TV");
	for (i = 0; i < G_N_ELEMENTS(tabs); i++) {
		HtmxLi *item;
		g_autofree gchar *href = NULL;
		HtmxA *link;

		if ((tabs[i].tab == TAB_BOOKS && !work->books) || (tabs[i].tab == TAB_MUSIC && !work->music))
			continue;
		item = htmx_li_new();
		href = search_url(work, tabs[i].tab, 1);
		link = region_link_new(href);

		add_label_and_count(link, tabs[i].label, tabs[i].count, tabs[i].known);
		if (tabs[i].tab == work->tab) {
			htmx_element_add_class(HTMX_ELEMENT(link), "current");
			htmx_element_set_attribute(HTMX_ELEMENT(link), "aria-current", "page");
		}
		ADD(item, link);
		ADD(list, item);
	}
	ADD(nav, list);
	return HTMX_NODE(nav);
}

/* What an Add that came back to a result's card says there, naming it
 * (add-activity-feedback); %NULL for none. */
static gchar *
done_text(
	const SearchWork *work,
	HtmxRequest      *request
){
	const gchar *done = htmx_request_get_query_param(request, "done");
	const gchar *place = axis_web_place_of(request);
	guint i;
	guint k;

	if (g_strcmp0(done, "add_defaults") == 0)
		return g_strdup("Saved: your Adds from a list go there now. A title's own Options still choose for it "
			"alone.");
	if (g_strcmp0(done, "added") != 0 && g_strcmp0(done, "managed") != 0)
		return NULL;
	for (k = 0; place != NULL && k < N_KINDS; k++) {
		const Found *found = &work->found[k];

		for (i = 0; found->answer.titles != NULL && i < found->answer.titles->len; i++) {
			const AxisMetaTitle *title = g_ptr_array_index(found->answer.titles, i);
			g_autofree gchar *card = g_strdup_printf("title-%" G_GINT64_FORMAT, title->id);

			if (title->id > 0 && strcmp(card, place) == 0)
				return axis_web_meta_added_text(done, title);
		}
	}
	return g_strdup(g_strcmp0(done, "managed") == 0 ? "Axis manages it now: its files on disk count as in the "
		"library." : "Added. Its card shows where it stands now; its page has the details.");
}

/* An album's lines under its name: "by Bo Sample", and what tells it from
 * another of its title; %NULL for none. */
static HtmxNode *
album_lines(const AxisMetaTitle *title)
{
	g_autofree gchar *by = title->album != NULL ? axis_meta_music_credit_line(title->album->credits) : NULL;
	HtmxDiv *lines;

	if (by == NULL && (title->album == NULL || title->album->disambiguation == NULL))
		return NULL;
	lines = htmx_div_new();
	if (by != NULL) {
		g_autofree gchar *text = g_strdup_printf("by %s", by);

		ADD(lines, axis_web_storage_text("card-people", text));
	}
	if (title->album != NULL && title->album->disambiguation != NULL)
		ADD(lines, axis_web_storage_text("help", title->album->disambiguation));
	return HTMX_NODE(lines);
}

/* An album's kind and year: "Album, 2019", "Live album". */
static gchar *
album_line(const AxisMetaTitle *title)
{
	const gchar *words = axis_meta_music_type_words(title->album != NULL ? title->album->primary_type : NULL,
		title->album != NULL ? title->album->secondary_types : NULL);

	return title->year > 0 ? g_strdup_printf("%s, %d", words, title->year) : g_strdup(words);
}

/* The cards of @found's shown titles from @first up to @end, into a grid. */
static HtmxNode *
cards_new(
	const SearchWork *work,
	HtmxRequest      *request,
	const Found      *found,
	guint             first,
	guint             end,
	AxisWebNotice    *placed
){
	HtmxDiv *grid = htmx_div_new();
	guint i;

	htmx_element_add_class(HTMX_ELEMENT(grid), "title-grid");
	for (i = first; i < end; i++) {
		const AxisMetaTitle *title = g_ptr_array_index(found->answer.titles, i);
		const gchar *poster = i < found->posters->len ? g_ptr_array_index(found->posters, i) : NULL;
		g_autofree gchar *own = NULL;
		g_autofree gchar *href = NULL;
		g_autofree gchar *place = g_strdup_printf("title-%" G_GINT64_FORMAT, title->id);
		g_autofree gchar *line = NULL;
		HtmxNode *extra = NULL;
		HtmxNode *card;

		/* Its page (the module's own of a title it manages, as a book's in
		 * Books) and its Add come back to this card, with the notice in
		 * it. */
		axis_web_actions_library(work->actions, title, &own);
		if (own != NULL)
			href = axis_web_back_page_href(request, own);
		else if (title->id > 0)
			href = axis_web_back_title_href(request, title->id);
		if (title->id > 0 && placed != NULL && axis_web_notice_is_at(placed, place)) {
			extra = HTMX_NODE(htmx_div_new());
			axis_web_notice_put(placed, extra, place);
		}
		/* Whose book or album it is: two of one title are told apart by it. */
		if (title->kind == AXIS_META_KIND_BOOK || title->kind == AXIS_META_KIND_ALBUM) {
			HtmxNode *lines = title->kind == AXIS_META_KIND_BOOK ? axis_web_meta_book_lines(title) :
				album_lines(title);

			if (extra == NULL)
				extra = lines;
			else if (lines != NULL)
				ADD(extra, lines);
		}
		if (title->kind == AXIS_META_KIND_ALBUM)
			line = album_line(title);
		card = axis_web_meta_card_new_full(title, poster, axis_web_actions_render(work->actions, request,
			AXIS_WEB_ACTION_CARD, title), FALSE, href, line, extra);
		if (title->id > 0)
			htmx_element_set_id(HTMX_ELEMENT(card), place);
		ADD(grid, card);
	}
	return HTMX_NODE(grid);
}

/*
 * @found's cards into @group: "In your library" first, then the others under
 * a heading of their own; no heading at all when the person has none of
 * them.  @under_heading: the kind's name is a heading above these.
 */
static void
add_cards(
	const SearchWork *work,
	HtmxRequest      *request,
	const Found      *found,
	gboolean          under_heading,
	AxisWebNotice    *placed,
	HtmxNode         *group
){
	guint part;

	for (part = 0; part < 2; part++) {
		guint first = part == 0 ? 0 : found->had;
		guint end = part == 0 ? found->had : found->shown;

		if (first == end)
			continue;
		if (found->had > 0 && !work->library) {
			HtmxHeading *heading = under_heading ? htmx_h3_new() : htmx_h2_new();
			g_autofree gchar *others = g_strdup_printf("Other %s", kind_word(found->kind));

			htmx_element_add_class(HTMX_ELEMENT(heading), part == 0 ? "title-group-had" : "title-group-others");
			htmx_node_set_text_content(HTMX_NODE(heading), part == 0 ? "In your library" : others);
			ADD(group, heading);
		}
		ADD(group, cards_new(work, request, found, first, end, placed));
	}
}

/* "Show all 23 movies", or "Show more", when not every title is shown. */
static void
add_more(
	const SearchWork *work,
	const Found      *found,
	HtmxNode         *group
){
	guint total = found->answer.titles != NULL ? found->answer.titles->len : 0;

	if (found->shown < total) {
		g_autofree gchar *text = NULL;
		g_autofree gchar *href = NULL;
		HtmxP *more = htmx_p_new();

		if (work->tab == TAB_ALL) {
			text = g_strdup_printf("Show all %u %s", total, kind_word(found->kind));
			href = search_url(work, tab_of(found->kind), 1);
		} else {
			text = g_strdup_printf("Show more %s (%u of %u shown)", kind_word(found->kind), found->shown, total);
			href = search_url(work, work->tab, MIN(work->page + 1, MAX_PAGES));
		}
		htmx_element_add_class(HTMX_ELEMENT(more), "more");
		ADD(more, region_link(text, href));
		ADD(group, more);
	}
}

static HtmxNode *
group_new(
	const SearchWork *work,
	HtmxRequest      *request,
	const Found      *found,
	AxisWebNotice    *placed
){
	HtmxSection *group = htmx_section_new();
	guint total = found->answer.titles != NULL ? found->answer.titles->len : 0;

	htmx_element_add_class(HTMX_ELEMENT(group), "title-group");
	if (work->tab == TAB_ALL) {
		HtmxHeading *heading = htmx_h2_new();

		add_label_and_count(heading, kind_heading(found->kind), total, TRUE);
		ADD(group, heading);
	}
	add_cards(work, request, found, work->tab == TAB_ALL, placed, HTMX_NODE(group));
	add_more(work, found, HTMX_NODE(group));
	return HTMX_NODE(group);
}

/* An artist found: its name, linking to its page in Music, and what tells it
 * from another of its name. */
static HtmxNode *
artist_item(const AxisMetaMusicArtist *artist)
{
	HtmxLi *item = htmx_li_new();
	HtmxBdi *words = htmx_bdi_new();
	g_autofree gchar *href = g_strdup_printf("/music/artists/%" G_GINT64_FORMAT, artist->id);
	HtmxA *link = htmx_a_new_with_href(href);

	htmx_node_set_text_content(HTMX_NODE(words), artist->name);
	ADD(link, words);
	ADD(item, link);
	if (artist->disambiguation != NULL) {
		g_autofree gchar *text = g_strdup_printf(" (%s)", artist->disambiguation);
		HtmxSpan *note = htmx_span_new();

		htmx_element_add_class(HTMX_ELEMENT(note), "help");
		htmx_node_set_text_content(HTMX_NODE(note), text);
		ADD(item, note);
	}
	return HTMX_NODE(item);
}

/* Whether MusicBrainz was asked and has not answered (yet). */
static gboolean
music_unanswered(const Found *found)
{
	return found->ask != NULL && found->ask_state != AXIS_META_MUSIC_ASK_FOUND;
}

/* The line that says how MusicBrainz's answer stands. */
static HtmxNode *
music_line(
	const SearchWork *work,
	const Found      *found
){
	const gchar *const fields[] = { "q", work->query, "kind", tab_value(work->tab), NULL };
	const AxisWebMusicAskPart line = {
		"search-music-ask", "artists", MUSIC_PART_PATH, "/search", fields, NULL
	};

	return axis_web_music_ask_line(&line, found->ask, found->ask_state);
}

/* The artists, a part of the page that MusicBrainz's answer replaces. */
static HtmxNode *
music_artists_new(
	const SearchWork *work,
	const Found      *found
){
	HtmxDiv *part = htmx_div_new();
	const guint n = found->artists != NULL ? found->artists->len : 0;
	guint i;

	htmx_element_set_id(HTMX_ELEMENT(part), "search-music-artists");
	if (n > 0) {
		HtmxHeading *heading = htmx_h3_new();
		HtmxUl *list = htmx_ul_new();

		htmx_node_set_text_content(HTMX_NODE(heading), "Artists");
		ADD(part, heading);
		if (music_unanswered(found))
			ADD(part, axis_web_storage_text("help", "Axis has stored these artists already:"));
		htmx_element_add_class(HTMX_ELEMENT(list), "music-artists");
		for (i = 0; i < n; i++)
			ADD(list, artist_item(g_ptr_array_index(found->artists, i)));
		ADD(part, list);
	} else if (!music_unanswered(found) && (found->answer.titles == NULL || found->answer.titles->len == 0)) {
		ADD(part, axis_web_storage_text("no-results", "No artist or album of that name."));
	}
	return HTMX_NODE(part);
}

/*
 * Music's results: the albums the person has, the artists, then the other
 * albums.  An administrator is told
 * what was not asked (a search typed and not yet sent asks MusicBrainz
 * nothing) and where albums are found by their title (Add music).
 */
static HtmxNode *
music_group_new(
	const SearchWork *work,
	HtmxRequest      *request,
	const Found      *found,
	AxisWebNotice    *placed
){
	HtmxSection *group = htmx_section_new();
	gboolean admin = axis_web_request_is_admin(request);

	htmx_element_set_id(HTMX_ELEMENT(group), "search-music");
	htmx_element_add_class(HTMX_ELEMENT(group), "title-group");
	if (work->tab == TAB_ALL) {
		HtmxHeading *heading = htmx_h2_new();

		add_label_and_count(heading, "Music", music_count(found), found->known);
		ADD(group, heading);
	}
	if (admin && !work->library && !work->music_asks)
		ADD(group, axis_web_storage_text("help", "These are the artists and albums Axis has stored. Press Enter to "
			"look for artists on MusicBrainz too."));
	/* The albums the person has, before everything else. */
	if (found->had > 0) {
		HtmxHeading *heading = htmx_h3_new();

		htmx_element_add_class(HTMX_ELEMENT(heading), "title-group-had");
		htmx_node_set_text_content(HTMX_NODE(heading), work->library ? "Albums" : "In your library");
		ADD(group, heading);
		ADD(group, cards_new(work, request, found, 0, found->had, placed));
	}
	if (work->music_asks)
		ADD(group, music_line(work, found));
	ADD(group, music_artists_new(work, found));
	if (found->shown > found->had) {
		HtmxHeading *heading = htmx_h3_new();

		htmx_node_set_text_content(HTMX_NODE(heading), found->had > 0 ? "Other albums" : "Albums");
		ADD(group, heading);
		ADD(group, cards_new(work, request, found, found->had, found->shown, placed));
	}
	if (found->shown > 0) {
		add_more(work, found, HTMX_NODE(group));
	}
	if (admin && !work->library) {
		g_autofree gchar *q = g_uri_escape_string(work->query, NULL, FALSE);
		g_autofree gchar *href = g_strdup_printf("/music/add?q=%s", q);
		g_autofree gchar *text = g_strdup_printf("Find \"%s\" on Add music", work->query);
		HtmxP *line = htmx_p_new();

		htmx_element_add_class(HTMX_ELEMENT(line), "help");
		htmx_node_set_text_content(HTMX_NODE(line), "Add music looks for albums on MusicBrainz by their title too. ");
		ADD(line, axis_web_browser_link(href, text));
		ADD(group, line);
	}
	return HTMX_NODE(group);
}

/* The address of @found's section. */
static gchar *
section_url(
	const SearchWork *work,
	const Found      *found,
	gboolean          alone
){
	g_autofree gchar *q = g_uri_escape_string(work->query, NULL, FALSE);

	return g_strdup_printf("/search/section?q=%s&kind=%s%s", q, tab_value(tab_of(found->kind)),
		alone ? "&alone=1" : "");
}

/*
 * Where the section of a kind that is still being asked will be: with htmx
 * it asks the server for the section when it loads, and is replaced by it;
 * without htmx (the page then waited for every kind) there is none.  Its
 * link opens the kind's tab, in case the section does not come.
 */
static HtmxNode *
pending_new(
	const SearchWork *work,
	const Found      *found,
	gboolean          alone
){
	HtmxSection *group = htmx_section_new();
	HtmxHeading *heading = htmx_h2_new();
	HtmxP *line = htmx_p_new();
	g_autofree gchar *path = section_url(work, found, alone);
	g_autofree gchar *tab = search_url(work, tab_of(found->kind), 1);
	g_autofree gchar *id = g_strdup_printf("search-section-%s", tab_value(tab_of(found->kind)));
	g_autofree gchar *text = g_strdup_printf("Looking for %s. ", kind_word(found->kind));

	htmx_element_set_id(HTMX_ELEMENT(group), id);
	htmx_element_add_class(HTMX_ELEMENT(group), "title-group");
	htmx_element_add_class(HTMX_ELEMENT(group), "search-pending");
	htmx_element_set_attribute(HTMX_ELEMENT(group), "hx-get", path);
	htmx_element_set_attribute(HTMX_ELEMENT(group), "hx-trigger", "load");
	htmx_element_set_attribute(HTMX_ELEMENT(group), "hx-swap", "outerHTML");
	add_label_and_count(heading, kind_heading(found->kind), 0, FALSE);
	ADD(group, heading);
	htmx_element_add_class(HTMX_ELEMENT(line), "help");
	htmx_node_set_text_content(HTMX_NODE(line), text);
	ADD(line, region_link("Open the tab", tab));
	ADD(group, line);
	return HTMX_NODE(group);
}

/* Whether anything of @found is shown: a card, or an artist. */
static gboolean
shows_any(const Found *found)
{
	return found->shown > 0 || (found->artists != NULL && found->artists->len > 0);
}

/* The switch between everything and the library, under the tabs: a link to
 * the same search the other way, and with it on what is shown. */
static HtmxNode *
scope_new(const SearchWork *work)
{
	HtmxP *line = htmx_p_new();
	g_autofree gchar *href = search_url_in(work, work->tab, 1, !work->library);
	HtmxA *link = region_link_new(href);

	htmx_element_add_class(HTMX_ELEMENT(line), "search-scope");
	htmx_element_add_class(HTMX_ELEMENT(link), "scope-switch");
	htmx_element_set_attribute(HTMX_ELEMENT(link), "role", "switch");
	htmx_element_set_attribute(HTMX_ELEMENT(link), "aria-checked", work->library ? "true" : "false");
	htmx_node_set_text_content(HTMX_NODE(link), "In your library only");
	ADD(line, link);
	if (work->library) {
		HtmxSpan *said = htmx_span_new();

		htmx_element_add_class(HTMX_ELEMENT(said), "help");
		htmx_node_set_text_content(HTMX_NODE(said), "Showing only what your library has. No other service was asked.");
		ADD(line, said);
	}
	return HTMX_NODE(line);
}

/* The list of a kind's module, which has every match by the same name. */
static const gchar *
list_path(AxisMetaKind kind)
{
	return kind == AXIS_META_KIND_FILM ? "/films" : kind == AXIS_META_KIND_SERIES ? "/series" :
		kind == AXIS_META_KIND_BOOK ? "/books" : "/music";
}

/* The results of a search of the library alone, into @region. */
static void
library_results(
	const SearchWork *work,
	HtmxRequest      *request,
	AxisWebNotice    *placed,
	HtmxNode         *region
){
	gboolean any = FALSE;
	guint i;

	for (i = 0; i < N_KINDS; i++) {
		const Found *found = &work->found[i];

		if ((work->tab != TAB_ALL && work->tab != tab_of(found->kind)) || !shows_any(found))
			continue;
		any = TRUE;
		ADD(region, found->kind == AXIS_META_KIND_ALBUM ? music_group_new(work, request, found, placed) :
			group_new(work, request, found, placed));
		if (found->cut) {
			g_autofree gchar *q = g_uri_escape_string(work->query, NULL, FALSE);
			g_autofree gchar *href = g_strdup_printf("%s?q=%s", list_path(found->kind), q);
			g_autofree gchar *text = g_strdup_printf("Your library has more %s that match than the %u listed here. ",
				kind_word(found->kind), found->answer.titles->len);
			g_autofree gchar *label = g_strdup_printf("See them all under %s", kind_heading(found->kind));
			HtmxP *line = htmx_p_new();

			htmx_element_add_class(HTMX_ELEMENT(line), "help");
			htmx_node_set_text_content(HTMX_NODE(line), text);
			ADD(line, axis_web_browser_link(href, label));
			ADD(region, line);
		}
	}
	if (!any) {
		g_autofree gchar *text = work->tab == TAB_ALL ? g_strdup_printf("Nothing in your library matches \"%s\". ",
			work->query) : g_strdup_printf("No %s in your library match \"%s\". ", kind_word(work->tab == TAB_FILMS ?
			AXIS_META_KIND_FILM : work->tab == TAB_SERIES ? AXIS_META_KIND_SERIES : work->tab == TAB_BOOKS ?
			AXIS_META_KIND_BOOK : AXIS_META_KIND_ALBUM), work->query);
		g_autofree gchar *href = search_url_in(work, work->tab, 1, FALSE);
		HtmxP *line = htmx_p_new();

		htmx_element_add_class(HTMX_ELEMENT(line), "no-results");
		htmx_node_set_text_content(HTMX_NODE(line), text);
		ADD(line, region_link("Search everywhere", href));
		ADD(region, line);
	}
	/* Whoever supplied what is shown is named, as its terms require. */
	for (i = 0; i < work->sources->len; i++)
		ADD(region, axis_web_meta_attribution(g_ptr_array_index(work->sources, i)));
}

static HtmxNode *
results_new(
	SearchWork    *work,
	HtmxRequest   *request,
	AxisWebNotice *placed
){
	HtmxDiv *region = htmx_div_new();
	gboolean any_saved = FALSE;
	gboolean has_deferred = FALSE;
	guint total = 0;
	guint i;

	htmx_element_set_id(HTMX_ELEMENT(region), RESULTS_ID);
	htmx_element_add_class(HTMX_ELEMENT(region), "search-results");
	/* The region is what changes while someone types: tell readers of the
	 * page that it did. */
	htmx_element_set_attribute(HTMX_ELEMENT(region), "aria-live", "polite");

	if (work->too_long) {
		ADD(region, notice("notice notice-warning", "That search is too long. Names of movies and series are shorter "
			"than 100 characters."));
		return HTMX_NODE(region);
	}
	if (work->too_short) {
		ADD(region, axis_web_storage_text("help", "Keep typing: a search needs at least two characters."));
		return HTMX_NODE(region);
	}
	if (work->query == NULL) {
		ADD(region, axis_web_storage_text("help", "Type the name of a movie or a series in the box at the top of "
			"the page."));
		return HTMX_NODE(region);
	}
	if (work->library) {
		ADD(region, tabs_new(work));
		ADD(region, scope_new(work));
		library_results(work, request, placed, HTMX_NODE(region));
		return HTMX_NODE(region);
	}
	if (!work->any_provider) {
		ADD(region, no_provider_notice(request));
		ADD(region, scope_new(work));
		return HTMX_NODE(region);
	}

	for (i = 0; i < N_KINDS; i++) {
		const Found *found = &work->found[i];

		if (found->provider != NULL && found->problem != NULL)
			ADD(region, notice("notice notice-warning", found->problem));
		if (found->provider != NULL && found->answer.saved)
			any_saved = TRUE;
		has_deferred = has_deferred || found->deferred;
		total += found->kind == AXIS_META_KIND_ALBUM ? music_count(found) : found->answer.titles != NULL ?
			found->answer.titles->len : 0;
	}
	saved_notices(work, HTMX_NODE(region));
	ADD(region, tabs_new(work));
	ADD(region, scope_new(work));
	/* Where this person's Adds go, for each kind shown (administrators). */
	for (i = 0; i < N_KINDS; i++) {
		HtmxNode *bar = work->found[i].shown > 0 ? axis_web_actions_render_bar(work->actions, request,
			work->found[i].kind) : NULL;

		if (bar == NULL)
			continue;
		/* (Each kind's bar its own notice: the movies' bar never shows the
		 * series' one.) */
		if (placed != NULL)
			axis_web_notice_put(placed, bar, axis_web_actions_bar_place(work->found[i].kind));
		ADD(region, bar);
	}
	/* Nothing shown because nothing could be asked is not "nothing matches";
	 * on Music's own tab, its part says it. */
	if (total == 0 && !any_saved && !has_deferred && work->tab != TAB_MUSIC && !music_unanswered(&work->found[MUSIC])) {
		g_autofree gchar *text = g_strdup_printf("Nothing matches \"%s\". Check the spelling, or try a shorter "
			"name.", work->query);

		ADD(region, axis_web_storage_text("no-results", text));
	}
	for (i = 0; i < N_KINDS; i++) {
		const Found *found = &work->found[i];

		/* Music's part: when it found something, and on its own tab. */
		if (found->kind == AXIS_META_KIND_ALBUM) {
			if (found->provider != NULL && found->waited && (music_count(found) > 0 || work->tab == TAB_MUSIC ||
			    music_unanswered(found)))
				ADD(region, music_group_new(work, request, found, placed));
		} else if (found->shown > 0) {
			ADD(region, group_new(work, request, found, placed));
		} else if (found->deferred) {
			ADD(region, pending_new(work, found, total == 0 && !any_saved && !music_unanswered(&work->found[MUSIC])));
		}
	}
	/* Whoever supplied what is shown is named, as its terms require. */
	for (i = 0; i < N_KINDS; i++) {
		const Found *found = &work->found[i];

		gboolean named = FALSE;
		guint j;

		if (found->provider == NULL || !(shows_any(found) || music_unanswered(found)))
			continue;
		/* Once per provider, not once per kind. */
		for (j = 0; j < i; j++)
			named = named || (shows_any(&work->found[j]) && work->found[j].provider == found->provider);
		if (named)
			continue;
		ADD(region, axis_web_meta_attribution(found->provider));
	}
	return HTMX_NODE(region);
}

static HtmxResponse *
search_done(
	AxisWebMeta *self,
	HtmxRequest *request,
	gpointer     data
){
	SearchWork *work = data;
	g_autoptr(HtmxNode) region = NULL;
	g_autoptr(HtmxDiv) content = NULL;
	g_autofree gchar *page_title = work->query != NULL ? g_strdup_printf("Search for \"%s\"", work->query) :
		g_strdup(page_heading(work->books, work->music));
	HtmxResponse *response;

	if (work->error != NULL)
		return axis_web_internal_error(request, work->error);
	if (work->region_only) {
		/* The region alone, as the page's content: htmx puts it in place of
		 * the old one.  A tab chose another kind, or the switch was pressed:
		 * the box's select and its field follow, so what is typed next keeps
		 * both. */
		g_autoptr(HtmxFragment) both = htmx_fragment_new();
		HtmxNode *select = kind_select_new(tab_value(work->tab), work->books, work->music);
		HtmxNode *library = library_field_new(work->library);

		region = results_new(work, request, NULL);
		htmx_element_set_attribute(HTMX_ELEMENT(select), "hx-swap-oob", "true");
		htmx_node_add_child(HTMX_NODE(both), region);
		ADD(both, select);
		htmx_element_set_attribute(HTMX_ELEMENT(library), "hx-swap-oob", "true");
		ADD(both, library);
		response = axis_web_page_respond(request, page_title, HTMX_NODE(both));
	} else {
		HtmxHeading *title = htmx_h1_new();
		AxisWebNotice placed;

		content = htmx_div_new();
		htmx_element_add_class(HTMX_ELEMENT(content), "search-page");
		htmx_node_set_text_content(HTMX_NODE(title), page_heading(work->books, work->music));
		ADD(content, title);
		/* An Add came back to a result's card: its notice there. */
		axis_web_notice_begin(&placed, request, FALSE, done_text(work, request), HTMX_NODE(content));
		region = results_new(work, request, &placed);
		htmx_node_add_child(HTMX_NODE(content), region);
		axis_web_notice_end(&placed);
		response = axis_web_page_respond(request, page_title, HTMX_NODE(content));
	}
	/* The same address answers a whole page, the content, or the region: the
	 * page's Vary names what tells them apart (HX-Target among them). */
	return response;
}

static HtmxResponse *
handle_search(
	HtmxRequest *request,
	GHashTable  *params,
	gpointer     user_data
){
	AxisWebMeta *self = user_data;
	const AxisAuthState *state = axis_web_auth_state(request);
	const gchar *raw = htmx_request_get_query_param(request, "q");
	const gchar *kind = htmx_request_get_query_param(request, "kind");
	const gchar *page = htmx_request_get_query_param(request, "page");
	HtmxRequestHeaders *headers = htmx_request_get_headers(request);
	SearchWork *work = g_new0(SearchWork, 1);
	guint retry = 0;

	work->web = axis_web_from_request(request);
	work->asker = axis_web_request_is_admin(request) ? 0 : axis_web_request_get_user_id(request);
	work->books = books_on(request);
	work->music = music_on(request);
	work->tab = TAB_ALL;
	if (g_strcmp0(kind, "film") == 0)
		work->tab = TAB_FILMS;
	else if (g_strcmp0(kind, "series") == 0)
		work->tab = TAB_SERIES;
	else if (g_strcmp0(kind, "book") == 0 && work->books)
		work->tab = TAB_BOOKS;
	else if (g_strcmp0(kind, "music") == 0 && work->music)
		work->tab = TAB_MUSIC;
	work->library = library_asked(request);
	/* MusicBrainz is asked for an administrator's search that was sent, not
	 * for what htmx sends while the box is typed in (its trigger the box). */
	work->music_how = axis_web_music_ask_how(request, FALSE);
	work->music_waits = axis_web_music_ask_waits(request);
	work->music_asks = work->music && !work->library && axis_web_request_is_admin(request) &&
		!(headers != NULL && htmx_request_is_htmx(request) &&
		  g_strcmp0(htmx_request_headers_get_trigger_id(headers), "search-q") == 0);
	work->page = 1;
	if (page != NULL && page[0] >= '1' && page[0] < '1' + MAX_PAGES && page[1] == '\0')
		work->page = (guint)(page[0] - '0');
	work->may_defer = work->books && htmx_request_is_htmx(request);
	work->region_only = headers != NULL && htmx_request_is_htmx(request) &&
		g_strcmp0(htmx_request_headers_get_target_id(headers), RESULTS_ID) == 0;

	if (raw != NULL && (strlen(raw) > MAX_QUERY_BYTES || !g_utf8_validate(raw, -1, NULL))) {
		work->too_long = TRUE;
	} else {
		work->query = axis_meta_query_clean(raw);
		if (work->query != NULL && g_utf8_strlen(work->query, -1) < MIN_QUERY_CHARS)
			work->too_short = TRUE;
	}
	/* Said on the page, with nothing asked. */
	if (work->too_short)
		g_clear_pointer(&work->query, g_free);
	/* The kind changed with nothing in the box: nothing to search, and the
	 * page stays as it is (htmx swaps nothing for a 204). */
	if (work->query == NULL && !work->too_long && !work->too_short && headers != NULL &&
	    htmx_request_is_htmx(request) && g_strcmp0(htmx_request_headers_get_trigger_id(headers), KIND_ID) == 0) {
		HtmxResponse *none = htmx_response_new();

		search_work_free(work);
		htmx_response_set_status(none, 204);
		return none;
	}

	/* Only a search that would be asked counts against the limit. */
	if (work->query != NULL && state != NULL && !take_search(self, state->user_id, &retry)) {
		HtmxResponse *refused;
		g_autofree gchar *after = g_strdup_printf("%u", retry);

		search_work_free(work);
		refused = axis_web_error_respond(request, 429, "Too many searches",
			"You are searching faster than Axis allows. Wait a few seconds and try again.");
		htmx_response_add_header(refused, "Retry-After", after);
		return refused;
	}
	return axis_web_meta_dispatch(self, request, search_run, search_done, work, search_work_free);
}

/* ── One kind's section, for its placeholder ───────────────────── */

static HtmxResponse *
section_done(
	AxisWebMeta *self,
	HtmxRequest *request,
	gpointer     data
){
	SearchWork *work = data;
	const Found *found = NULL;
	g_autoptr(HtmxFragment) both = htmx_fragment_new();
	g_autofree gchar *here = NULL;
	g_autofree gchar *markup = NULL;
	HtmxResponse *response;
	HtmxNode *bar;
	guint k;

	if (work->error != NULL)
		return axis_web_internal_error(request, work->error);
	for (k = 0; k < N_KINDS; k++) {
		if (work->found[k].kind == work->section_kind && work->found[k].provider != NULL)
			found = &work->found[k];
	}
	/* Without htmx there is no placeholder: the tab is the page for it. */
	if (!htmx_request_is_htmx(request)) {
		g_autofree gchar *tab = search_url(work, tab_of(work->section_kind), 1);

		response = htmx_response_new();
		htmx_response_set_status(response, 303);
		htmx_response_add_header(response, "Location", tab);
		return response;
	}
	/* The cards' forms and links come back to the results, not to this part. */
	here = search_url(work, TAB_ALL, 1);
	axis_web_back_set_here(request, here);
	if (found != NULL) {
		if (found->problem != NULL)
			ADD(both, notice("notice notice-warning", found->problem));
		saved_notices(work, HTMX_NODE(both));
		bar = found->shown > 0 ? axis_web_actions_render_bar(work->actions, request, found->kind) : NULL;
		if (bar != NULL)
			ADD(both, bar);
		if (found->shown > 0) {
			ADD(both, group_new(work, request, found, NULL));
			ADD(both, axis_web_meta_attribution(found->provider));
		} else if (work->alone && found->problem == NULL && !found->answer.saved) {
			g_autofree gchar *text = g_strdup_printf("Nothing matches \"%s\". Check the spelling, or try a "
				"shorter name.", work->query);

			ADD(both, axis_web_storage_text("no-results", text));
		}
	}
	markup = htmx_element_render(HTMX_ELEMENT(both));
	response = htmx_response_new();
	htmx_response_set_content(response, markup);
	htmx_response_set_content_type(response, "text/html; charset=utf-8");
	return response;
}

static HtmxResponse *
handle_section(
	HtmxRequest *request,
	GHashTable  *params,
	gpointer     user_data
){
	AxisWebMeta *self = user_data;
	const AxisAuthState *state = axis_web_auth_state(request);
	const gchar *raw = htmx_request_get_query_param(request, "q");
	const gchar *kind = htmx_request_get_query_param(request, "kind");
	SearchWork *work = g_new0(SearchWork, 1);
	guint retry = 0;

	work->web = axis_web_from_request(request);
	work->asker = axis_web_request_is_admin(request) ? 0 : axis_web_request_get_user_id(request);
	work->books = books_on(request);
	work->tab = TAB_ALL;
	work->section = TRUE;
	work->page = 1;
	work->alone = g_strcmp0(htmx_request_get_query_param(request, "alone"), "1") == 0;
	if (g_strcmp0(kind, "film") == 0)
		work->section_kind = AXIS_META_KIND_FILM;
	else if (g_strcmp0(kind, "series") == 0)
		work->section_kind = AXIS_META_KIND_SERIES;
	else if (g_strcmp0(kind, "book") == 0 && work->books)
		work->section_kind = AXIS_META_KIND_BOOK;
	else
		work->too_long = TRUE;
	if (!work->too_long && raw != NULL && strlen(raw) <= MAX_QUERY_BYTES && g_utf8_validate(raw, -1, NULL)) {
		work->query = axis_meta_query_clean(raw);
		if (work->query != NULL && g_utf8_strlen(work->query, -1) < MIN_QUERY_CHARS)
			g_clear_pointer(&work->query, g_free);
	}
	if (work->query == NULL) {
		HtmxResponse *none = htmx_response_new();

		search_work_free(work);
		htmx_response_set_status(none, 204);
		return none;
	}
	/* The sections of a search are limited as searches are, with a bucket of
	 * their own: one search is two requests, and asking is not free. */
	if (state != NULL && !take_search(self, -1 - state->user_id, &retry)) {
		HtmxResponse *refused;
		g_autofree gchar *after = g_strdup_printf("%u", retry);

		search_work_free(work);
		refused = axis_web_error_respond(request, 429, "Too many searches",
			"You are searching faster than Axis allows. Wait a few seconds and try again.");
		htmx_response_add_header(refused, "Retry-After", after);
		return refused;
	}
	return axis_web_meta_dispatch(self, request, search_run, section_done, work, search_work_free);
}

/* ── Music's artists, when MusicBrainz's answer comes ──────────── */

static void
music_part_run(
	AxisWebMeta *self,
	gpointer     data
){
	SearchWork *work = data;
	Found *found = &work->found[MUSIC];

	found->kind = AXIS_META_KIND_ALBUM;
	found->provider = ready_provider(self->meta, found->kind);
	if (found->provider == NULL)
		return;
	ask_music(self, work, found);
	work->error = g_steal_pointer(&found->error);
}

static HtmxResponse *
music_part_done(
	AxisWebMeta *self,
	HtmxRequest *request,
	gpointer     data
){
	SearchWork *work = data;
	const Found *found = &work->found[MUSIC];

	if (work->error != NULL)
		return axis_web_internal_error(request, work->error);
	if (found->ask != NULL && axis_web_music_ask_seen(request, found->ask_state))
		return axis_web_music_ask_respond(NULL, NULL);
	return axis_web_music_ask_respond(music_line(work, found), found->ask != NULL && !music_unanswered(found) ?
		music_artists_new(work, found) : NULL);
}

/* The line's look for the outcome, which begins nothing, or Try again,
 * which counts as a search. */
static HtmxResponse *
handle_music_part(
	HtmxRequest *request,
	GHashTable  *params,
	gpointer     user_data
){
	AxisWebMeta *self = user_data;
	const AxisAuthState *state = axis_web_auth_state(request);
	const gchar *raw = htmx_request_get_query_param(request, "q");
	SearchWork *work;
	g_autofree gchar *query = NULL;
	guint retry = 0;

	if (raw != NULL && strlen(raw) <= MAX_QUERY_BYTES && g_utf8_validate(raw, -1, NULL))
		query = axis_meta_query_clean(raw);
	if (!music_on(request) || query == NULL || g_utf8_strlen(query, -1) < MIN_QUERY_CHARS)
		return axis_web_error_respond(request, 404, "Not found", "There is nothing at this address.");
	work = g_new0(SearchWork, 1);
	work->query = g_steal_pointer(&query);
	work->tab = g_strcmp0(htmx_request_get_query_param(request, "kind"), "music") == 0 ? TAB_MUSIC : TAB_ALL;
	work->page = 1;
	work->music = TRUE;
	work->music_asks = TRUE;
	work->music_part = TRUE;
	work->music_how = axis_web_music_ask_how(request, TRUE);
	if (work->music_how == AXIS_META_MUSIC_ASK_AGAIN && state != NULL && !take_search(self, state->user_id, &retry)) {
		HtmxResponse *refused;
		g_autofree gchar *after = g_strdup_printf("%u", retry);

		search_work_free(work);
		refused = axis_web_error_respond(request, 429, "Too many searches",
			"You are searching faster than Axis allows. Wait a few seconds and try again.");
		htmx_response_add_header(refused, "Retry-After", after);
		return refused;
	}
	return axis_web_meta_dispatch(self, request, music_part_run, music_part_done, work, search_work_free);
}

/* ── The posters that come later ────────────────────────────────── */

typedef struct
{
	gchar    *provider;
	gchar    *ref;
	gchar    *name;
	gboolean  large;
	guint     attempt;
	gchar    *hash;
	gboolean  refused;	/* the provider does not have it: ask no more */
} PosterWork;

static void
poster_work_free(gpointer data)
{
	PosterWork *work = data;

	g_free(work->provider);
	g_free(work->ref);
	g_free(work->name);
	g_free(work->hash);
	g_free(work);
}

static void
poster_run(
	AxisWebMeta *self,
	gpointer     data
){
	PosterWork *work = data;

	/* The first ask fetches what is not kept yet (one fetch, whoever else
	 * asked for it); the retries only look. */
	work->hash = axis_meta_artwork_find_shown(self->meta, work->provider, work->ref,
		work->large ? AXIS_META_ART_POSTER : AXIS_META_ART_POSTER_SMALL, work->attempt == 0, &work->refused);
}

static HtmxResponse *
poster_done(
	AxisWebMeta *self,
	HtmxRequest *request,
	gpointer     data
){
	PosterWork *work = data;
	AxisMetaTitle title;
	g_autoptr(HtmxNode) poster = NULL;
	g_autofree gchar *markup = NULL;
	HtmxResponse *response = htmx_response_new();
	guint next;

	/* Only the three fields the poster's place reads: nothing here is owned. */
	memset(&title, 0, sizeof(title));
	title.provider = work->provider;
	title.poster_ref = work->ref;
	title.title = work->name;
	/* Refused: past the last try, a placeholder that asks nothing more. */
	next = work->hash != NULL ? 0 : work->refused ? AXIS_WEB_META_POSTER_RETRIES + 1 : work->attempt + 1;
	poster = axis_web_meta_poster_new(&title, work->hash, work->large, next);
	markup = htmx_element_render(HTMX_ELEMENT(poster));
	htmx_response_set_content(response, markup);
	htmx_response_set_content_type(response, "text/html; charset=utf-8");
	return response;
}

static HtmxResponse *
handle_poster(
	HtmxRequest *request,
	GHashTable  *params,
	gpointer     user_data
){
	AxisWebMeta *self = user_data;
	PosterWork *work;
	g_autofree gchar *size = axis_web_meta_param(request, "size", 8);
	g_autofree gchar *tries = axis_web_meta_param(request, "try", 2);
	g_autofree gchar *provider = axis_web_meta_param(request, "provider", 16);
	g_autofree gchar *ref = axis_web_meta_param(request, "ref", 200);
	g_autofree gchar *name = axis_web_meta_param(request, "t", 200);
	HtmxResponse *none;

	/* An error page would be swapped into the card: nothing is the answer
	 * to whatever is not as it should be (the card keeps its placeholder). */
	if (provider != NULL && ref != NULL && name != NULL && size != NULL && tries != NULL &&
	    axis_meta_provider_name_valid(provider) && axis_meta_provider_find(self->meta, provider) != NULL &&
	    axis_meta_image_ref_valid(ref) && (strcmp(size, "card") == 0 || strcmp(size, "page") == 0) &&
	    g_ascii_isdigit(tries[0]) && (tries[1] == '\0' || g_ascii_isdigit(tries[1])) &&
	    !axis_web_meta_is_busy(self)) {
		work = g_new0(PosterWork, 1);
		work->provider = g_steal_pointer(&provider);
		work->ref = g_steal_pointer(&ref);
		work->name = g_steal_pointer(&name);
		work->large = strcmp(size, "page") == 0;
		work->attempt = (guint)g_ascii_strtoull(tries, NULL, 10);
		return axis_web_meta_dispatch(self, request, poster_run, poster_done, work, poster_work_free);
	}
	none = htmx_response_new();
	htmx_response_set_status(none, 204);
	return none;
}

/* ── The routes ─────────────────────────────────────────────────── */

void
axis_web_search_register(
	AxisWebMeta *self,
	AxisWeb     *web
){
	axis_web_route_full(web, HTMX_METHOD_GET, "/search", AXIS_WEB_ROUTE_DEFAULT, handle_search, self);
	axis_web_route_full(web, HTMX_METHOD_GET, "/search/section", AXIS_WEB_ROUTE_DEFAULT, handle_section, self);
	axis_web_route_full(web, HTMX_METHOD_GET, MUSIC_PART_PATH, AXIS_WEB_ROUTE_ADMIN, handle_music_part, self);
	axis_web_route_full(web, HTMX_METHOD_GET, AXIS_WEB_META_POSTER_PATH, AXIS_WEB_ROUTE_DEFAULT, handle_poster, self);
	axis_web_set_search_box(web, search_box, self);
}
