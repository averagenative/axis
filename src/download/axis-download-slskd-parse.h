/*
 * axis-download-slskd-parse.h - slskd's API v0 answers, and Axis's own
 * description of a Soulseek folder, read into checked structures
 * SPDX-License-Identifier: AGPL-3.0-or-later
 *
 * Everything slskd says is untrusted, and much of it is a stranger's: the
 * user names, the folders and the files of an answer come from peers.  So
 * each answer is parsed by the bounded reader of probe/axis-probe-json.h, each
 * field is optional and type-checked, and each list is cut at a limit of its
 * own.  What was read of slskd 0.26.2's source: members are in camel case, a
 * member that is null is left out, and a set of flags is its names joined by
 * commas ("Completed, Succeeded").  Names are compared without regard to the
 * order of the flags or to spaces beside a comma.
 *
 * A peer's user name and the name of a file are kept only as the rules of
 * add-music-module, design.md section 15, allow ("From answers to releases"):
 * a peer whose user name fails them is left out, and a file whose name fails
 * them is marked, for the folder it is in to be refused whole.
 *
 * GLib only (and the GLib-only JSON reader), no I/O: read by
 * tests/fuzz/fuzz-download-slskd.c.  The kind, which makes the requests, is
 * download/axis-download-slskd.h.
 */

#ifndef AXIS_DOWNLOAD_SLSKD_PARSE_H
#define AXIS_DOWNLOAD_SLSKD_PARSE_H

#include <glib.h>

#include "download/axis-download-model.h"

G_BEGIN_DECLS

/* What is read of one answer of a search. */
#define AXIS_SLSKD_MAX_PEERS          250
#define AXIS_SLSKD_MAX_FILES          10000
#define AXIS_SLSKD_MAX_PEER_FILES     2000	/* a peer that lists more is left out whole */

/* A peer's listing of a folder. */
#define AXIS_SLSKD_MAX_LISTING_BYTES  (4 * 1024 * 1024)
#define AXIS_SLSKD_MAX_LISTING_FILES  1000

/* A download: one peer's folder, in at most six disc folders. */
#define AXIS_SLSKD_MAX_PARTS          6
#define AXIS_SLSKD_MAX_BATCH_FILES    200
#define AXIS_SLSKD_MAX_TRANSFERS      400	/* of one batch, read */

#define AXIS_SLSKD_USER_MAX           100	/* bytes */
#define AXIS_SLSKD_NAME_MAX           1024
#define AXIS_SLSKD_SEGMENT_MAX        200
#define AXIS_SLSKD_FILE_BYTES_MAX     G_GINT64_CONSTANT(2147483648)	/* 2 GiB */

#define AXIS_SLSKD_ID_LENGTH          36

/* The versions of slskd that Axis works with: this one and later, below
 * 1.0.0; and the newest that `make check-slskd` ran. */
#define AXIS_SLSKD_VERSION_FIRST      "0.26.0"
#define AXIS_SLSKD_VERSION_CHECKED    "0.26.2"

/* The words that slskd puts on every download that was not finished when it
 * was shut down (read at 0.26.0, 0.26.1 and 0.26.2): the one place of them. */
#define AXIS_SLSKD_RESTART_WORDS      "Application shut down"

/* The words of a file that slskd is fetching already from that peer. */
#define AXIS_SLSKD_IN_PROGRESS_WORDS  "Skipped: Already in progress"

/* ── The plain rules ────────────────────────────────────────────── */

/* Whether @text is an id in the form Axis makes: a UUID in lower case. */
gboolean
axis_slskd_id_valid(const gchar *text);

/* Whether @text may be a peer's user name: valid UTF-8 of 1 to
 * %AXIS_SLSKD_USER_MAX bytes, without a control or bidirectional character,
 * a space at either end, or any of / \ % ? #, and not "." or "..". */
gboolean
axis_slskd_user_valid(const gchar *text);

/* Whether @text may be a peer's name of a file (or, with @folder, of a
 * folder): at most %AXIS_SLSKD_NAME_MAX bytes, and each part between the
 * separators ('\', or '/' when it has none) valid UTF-8 of 1 to
 * %AXIS_SLSKD_SEGMENT_MAX bytes, without a control or bidirectional character,
 * a separator of the other kind, and not "." or "..". */
gboolean
axis_slskd_name_valid(const gchar *text);

/**
 * AxisSlskdVersion:
 * @AXIS_SLSKD_VERSION_OK: one that the live check ran, or between two
 * @AXIS_SLSKD_VERSION_NEWER: above the newest that it ran, and below 1.0.0
 * @AXIS_SLSKD_VERSION_OLD: below 0.26.0
 * @AXIS_SLSKD_VERSION_DEVELOPMENT: 0.0.0
 * @AXIS_SLSKD_VERSION_MAJOR: 1.0.0 or later
 * @AXIS_SLSKD_VERSION_UNREADABLE: not three numbers
 */
