/*
 * axis-download-kind.h - what a kind of download client is: a table of
 * functions, the protocol it takes, and the connection it is given
 * SPDX-License-Identifier: AGPL-3.0-or-later
 *
 * A kind (SABnzbd, Deluge; the tests' "fixture") is a static
 * AxisDownloadKindInfo in a file of its own that speaks its client's API.
 * It never makes a request by itself and never sees an address: the layer
 * gives each function an AxisDownloadConn to one configured client, and
 * the kind asks it for GETs and POSTs of paths on that client's origin
 * (core/axis-http.h: the same fixed origin, redirects refused, a POST never
 * followed, bounded answers and deadlines).  The client's secret is the
 * kind's to place where its API wants it (a header, a login body), and
 * nowhere else: never in a path, unless the client's API allows nothing
 * else, and then in a POST's body rather than its query.  A session cookie
 * a client sets is kept by the connection, in memory, and sent back to it.
 *
 * What a kind returns is checked by the layer before it is used: an item
 * whose identifier, name or category is not of the right form is dropped
 * (axis_download_item_check()), a category other than Axis's is never
 * looked at, and an identifier Axis has no record of is never acted on.
 *
 * Errors: %AXIS_DOWNLOAD_ERROR_AUTH when the client refused the secret,
 * %AXIS_DOWNLOAD_ERROR_UNREACHABLE when it could not be reached,
 * %AXIS_DOWNLOAD_ERROR_REFUSED when it answered that it will not do what
 * was asked (a bad release, an unknown identifier),
 * %AXIS_DOWNLOAD_ERROR_UNREADABLE when its answer could not be read; what
 * a connection function reported is passed on as it is.  Messages never
 * hold the secret (the connection's are scrubbed; a kind writes its own
 * from fixed text and the client's cleaned words).
 *
 * Every function runs on a worker thread and may block on the network.
 * Calls to one client are made one at a time, but for one given a time limit
 * of its own (axis_download_conn_post_within()), beside which others run.
 */

#ifndef AXIS_DOWNLOAD_KIND_H
#define AXIS_DOWNLOAD_KIND_H

#include <gio/gio.h>
#include <glib.h>

#include "download/axis-download-model.h"

G_BEGIN_DECLS

#define AXIS_DOWNLOAD_ERROR (axis_download_error_quark())

/**
 * AxisDownloadError:
 * @AXIS_DOWNLOAD_ERROR_INVALID: the request is not one that can be made (a
 *   bad magnet link, a file too large, a release for the other protocol)
 * @AXIS_DOWNLOAD_ERROR_NOT_FOUND: no such client or download, or a download
 *   Axis did not add
 * @AXIS_DOWNLOAD_ERROR_NO_CLIENT: no enabled client takes the release
 * @AXIS_DOWNLOAD_ERROR_EXISTS: that release is being downloaded at that
 *   client already, or a client of that name exists
 * @AXIS_DOWNLOAD_ERROR_AUTH: the client refused the secret
 * @AXIS_DOWNLOAD_ERROR_UNREACHABLE: the client could not be reached or did
 *   not answer in time
 * @AXIS_DOWNLOAD_ERROR_REFUSED: the client answered that it will not
 * @AXIS_DOWNLOAD_ERROR_UNREADABLE: the client's answer could not be read
 * @AXIS_DOWNLOAD_ERROR_UNCERTAIN: a release was handed over, but whether the
 *   client took it is not known; it is recorded and will be matched against
 *   the client's list, and must not be sent again
 * @AXIS_DOWNLOAD_ERROR_BUSY: a download of the client is being sent or
 *   removed now; try again in a moment
 * @AXIS_DOWNLOAD_ERROR_CANCELLED: the daemon or the job is stopping
 * @AXIS_DOWNLOAD_ERROR_FAILED: anything else
 * @AXIS_DOWNLOAD_ERROR_GONE: (remove()) the client says it does not have that
 *   download: something else removed it already (a person, a plugin of the
 *   client, another program).  Nothing was removed now, and nothing of its
 *   files was deleted by this call.  Only a kind that can tell this from a
 *   refusal by the client's own answer says it; one that cannot reports what
 *   it can (SABnzbd's history delete answers the same either way)
 * @AXIS_DOWNLOAD_ERROR_NOT_OURS: (remove(), find()) the client has that
 *   torrent, but in another category or label than Axis's (a person moved it
 *   there, to keep it): it is not Axis's any more, and nothing was asked of
 *   the client about it
 * @AXIS_DOWNLOAD_ERROR_SETUP: the client cannot take Axis's downloads as it
 *   is set up (Deluge's Label plugin is off): nothing was sent, no release is
 *   at fault, and nothing works until a person changes the client's setup.
 *   The client is marked as refusing (axis_download_contact_problem()), and
 *   its next check that finds it set up marks it working again
 * @AXIS_DOWNLOAD_ERROR_PEER: (add()) the person whose files were asked for
 *   could not be reached: nothing was sent, and neither the client nor the
 *   release is at fault
 * @AXIS_DOWNLOAD_ERROR_UNDONE: (add()) the client took the release only in
 *   part, or not at all for a reason of its own, and what it took was taken
 *   back: it has nothing of it now
 * @AXIS_DOWNLOAD_ERROR_BUSY_PART: (add()) as BUSY, for a release that is sent in
 *   several requests: the client took the first ones and then no more, and what
 *   it took was taken back
 */
