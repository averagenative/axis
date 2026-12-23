/*
 * axis-def-source.h - the definition of a direct source of books: a site
 * that Axis searches and fetches a file from itself, read as data
 * SPDX-License-Identifier: AGPL-3.0-or-later
 *
 * (add-books-module, stage 6: design.md section 5, "Direct sources".)  A
 * direct source is a YAML file of its own form, read by the reader of
 * indexer definitions within its bounds (indexer/def/axis-def-yaml.h) and
 * searched by their engine (indexer/def/axis-def-engine.h).  It adds what
 * an indexer's lacks: its terms, its hosts, its limits, whether it takes a
 * key, the steps by which a file is fetched, and what its answers mean:
 *
 *   id: publicshelf
 *   name: Public Shelf
 *   version: 1
 *   source: books
 *   kind: public-domain          # or members, other
 *   terms:
 *     address: https://shelf.example.org/terms
 *     automated: permitted       # or route, not-stated, not-permitted
 *     says: Programs may read the catalogue, two seconds apart.
 *   hosts: [shelf.example.org, files.example.org]
 *                                # or "host: setting", with no default
 *   contact: [shelf.example.org] # those that ask programs for a contact address
 *   limits:
 *     searches: {minute: 6, day: 200}
 *     fetches: {minute: 2, day: 20}
 *     wait: 2                    # seconds between two requests
 *   key: {label: Member's key, page: /account, paid: true}
 *   search:                      # as an indexer definition's
 *     paths:
 *       - path: /search.json
 *         response: {type: json}
 *         inputs: {title: "{{ .Query.Title }}", isbn: "{{ .Query.ISBN }}"}
 *     rows: {selector: results, expect: results}
 *     fields:
 *       title: {selector: title}
 *       authors: {selector: author}
 *       md5: {selector: md5, optional: true}
 *       id: {selector: id}
 *   fetch:
 *     - path: "/file/{{ .Result.id }}"
 *       response: {type: json}
 *       expect: link
 *       read: {link: {selector: link}}
 *     - address: link            # the file
 *   answers:
 *     - {status: 403, means: key-refused}
 *     - {field: error, has: no downloads left, means: quota-spent}
 *   quota: {left: account.left, day: account.a_day, renews: 24}
 *
 * A source whose host is a setting may say in "host-help" how a person finds
 * it (no address in it: the page shows it beside the field), and name in
 * "host-status" a page of somebody else that shows which hosts answer now:
 *
 *   host-status: {address: "https://status.example.org/", says: A sentence.}
 *
 * Axis shows a link to it beside the field, and never asks it itself.
 *
 * A source whose terms ask a program to say whom to contact names, in
 * "contact", those of its listed hosts that ask it.  They, and no other, are
 * asked with the User-Agent "Axis/<version> (<address>)", the address being the
 * one that an administrator set for such services; while none is set, the source
 * is asked nothing at all, its other hosts neither.  A source whose host is a
 * setting lists none, and cannot ask for one.
 *
 *  - The fields of a result that Axis reads are title (needed), authors,
 *    year, language, format, size, md5, sha1, sha256, isbn and id; every
 *    field, of 32 at most, is there for the fetch steps as .Result.<name>.
 *  - What tells one file of the source from another, at every search, is its
 *    checksum (md5, sha1 or sha256) or its "id", the source's own lasting name
 *    of it.  A search has a field for one of these at least, and a result that
 *    gives none is left out.
 *  - A search sends no header of its own, has no row filter andmatch, and
 *    puts the key (.Config.key) into no row and no field: what a search finds
 *    is stored and shown.
 *  - The wait is at most 60 seconds, and a search waits at most 60 seconds in
 *    all between its own requests.
 *  - A step asks a path of a listed host (the first, or the one its "host"
 *    names), or the address that an earlier step read ("address: link").
 *    Such an address must be on a listed host, unless the step says
 *    "any-host: true", which the last step alone may.  The last step answers
 *    the file, and reads nothing.
 *  - The step before the last may say that its answer is a redirect
 *    ("redirect: file"), and nothing else.  The redirect is not followed: the
 *    address in its Location is the last step's ("address: file"), under the
 *    rules of any address that an answer gave.  An answer that is no redirect
 *    is then not the source's.  Everywhere else a redirect to another host
 *    stays refused.
 *  - With "takes: md5" the source is never searched: its steps take the MD5
 *    (.Result.md5) of a file that another source's result listed.
 *  - Every search and every step that reads says what each of its answers
 *    has ("expect"), so that a page that is not the source's (a parked
 *    domain, a notice of seizure) is never taken for "nothing found".
 *
 * As with an indexer's definition, one that needs what the engine lacks, or
 * asks what Axis never does (another host than its own), is read and not
 * usable, saying why.  Every request is HTTPS.
 *
 * GLib only, no I/O: fuzzed through tests/fuzz/fuzz-book-source.c.
 */

