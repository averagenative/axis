/*
 * axis-web-storage-private.h - shared by the files of the storage pages
 * SPDX-License-Identifier: AGPL-3.0-or-later
 */

#ifndef AXIS_WEB_STORAGE_PRIVATE_H
#define AXIS_WEB_STORAGE_PRIVATE_H

#include <htmx-glib.h>

#include "core/axis-size.h"
#include "web/axis-web-text.h"
#include "web/axis-web-storage.h"
#include "web/axis-web-auth-private.h"
#include "web/axis-web-hub.h"

G_BEGIN_DECLS

/* Tasks waiting for a thread beyond this are answered 503. */
#define AXIS_WEB_STORAGE_MAX_PENDING 16

/* The event that makes the volume list fetch itself again. */
#define AXIS_STORAGE_EVENT_CHANGED   "volumes-changed"
#define AXIS_STORAGE_EVENT_OOB       "oob"

struct _AxisWebStorage
{
	AxisStorage *storage;	/* owned reference */
	AxisWebHub  *hub;	/* nullable, not owned */
	AxisWeb     *web;	/* set when the routes are registered */
	guint        listener;
	guint        pending;	/* dispatched, not yet answered */
	gboolean     stopping;
	/* What needs attention is read again when a disk's state changed
	 * (nullable: set when the routes are registered). */
	struct _AxisAttentionPing *attention;
	/* When these pages were made (real time): a disk whose last check is
	 * before it has not been checked by this daemon. */
	gint64       started_us;
};

typedef void (*AxisWebStorageWorkFunc)(AxisWebStorage *self, gpointer data);

typedef HtmxResponse *(*AxisWebStorageDoneFunc)(
	AxisWebStorage *self,
	HtmxRequest    *request,
	gpointer        data
);

/*
 * Runs @work on a worker thread, then answers @request with what @done
 * returns, on the main loop.  Returns the deferred response for the
 * handler to return, or at once a 503 when too much is waiting or the
 * pages are stopping (then neither runs).  @free_data is called on the
 * main loop in every case.
 */
HtmxResponse *
axis_web_storage_dispatch(
	AxisWebStorage         *self,
	HtmxRequest            *request,
	AxisWebStorageWorkFunc  work,
	AxisWebStorageDoneFunc  done,
	gpointer                data,
	GDestroyNotify          free_data
);

/* ── Pieces (axis-web-storage-view.c) ───────────────────────────── */

/* Adds @child to @parent and drops the caller's reference. */
void
axis_web_storage_add(
	gpointer parent,
	gpointer child
);

/* A card with an h2 heading. */
HtmxNode *
axis_web_storage_card(const gchar *heading);

/* A paragraph with @css_class (nullable) and @text. */
HtmxNode *
axis_web_storage_text(
	const gchar *css_class,
	const gchar *text
);

/* "2026-11-12 10:15 UTC", or @never for 0. */
gchar *
axis_web_storage_format_time(
	gint64       us,
	const gchar *never
);

/* The live state of a volume: badge and explanation (id volume-N-state). */
HtmxNode *
axis_web_storage_state_block(const AxisVolumeInfo *volume);

/* Its space (id volume-N-space): the words, and for a volume that is online
 * or mounted read-only with a known size, the bar of how full it is. */
HtmxNode *
axis_web_storage_space_block(const AxisVolumeInfo *volume);

/* How full a volume is, in percent of its size as its last check found it
 * (0 when its space is not known). */
guint
axis_web_storage_used_percent(const AxisVolumeInfo *volume);

/* A thin bar of how full a volume is, drawn as SVG (its length is an
 * attribute, which the content security policy allows where a style would
 * not be), in the warning colour from 90 percent, labelled "N% used" for a
 * screen reader: the dashboard's, the volume list's and a volume's page's. */
HtmxNode *
axis_web_storage_fullness_bar(guint percent);

/* When it was checked and last seen (id volume-N-checked). */
HtmxNode *
axis_web_storage_checked_block(const AxisVolumeInfo *volume);

/* The volume list, refreshed from /storage/list (id volume-list). */
HtmxNode *
axis_web_storage_volume_list(GPtrArray *volumes, gboolean admin);

/* The live fragments of one volume, for the hub. */
gchar *
axis_web_storage_render_live(const AxisVolumeInfo *volume);

/*
 * For the Workers and Conversions pages: a notice naming the volumes that
 * have no marker yet (@names, of gchar*), which no worker can recognise, and
 * when Axis writes their markers; %NULL when there are none.
 */
HtmxNode *
axis_web_storage_unmarked_notice(GPtrArray *names);