typedef enum
{
	AXIS_DOWNLOAD_ERROR_INVALID,
	AXIS_DOWNLOAD_ERROR_NOT_FOUND,
	AXIS_DOWNLOAD_ERROR_NO_CLIENT,
	AXIS_DOWNLOAD_ERROR_EXISTS,
	AXIS_DOWNLOAD_ERROR_AUTH,
	AXIS_DOWNLOAD_ERROR_UNREACHABLE,
	AXIS_DOWNLOAD_ERROR_REFUSED,
	AXIS_DOWNLOAD_ERROR_UNREADABLE,
	AXIS_DOWNLOAD_ERROR_UNCERTAIN,
	AXIS_DOWNLOAD_ERROR_BUSY,
	AXIS_DOWNLOAD_ERROR_CANCELLED,
	AXIS_DOWNLOAD_ERROR_FAILED,
	AXIS_DOWNLOAD_ERROR_GONE,
	AXIS_DOWNLOAD_ERROR_NOT_OURS,
	AXIS_DOWNLOAD_ERROR_SETUP,
	AXIS_DOWNLOAD_ERROR_PEER,
	AXIS_DOWNLOAD_ERROR_UNDONE,
	AXIS_DOWNLOAD_ERROR_BUSY_PART
} AxisDownloadError;

GQuark
axis_download_error_quark(void);

/* One configured client, as a kind's function talks to it. */
typedef struct _AxisDownloadConn AxisDownloadConn;

/**
 * axis_download_conn_post:
 * @path: an absolute path on the client's origin, with an optional query
 *   that holds no secret.  A client served under a base path (set by the
 *   administrator, "/sabnzbd") is asked for that prefix and this path: the
 *   kind names its own path ("/api") and never sees the prefix
 * @content_type: the body's media type
 * @body: the body
 * @headers: (nullable): further request headers, name and value pairs
 *   ended by %NULL
 * @answer: (out) (transfer full): the body of a 2xx answer
 *
 * Fails with %AXIS_DOWNLOAD_ERROR_AUTH for a 401 or 403,
 * %AXIS_DOWNLOAD_ERROR_UNREACHABLE when the client could not be reached or
 * did not answer in time, %AXIS_DOWNLOAD_ERROR_UNREADABLE for an answer too
 * large, %AXIS_DOWNLOAD_ERROR_CANCELLED, and %AXIS_DOWNLOAD_ERROR_FAILED for
 * any other status or a redirect (never followed).
 *
 * Returns: %TRUE on a 2xx answer
 */
gboolean
axis_download_conn_post(
	AxisDownloadConn    *conn,
	const gchar         *path,
	const gchar         *content_type,
	GBytes              *body,
	const gchar *const  *headers,
	GBytes             **answer,
	GError             **error
);

/**
 * axis_download_conn_post_within:
 * @limit_ms: how long this one call may take, in place of the layer's own
 *   limit; more than 0
 *
 * As axis_download_conn_post(), for a call that the client answers only after
 * it has waited for something itself (slskd connects to a peer first).  It is
 * made on a session of its own, and the client's turn is let go while it
 * waits: polls, a test and other calls of the client run meanwhile, and a
 * record that this process is sending stays marked as such, so that no poll
 * concludes anything about it.  The turn is the caller's again when this
 * returns.
 */
gboolean
axis_download_conn_post_within(
	AxisDownloadConn    *conn,
	const gchar         *path,
	const gchar         *content_type,
	GBytes              *body,
	const gchar *const  *headers,
	guint                limit_ms,
	GBytes             **answer,
	GError             **error
);

