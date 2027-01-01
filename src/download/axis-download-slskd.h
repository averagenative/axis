/*
 * axis-download-slskd.h - the slskd download client kind, and the calls of a
 * search on the Soulseek network through such a client
 * SPDX-License-Identifier: AGPL-3.0-or-later
 *
 * slskd (0.26.0 and later, below 1.0.0) is a Soulseek client with an HTTP API
 * under "<base>/api/v0/", which takes an API key in the header X-API-Key and
 * nowhere else.  A release is one folder of one person on Soulseek
 * (download/axis-download-slskd-parse.h, AxisSlskdDescription); its
 * identifier is that of its batches, which Axis makes and records before
 * anything is sent.  The kind:
 *
 *   test    whether slskd takes requests without a key; its version; whether
 *           it is a relay agent (a search that cannot exist is asked for: 403);
 *           whether it is logged in to Soulseek, and what it shares; whether it
 *           sees an empty file that Axis puts into its own folder there
 *   add     one POST of a batch for each disc's folder, 30 seconds apart, each
 *           with its own time limit of 120 seconds, and the destination
 *           "<category>/<first batch>[/CD<n>]", which holds no text of a
 *           peer's.  After an answer that does not say what became of it, the
 *           batch is read by its id.  A release is taken whole or not at all:
 *           what slskd took of one that fails is cancelled and removed
 *   list    each of Axis's batches, read by its id, and no other transfer:
 *           slskd's list of every transfer, or of one person's, is never
 *           asked for.  Complete once every file came and slskd lists each in
 *           the batch's folder
 *   remove  each transfer of the batches by its id, until slskd's answer shows
 *           every one removed; slskd deletes no files, so their folder is the
 *           layer's to remove (folder_name)
 *
 * The functions below are the calls of a search, for the one source that
 * searches Soulseek (modules/music).  They are here, in the downloads layer,
 * so that the key stays in it.  None decides whether or when to search: their
 * caller counts, waits and stops.  Each fails with the errors of
 * download/axis-download-kind.h; what slskd answers in its own right is an
 * AxisSlskdAnswer.
 */

#ifndef AXIS_DOWNLOAD_SLSKD_H
#define AXIS_DOWNLOAD_SLSKD_H

#include <gio/gio.h>

#include "download/axis-download.h"
#include "download/axis-download-slskd-parse.h"

G_BEGIN_DECLS

#define AXIS_DOWNLOAD_SLSKD_NAME      "slskd"
#define AXIS_DOWNLOAD_SLSKD_CATEGORY  "axis-slskd"

/* One POST that waits for a peer, and the wait between two batches. */
#define AXIS_SLSKD_BATCH_LIMIT_MS     (120 * 1000)
#define AXIS_SLSKD_LISTING_LIMIT_MS   (60 * 1000)
#define AXIS_SLSKD_BATCH_GAP_MS       (30 * 1000)

/* slskd is at two others: waited for this long, this many times. */
#define AXIS_SLSKD_BUSY_WAIT_MS       (30 * 1000)
#define AXIS_SLSKD_BUSY_TRIES         2

/* Before a record left 'sending' is taken as never sent. */
#define AXIS_SLSKD_RECONCILE_S        600

/* A file that came and is not in Axis's folder. */
#define AXIS_SLSKD_MOVE_LIMIT_S       3600

/* A batch made after its download was taken as never sent is looked for this
 * often, for a day. */
#define AXIS_SLSKD_LATE_LOOK_S        3600

/* What every search sends ("What each search sends"). */
#define AXIS_SLSKD_SEARCH_TIMEOUT     15000
#define AXIS_SLSKD_QUERY_MAX          200	/* bytes */

const AxisDownloadKindInfo *
axis_download_slskd_kind(void);

/* For tests: forgets when it last looked for a download that failed. */
void
axis_download_slskd_forget(void);