/* The same, for the volumes @storage knows now (no I/O). */
HtmxNode *
axis_web_storage_unmarked_notice_for(AxisStorage *storage);

/*
 * Why a deletion that is due (@due_us has passed) has not happened: storage
 * is read-only, or the disk @volume_id is mounted read-only.  %NULL (and for
 * a deletion not yet due) when nothing holds it back.
 */
gchar *
axis_web_storage_removal_wait_note(
	AxisStorage *storage,
	gint64       volume_id,
	gint64       due_us
);

/* A labelled text input in a div.field (not required). */
HtmxNode *
axis_web_storage_text_field(
	const gchar *id,
	const gchar *label,
	const gchar *name,
	const gchar *value,
	const gchar *placeholder,
	const gchar *help
);

/* The same for a mail address or a user name: the keyboard of a mail address
 * (inputmode "email"); no autocorrect, capital or spell check either way. */
HtmxNode *
axis_web_storage_address_field(
	const gchar *id,
	const gchar *label,
	const gchar *name,
	const gchar *value,
	const gchar *placeholder,
	const gchar *help
);

/* The guide page that says how to set up an ingest folder and the library
 * application that takes books from it (add-books-module, stage 2). */
#define AXIS_WEB_HANDOVER_GUIDE_URL \
	"https://github.com/averagenative/axis/blob/main/docs/30-hand-books-to-calibre-web-automated.md"
#define AXIS_WEB_HANDOVER_GUIDE_NAME "Hand books to Calibre-Web-Automated"

/* The guide page of the import folder of Books (add-books-module, stage 3). */
#define AXIS_WEB_IMPORT_FOLDER_GUIDE_URL \
	"https://github.com/averagenative/axis/blob/main/docs/33-put-books-into-an-import-folder.md"
#define AXIS_WEB_IMPORT_FOLDER_GUIDE_NAME "Put books into an import folder"

/* The guide page of Soulseek (add-music-module, stage 8), and what its pages
 * link to: slskd's own pages, and the network's rules. */
#define AXIS_WEB_SOULSEEK_GUIDE_URL \
	"https://github.com/averagenative/axis/blob/main/docs/45-get-music-from-soulseek.md"
#define AXIS_WEB_SOULSEEK_GUIDE_NAME "Get music from Soulseek"
#define AXIS_WEB_SLSKD_KEYS_URL   "https://github.com/slskd/slskd/blob/master/docs/config.md#api-keys"
#define AXIS_WEB_SLSKD_SHARES_URL "https://github.com/slskd/slskd/blob/master/docs/config.md#shares"
#define AXIS_WEB_SOULSEEK_RULES_URL "https://www.slsknet.org/news/node/681"

/* The guide page of the import folder of Music (add-music-module, stage
 * 4's second part). */
#define AXIS_WEB_MUSIC_IMPORT_FOLDER_GUIDE_URL \
	"https://github.com/averagenative/axis/blob/main/docs/44-put-music-into-an-import-folder.md"
#define AXIS_WEB_MUSIC_IMPORT_FOLDER_GUIDE_NAME "Put music into an import folder"

/* The guide page of the books already on disk and a Calibre library
 * (add-books-module, stage 3, tasks 5.1 to 5.4). */
#define AXIS_WEB_BOOKS_ON_DISK_GUIDE_URL \
	"https://github.com/averagenative/axis/blob/main/docs/34-recognize-the-books-you-already-have.md"
#define AXIS_WEB_BOOKS_ON_DISK_GUIDE_NAME "Recognize the books you already have"

/* The guide page of the direct sources of Books (add-books-module, stage 6). */
#define AXIS_WEB_BOOK_SOURCES_GUIDE_URL \
	"https://github.com/averagenative/axis/blob/main/docs/37-get-books-from-a-direct-source.md"
#define AXIS_WEB_BOOK_SOURCES_GUIDE_NAME "Get books from a direct source"

/* The guide page of the IRC source of Books (add-books-module, stage 6b). */
#define AXIS_WEB_BOOKS_IRC_GUIDE_URL \
	"https://github.com/averagenative/axis/blob/main/docs/38-get-books-from-irc.md"
#define AXIS_WEB_BOOKS_IRC_GUIDE_NAME "Get books from IRC"

/* The kind of a library folder for Books (add-books-module, stages 2 and 3),
 * as four radio buttons named "mode" ("keep", "handover", "import", "calibre"), each
 * with the words that say what follows from it; @mode is chosen.  @prefix
 * makes the ids. */
HtmxNode *
axis_web_storage_root_kind_field(
	const gchar  *prefix,
	AxisRootMode  mode
);