/* As axis_download_conn_post(), a PUT, for a kind with
 * AxisDownloadKindInfo.rest_api alone: for any other nothing is sent and it
 * fails with %AXIS_DOWNLOAD_ERROR_INVALID. */
gboolean
axis_download_conn_put(
	AxisDownloadConn    *conn,
	const gchar         *path,
	const gchar         *content_type,
	GBytes              *body,
	const gchar *const  *headers,
	GBytes             **answer,
	GError             **error
);

/* As axis_download_conn_put(), a DELETE, which has no body. */
gboolean
axis_download_conn_delete(
	AxisDownloadConn    *conn,
	const gchar         *path,
	const gchar *const  *headers,
	GBytes             **answer,
	GError             **error
);

/* As axis_download_conn_post(), a GET. */
gboolean
axis_download_conn_get(
	AxisDownloadConn    *conn,
	const gchar         *path,
	const gchar *const  *headers,
	GBytes             **answer,
	GError             **error
);

/* The client's secret, for the kind to place where its API wants it.
 * Never log it, never put it in a message.  (nullable): none is set. */
const gchar *
axis_download_conn_get_secret(AxisDownloadConn *conn);

/* The client's user name, for a login that takes one (qBittorrent's).  Not a
 * secret, but it is Axis's configuration: send it to the client only.
 * (nullable): none is set. */
const gchar *
axis_download_conn_get_username(AxisDownloadConn *conn);

/* The client's own address, as configured: scheme, host and port, with no
 * base path and no slash at the end.  For a header the client's API wants to
 * see (qBittorrent's Referer and Origin), never for a request: requests are
 * made by the connection, to this address only. */
const gchar *
axis_download_conn_get_address(AxisDownloadConn *conn);

/* The status of the last answer (0 for none). */
guint
axis_download_conn_get_last_status(AxisDownloadConn *conn);

/* The first bytes of the body of the last answer when it was a 403 ("" for
 * any other answer).  The client's own words: to be compared with, never put
 * in a message. */
const gchar *
axis_download_conn_get_last_refusal(AxisDownloadConn *conn);

/* The first words of the last answer when it was a 400, for a kind with
 * AxisDownloadKindInfo.rest_api: cleaned, with the secret blanked out, so that
 * they can be shown.  (nullable): none, as for any other answer or kind. */
const gchar *
axis_download_conn_get_last_words(AxisDownloadConn *conn);

/* @text, a part of an answer of the client's, safe to show: cleaned, with the
 * secret blanked out.  (transfer full) (nullable) */
gchar *
axis_download_conn_words(
	AxisDownloadConn *conn,
	const gchar      *text
);

/**
 * axis_download_conn_pause:
 * @ms: how long
 *
 * Waits between two requests of one call, with the client's turn let go as
 * axis_download_conn_post_within() lets it go, so that polls and other calls
 * of the client run meanwhile.  Ends at once, with
 * %AXIS_DOWNLOAD_ERROR_CANCELLED, when the call is cancelled.
 */
gboolean
axis_download_conn_pause(
	AxisDownloadConn  *conn,
	guint              ms,
	GError           **error
);

/* One of the time limits of a kind that waits for somebody else than its
 * client, in milliseconds: @usual_ms, or what a test set in its place
 * (AxisDownloadTuning.peer_waits_percent). */
guint
axis_download_conn_wait_ms(
	AxisDownloadConn *conn,
	guint             usual_ms
);

/* The client's folder of finished downloads, as the client sees it
 * (AxisDownloadClientInfo.downloads_folder).  (nullable) */
const gchar *
axis_download_conn_get_downloads_folder(AxisDownloadConn *conn);

/**
 * axis_download_conn_put_marker:
 * @folder: the folder of Axis's category, as the client sees it
 * @name: (out) (transfer full): the name of the file
 * @place: (out) (transfer full): where it is on the volume, for a message
 *
 * Puts an empty file of Axis's into @folder through the client's path
 * mappings and the volume write layer, for the client to be asked whether it
 * sees it; @folder is made when it is not there, as its parent's.  To be taken
 * away by axis_download_conn_take_marker().  Fails with
 * %AXIS_DOWNLOAD_ERROR_SETUP and the reason.
 */
gboolean
axis_download_conn_put_marker(
	AxisDownloadConn  *conn,
	const gchar       *folder,
	gchar            **name,
	gchar            **place,
	GError           **error
);