typedef enum
{
	AXIS_SLSKD_VERSION_OK,
	AXIS_SLSKD_VERSION_NEWER,
	AXIS_SLSKD_VERSION_OLD,
	AXIS_SLSKD_VERSION_DEVELOPMENT,
	AXIS_SLSKD_VERSION_MAJOR,
	AXIS_SLSKD_VERSION_UNREADABLE
} AxisSlskdVersion;

/* What @version is ("0.26.2", perhaps with "-" and more behind it). */
AxisSlskdVersion
axis_slskd_version_check(const gchar *version);

/* A version as slskd answers it, a JSON string or plain text: 1 to 40
 * letters, digits, '.', '-' and '+'; else %NULL. */
gchar *
axis_slskd_parse_version(
	const gchar *data,
	gsize        length
);

/* GET session/enabled: 1 for true, 0 for false, -1 for anything else. */
gint
axis_slskd_parse_enabled(
	const gchar *data,
	gsize        length
);

/* ── slskd's state ──────────────────────────────────────────────── */

/**
 * AxisSlskdState:
 * @version: (nullable): version.current
 * @server: (nullable): server.state, its flags as written, cleaned
 * @watchdog_enabled: whether slskd tries again by itself to log in
 * @next_attempt_us: when, 0 when it does not say
 * @shared_folders, @shared_files: -1 when it does not say
 *
 * What is kept of GET application.  The rest of that answer (the account's
 * name, the VPN's address, the rooms, the users) is dropped unread.
 */
typedef struct
{
	gchar    *version;
	gchar    *server;
	gboolean  connected;
	gboolean  logged_in;
	gboolean  connecting;
	gboolean  logging_in;
	gboolean  watchdog_enabled;
	gboolean  watchdog_attempting;
	gboolean  watchdog_vpn;
	gint64    next_attempt_us;
	gint64    shared_folders;
	gint64    shared_files;
} AxisSlskdState;

void
axis_slskd_state_free(AxisSlskdState *state);

G_DEFINE_AUTOPTR_CLEANUP_FUNC(AxisSlskdState, axis_slskd_state_free)

/* %NULL when the answer is not one JSON object with a "server". */
AxisSlskdState *
axis_slskd_parse_state(
	const gchar *data,
	gsize        length
);

/* The account's name alone, for the one page that asks a person to confirm
 * it: %NULL when it says none that Axis can show. */
gchar *
axis_slskd_parse_account(
	const gchar *data,
	gsize        length
);

/* ── A search ───────────────────────────────────────────────────── */

/**
 * AxisSlskdSearch:
 * @id: (nullable): its id, when that is a UUID
 * @complete: it has ended, whatever its end
 * @errored: its end was an error
 * @cancelled: it was cancelled
 * @timed_out: it ended by its time, as an ordinary search does, and as slskd
 *   marks one that it found unfinished at its start
 */
typedef struct
{
	gchar    *id;
	gboolean  complete;
	gboolean  errored;
	gboolean  cancelled;
	gboolean  timed_out;
	gint      responses;
	gint      files;
	gint      locked_files;
} AxisSlskdSearch;

void
axis_slskd_search_free(AxisSlskdSearch *search);

G_DEFINE_AUTOPTR_CLEANUP_FUNC(AxisSlskdSearch, axis_slskd_search_free)

AxisSlskdSearch *
axis_slskd_parse_search(
	const gchar *data,
	gsize        length
);

/**
 * AxisSlskdFile:
 * @name: (nullable): the peer's full name of it; %NULL when that fails
 *   axis_slskd_name_valid()
 * @hostile: (nullable): the name as it came, when @name is %NULL: for telling
 *   which folder it is in, and for nothing else; never shown, stored or sent
 * @size: in bytes, 0 when it says none
 * @bit_rate, @bit_depth, @sample_rate, @length_s: the peer's claims, 0 when it
 *   makes none
 * @variable: 1 or 0 as the peer says, -1 when it says nothing
 * @locked: the peer does not give it to everyone
 */
typedef struct
{
	gchar    *name;
	gchar    *hostile;
	gint64    size;
	gint      bit_rate;
	gint      bit_depth;
	gint      sample_rate;
	gint      length_s;
	gint      variable;
	gboolean  locked;
} AxisSlskdFile;

/**
 * AxisSlskdPeer:
 * @files: (element-type AxisSlskdFile): those it gives and the locked ones
 */
typedef struct
{
	gchar     *user;
	gboolean   free_slot;
	gint64     queue_length;
	gint64     speed;
	GPtrArray *files;
} AxisSlskdPeer;