#ifndef AXIS_DEF_SOURCE_H
#define AXIS_DEF_SOURCE_H

#include <gio/gio.h>
#include <glib.h>

#include "core/axis-http-origin.h"
#include "indexer/axis-indexer-model.h"
#include "indexer/def/axis-def.h"
#include "indexer/def/axis-def-engine.h"

G_BEGIN_DECLS

#define AXIS_DEF_SOURCE_MAX_HOSTS    8
#define AXIS_DEF_SOURCE_MAX_STEPS    6
#define AXIS_DEF_SOURCE_MAX_READS    16
#define AXIS_DEF_SOURCE_MAX_ANSWERS  16

/* The most results of one answer kept, the fields a search may have, and the
 * longest value of one that is kept, in bytes. */
#define AXIS_DEF_SOURCE_MAX_RESULTS  200
#define AXIS_DEF_SOURCE_MAX_FIELDS   32
#define AXIS_DEF_SOURCE_MAX_VALUE    2048

/* What a definition that states no limits gets, and the most it may state. */
#define AXIS_DEF_SOURCE_SEARCHES_MINUTE 6
#define AXIS_DEF_SOURCE_SEARCHES_DAY    200
#define AXIS_DEF_SOURCE_FETCHES_MINUTE  2
#define AXIS_DEF_SOURCE_FETCHES_DAY     20
#define AXIS_DEF_SOURCE_WAIT_S          2
#define AXIS_DEF_SOURCE_MAX_MINUTE      60
#define AXIS_DEF_SOURCE_MAX_DAY         10000
#define AXIS_DEF_SOURCE_MAX_WAIT_S      60

/* How long the requests of one search may wait for each other, in all. */
#define AXIS_DEF_SOURCE_MAX_SLEEP_S     60

typedef enum
{
	AXIS_DEF_SOURCE_PUBLIC_DOMAIN,
	AXIS_DEF_SOURCE_MEMBERS,
	AXIS_DEF_SOURCE_OTHER
} AxisDefSourceKind;

/* "Public domain", "Interface for members", "Other" */
const gchar *
axis_def_source_kind_label(AxisDefSourceKind kind);

/**
 * AxisDefSourceTerms:
 * @AXIS_DEF_SOURCE_PERMITTED: its terms permit automated clients
 * @AXIS_DEF_SOURCE_ROUTE: permitted by a stated route, which the definition
 *   takes
 * @AXIS_DEF_SOURCE_NOT_STATED: its terms do not say
 * @AXIS_DEF_SOURCE_NOT_PERMITTED: not permitted: switched on only after a
 *   second confirmation that names the source
 */
typedef enum
{
	AXIS_DEF_SOURCE_PERMITTED,
	AXIS_DEF_SOURCE_ROUTE,
	AXIS_DEF_SOURCE_NOT_STATED,
	AXIS_DEF_SOURCE_NOT_PERMITTED
} AxisDefSourceTerms;

/* "Its terms permit automated clients.", ... */
const gchar *
axis_def_source_terms_label(AxisDefSourceTerms terms);

/**
 * AxisDefMeaning:
 * @AXIS_DEF_MEANS_NOTHING: nothing the definition names
 * @AXIS_DEF_MEANS_KEY_REFUSED: the key is refused: the source stops
 * @AXIS_DEF_MEANS_QUOTA_SPENT: no downloads are left: it is asked no more
 *   until its quota renews
 * @AXIS_DEF_MEANS_FILE_UNKNOWN: it has no such file: that release alone is
 *   refused
 *
 * What an answer means, by the definition's "answers".
 */
typedef enum
{
	AXIS_DEF_MEANS_NOTHING,
	AXIS_DEF_MEANS_KEY_REFUSED,
	AXIS_DEF_MEANS_QUOTA_SPENT,
	AXIS_DEF_MEANS_FILE_UNKNOWN
} AxisDefMeaning;