/* Removes the file @name of axis_download_conn_put_marker(); best effort. */
void
axis_download_conn_take_marker(
	AxisDownloadConn *conn,
	const gchar      *folder,
	const gchar      *name
);

/* Whether the folder of Axis's category was checked with a marker since Axis
 * started and since the client's settings or mappings changed; and that it was
 * just now. */
gboolean
axis_download_conn_folder_checked(AxisDownloadConn *conn);

void
axis_download_conn_set_folder_checked(AxisDownloadConn *conn);

/* The client had a part of the release that it is given by this call, which was
 * taken back: its record is kept (AxisDownloadRequest.forget_untaken). */
void
axis_download_conn_set_had_part(AxisDownloadConn *conn);

/* Removes the folder that the download @client_ref has to itself
 * (AxisDownloadKindInfo.folder_name), for a download that the client made
 * after Axis took it as never sent.  Best effort: why not goes to the log. */
void
axis_download_conn_remove_folder(
	AxisDownloadConn *conn,
	const gchar      *client_ref
);

/**
 * AxisDownloadKnownRef:
 * @client_ref: the client's identifier of it
 * @state: the record's state.  %AXIS_DOWNLOAD_SENDING: it may not be at the
 *   client yet.  %AXIS_DOWNLOAD_FAILED: Axis took it as never sent, within the
 *   last day; if it is at the client after all, it was made late
 * @settled: for %AXIS_DOWNLOAD_SENDING: whether what the client has now says
 *   what became of it.  %FALSE while this process sends it, and until the
 *   kind's @reconcile_after_s have passed; %TRUE for every other state
 *
 * One of Axis's downloads at a client, for a kind that reads its downloads by
 * their identifiers.
 */
typedef struct
{
	gchar             *client_ref;
	AxisDownloadState  state;
	gboolean           settled;
} AxisDownloadKnownRef;

/**
 * axis_download_conn_get_refs:
 * @refs: (out) (transfer full) (element-type AxisDownloadKnownRef): the
 *   identifiers of Axis's downloads at this client, oldest first
 *
 * For a kind whose client cannot list a category: what it asks the client for
 * one by one.  Every record of the client that has an identifier and is being
 * sent, in progress or completed, and those of the last day that failed
 * without having been sent (@state says which).
 */
gboolean
axis_download_conn_get_refs(
	AxisDownloadConn  *conn,
	GPtrArray        **refs,
	GError           **error
);

/* Whether the connection holds a session cookie of the client's. */
gboolean
axis_download_conn_has_session(AxisDownloadConn *conn);

/* Forgets the session cookies (before logging in again). */
void
axis_download_conn_forget_session(AxisDownloadConn *conn);

/* What messages call the client: its configured name. */
const gchar *
axis_download_conn_get_label(AxisDownloadConn *conn);

/* A kind's list says, by this, that it is not whole (it reached a limit of
 * what it reads, or it holds an entry whose identifier cannot be read): what
 * it does not show is not taken for absent where that matters (gone or failed
 * downloads, what may be deleted in the client's folder for Axis).  An entry
 * whose identifier is read and nothing else is returned instead, its item's
 * @unreadable set: it does not make the list not whole. */
void
axis_download_conn_set_list_partial(AxisDownloadConn *conn);

/* A kind that reaches its client by other means than this connection (a
 * plugin's) says, by this, that what follows may reach it: a failure from here
 * on does not prove that nothing was sent. */
void
axis_download_conn_set_sent(AxisDownloadConn *conn);

/* Axis's category (or label) at the client, as configured: what a torrent of
 * Axis's carries there.  A removal acts only on a torrent that still carries
 * it (%AXIS_DOWNLOAD_ERROR_NOT_OURS otherwise). */
const gchar *
axis_download_conn_get_category(AxisDownloadConn *conn);

/**
 * AxisDownloadRelease:
 * @protocol: what it is for
 * @file: (nullable): the .nzb or .torrent as it was fetched, to be uploaded
 *   unchanged
 * @file_name: (nullable): a name for the uploaded file ("<release>.nzb")
 * @magnet: (nullable): a magnet link (checked), instead of a file
 * @name: the release's name
 * @info_hash: (nullable): a torrent's info-hash, 40 lower-case hex digits
 * @address: (nullable): an address (axis_download_address_valid()), instead
 *   of a file or a magnet link: what a built-in kind fetches
 * @module: (nullable): the module that asked (AxisDownloadRequest.module): a
 *   built-in kind tells by it what its fetch is for (youtube-episode)
 * @go_on: (nullable): the request's, asked with @go_on_data
 *
 * What add() hands to the client: exactly one of @file, @magnet and
 * @address.
 */