/**
 * AxisSlskdAnswers:
 * @peers: (element-type AxisSlskdPeer): those that are kept
 * @responses: how many peers answered, those left out too
 * @n_left_out: of them, left out: a user name that fails the rules, more than
 *   %AXIS_SLSKD_MAX_PEER_FILES files, or past the limits
 */
typedef struct
{
	GPtrArray *peers;
	guint      responses;
	guint      n_files;
	guint      n_locked;
	guint      n_left_out;
} AxisSlskdAnswers;

void
axis_slskd_answers_free(AxisSlskdAnswers *answers);

G_DEFINE_AUTOPTR_CLEANUP_FUNC(AxisSlskdAnswers, axis_slskd_answers_free)

/* %NULL when the answer is not one JSON list within the reader's limits. */
AxisSlskdAnswers *
axis_slskd_parse_answers(
	const gchar *data,
	gsize        length
);

/**
 * AxisSlskdListing:
 * @folder: (nullable): the folder's name as the peer says it
 * @files: (element-type AxisSlskdFile): its files; each name is the folder's,
 *   a '\' and the file's own
 *
 * One folder of a peer's listing.
 */
typedef struct
{
	gchar     *folder;
	GPtrArray *files;
} AxisSlskdListing;

void
axis_slskd_listing_free(AxisSlskdListing *listing);

/* The folders of a peer's listing (element-type AxisSlskdListing), the one
 * that was asked for first; %NULL when it is not one JSON list, is longer than
 * %AXIS_SLSKD_MAX_LISTING_BYTES or holds more than
 * %AXIS_SLSKD_MAX_LISTING_FILES files. */
GPtrArray *
axis_slskd_parse_listing(
	const gchar *data,
	gsize        length
);

/* ── A batch ────────────────────────────────────────────────────── */

/**
 * AxisSlskdTransferState:
 * @AXIS_SLSKD_TRANSFER_UNKNOWN: words that Axis does not know: it is left as
 *   it was
 * @AXIS_SLSKD_TRANSFER_QUEUED_HERE: in slskd's own queue
 * @AXIS_SLSKD_TRANSFER_QUEUED_THERE: in the peer's queue
 * @AXIS_SLSKD_TRANSFER_MOVING: starting, or its bytes come
 * @AXIS_SLSKD_TRANSFER_SUCCEEDED: every byte came
 * @AXIS_SLSKD_TRANSFER_CANCELLED, ...: it ended so
 */
typedef enum
{
	AXIS_SLSKD_TRANSFER_UNKNOWN,
	AXIS_SLSKD_TRANSFER_QUEUED_HERE,
	AXIS_SLSKD_TRANSFER_QUEUED_THERE,
	AXIS_SLSKD_TRANSFER_MOVING,
	AXIS_SLSKD_TRANSFER_SUCCEEDED,
	AXIS_SLSKD_TRANSFER_CANCELLED,
	AXIS_SLSKD_TRANSFER_TIMED_OUT,
	AXIS_SLSKD_TRANSFER_ERRORED,
	AXIS_SLSKD_TRANSFER_REJECTED,
	AXIS_SLSKD_TRANSFER_ABORTED
} AxisSlskdTransferState;

/* What the flags @words say. */
AxisSlskdTransferState
axis_slskd_transfer_state(const gchar *words);

/* Whether a transfer in @state has ended. */
gboolean
axis_slskd_transfer_ended(AxisSlskdTransferState state);

/**
 * AxisSlskdTransfer:
 * @id: (nullable): its id, when that is a UUID; one without can not be asked
 *   to go
 * @why: (nullable): its exception, cleaned: slskd's words or the peer's
 * @restarted: it errored, and @why is %AXIS_SLSKD_RESTART_WORDS and no more
 * @removed: slskd's list shows it no more
 */
typedef struct
{
	gchar                  *id;
	AxisSlskdTransferState  state;
	gint64                  size;
	gint64                  done;
	gint64                  speed;
	gint64                  enqueued_us;
	gint64                  ended_us;
	gchar                  *why;
	gboolean                restarted;
	gboolean                removed;
} AxisSlskdTransfer;

/**
 * AxisSlskdBatch:
 * @id: its id
 * @user: (nullable): the peer, when its name passes axis_slskd_user_valid()
 * @destination: (nullable): options.destination as slskd says it, when it is
 *   one that Axis may have written (axis_slskd_destination_valid())
 * @transfers: (element-type AxisSlskdTransfer): every one, removed ones too
 * @cut: it holds more than %AXIS_SLSKD_MAX_TRANSFERS
 */
typedef struct
{
	gchar     *id;
	gchar     *user;
	gchar     *destination;
	GPtrArray *transfers;
	gboolean   cut;
} AxisSlskdBatch;