/**
 * AxisDefSourceAnswer:
 * @status: the answer's status, 0 for any
 * @field: (nullable): a value of it (a selector, or a JSON path)
 * @is: (nullable): @field's whole text, in any case
 * @has: (nullable): a part of @field's text, in any case; with neither, that
 *   @field is there and not empty
 * @means: what such an answer means
 */
typedef struct
{
	gint            status;
	gchar          *field;
	gchar          *is;
	gchar          *has;
	AxisDefMeaning  means;
} AxisDefSourceAnswer;

/**
 * AxisDefSourceStep:
 * @host: (nullable): the listed host it asks; %NULL the first
 * @path: (nullable): a template, a path on that host
 * @address: (nullable): instead of @path, the name of a value an earlier
 *   step read: the address asked
 * @any_host: that address may be on a host that is not listed (the last
 *   step only)
 * @inputs: (element-type AxisDefPair)
 * @redirect: (nullable): its answer is a redirect, whose address is that of
 *   the last step, which names it so (the step before the last only; it has no
 *   @expect and reads nothing)
 * @response: how its answer is read
 * @expect: (nullable): what every answer of it has
 * @reads: (element-type AxisDefBlock): what is read of its answer, as
 *   .Step.<name> for the steps after it; empty for the last step, which
 *   answers the file
 */
typedef struct
{
	gchar           *host;
	gchar           *path;
	gchar           *address;
	gboolean         any_host;
	gchar           *redirect;
	GPtrArray       *inputs;
	AxisDefResponse  response;
	gchar           *expect;
	GPtrArray       *reads;
} AxisDefSourceStep;

/**
 * AxisDefSource:
 * @def: its id, name, version and search, and its needs (axis_def_usable())
 * @kind, @terms_address, @terms, @terms_says: what it is, and its terms;
 *   @terms_says is (nullable)
 * @hosts: (element-type utf8): the hosts it may reach ("name" or
 *   "name:port", lower case); empty when its host is a setting
 * @contacts: (element-type utf8): those of @hosts that are told whom to
 *   contact; empty for a source that asks for no contact address
 * @host_setting: its host is a setting with no default
 * @host_help: (nullable): how a person finds the host to set, in the
 *   definition's words
 * @host_status, @host_status_says: (nullable): the address of a page that
 *   shows which of the source's hosts answer, and what to know of it
 * @searches_minute, @searches_day, @fetches_minute, @fetches_day, @wait_s:
 *   its limits
 * @takes_key: it takes a key, a secret sent only to its hosts
 * @key_label, @key_page: (nullable): what the key is called, and the path
 *   of the source's page where a person finds theirs
 * @key_paid: a paid membership is needed for it
 * @takes_md5: it is not searched: it fetches a file by the MD5 that another
 *   source's result lists
 * @steps: (element-type AxisDefSourceStep): how a file is fetched
 * @answers: (element-type AxisDefSourceAnswer): what its answers mean
 * @quota_left, @quota_day: (nullable): the downloads left and a day, read
 *   from a step's answer
 * @quota_renews_s: how long after it is spent the quota renews
 */
typedef struct
{
	AxisDef            *def;
	AxisDefSourceKind   kind;
	gchar              *terms_address;
	AxisDefSourceTerms  terms;
	gchar              *terms_says;
	GPtrArray          *hosts;
	GPtrArray          *contacts;
	gboolean            host_setting;
	gchar              *host_help;
	gchar              *host_status;
	gchar              *host_status_says;
	guint               searches_minute;
	guint               searches_day;
	guint               fetches_minute;
	guint               fetches_day;
	guint               wait_s;
	gboolean            takes_key;
	gchar              *key_label;
	gchar              *key_page;
	gboolean            key_paid;
	gboolean            takes_md5;
	GPtrArray          *steps;
	GPtrArray          *answers;
	AxisDefBlock       *quota_left;
	AxisDefBlock       *quota_day;
	gint64              quota_renews_s;
} AxisDefSource;

/**
 * axis_def_source_load:
 * @problem: (out) (optional) (transfer full): why it is not a definition of
 *   a direct source, a sentence
 *
 * Returns: (transfer full) (nullable): the definition, judged: usable when
 *   axis_def_usable() is %TRUE of its @def, else axis_def_problem() says why
 */
AxisDefSource *
axis_def_source_load(
	const gchar  *data,
	gsize         length,
	gchar       **problem
);