typedef struct
{
	AxisDownloadProtocol  protocol;
	GBytes               *file;
	const gchar          *file_name;
	const gchar          *magnet;
	const gchar          *name;
	const gchar          *info_hash;
	const gchar          *address;
	const gchar          *module;
	AxisDownloadGoOn      go_on;
	gpointer              go_on_data;
} AxisDownloadRelease;

/**
 * AxisDownloadTestResult:
 * @version: (nullable): what the client says it is
 * @category_exists: whether the category is configured at the client: 1,
 *   0, or -1 when the kind cannot tell
 * @note: (nullable): anything else the administrator should know
 */
typedef struct
{
	gchar *version;
	gint   category_exists;
	gchar *note;
} AxisDownloadTestResult;

void
axis_download_test_result_clear(AxisDownloadTestResult *result);

typedef struct _AxisDownloadKindInfo AxisDownloadKindInfo;

/**
 * AxisDownloadKindInfo:
 * @name: 1 to 16 lower-case letters and digits, as stored
 * @label: its name for people ("SABnzbd")
 * @protocol: what it takes
 * @secret_label: what its secret is called ("API key", "Password")
 * @category_label: what Axis's tag is called there ("Category", "Label")
 * @address_help: (nullable): the form's words about its address
 * @username_label: (nullable): what its user name is called ("User name"),
 *   when its login takes one; %NULL for a kind that has none.  Last in the
 *   structure, after @data
 * @test: reaches the client, authenticates, and fills @result (its
 *   version, whether @category exists)
 * @add: hands @release to the client in @category at @priority; returns
 *   the client's identifier of it in @client_ref
 * @list: the client's downloads in @category, as AxisDownloadItem (only
 *   that category, if the client can filter; the layer filters again); with
 *   @category %NULL, everything the client has, in every category or label
 *   (for whether anything of the client's is at a path), with no state
 *   remembered for tracking
 * @remove: removes the download @client_ref, and its files when
 *   @delete_data; %AXIS_DOWNLOAD_ERROR_GONE when the client's own answer says
 *   it does not have it
 * @data: the kind's own, for its functions
 * @category_folder: (nullable): where the client puts the finished
 *   downloads of @category, as the client's own absolute path: the folder
 *   of that category alone, never one shared with other categories (nor the
 *   client's own folder for every download).  Fails with
 *   %AXIS_DOWNLOAD_ERROR_REFUSED (and the reason, for the page) when the
 *   client's configuration gives the category no folder of its own, or none
 *   Axis can use, and with the usual errors when the client cannot be asked.
 *   Read only.  A Usenet kind is asked after an import (Axis removes the
 *   job's leftover folder, which is inside it) and before one, for a job
 *   reported by a file inside its folder; a torrent kind only for a torrent
 *   its client no longer has after its import, whose leftover files Axis
 *   then removes
 * @find: (nullable): a torrent kind's look-up of the torrent @client_ref in
 *   every category or label, read only: %TRUE with *@item (its category or
 *   label as the client says it, "" for none) when the client has it, %TRUE
 *   with %NULL when its own answer says it has not, %FALSE with the usual
 *   errors when it cannot be asked; last in the structure.  The remove() of
 *   such a kind acts only on a torrent in Axis's category or label
 *   (axis_download_conn_get_category()), and fails with
 *   %AXIS_DOWNLOAD_ERROR_NOT_OURS, asking nothing more, for one in another
 * @builtin: the kind is a part of Axis itself, not a program behind an
 *   address (the YouTube kind, which runs yt-dlp): it has one client, which
 *   the layer makes for it (axis_downloads_builtin_client()) and no
 *   administrator adds, changes or deletes, with no address, secret or path
 *   mapping; its functions get a connection that can make no request
 *   (axis_download_conn_get() and _post() are not for it).  A path it reports
 *   for a finished download is Axis's own: "/" and the volume's id, "/" and
 *   the path on that volume ("/3/YouTube/A Channel/a file.mkv"), checked
 *   through the volume guard like any other.  That file is in the library
 *   already (the kind put it there), so its download is recorded as imported
 *   the moment tracking sees it finished, never as completed: it is not one
 *   waiting to be imported.  Its label is a client's name no administrator
 *   can give a client of their own.
 * @own_folder: (nullable): a built-in kind whose finished downloads wait for
 *   an import: the folder of Axis's own in which each is left, in a folder
 *   of its own directly in it (".axis-youtube", ".axis-work").  An import
 *   takes a download from there though the folder is inside a library
 *   folder, and the kind removes the download's folder afterwards
 * @own_prefix: (nullable): how the name of a download's folder in
 *   @own_folder begins ("direct-"); %NULL: any name
 * @own_in_root: @own_folder is at the top of the title's library folder; it
 *   is at the top of the volume otherwise
 * @rest_api: the client's API is one of PUT, DELETE and statuses: its
 *   connection may send the two (axis_download_conn_put() and _delete()), a
 *   403 is %AXIS_DOWNLOAD_ERROR_SETUP (the secret is right and does not allow
 *   this, or the client is set up so that it refuses it), not
 *   %AXIS_DOWNLOAD_ERROR_AUTH, which a 401 still is, and a 400's words are
 *   kept (axis_download_conn_get_last_words())
 * @ref_of: (nullable): the client's identifier of @release, known before it is
 *   sent because Axis chose it: recorded with the record before add() is
 *   called, which must return the same.  A record left 'sending' is then
 *   matched by it alone, never by a name.  %NULL: known only after add()
 * @reconcile_after_s: how long a record is left 'sending' before the client's
 *   list decides what became of it, counted from the later of the record and
 *   Axis's own start; 0: %AXIS_DOWNLOAD_RECONCILE_AFTER_S from the record
 * @quick_polls: while the client does not answer and has downloads of Axis's
 *   in progress, it is asked every %AXIS_DOWNLOAD_QUICK_POLL_S seconds, for at
 *   most %AXIS_DOWNLOAD_QUICK_POLLS_FOR_S
 * @folder_name: (nullable): for a kind whose client deletes no files: the name
 *   of the folder that the download @client_ref has to itself, in the folder
 *   of Axis's category in the client's downloads folder
 *   (AxisDownloadClientInfo.downloads_folder).  After the client's own removal
 *   of a download with its data, Axis removes that folder itself, by the
 *   volume write layer, and tries again later when it cannot
 *   (axis_downloads_retry_folders()).  %NULL: the client deletes the files
 * @default_category: (nullable): Axis's category of a client that names none;
 *   %NULL: %AXIS_DOWNLOAD_DEFAULT_CATEGORY.  Last in the structure
 */