/* The kind of a library folder for Music (add-music-module, stage 4's
 * second part): one Axis keeps, or an import folder, as the radio buttons
 * above. */
HtmxNode *
axis_web_storage_root_kind_field_music(
	const gchar  *prefix,
	AxisRootMode  mode
);

/* "A folder Axis keeps", "An ingest folder": a root's kind, for its page. */
const gchar *
axis_web_storage_root_kind_label(AxisRootMode mode);

/* A labelled checkbox, value "yes"; @required makes the browser insist. */
HtmxNode *
axis_web_storage_checkbox(
	const gchar *id,
	const gchar *label,
	const gchar *name,
	gboolean     required
);

/* The same, ticked when the page opens with @checked. */
HtmxNode *
axis_web_storage_checkbox_full(
	const gchar *id,
	const gchar *label,
	const gchar *name,
	gboolean     required,
	gboolean     checked
);

/* The media type choice. */
HtmxNode *
axis_web_storage_media_select(
	const gchar *id,
	const gchar *name
);

/* A message from a fixed key in a redirect ("added", ...), or %NULL.  The
 * keys "root-added-took-N" and "root-added-waiting-N" carry the count of
 * books that took the new library folder, or that still have none; the text
 * is then in a buffer that holds until the next call (main loop only). */
const gchar *
axis_web_storage_done_message(const gchar *key);

/* The key of the confirmation after a library folder is added: "root-added"
 * with the counts, in a string to free. */
gchar *
axis_web_storage_root_added_key(
	guint taken,
	guint waiting
);

/* The :id route parameter, or 0. */
gint64
axis_web_storage_param_id(GHashTable *params);

/* A form field as an unsigned number; FALSE when missing or malformed. */
gboolean
axis_web_storage_form_u64(
	HtmxRequest *request,
	const gchar *name,
	guint64     *value
);

/* Whether a checkbox or confirmation field says "yes". */
gboolean
axis_web_storage_form_yes(
	HtmxRequest *request,
	const gchar *name
);

/* The HTTP status for a storage error. */
guint
axis_web_storage_error_status(const GError *error);

/* An audit line naming the acting user. */
void
axis_web_storage_audit(
	HtmxRequest *request,
	const gchar *format,
	...
) G_GNUC_PRINTF(2, 3);

/* ── A disk's page, for a disk that is filling up (axis-web-storage-disk.c) ── */

typedef struct _AxisWebStorageDisk AxisWebStorageDisk;

/* What the cards of a volume's page read, for @admin or not: made on the
 * main loop (the modules' switches are read there), read on the page's
 * worker thread. */
AxisWebStorageDisk *
axis_web_storage_disk_new(
	AxisWebStorage *self,
	gboolean        admin
);

void
axis_web_storage_disk_free(AxisWebStorageDisk *disk);

/* The reads, in one transaction under a statement timeout, a fixed number
 * of bounded statements; @roots: the volume's (AxisRootInfo).  A failure is
 * kept in @disk, and the cards say so.  Worker thread. */
void
axis_web_storage_disk_read(
	AxisWebStorage     *self,
	gint64              volume_id,
	GPtrArray          *roots,
	AxisWebStorageDisk *disk
);

/* "Save space on this disk" (id volume-save), for an administrator while
 * conversions are switched on; %NULL otherwise or for a %NULL @disk. */
HtmxNode *
axis_web_storage_disk_save_card(
	const AxisWebStorageDisk *disk,
	const AxisVolumeInfo     *volume,
	GPtrArray                *roots,
	gboolean                  read_only_storage
);

/* "What will add to this disk" (id volume-coming); %NULL for a %NULL
 * @disk. */
HtmxNode *
axis_web_storage_disk_coming_card(
	const AxisWebStorageDisk *disk,
	const AxisVolumeInfo     *volume
);

/* "Largest files on this disk" (id volume-largest); %NULL for a %NULL
 * @disk. */
HtmxNode *
axis_web_storage_disk_largest_card(
	const AxisWebStorageDisk *disk,
	const AxisVolumeInfo     *volume
);

/* ── Pages ──────────────────────────────────────────────────────── */

void
axis_web_storage_register_volume_pages(
	AxisWebStorage *self,
	AxisWeb        *web
);

void
axis_web_storage_register_root_pages(
	AxisWebStorage *self,
	AxisWeb        *web
);

/* The volumes on the dashboard (axis-web-storage-dashboard.c). */
void
axis_web_storage_register_dashboard(
	AxisWebStorage *self,
	AxisWeb        *web
);

G_END_DECLS

#endif /* AXIS_WEB_STORAGE_PRIVATE_H */