/* Whether @data says "source: books", so that it is meant as the definition
 * of a direct source, whatever else is wrong with it. */
gboolean
axis_def_source_is_books(
	const gchar  *data,
	gsize         length
);

void
axis_def_source_free(AxisDefSource *source);

G_DEFINE_AUTOPTR_CLEANUP_FUNC(AxisDefSource, axis_def_source_free)

/* The longest wait between two requests with which a search of @source keeps
 * to %AXIS_DEF_SOURCE_MAX_SLEEP_S, in seconds: its own is no longer, and an
 * administrator's may not be. */
guint
axis_def_source_longest_wait(const AxisDefSource *source);

/* Whether @a and @b reach the same hosts: the same list in any order, or
 * both the one that a setting names. */
gboolean
axis_def_source_same_hosts(
	const AxisDefSource *a,
	const AxisDefSource *b
);

/* Whether @source is asked with a contact address: @host (nullable: any of its
 * hosts), as an #AxisDefSourceRequest or the list of its hosts names it.  An
 * address that an answer gave (AxisDefSourceRequest.bare) is never told one,
 * whatever its host is. */
gboolean
axis_def_source_tells_contact(
	const AxisDefSource *source,
	const gchar         *host
);

/* A host as it is kept ("Shelf.Example.org" -> "shelf.example.org",
 * "name:port" with a port): letters, digits, dots and dashes, of at least
 * two labels, or an IPv4 address (which is refused where it is connected
 * to unless it is public).  %NULL with @problem, a sentence fragment
 * without the text, for anything else. */
gchar *
axis_def_source_host_clean(
	const gchar  *text,
	gchar       **problem
);

/**
 * AxisDefSourceResult:
 * @title: its title
 * @authors: (nullable): its authors as one line
 * @year: 0 when not stated
 * @language: (nullable): its language, in the source's words
 * @format: (nullable): its format's word, in lower case without a dot, as the
 *   source states it; it may be one that is no ebook's
 * @size_bytes: -1 when not stated
 * @md5, @sha1, @sha256: (nullable): the file's checksums, lower-case hex
 * @isbn: (nullable): an ISBN-13
 * @id: (nullable): the source's own lasting name of the file; never %NULL
 *   when the three checksums are
 * @fields: (element-type utf8 utf8): every field, for the fetch steps
 *
 * One result of a source's search, checked and cut.
 */
typedef struct
{
	gchar      *title;
	gchar      *authors;
	gint        year;
	gchar      *language;
	gchar      *format;
	gint64      size_bytes;
	gchar      *md5;
	gchar      *sha1;
	gchar      *sha256;
	gchar      *isbn;
	gchar      *id;
	GHashTable *fields;
} AxisDefSourceResult;

void
axis_def_source_result_free(AxisDefSourceResult *result);

/* What a result is called as a release: "Ann Example - The Saltmere Ledger
 * (2019) [en] (epub)", as the book name reader reads names, with @tail (what
 * tells it from another file of the same book) in brackets at the end. */
gchar *
axis_def_source_result_name(
	const AxisDefSourceResult *result,
	const gchar               *tail
);

/**
 * AxisDefSourceSite:
 * @source: the definition; usable
 * @host: (nullable): the host an administrator set, when it is a setting
 * @key: (nullable): the key, a secret
 * @now_us: now
 * @cancellable: (nullable)
 *
 * Where a definition is run; everything is borrowed.
 */
typedef struct
{
	const AxisDefSource *source;
	const gchar         *host;
	const gchar         *key;
	gint64               now_us;
	GCancellable        *cancellable;
} AxisDefSourceSite;

/* The hosts it may reach now: the definition's, or the one that was set.
 * (transfer container) (element-type utf8) */
GPtrArray *
axis_def_source_site_hosts(const AxisDefSourceSite *site);

typedef struct _AxisDefSourceSearch AxisDefSourceSearch;

/**
 * axis_def_source_search_new:
 * @title, @author, @isbn: (nullable but @title): the book's
 *
 * Returns: (transfer full) (nullable): the search: its requests to make
 */
AxisDefSourceSearch *
axis_def_source_search_new(
	const AxisDefSourceSite  *site,
	const gchar              *title,
	const gchar              *author,
	const gchar              *isbn,
	gchar                   **problem
);

void
axis_def_source_search_free(AxisDefSourceSearch *search);