void
axis_slskd_batch_free(AxisSlskdBatch *batch);

G_DEFINE_AUTOPTR_CLEANUP_FUNC(AxisSlskdBatch, axis_slskd_batch_free)

/* %NULL when the answer is not a batch with a UUID. */
AxisSlskdBatch *
axis_slskd_parse_batch(
	const gchar *data,
	gsize        length
);

/* Whether @text is a destination of Axis's: a category, a batch's id, and
 * perhaps "CD" and a number of 1 or 2 digits, with slashes between. */
gboolean
axis_slskd_destination_valid(const gchar *text);

/**
 * AxisSlskdQueued:
 * @failures: how many files slskd did not queue
 * @in_progress: every one of them because slskd is fetching it already
 * @words: (nullable): the first other failure's words, cleaned
 *
 * What a batch's POST was answered (201, 207 or 200).
 */
typedef struct
{
	guint     failures;
	gboolean  in_progress;
	gchar    *words;
} AxisSlskdQueued;

void
axis_slskd_queued_clear(AxisSlskdQueued *queued);

/* %FALSE when it is not one JSON object. */
gboolean
axis_slskd_parse_queued(
	const gchar     *data,
	gsize            length,
	AxisSlskdQueued *queued
);

/* ── slskd's files ──────────────────────────────────────────────── */

/**
 * AxisSlskdPlaced:
 * @folder: "" for the folder that was asked for, else the name of the folder
 *   directly in it
 * @name: (nullable): the file's name, when it is valid text without a slash
 * @size: its size, -1 when slskd says none
 */
typedef struct
{
	gchar  *folder;
	gchar  *name;
	gint64  size;
} AxisSlskdPlaced;

/* The files of GET files/downloads/directories/..., those of the folders
 * directly in it too (element-type AxisSlskdPlaced), at most 1,000; %NULL when
 * the answer is not one JSON object. */
GPtrArray *
axis_slskd_parse_files(
	const gchar *data,
	gsize        length
);

/* ── Axis's description of a release ────────────────────────────── */

/**
 * AxisSlskdPart:
 * @disc: its disc's number, 0 for none
 * @batch: the batch's id, which Axis made
 * @names: the peer's full names of its files
 * @sizes: (element-type gint64): theirs
 *
 * One folder of a release: one batch.
 */
typedef struct
{
	guint      disc;
	gchar     *batch;
	GPtrArray *names;
	GArray    *sizes;
} AxisSlskdPart;

/**
 * AxisSlskdDescription:
 * @user: the peer
 * @folder: its folder (the parent folder of the discs)
 * @search: (nullable): the id of the search at slskd that found it
 * @parts: (element-type AxisSlskdPart): 1 to %AXIS_SLSKD_MAX_PARTS
 *
 * What the downloads layer gives the kind, as an .nzb is a file:
 * {"v":1,"user":...,"folder":...,"search":...,"parts":[{"disc":0,
 * "batch":...,"files":[{"name":...,"size":...,"track":...}]}]}.
 */
typedef struct
{
	gchar     *user;
	gchar     *folder;
	gchar     *search;
	GPtrArray *parts;
} AxisSlskdDescription;

void
axis_slskd_description_free(AxisSlskdDescription *description);

G_DEFINE_AUTOPTR_CLEANUP_FUNC(AxisSlskdDescription, axis_slskd_description_free)

/* Reads a description; %NULL with *@problem (a clause) when it is out of
 * shape, has more than %AXIS_SLSKD_MAX_PARTS parts or
 * %AXIS_SLSKD_MAX_BATCH_FILES files, two files of one name, two parts of one
 * disc or batch, or a name that fails the rules. */
AxisSlskdDescription *
axis_slskd_description_parse(
	const gchar  *data,
	gsize         length,
	gchar       **problem
);

/* The identifier that Axis keeps of a release at slskd: each batch's id, a
 * ':' and how many files it was sent with, joined by '+'. */
gchar *
axis_slskd_description_ref(const AxisSlskdDescription *description);

/**
 * AxisSlskdRefPart:
 * @batch: a batch's id
 * @files: how many files it was sent with
 */
typedef struct
{
	gchar batch[AXIS_SLSKD_ID_LENGTH + 1];
	guint files;
} AxisSlskdRefPart;

/* Reads an identifier into @parts; the number of them, 0 when it is none of
 * Axis's. */
guint
axis_slskd_ref_parse(
	const gchar      *ref,
	AxisSlskdRefPart  parts[AXIS_SLSKD_MAX_PARTS]
);

G_END_DECLS

#endif /* AXIS_DOWNLOAD_SLSKD_PARSE_H */