struct _AxisDownloadKindInfo
{
	const gchar          *name;
	const gchar          *label;
	AxisDownloadProtocol  protocol;
	const gchar          *secret_label;
	const gchar          *category_label;
	const gchar          *address_help;

	gboolean (*test)(const AxisDownloadKindInfo *self, AxisDownloadConn *conn, const gchar *category,
	                 AxisDownloadTestResult *result, GError **error);
	gboolean (*add)(const AxisDownloadKindInfo *self, AxisDownloadConn *conn, const AxisDownloadRelease *release,
	                const gchar *category, AxisDownloadPriority priority, gchar **client_ref, GError **error);
	gboolean (*list)(const AxisDownloadKindInfo *self, AxisDownloadConn *conn, const gchar *category,
	                 GPtrArray **items, GError **error);
	gboolean (*remove)(const AxisDownloadKindInfo *self, AxisDownloadConn *conn, const gchar *client_ref,
	                   gboolean delete_data, GError **error);

	gpointer data;

	const gchar *username_label;

	gboolean (*category_folder)(const AxisDownloadKindInfo *self, AxisDownloadConn *conn, const gchar *category,
	                            gchar **folder, GError **error);

	gboolean (*find)(const AxisDownloadKindInfo *self, AxisDownloadConn *conn, const gchar *client_ref,
	                 AxisDownloadItem **item, GError **error);

	gboolean builtin;

	const gchar *own_folder;
	const gchar *own_prefix;
	gboolean     own_in_root;

	gboolean rest_api;
	gchar   *(*ref_of)(const AxisDownloadKindInfo *self, const AxisDownloadRelease *release, GError **error);
	guint    reconcile_after_s;
	gboolean quick_polls;
	gchar   *(*folder_name)(const AxisDownloadKindInfo *self, const gchar *client_ref);
	const gchar *default_category;
};

G_END_DECLS

#endif /* AXIS_DOWNLOAD_KIND_H */