G_DEFINE_AUTOPTR_CLEANUP_FUNC(AxisDefSourceSearch, axis_def_source_search_free)

guint
axis_def_source_search_n_requests(const AxisDefSourceSearch *search);

/* The path and query of a request, on the source's first host (a secret when
 * the source takes a key). */
const gchar *
axis_def_source_search_path(
	const AxisDefSourceSearch *search,
	guint                      index
);

/**
 * axis_def_source_search_read:
 * @results: (element-type AxisDefSourceResult): what is found is added
 * @means: (out): what an answer that is not read means by the definition
 * @problem: (out) (optional) (transfer full): why it was not read
 *
 * Reads the answer to request @index.  Only %AXIS_DEF_ANSWER_READ with
 * nothing added is "nothing found".
 */
AxisDefVerdict
axis_def_source_search_read(
	AxisDefSourceSearch  *search,
	guint                 index,
	const gchar          *body,
	gsize                 length,
	GPtrArray            *results,
	AxisDefMeaning       *means,
	gchar               **problem
);

typedef struct _AxisDefSourceFetch AxisDefSourceFetch;

/**
 * axis_def_source_fetch_new:
 * @fields: (element-type utf8 utf8): the result's fields
 *
 * One fetch of a file, step by step.
 */
AxisDefSourceFetch *
axis_def_source_fetch_new(
	const AxisDefSourceSite  *site,
	GHashTable               *fields,
	gchar                   **problem
);

void
axis_def_source_fetch_free(AxisDefSourceFetch *fetch);

G_DEFINE_AUTOPTR_CLEANUP_FUNC(AxisDefSourceFetch, axis_def_source_fetch_free)

/**
 * AxisDefSourceRequest:
 * @host: the host to ask ("name" or "name:port"), over HTTPS
 * @path: the path and query (a secret when the source takes a key)
 * @file: it answers the file (the last step)
 * @bare: the address came from an answer and may be on any host: nothing of
 *   Axis's is sent there, and no redirect is followed
 * @redirect: its answer is to be a redirect, which is not followed:
 *   axis_def_source_fetch_redirected() takes where it leads, and
 *   axis_def_source_fetch_read() anything else
 */
typedef struct
{
	gchar    *host;
	gchar    *path;
	gboolean  file;
	gboolean  bare;
	gboolean  redirect;
} AxisDefSourceRequest;

void
axis_def_source_request_clear(AxisDefSourceRequest *request);

/**
 * axis_def_source_fetch_next:
 * @request: (out): what to ask now
 * @elsewhere: (out) (optional) (transfer full) (nullable): the host, when
 *   the step leads to one the definition does not list
 *
 * The next step's request, once the answer of the one before was read.
 */
gboolean
axis_def_source_fetch_next(
	AxisDefSourceFetch    *fetch,
	AxisDefSourceRequest  *request,
	gchar                **elsewhere,
	gchar                **problem
);

/**
 * axis_def_source_fetch_redirected:
 * @location: (nullable): the Location of the answer, as it was written
 *
 * Takes where the redirect that the step asked last expects leads: the last
 * step's address, which axis_def_source_fetch_next() judges as any that an
 * answer gave.  %FALSE when there is none, or the step expects no redirect.
 */
gboolean
axis_def_source_fetch_redirected(
	AxisDefSourceFetch  *fetch,
	const gchar         *location,
	gchar              **problem
);

/* Reads the answer of the step asked last, one that is not the file:
 * %AXIS_DEF_ANSWER_READ when the next may be asked; otherwise @means and
 * @problem say why not.  An answer to a step that expects a redirect is never
 * read: it is a browser challenge, what the definition says of it, or not the
 * source's. */
AxisDefVerdict
axis_def_source_fetch_read(
	AxisDefSourceFetch  *fetch,
	const gchar         *body,
	gsize                length,
	AxisDefMeaning      *means,
	gchar              **problem
);

/* The quota that an answer read so far gave: -1 for what none gave. */
void
axis_def_source_fetch_quota(
	AxisDefSourceFetch *fetch,
	gint64             *left,
	gint64             *a_day);

/* What an answer of the status @status means, with the start of its body
 * (nullable) for the definition's fields. */
AxisDefMeaning
axis_def_source_meaning(
	const AxisDefSourceSite *site,
	guint                    status,
	const gchar             *body
);

G_END_DECLS

#endif /* AXIS_DEF_SOURCE_H */