/**
 * AxisSlskdAnswer:
 * @AXIS_SLSKD_ANSWER_OK: done
 * @AXIS_SLSKD_ANSWER_ABSENT: 404: it does not have it; of a listing: the peer
 *   is offline
 * @AXIS_SLSKD_ANSWER_BUSY: 429: at another search now
 * @AXIS_SLSKD_ANSWER_NOT_READY: 409 to a search: not logged in to Soulseek
 * @AXIS_SLSKD_ANSWER_REFUSED: 400: it does not take such a request
 * @AXIS_SLSKD_ANSWER_NOT_REACHED: a listing: 500 or no answer in time: the peer
 *   could not be reached
 */
typedef enum
{
	AXIS_SLSKD_ANSWER_OK,
	AXIS_SLSKD_ANSWER_ABSENT,
	AXIS_SLSKD_ANSWER_BUSY,
	AXIS_SLSKD_ANSWER_NOT_READY,
	AXIS_SLSKD_ANSWER_REFUSED,
	AXIS_SLSKD_ANSWER_NOT_REACHED
} AxisSlskdAnswer;

/* slskd's own state; nothing of it reaches the network. */
gboolean
axis_slskd_get_state(
	AxisDownloads   *downloads,
	gint64           client_id,
	GCancellable    *cancellable,
	AxisSlskdState **state,
	GError         **error
);

/* The name of the Soulseek account that slskd uses, for the one page that asks
 * a person to confirm it: not stored, not logged.  *@account is %NULL when
 * slskd says none. */
gboolean
axis_slskd_get_account(
	AxisDownloads  *downloads,
	gint64          client_id,
	GCancellable   *cancellable,
	gchar         **account,
	GError        **error
);

/* Starts the search @id (axis_slskd_id_valid(), the caller's) for @query.
 * Reaches the Soulseek network. */
gboolean
axis_slskd_search_start(
	AxisDownloads    *downloads,
	gint64            client_id,
	GCancellable     *cancellable,
	const gchar      *id,
	const gchar      *query,
	AxisSlskdAnswer  *answer,
	GError          **error
);

/* @search: (out) (transfer full) (nullable): with %AXIS_SLSKD_ANSWER_OK */
gboolean
axis_slskd_search_read(
	AxisDownloads    *downloads,
	gint64            client_id,
	GCancellable     *cancellable,
	const gchar      *id,
	AxisSlskdAnswer  *answer,
	AxisSlskdSearch **search,
	GError          **error
);

/* Ends the search @id; what came so far is kept. */
gboolean
axis_slskd_search_cancel(
	AxisDownloads    *downloads,
	gint64            client_id,
	GCancellable     *cancellable,
	const gchar      *id,
	AxisSlskdAnswer  *answer,
	GError          **error
);

/* What the peers answered: saved by slskd only once the search has ended. */
gboolean
axis_slskd_search_answers(
	AxisDownloads     *downloads,
	gint64             client_id,
	GCancellable      *cancellable,
	const gchar       *id,
	AxisSlskdAnswer   *answer,
	AxisSlskdAnswers **answers,
	GError           **error
);

gboolean
axis_slskd_search_delete(
	AxisDownloads    *downloads,
	gint64            client_id,
	GCancellable     *cancellable,
	const gchar      *id,
	AxisSlskdAnswer  *answer,
	GError          **error
);

/* The folder @folder of the peer @user, as that peer lists it (element-type
 * AxisSlskdListing).  Reaches the Soulseek network, and waits for the peer at
 * most %AXIS_SLSKD_LISTING_LIMIT_MS. */
gboolean
axis_slskd_folder_list(
	AxisDownloads    *downloads,
	gint64            client_id,
	GCancellable     *cancellable,
	const gchar      *user,
	const gchar      *folder,
	AxisSlskdAnswer  *answer,
	GPtrArray       **folders,
	GError          **error
);

/* What slskd has of a download of Axis's, by its identifier: *@batches
 * (element-type AxisSlskdBatch) those it has, and how many files were asked for.
 * Nothing of it reaches the network. */
gboolean
axis_slskd_fetch_read(
	AxisDownloads  *downloads,
	gint64          client_id,
	GCancellable   *cancellable,
	const gchar    *client_ref,
	GPtrArray     **batches,
	guint          *files,
	GError        **error
);

G_END_DECLS

#endif /* AXIS_DOWNLOAD_SLSKD_H */
