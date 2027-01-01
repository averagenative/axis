/*
 * axis-acquire-search.c - searching for what a module wants and grabbing a
 * release once: the search-and-grab job's work, and an administrator's
 * grab of a listed release
 * SPDX-License-Identifier: AGPL-3.0-or-later
 *
 * One search, for one target:
 *
 *  1. Nothing is asked when it cannot lead anywhere: the module's load()
 *     says it is in flight or not available yet; its profile is unusable,
 *     its destination offline, no download client usable, no indexer
 *     source.  Each of those is the search's outcome (the module's pages say
 *     it).
 *  2. The module's prepare() gives the indexer request and the titles the
 *     names are matched against; every enabled indexer source is asked.
 *  3. Each release name is read (release/axis-release.h) and matched against
 *     those titles: anything but a match to the first is rejected by a
 *     fixed rule.  The identifiers its indexer states on it
 *     (axis_acquire_stated()) rule out a release that is another title, and
 *     settle a name that the first and other titles fit alike.  The
 *     module's judge() then says what the release is for (the episodes it
 *     holds).  The blocklist rejects what failed before.
 *  4. The profile decides every release (quality/axis-quality.h), against
 *     the file on disk it would replace (the want's, or with decide_each the
 *     release's own), and ranks the acceptable ones.
 *  5. Every release is stored with its verdict, reasons and rank.
 *  6. The best acceptable release whose protocol has a usable client is
 *     claimed, fetched and sent (grab_release(), below); a release that
 *     cannot be fetched or that the client refuses is put on the blocklist
 *     and the next is tried, up to AXIS_ACQUIRE_MAX_TRIES.
 *
 * The claim (claim()) is the grab-once rule: in one transaction the owner's
 * row is locked, the module's claim_check() reads what is in flight under
 * that lock, and the grab is written (with the module's own rows, claimed())
 * only when nothing it is for is; the module's unique indexes refuse a
 * second open grab besides.  Only then is the release fetched and sent,
 * outside the transaction (a job holds one connection at a time, and none
 * while it waits on the network).
 */

#include "acquire/axis-acquire-private.h"
#include "plugin/axis-plugin-manager.h"

#include <json-glib/json-glib.h>
#include <string.h>

#include "compat/axis-compat.h"
#include "compat/axis-compat-report.h"
#include "library/axis-library-keep.h"
#include "quality/axis-quality-store.h"

static void
considered_free(AxisAcquireConsidered *c)
{
	axis_release_free(c->parsed);
	g_free(c->match_text);
	g_free(c->name_key);
	g_free(c->note);
	g_free(c->reject_text);
	if (c->data_free != NULL && c->data != NULL)
		c->data_free(c->data);
	axis_quality_verdict_free(c->own_verdict);
	g_free(c);
}

/* A history line written when the search is finished, after its own. */
typedef struct
{
	gchar  *kind;
	gchar  *text;
	gint64  grab_id;
} Deferred;

static void
deferred_free(Deferred *d)
{
	g_free(d->kind);
	g_free(d->text);
	g_free(d);
}

/* Everything one search holds. */
typedef struct
{
	AxisAcquire           *self;
	AxisAcquireWant       *want;
	const gchar           *cause;
	const gchar           *user;
	GCancellable          *cancellable;
	gint64                 now_us;
	gint64                 plugin_later_us;	/* a plugin said "later": search again then; 0 no */
	AxisQualityProfile     profile;
	GPtrArray             *blocklist;	/* AxisAcquireBlockKey */
	GPtrArray             *titles;		/* AxisMetaTitle, borrowed from the want */
	AxisIndexerRequest     request;
	guint                  n_compared;
	GPtrArray             *results;		/* AxisIndexerSearchResult */
	GPtrArray             *considered;	/* AxisAcquireConsidered */
	AxisQualityDecision   *decision;	/* (nullable) one decision for them all */
	guint                  n_accepted;	/* by the profile (blocklisted or not) */
	GString               *how;
	gboolean               how_begun;	/* "Asked ...: " was just written */
	GString               *source_errors;
	guint                  n_sources;
	gboolean               answered;	/* one of them answered now, and not from what it kept of an earlier day */
	AxisAcquireClients     clients;
	gint64                 search_id;
	guint                  first_position;	/* of a list that is extended: the place after its last */
	GPtrArray             *deferred;	/* Deferred */
	gchar                 *phrase_no_match;
	gchar                 *phrase_ambiguous;
	gchar *plugin_words;	/* what request.title points at, when a plugin gave it */
	gint64                 source_later_us;	/* what can be had waits at a direct source until then; 0 no */
} Search;

static void
search_clear(Search *s)
{
	g_free(s->plugin_words);
	axis_acquire_want_free(s->want);
	g_clear_pointer(&s->blocklist, g_ptr_array_unref);
	g_clear_pointer(&s->titles, g_ptr_array_unref);
	g_clear_pointer(&s->results, g_ptr_array_unref);
	g_clear_pointer(&s->considered, g_ptr_array_unref);
	axis_quality_decision_free(s->decision);
	if (s->how != NULL)
		g_string_free(s->how, TRUE);
	if (s->source_errors != NULL)
		g_string_free(s->source_errors, TRUE);
	g_clear_pointer(&s->deferred, g_ptr_array_unref);
	g_free(s->phrase_no_match);
	g_free(s->phrase_ambiguous);
}

static const gchar *
noun(const AxisAcquire *self)
{
	return self->info->noun != NULL ? self->info->noun : "title";
}

/* "film's", "series'" */
static gchar *
possessive(const AxisAcquire *self)
{
	const gchar *n = noun(self);

	return g_strdup_printf("%s%s", n, g_str_has_suffix(n, "s") ? "'" : "'s");
}

/* What the owner's profile is called: "quality profile", or the module's
 * own ("format profile"). */
static const gchar *
profile_noun(const AxisAcquire *self)
{
	return self->info->own != NULL && self->info->own->profile_noun != NULL ? self->info->own->profile_noun :
		"quality profile";
}

/* ── The household's players, for the players preference ────────── */

typedef struct
{
	GPtrArray          *infos;		/* AxisCompatDeviceInfo */
	GPtrArray          *observations;	/* GArray of AxisCompatObservation */
	GArray             *devices;		/* AxisQualityDevice */
	AxisQualityPlayers  players;
} Players;

static void
players_clear(Players *p)
{
	g_clear_pointer(&p->infos, g_ptr_array_unref);
	g_clear_pointer(&p->observations, g_ptr_array_unref);
	g_clear_pointer(&p->devices, g_array_unref);
}

/* As the Quality page reads them (web/axis-web-quality-pages.c): every
 * device seen playing in the look-back window, or pinned. */
static void
players_read(
	AxisAcquire *self,
	Players     *p
){
	g_autoptr(GPtrArray) list = NULL;
	g_autoptr(GError) error = NULL;
	guint i;
	guint k;

	p->infos = g_ptr_array_new_with_free_func((GDestroyNotify)axis_compat_device_info_free);
	p->observations = g_ptr_array_new_with_free_func((GDestroyNotify)g_array_unref);
	p->devices = g_array_new(FALSE, TRUE, sizeof(AxisQualityDevice));
	if (self->compat == NULL || !axis_compat_is_enabled(self->compat))
		return;
	if (!axis_compat_list_devices(self->compat, &list, &error)) {
		g_message("%s: the household's players could not be read: %s", self->info->module, error->message);
		return;
	}
	for (i = 0; i < list->len && i < 64; i++) {
		const AxisCompatDeviceInfo *d = g_ptr_array_index(list, i);
		g_autofree gchar *handle = NULL;
		AxisCompatDeviceInfo *info = NULL;
		AxisQualityDevice device;
		GArray *obs;

		if (d->plays_in_window == 0 && !d->pinned)
			continue;
		handle = axis_compat_handle(d->server_kind, d->client_id);
		if (handle == NULL || !axis_compat_get_device(self->compat, handle, &info, NULL) || info == NULL)
			continue;
		g_ptr_array_add(p->infos, info);
		obs = g_array_new(FALSE, TRUE, sizeof(AxisCompatObservation));
		for (k = 0; info->rows != NULL && k < info->rows->len; k++) {
			const AxisCompatObsRow *row = g_ptr_array_index(info->rows, k);

			g_array_append_val(obs, row->obs);
		}
		g_ptr_array_add(p->observations, obs);
		device.obs = (const AxisCompatObservation *)obs->data;
		device.n_obs = obs->len;
		g_array_append_val(p->devices, device);
	}
}

/* ── Closing and recording a grab ───────────────────────────────── */

static gboolean
close_grab(
	AxisAcquire  *self,
	AxisDbConn   *conn,
	gint64        grab_id,
	const gchar  *reason,
	const gchar  *text,
	gint64        download_id,
	GError      **error
){
	g_autofree gchar *id = axis_acquire_int_text(grab_id);
	g_autofree gchar *download = download_id > 0 ? axis_acquire_int_text(download_id) : NULL;
	g_autofree gchar *cut = axis_acquire_text_cut(text, 1000);
	g_autofree gchar *sql = axis_acquire_sql(self, "UPDATE %G SET closed_at = now(), close_reason = $2,"
		" close_text = $3, download_id = coalesce($4::bigint, download_id) WHERE id = $1::bigint AND closed_at IS NULL");
	const gchar *params[4];

	params[0] = id;
	params[1] = reason;
	params[2] = cut;
	params[3] = download;
	return axis_db_conn_exec(conn, sql, 4, params, NULL, error);
}

/* What grab_release() is given. */
typedef struct
{
	AxisAcquireGrabSpec  spec;
	GPtrArray           *deferred;	/* (nullable) Deferred: a search's own grabs */
	AxisAcquireWant     *want;
	GCancellable        *cancellable;
	AxisAcquireSending  *later;	/* (nullable) claimed before, sent by axis_acquire_send_claimed() */
} GrabSpec;

static void
run_claim_hook(
	AxisAcquire *self,
	gint64       owner_id
){
	AxisAcquireClaimHook hook;
	gpointer data;

	g_mutex_lock(&self->hook_lock);
	hook = self->claim_hook;
	data = self->claim_hook_data;
	g_mutex_unlock(&self->hook_lock);
	if (hook != NULL)
		hook(owner_id, data);
}

static void
run_replace_hook(
	AxisAcquire *self,
	gint64       owner_id
){
	AxisAcquireClaimHook hook;
	gpointer data;

	g_mutex_lock(&self->hook_lock);
	hook = self->replace_hook;
	data = self->replace_hook_data;
	g_mutex_unlock(&self->hook_lock);
	if (hook != NULL)
		hook(owner_id, data);
}

/* THE CLAIM: the in-flight check and the grab's record, in one transaction
 * with the owner's row locked.  *@result is SENT when the claim was written
 * (the caller fetches and sends next). */
static gboolean
claim(
	AxisAcquire            *self,
	const GrabSpec         *g,
	gint64                 *grab_id,
	AxisAcquireGrabResult  *result,
	GError                **error
){
	const AxisAcquireGrabSpec *spec = &g->spec;
	g_autoptr(AxisDbResult) inserted = NULL;
	g_autoptr(GError) local = NULL;
	g_autofree gchar *owner = axis_acquire_int_text(g->want->owner_id);
	g_autofree gchar *search = spec->search_id > 0 ? axis_acquire_int_text(spec->search_id) : NULL;
	g_autofree gchar *candidate = spec->candidate_id > 0 ? axis_acquire_int_text(spec->candidate_id) : NULL;
	g_autofree gchar *source = axis_acquire_int_text(spec->source_id);
	g_autofree gchar *size = spec->size_bytes >= 0 ? axis_acquire_int_text(spec->size_bytes) : NULL;
	g_autofree gchar *indexer_id = axis_acquire_int_text(spec->indexer_id);
	g_autofree gchar *why = axis_acquire_text_cut(spec->why, 2000);
	g_autofree gchar *hash = spec->info_hash != NULL && axis_download_hash_valid(spec->info_hash) ?
		g_strdup(spec->info_hash) : NULL;
	g_autofree gchar *sql = axis_acquire_sql(self, "INSERT INTO %G (%O, search_id, candidate_id, release_name,"
		" protocol, source_id, indexer, indexer_id, size_bytes, quality, name_key, info_hash, why, manual,"
		" grabbed_by, set_aside, replaces_files, numbering_ok, forced, bound) VALUES ($1::bigint, $2::bigint,"
		" $3::bigint, $4, $5, $6::bigint, $7, $8::bigint, $9::bigint, $10, $11, $12, $13, $14::boolean, $15, $16,"
		" coalesce($17::jsonb, '[]'), $18::boolean, coalesce($19::jsonb, '[]'), $20::boolean) RETURNING id");
	const gchar *params[20];
	AxisDbConn *conn;
	gboolean found = FALSE;
	gboolean gone = FALSE;
	gboolean in_flight = FALSE;
	gboolean ok;

	*result = AXIS_ACQUIRE_GRAB_IN_FLIGHT;
	run_claim_hook(self, g->want->owner_id);
	conn = axis_db_pool_acquire(self->pool, error);
	if (conn == NULL)
		return FALSE;
	ok = axis_db_conn_begin(conn, error) && axis_acquire_store_lock(self, conn, g->want->owner_id, &found, error);
	if (ok && !found) {
		*result = AXIS_ACQUIRE_GRAB_GONE;
		goto done;
	}
	ok = ok && self->info->claim_check(self->data, conn, g->want, spec, &gone, &in_flight, error);
	if (ok && gone) {
		*result = AXIS_ACQUIRE_GRAB_GONE;
		goto done;
	}
	if (ok && in_flight) {
		*result = AXIS_ACQUIRE_GRAB_IN_FLIGHT;
		goto done;
	}
	params[0] = owner;
	params[1] = search;
	params[2] = candidate;
	params[3] = spec->name;
	params[4] = axis_download_protocol_to_string(spec->protocol);
	params[5] = source;
	params[6] = spec->indexer;
	params[7] = indexer_id;
	params[8] = size;
	params[9] = spec->quality;
	params[10] = spec->name_key;
	params[11] = hash;
	params[12] = why;
	params[13] = spec->manual ? "true" : "false";
	params[14] = spec->user;
	/* What a person set aside and ticked: only a person's grab has any. */
	params[15] = spec->manual ? spec->set_aside : NULL;
	params[16] = spec->manual ? spec->replaces_files : NULL;
	params[17] = spec->manual && spec->numbering_ok ? "true" : "false";
	/* By force: the fixed rules set aside, and the grab bound to what the
	 * person named. */
	params[18] = spec->manual ? spec->forced : NULL;
	params[19] = spec->manual && spec->bound ? "true" : "false";
	if (ok && !axis_db_conn_exec(conn, sql, 20, params, &inserted, &local)) {
		/* The database's own guard: an open grab exists after all. */
		if (g_error_matches(local, AXIS_DB_ERROR, AXIS_DB_ERROR_UNIQUE_VIOLATION)) {
			*result = AXIS_ACQUIRE_GRAB_IN_FLIGHT;
			goto done;
		}
		g_propagate_error(error, g_steal_pointer(&local));
		ok = FALSE;
	}
	if (ok)
		axis_db_result_get_int64(inserted, 0, 0, grab_id);
	if (ok && self->info->claimed != NULL && !self->info->claimed(self->data, conn, g->want, spec, *grab_id, &local)) {
		/* The module's own guard (an item it is for has an open grab). */
		if (g_error_matches(local, AXIS_DB_ERROR, AXIS_DB_ERROR_UNIQUE_VIOLATION)) {
			*result = AXIS_ACQUIRE_GRAB_IN_FLIGHT;
			*grab_id = 0;
			goto done;
		}
		g_propagate_error(error, g_steal_pointer(&local));
		ok = FALSE;
	}
	if (ok) {
		ok = axis_db_conn_commit(conn, error);
		if (ok)
			*result = AXIS_ACQUIRE_GRAB_SENT;
	}
done:
	axis_db_conn_rollback(conn, NULL);
	axis_db_pool_release(self->pool, conn);
	return ok;
}

/* After the claim: what became of it, in one transaction. */
static const gchar *
quality_label(
	const AxisAcquire *self,
	const gchar       *name
){
	AxisQuality q;

	if (self->info->own != NULL && self->info->own->label != NULL)
		return self->info->own->label(name);
	if (name != NULL && axis_quality_from_name(name, &q))
		return axis_quality_label(q);
	return "unknown quality";
}

/* Whether the grab is closed (or gone) by now, with the owner's row locked. */
static gboolean
closed_meanwhile(
	AxisAcquire  *self,
	AxisDbConn   *conn,
	gint64        owner_id,
	gint64        grab_id,
	gboolean     *closed,
	GError      **error
){
	g_autoptr(AxisDbResult) row = NULL;
	g_autofree gchar *grab = axis_acquire_int_text(grab_id);
	g_autofree gchar *sql = axis_acquire_sql(self, "SELECT 1 FROM %G WHERE id = $1::bigint AND closed_at IS NULL");
	const gchar *params[1];
	gboolean found = FALSE;

	params[0] = grab;
	if (!axis_acquire_store_lock(self, conn, owner_id, &found, error) ||
	    !axis_db_conn_exec(conn, sql, 1, params, &row, error))
		return FALSE;
	*closed = axis_db_result_get_n_rows(row) == 0;
	return TRUE;
}

/* @block: (nullable) the blocklist's reason, when the release goes on it. */
static gboolean
record_outcome(
	AxisAcquire           *self,
	const GrabSpec        *g,
	gint64                 grab_id,
	AxisAcquireGrabResult  result,
	gint64                 download_id,
	const gchar           *hash,
	const gchar           *problem,
	const gchar           *block,
	gboolean               uncertain,
	GError               **error
){
	const AxisAcquireGrabSpec *spec = &g->spec;
	g_autofree gchar *grab = axis_acquire_int_text(grab_id);
	g_autofree gchar *download = download_id > 0 ? axis_acquire_int_text(download_id) : NULL;
	g_autoptr(AxisDownloadInfo) info = NULL;
	g_autofree gchar *size = spec->size_bytes > 0 ? axis_quality_format_size(spec->size_bytes) : NULL;
	g_autofree gchar *text = NULL;
	const gchar *kind;
	AxisDbConn *conn;
	const gchar *params[3];
	gboolean closed = FALSE;
	gboolean ok;

	if (result == AXIS_ACQUIRE_GRAB_SENT && download_id > 0)
		axis_downloads_get(self->downloads, download_id, &info, NULL);
	if (result == AXIS_ACQUIRE_GRAB_SENT) {
		kind = "grabbed";
		text = g_strdup_printf("%s %s (%s%s%s%s%s) and sent it to %s%s.%s%s", spec->manual && spec->forced != NULL ?
			"Grabbed by force" : spec->manual ? "Grabbed by hand" : "Grabbed", spec->name, quality_label(self, spec->quality), size != NULL ? ", " : "", size != NULL ? size : "",
			spec->indexer != NULL ? ", from " : "", spec->indexer != NULL ? spec->indexer : "",
			info != NULL ? info->client_name : "a download client",
			uncertain ? "; whether the client took it is not known yet, and it is not sent again" : "",
			spec->why != NULL ? " " : "", spec->why != NULL ? spec->why : "");
	} else {
		kind = "not_sent";
		text = g_strdup_printf("%s was not sent: %s%s", spec->name, problem != NULL ? problem : "it could not be had",
			block != NULL ? " It is on the blocklist now." : "");
	}
	conn = axis_db_pool_acquire(self->pool, error);
	if (conn == NULL)
		return FALSE;
	ok = axis_db_conn_begin(conn, error);
	if (ok && g->later != NULL)
		ok = closed_meanwhile(self, conn, g->want->owner_id, grab_id, &closed, error);
	if (ok && closed && result == AXIS_ACQUIRE_GRAB_SENT && download_id > 0) {
		/* Given up, or its album's removal, while the client was asked: the
		 * follow-up removes what was sent (retry_removals()). */
		g_autofree gchar *sql = axis_acquire_sql(self, "UPDATE %G SET download_id = $2::bigint, sent_at = now(),"
			" removal = 'pending' WHERE id = $1::bigint AND download_id IS NULL");

		kind = "removal";
		g_free(text);
		text = g_strdup_printf("%s was sent in the moment its grab was closed: Axis asks the client to remove it.",
			spec->name);
		params[0] = grab;
		params[1] = download;
		ok = axis_db_conn_exec(conn, sql, 2, params, NULL, error);
	} else if (result == AXIS_ACQUIRE_GRAB_SENT) {
		g_autofree gchar *sql = axis_acquire_sql(self, "UPDATE %G SET download_id = $2::bigint, sent_at = now(),"
			" info_hash = coalesce($3, info_hash) WHERE id = $1::bigint");

		params[0] = grab;
		params[1] = download;
		params[2] = hash != NULL && axis_download_hash_valid(hash) ? hash : NULL;
		ok = ok && axis_db_conn_exec(conn, sql, 3, params, NULL, error);
		if (ok && !spec->manual && g->want->pace_ids->len > 0) {
			/* A grab starts the pacing over. */
			g_autoptr(GString) rows = g_string_new("{");
			g_autofree gchar *floor = axis_acquire_int_text(axis_acquire_setting_duration(self,
				self->info->setting_floor, 6 * 3600));
			g_autofree gchar *pace_sql = axis_acquire_sql(self, "UPDATE %P SET search_floor_s = $2::integer"
				" WHERE id = ANY ($1::bigint[])");
			const gchar *pace[2];
			guint i;

			for (i = 0; i < g->want->pace_ids->len; i++)
				g_string_append_printf(rows, "%s%" G_GINT64_FORMAT, i > 0 ? "," : "",
					g_array_index(g->want->pace_ids, gint64, i));
			g_string_append_c(rows, '}');
			pace[0] = rows->str;
			pace[1] = floor;
			ok = axis_db_conn_exec(conn, pace_sql, 2, pace, NULL, error);
		}
	} else {
		ok = ok && close_grab(self, conn, grab_id, "not_sent", problem, download_id, error);
		if (ok && block != NULL)
			ok = axis_acquire_store_block(self, conn, g->want->owner_id, spec->name_key,
				hash != NULL ? hash : spec->info_hash, spec->name, spec->indexer, block, problem, grab_id, spec->user,
				error);
	}
	/* A search's own grabs go in the history after the search itself. */
	if (ok && g->deferred != NULL) {
		Deferred *d = g_new0(Deferred, 1);

		d->kind = g_strdup(kind);
		d->text = g_steal_pointer(&text);
		d->grab_id = grab_id;
		g_ptr_array_add(g->deferred, d);
	} else if (ok) {
		ok = self->info->event(self->data, conn, g->want->owner_id, g->want, kind, spec->user, spec->search_id,
			grab_id, text, error);
	}
	ok = ok && axis_db_conn_commit(conn, error);
	axis_db_conn_rollback(conn, NULL);
	axis_db_pool_release(self->pool, conn);
	return ok;
}

static gchar *
sentence(
	const gchar *prefix,
	const gchar *message
){
	return g_strdup_printf("%s%s%s", prefix, message != NULL ? message : "",
		message != NULL && g_str_has_suffix(message, ".") ? "" : ".");
}

/* Hands the claimed release to its client and records what came of it:
 * @fetched (cleared here) and, for a built-in client, @reference.  As
 * grab_release() otherwise. */
static gboolean
send_release(
	AxisAcquire            *self,
	const GrabSpec         *g,
	gint64                  grab_id,
	AxisIndexerFetched     *fetched,
	const gchar            *reference,
	AxisAcquireGrabResult  *result,
	gchar                 **problem,
	GError                **error
);

/**
 * grab_release:
 * @problem: (out) (transfer full): why not, when not sent
 *
 * Claims, fetches and sends one release; or claims it only, for one that the
 * module sends later (CLAIMED).  Returns %FALSE only for a database error or
 * cancellation.
 */
static gboolean
grab_release(
	AxisAcquire            *self,
	const GrabSpec         *g,
	AxisAcquireGrabResult  *result,
	gint64                 *grab_id_out,
	gchar                 **problem,
	GError                **error
){
	const AxisAcquireGrabSpec *spec = &g->spec;
	g_autoptr(GError) failure = NULL;
	AxisIndexerFetched fetched;
	g_autofree gchar *reference = NULL;
	gint64 grab_id = 0;
	const gchar *block = NULL;

	*problem = NULL;
	if (!claim(self, g, &grab_id, result, error))
		return FALSE;
	if (*result != AXIS_ACQUIRE_GRAB_SENT) {
		*problem = *result == AXIS_ACQUIRE_GRAB_GONE ? g_strdup_printf("the %s was removed meanwhile", noun(self)) :
			g->want->refusal != NULL ? g_strdup(g->want->refusal) :
			g_strdup_printf("another grab of the %s is in flight", noun(self));
		return TRUE;
	}
	if (grab_id_out != NULL)
		*grab_id_out = grab_id;
	if (self->info->sends_later != NULL && self->info->sends_later(self->data, spec)) {
		*result = AXIS_ACQUIRE_GRAB_CLAIMED;
		return TRUE;
	}

	memset(&fetched, 0, sizeof(fetched));
	if (spec->protocol == AXIS_DOWNLOAD_DIRECT) {
		g_autofree gchar *why = NULL;
		gboolean expired = FALSE;

		/* The module's own source: nothing is fetched here, the built-in
		 * client does it; it is sent what the module calls the release. */
		if (self->info->sources == NULL || self->info->sources->reference == NULL) {
			why = g_strdup("no direct source is set up for it.");
		} else if (!self->info->sources->reference(self->data, spec->release_id, &reference, &expired, &why, error)) {
			record_outcome(self, g, grab_id, AXIS_ACQUIRE_GRAB_SOURCE_ERROR, 0, NULL, "its source could not be read",
				NULL, FALSE, NULL);
			return FALSE;
		}
		if (reference == NULL) {
			/* Its source's reason (or its search has expired), nothing against
			 * the release: no blocklist. */
			*result = expired ? AXIS_ACQUIRE_GRAB_BAD_RELEASE : AXIS_ACQUIRE_GRAB_SOURCE_ERROR;
			*problem = sentence("", why != NULL ? why : "its source cannot give it now");
			return record_outcome(self, g, grab_id, *result, 0, NULL, *problem, NULL, FALSE, error);
		}
		fetched.protocol = AXIS_DOWNLOAD_DIRECT;
	} else if (!axis_indexers_fetch(self->indexers, spec->release_id, g->cancellable, &fetched, &failure)) {
		if (g_error_matches(failure, AXIS_INDEXER_ERROR, AXIS_INDEXER_ERROR_CANCELLED)) {
			record_outcome(self, g, grab_id, AXIS_ACQUIRE_GRAB_SOURCE_ERROR, 0, NULL, "the search was stopped", NULL,
				FALSE, NULL);
			g_propagate_error(error, g_steal_pointer(&failure));
			return FALSE;
		}
		if (g_error_matches(failure, AXIS_INDEXER_ERROR, AXIS_INDEXER_ERROR_NOT_FOUND)) {
			*result = AXIS_ACQUIRE_GRAB_BAD_RELEASE;
			*problem = g_strdup("its search has expired: search again.");
		} else if (g_error_matches(failure, AXIS_INDEXER_ERROR, AXIS_INDEXER_ERROR_REFUSED) ||
		           g_error_matches(failure, AXIS_INDEXER_ERROR, AXIS_INDEXER_ERROR_TOO_LARGE) ||
		           g_error_matches(failure, AXIS_INDEXER_ERROR, AXIS_INDEXER_ERROR_REDIRECT)) {
			*result = AXIS_ACQUIRE_GRAB_BAD_RELEASE;
			block = "unfetchable";
			*problem = sentence("the indexer would not give it: ", failure->message);
		} else {
			*result = AXIS_ACQUIRE_GRAB_SOURCE_ERROR;
			*problem = sentence("the indexer could not be fetched from: ", failure->message);
		}
		return record_outcome(self, g, grab_id, *result, 0, NULL, *problem, block, FALSE, error);
	}
	return send_release(self, g, grab_id, &fetched, reference, result, problem, error);
}

static gboolean
send_release(
	AxisAcquire            *self,
	const GrabSpec         *g,
	gint64                  grab_id,
	AxisIndexerFetched     *fetched,
	const gchar            *reference,
	AxisAcquireGrabResult  *result,
	gchar                 **problem,
	GError                **error
){
	const AxisAcquireGrabSpec *spec = &g->spec;
	g_autoptr(GError) failure = NULL;
	AxisDownloadRequest request;
	gint64 download_id = 0;
	const gchar *block = NULL;
	gboolean sent;

	memset(&request, 0, sizeof(request));
	if (g->later != NULL) {
		request.client_id = g->later->client_id;
		request.go_on = g->later->go_on;
		request.go_on_data = g->later->go_on_data;
		request.forget_untaken = g->later->hold;
	}
	request.protocol = fetched->protocol;
	request.file = fetched->file;
	request.magnet = fetched->magnet;
	request.address = reference;
	request.release_name = spec->name;
	request.title_id = g->want->title_id;
	request.title_label = g->want->label;
	request.module = self->info->module;
	sent = axis_downloads_add(self->downloads, &request, &download_id, &failure);
	if (g->later != NULL && failure != NULL && failure->domain == AXIS_DOWNLOAD_ERROR)
		g->later->failed = failure->code;
	if (sent || g_error_matches(failure, AXIS_DOWNLOAD_ERROR, AXIS_DOWNLOAD_ERROR_UNCERTAIN)) {
		/* Uncertain counts as sent: the downloads layer settles it, and the
		 * grab stays in flight until it has. */
		gboolean ok = record_outcome(self, g, grab_id, AXIS_ACQUIRE_GRAB_SENT, download_id, fetched->info_hash, NULL,
			NULL, !sent, error);

		axis_indexer_fetched_clear(fetched);
		*result = AXIS_ACQUIRE_GRAB_SENT;
		return ok;
	}
	axis_indexer_fetched_clear(fetched);
	if (g_error_matches(failure, AXIS_DOWNLOAD_ERROR, AXIS_DOWNLOAD_ERROR_CANCELLED)) {
		record_outcome(self, g, grab_id, AXIS_ACQUIRE_GRAB_CLIENT_ERROR, download_id, NULL, "the search was stopped",
			NULL, FALSE, NULL);
		g_propagate_error(error, g_steal_pointer(&failure));
		return FALSE;
	}
	if (g->later != NULL && g->later->hold &&
	    (g_error_matches(failure, AXIS_DOWNLOAD_ERROR, AXIS_DOWNLOAD_ERROR_BUSY) ||
	     g_error_matches(failure, AXIS_DOWNLOAD_ERROR, AXIS_DOWNLOAD_ERROR_BUSY_PART) ||
	     g_error_matches(failure, AXIS_DOWNLOAD_ERROR, AXIS_DOWNLOAD_ERROR_SETUP) ||
	     g_error_matches(failure, AXIS_DOWNLOAD_ERROR, AXIS_DOWNLOAD_ERROR_AUTH))) {
		*result = AXIS_ACQUIRE_GRAB_IN_FLIGHT;
		*problem = sentence("", failure->message);
		return TRUE;
	}
	if (g_error_matches(failure, AXIS_DOWNLOAD_ERROR, AXIS_DOWNLOAD_ERROR_NO_CLIENT)) {
		*result = AXIS_ACQUIRE_GRAB_NO_CLIENT;
		*problem = sentence("no download client takes it: ", failure->message);
	} else if (g_error_matches(failure, AXIS_DOWNLOAD_ERROR, AXIS_DOWNLOAD_ERROR_EXISTS)) {
		*result = AXIS_ACQUIRE_GRAB_BAD_RELEASE;
		*problem = sentence("the client has it in progress already, for something else: ", failure->message);
	} else if (spec->protocol == AXIS_DOWNLOAD_DIRECT && !g_error_matches(failure, AXIS_DOWNLOAD_ERROR,
	           AXIS_DOWNLOAD_ERROR_INVALID)) {
		/* Not a client that failed, and nothing against the release: its
		 * source, or the disk, cannot take it now. */
		*result = AXIS_ACQUIRE_GRAB_SOURCE_ERROR;
		*problem = sentence("", failure->message);
	} else if (g_error_matches(failure, AXIS_DOWNLOAD_ERROR, AXIS_DOWNLOAD_ERROR_INVALID) ||
	           g_error_matches(failure, AXIS_DOWNLOAD_ERROR, AXIS_DOWNLOAD_ERROR_REFUSED)) {
		*result = AXIS_ACQUIRE_GRAB_BAD_RELEASE;
		/* (A caller that holds its claims says itself what that means.) */
		block = g->later != NULL && g->later->hold ? NULL : "refused";
		*problem = sentence("the download client refused it: ", failure->message);
	} else {
		*result = AXIS_ACQUIRE_GRAB_CLIENT_ERROR;
		*problem = sentence("the download client could not take it: ", failure->message);
	}
	return record_outcome(self, g, grab_id, *result, download_id, NULL, *problem, block, FALSE, error);
}

/* ── A claim that is sent later ─────────────────────────────────── */

gboolean
axis_acquire_is_sending(
	AxisAcquire *self,
	gint64       grab_id
){
	gboolean sending;

	g_mutex_lock(&self->hook_lock);
	sending = self->sending != NULL && g_hash_table_contains(self->sending, &grab_id);
	g_mutex_unlock(&self->hook_lock);
	return sending;
}

/* @on: marks @grab_id as being sent now; %FALSE when it is already. */
static gboolean
mark_sending(
	AxisAcquire *self,
	gint64       grab_id,
	gboolean     on
){
	gboolean ok = TRUE;

	g_mutex_lock(&self->hook_lock);
	if (self->sending == NULL)
		self->sending = g_hash_table_new_full(g_int64_hash, g_int64_equal, g_free, NULL);
	if (on)
		ok = g_hash_table_add(self->sending, g_memdup2(&grab_id, sizeof(grab_id)));
	else
		g_hash_table_remove(self->sending, &grab_id);
	g_mutex_unlock(&self->hook_lock);
	return ok;
}

/* The claim @grab_id as it is now, under the owner's lock: *@row its columns
 * when it is still to be sent, %NULL when there is nothing to send (*@result
 * and *@problem say why). */
static gboolean
take_claimed(
	AxisAcquire              *self,
	const AxisAcquireTarget  *target,
	gint64                    grab_id,
	AxisAcquireWant         **want,
	AxisDbResult            **row,
	AxisAcquireGrabResult    *result,
	gchar                   **problem,
	GError                  **error
){
	g_autofree gchar *grab = axis_acquire_int_text(grab_id);
	g_autofree gchar *owner = axis_acquire_int_text(target->owner_id);
	g_autofree gchar *sql = axis_acquire_sql(self, "SELECT g.release_name, g.protocol, coalesce(g.size_bytes, -1),"
		" g.indexer, g.quality, g.name_key, g.info_hash, g.why, g.manual, g.grabbed_by, g.search_id,"
		" g.forced::text, " AXIS_ACQUIRE_US("g.created_at") " FROM %G g WHERE g.id = $1::bigint"
		" AND g.%O = $2::bigint AND g.closed_at IS NULL AND g.download_id IS NULL");
	g_autoptr(AxisDbResult) found_row = NULL;
	AxisAcquireTarget own = *target;
	const gchar *skipped = NULL;
	const gchar *params[2];
	gboolean found = FALSE;
	gint64 claimed_us = 0;
	gint64 download_id = 0;
	AxisDbConn *conn;
	gboolean ok;

	/* (As by hand: what the automatic rules say of the owner now is the
	 * caller's to ask, and the grab itself is in flight.) */
	own.by_hand = TRUE;
	conn = axis_db_pool_acquire(self->pool, error);
	if (conn == NULL)
		return FALSE;
	ok = self->info->load(self->data, conn, &own, want, &skipped, error) && axis_db_conn_begin(conn, error) &&
		axis_acquire_store_lock(self, conn, target->owner_id, &found, error);
	if (ok && (*want == NULL || !found)) {
		*result = AXIS_ACQUIRE_GRAB_GONE;
		*problem = g_strdup_printf("the %s was removed meanwhile", noun(self));
		goto done;
	}
	params[0] = grab;
	params[1] = owner;
	ok = ok && axis_db_conn_exec(conn, sql, 2, params, &found_row, error);
	if (ok && axis_db_result_get_n_rows(found_row) == 0) {
		*result = AXIS_ACQUIRE_GRAB_IN_FLIGHT;
		*problem = g_strdup("the grab is closed or was sent already");
		goto done;
	}
	if (ok)
		axis_db_result_get_int64(found_row, 0, 12, &claimed_us);
	ok = ok && axis_acquire_adopt_sent(self, conn, target->owner_id, grab_id, (*want)->title_id,
		axis_db_result_get_text(found_row, 0, 0), claimed_us, &download_id, error) && axis_db_conn_commit(conn, error);
	if (ok && download_id > 0)
		*result = AXIS_ACQUIRE_GRAB_SENT;
	else if (ok)
		*row = g_steal_pointer(&found_row);
done:
	axis_db_conn_rollback(conn, NULL);
	axis_db_pool_release(self->pool, conn);
	return ok;
}

gboolean
axis_acquire_send_claimed(
	AxisAcquire              *self,
	const AxisAcquireTarget  *target,
	gint64                    grab_id,
	AxisAcquireSending       *sending,
	AxisAcquireGrabResult    *result,
	gchar                   **problem,
	GError                  **error
){
	g_autoptr(AxisAcquireWant) want = NULL;
	g_autoptr(AxisDbResult) row = NULL;
	AxisIndexerFetched fetched;
	GrabSpec g;
	gboolean ok;

	*problem = NULL;
	*result = AXIS_ACQUIRE_GRAB_IN_FLIGHT;
	sending->failed = -1;
	if (!mark_sending(self, grab_id, TRUE)) {
		*problem = g_strdup("it is being sent already");
		return TRUE;
	}
	ok = take_claimed(self, target, grab_id, &want, &row, result, problem, error);
	if (ok && row != NULL && !sending->adopt) {
		const gchar *forced = axis_db_result_get_text(row, 0, 11);

		memset(&g, 0, sizeof(g));
		memset(&fetched, 0, sizeof(fetched));
		g.want = want;
		g.later = sending;
		g.spec.name = axis_db_result_get_text(row, 0, 0);
		axis_download_protocol_from_string(axis_db_result_get_text(row, 0, 1), &g.spec.protocol);
		axis_db_result_get_int64(row, 0, 2, &g.spec.size_bytes);
		g.spec.indexer = axis_db_result_get_text(row, 0, 3);
		g.spec.quality = axis_db_result_get_text(row, 0, 4);
		g.spec.name_key = axis_db_result_get_text(row, 0, 5);
		g.spec.info_hash = axis_db_result_get_text(row, 0, 6);
		g.spec.why = axis_db_result_get_text(row, 0, 7);
		axis_db_result_get_boolean(row, 0, 8, &g.spec.manual);
		g.spec.user = axis_db_result_get_text(row, 0, 9);
		if (!axis_db_result_is_null(row, 0, 10))
			axis_db_result_get_int64(row, 0, 10, &g.spec.search_id);
		g.spec.forced = forced != NULL && strcmp(forced, "[]") != 0 ? forced : NULL;
		fetched.protocol = g.spec.protocol;
		fetched.file = sending->file != NULL ? g_bytes_ref(sending->file) : NULL;
		ok = send_release(self, &g, grab_id, &fetched, NULL, result, problem, error);
	}
	mark_sending(self, grab_id, FALSE);
	return ok;
}

/* ── Reading and deciding ───────────────────────────────────────── */

/*
 * What tells a release found by one request of a search from the same release
 * found by another (the requests are kept apart by the indexer layer, each
 * with its own stored releases): the key by which the layer itself knows one
 * release at several indexers (a torrent's info-hash; a Usenet release's exact
 * name and size), else where it came from, its name and its size.
 */
static gchar *
once_key(
	const AxisIndexerRelease *release,
	gint64                    source_id
){
	gchar *group = axis_indexer_release_group_key(release);
	g_autofree gchar *name = NULL;

	if (group != NULL)
		return group;
	name = axis_acquire_name_key(source_id, release->indexer_id, release->indexer_name, release->name);
	return g_strdup_printf("n|%s|%" G_GINT64_FORMAT, name != NULL ? name : "", release->size_bytes);
}

static void
read_releases(Search *s)
{
	g_autoptr(GHashTable) once = s->results->len > 1 ? g_hash_table_new_full(g_str_hash, g_str_equal, g_free, NULL) :
		NULL;
	g_autofree guint *share = g_new0(guint, MAX(s->results->len, 1));
	guint left = AXIS_INDEXER_MAX_RESULTS;
	guint i;
	guint k;

	/* How many releases of each request are read, of the most a search
	 * considers.  One request: all of them up to that, as always.  Several:
	 * each an equal share first, so that a first request that returns the
	 * most there can be does not leave the others unread, and what the shares
	 * leave over goes to the requests in their order. */
	for (i = 0; i < s->results->len; i++) {
		const AxisIndexerSearchResult *result = g_ptr_array_index(s->results, i);

		share[i] = MIN(result->releases->len, AXIS_INDEXER_MAX_RESULTS / s->results->len);
		left -= share[i];
	}
	for (i = 0; i < s->results->len; i++) {
		const AxisIndexerSearchResult *result = g_ptr_array_index(s->results, i);
		guint more = MIN(result->releases->len - share[i], left);

		share[i] += more;
		left -= more;
	}
	s->n_compared = s->titles->len;
	s->considered = g_ptr_array_new_with_free_func((GDestroyNotify)considered_free);
	for (i = 0; i < s->results->len; i++) {
		const AxisIndexerSearchResult *result = g_ptr_array_index(s->results, i);
		guint taken = 0;

		for (k = 0; k < result->releases->len && taken < share[i] &&
		     s->considered->len < AXIS_INDEXER_MAX_RESULTS; k++) {
			const AxisIndexerRelease *release = g_ptr_array_index(result->releases, k);
			const AxisMetaTitle *const *titles = (const AxisMetaTitle *const *)s->titles->pdata;
			g_autofree gchar *ids_text = NULL;
			AxisAcquireStated stated;
			AxisAcquireConsidered *c;

			/* Several requests (an anime series' search): a release that a
			 * later one returns again is listed once, as the first found it. */
			if (once != NULL) {
				gchar *key = once_key(release, release->source_id != 0 ? release->source_id : result->source_id);
				guint first = GPOINTER_TO_UINT(g_hash_table_lookup(once, key));

				/* (Only what an earlier request found: two results of one
				 * request that look alike are both listed, as they always
				 * were.) */
				if (first != 0 && first != i + 1) {
					g_free(key);
					continue;
				}
				if (first == 0)
					g_hash_table_insert(once, key, GUINT_TO_POINTER(i + 1));
				else
					g_free(key);
			}
			c = g_new0(AxisAcquireConsidered, 1);
			c->release = release;
			/* A merged search's releases each say where they came from. */
			c->source_id = release->source_id != 0 ? release->source_id : result->source_id;
			c->matched = -1;
			if (s->self->info->own != NULL) {
				/* The module's own reader and matcher (books): the stated
				 * identifiers are its to read too. */
				s->self->info->own->read(s->self->data, s->want, s->titles, c);
				goto matched;
			}
			c->parsed = axis_release_parse(release->name);
			c->match = axis_release_match(c->parsed, titles, s->titles->len, &c->matched, &c->match_text);
			/*
			 * The identifiers the indexer states on it.  One that differs from
			 * the title's of its kind: not this title, whatever its name fits.
			 * One that is the title's settles a name that more than one title
			 * fits, the title asked for among them by its name alone (never a
			 * name that matches another title, or none): the name is read
			 * first, and the identifier only breaks the tie.  Neither changes
			 * anything else.  A series' name that is this series alone and
			 * states its year outweighs another one's identifier: indexers
			 * file a new series under an older one of its name.
			 */
			stated = axis_acquire_stated(release, titles, s->titles->len, noun(s->self), &ids_text);
			c->stated = stated;
			if (stated == AXIS_ACQUIRE_STATED_OTHER && c->match == AXIS_RELEASE_MATCH_YES && c->matched == 0 &&
			    titles[0]->kind == AXIS_META_KIND_SERIES && c->parsed != NULL && c->parsed->year > 0 &&
			    c->parsed->year == titles[0]->year) {
				g_autofree gchar *read = c->match_text;

				c->match_text = g_strdup_printf("%s; %s, but its name and year are this series'", read != NULL ?
					read : "it matches this series", ids_text);
			} else if (stated == AXIS_ACQUIRE_STATED_OTHER && (c->match == AXIS_RELEASE_MATCH_AMBIGUOUS ||
			    (c->match == AXIS_RELEASE_MATCH_YES && c->matched == 0))) {
				c->match = AXIS_RELEASE_MATCH_NONE;
				c->matched = -1;
				g_free(c->match_text);
				c->match_text = g_steal_pointer(&ids_text);
			} else if (stated == AXIS_ACQUIRE_STATED_THIS && c->match == AXIS_RELEASE_MATCH_AMBIGUOUS &&
			           axis_release_match(c->parsed, titles, 1, NULL, NULL) != AXIS_RELEASE_MATCH_NONE) {
				g_autofree gchar *read = c->match_text;

				c->match = AXIS_RELEASE_MATCH_YES;
				c->matched = 0;
				c->match_text = g_strdup_printf("%s; %s, and that decided it", read != NULL ? read :
					"more than one title fits", ids_text);
			}
matched:
			/* A match to another title is not what was asked for. */
			if (c->match == AXIS_RELEASE_MATCH_YES && c->matched != 0) {
				g_autofree gchar *said = c->match_text;

				c->match = AXIS_RELEASE_MATCH_NONE;
				c->match_text = g_strdup_printf("it is another %s: it %s", noun(s->self),
					said != NULL ? said : "matches another title");
			} else if (c->match == AXIS_RELEASE_MATCH_YES && s->self->info->judge != NULL) {
				s->self->info->judge(s->self->data, s->want, c);
			} else if (c->match == AXIS_RELEASE_MATCH_NONE && c->matched < 0 && c->stated != AXIS_ACQUIRE_STATED_OTHER &&
			           s->self->info->unmatched != NULL) {
				/* None of the titles by its own reading: the module's own
				 * fixed rule, if it has one (an anime series alone), never for
				 * a release its indexer says is another title. */
				s->self->info->unmatched(s->self->data, s->want, c);
			}
			/* (A module's own source has a key of its own.) */
			if (c->name_key == NULL)
				c->name_key = axis_acquire_name_key(c->source_id, release->indexer_id, release->indexer_name,
					release->name);
			{
				const AxisAcquireBlockKey *block = axis_acquire_blocked_by(s->blocklist, c->name_key,
					release->info_hash);

				c->blocklisted = block != NULL;
				c->block_reason = block != NULL ? block->reason : NULL;
				c->block_by = block != NULL ? block->created_by : NULL;
			}
			g_ptr_array_add(s->considered, c);
			taken++;
		}
	}
}

static void
candidate_input(
	const AxisAcquireConsidered *c,
	AxisQualityCandidate        *input
){
	input->release = c->parsed;
	input->name = c->release->name;
	input->match = c->match;
	input->match_reason = c->match_text;
	input->size_bytes = c->release->size_bytes;
	input->protocol = c->release->protocol;
	input->seeders = c->release->seeders;
	input->published_us = c->release->published_us;
}

/* The accepted best first by the profile's keys (whose last key is the
 * position: equals keep their order). */
static gint
compare_rank(
	gconstpointer a,
	gconstpointer b
){
	const AxisAcquireConsidered *x = *(const AxisAcquireConsidered *const *)a;
	const AxisAcquireConsidered *y = *(const AxisAcquireConsidered *const *)b;

	return axis_quality_keys_compare(&x->verdict->keys, &y->verdict->keys, NULL);
}

/* What every decision about a release shares, whatever the profile: the
 * languages, protocol, retention and Better releases settings, the time, and
 * the household's players (read once, when a profile asks for them). */
typedef struct
{
	gchar                         **languages;
	AxisQualityProtocolPreference   protocol;
	gint                            retention_days;
	gboolean                        upgrades_never;
	gint64                          now_us;
	AxisAcquireKindOrder            order;	/* a module's own decision's (books) */
	Players                         players;
	gboolean                        players_read;
} Around;

static void
around_init(
	AxisAcquire *self,
	gint64       now_us,
	Around      *a
){
	g_autofree gchar *protocol = axis_acquire_setting_string(self, self->info->setting_protocol, "any");

	memset(a, 0, sizeof(*a));
	a->languages = axis_acquire_setting_languages(self);
	a->protocol = g_strcmp0(protocol, "usenet") == 0 ? AXIS_QUALITY_PROTOCOL_USENET :
		g_strcmp0(protocol, "torrent") == 0 ? AXIS_QUALITY_PROTOCOL_TORRENT : AXIS_QUALITY_PROTOCOL_ANY;
	(void)axis_acquire_kind_order_read(protocol, &a->order);
	a->retention_days = (gint)axis_acquire_setting_integer(self, self->info->setting_retention, 0);
	/* With "never" no release is an upgrade over a file on disk: a search
	 * by hand lists them as such, and only Grab this one takes one. */
	a->upgrades_never = axis_library_upgrades_never(self->settings);
	a->now_us = now_us;
}

static void
around_clear(Around *a)
{
	g_strfreev(a->languages);
	players_clear(&a->players);
}

/* The context of one decision under @profile: @title's languages are set
 * here. */
static void
around_context(
	Around                   *a,
	AxisAcquire              *self,
	const AxisQualityProfile *profile,
	AxisQualityTitle         *title,
	const AxisQualityOnDisk  *disk,
	gint64                    wait_since_us,
	AxisQualityContext       *context
){
	title->languages = (const gchar *const *)a->languages;
	memset(context, 0, sizeof(*context));
	context->profile = profile;
	context->title = title;
	context->disk = disk;
	/* The start of the title's wait, for the profile's waits (the module's:
	 * 0 when it does not wait). */
	context->wait_since_us = wait_since_us;
	context->protocol = a->protocol;
	context->retention_days = a->retention_days;
	context->upgrades_never = a->upgrades_never;
	context->now_us = a->now_us;
	if (profile->players > 0 && !a->players_read) {
		players_read(self, &a->players);
		a->players.players.devices = (const AxisQualityDevice *)a->players.devices->data;
		a->players.players.n_devices = a->players.devices->len;
		a->players_read = TRUE;
	}
	if (profile->players > 0 && a->players.devices != NULL && a->players.devices->len > 0) {
		context->players = axis_quality_players_verdict;
		context->players_data = &a->players.players;
	}
}

static void
decide(Search *s)
{
	g_autofree AxisQualityCandidate *input = g_new0(AxisQualityCandidate, MAX(s->considered->len, 1));
	AxisQualityContext context;
	AxisQualityTitle title;
	Around around;
	guint rank = 0;
	guint i;

	around_init(s->self, s->now_us, &around);
	if (s->self->info->own != NULL) {
		g_autoptr(GPtrArray) accepted = g_ptr_array_new();
		AxisAcquireOwnContext own;

		/* The module's own profile decides each release (books); ranked by
		 * the keys it sets, as any. */
		memset(&own, 0, sizeof(own));
		own.order = around.order;
		own.retention_days = around.retention_days;
		own.now_us = s->now_us;
		for (i = 0; i < s->considered->len; i++) {
			AxisAcquireConsidered *c = g_ptr_array_index(s->considered, i);

			c->own_verdict = s->self->info->own->decide(s->self->data, s->want, c, i, &own);
			c->own_verdict->keys.index = i;
			c->verdict = c->own_verdict;
			if (c->verdict->accepted)
				s->n_accepted++;
			c->accepted = c->verdict->accepted && !c->blocklisted && !c->rejected;
			if (c->accepted)
				g_ptr_array_add(accepted, c);
		}
		g_ptr_array_sort(accepted, compare_rank);
		for (i = 0; i < accepted->len; i++)
			((AxisAcquireConsidered *)g_ptr_array_index(accepted, i))->rank = i + 1;
		around_clear(&around);
		return;
	}
	for (i = 0; i < s->considered->len; i++)
		candidate_input(g_ptr_array_index(s->considered, i), &input[i]);
	memset(&title, 0, sizeof(title));
	title.noun = noun(s->self);
	title.runtime_minutes = s->want->runtime_minutes;
	/* With a file in the library a release must be an upgrade over it, by
	 * the same rules its import applies. */
	around_context(&around, s->self, &s->profile, &title, s->want->on_disk ? &s->want->disk : NULL,
		s->want->wait_since_us, &context);
	if (!s->self->info->decide_each) {
		s->decision = axis_quality_decide(&context, input, s->considered->len);
		s->n_accepted = s->decision->n_accepted;
		/* The profile's order, without what is on the blocklist or what the
		 * module does not want. */
		for (i = 0; i < s->considered->len; i++) {
			guint index = s->decision->order[i];
			AxisAcquireConsidered *c = g_ptr_array_index(s->considered, index);

			c->verdict = g_ptr_array_index(s->decision->verdicts, index);
			c->accepted = c->verdict->accepted && !c->blocklisted && !c->rejected;
			if (c->accepted)
				c->rank = ++rank;
		}
	} else {
		g_autoptr(GPtrArray) accepted = g_ptr_array_new();

		/* Each release against its own file on disk and its own runtime. */
		for (i = 0; i < s->considered->len; i++) {
			AxisAcquireConsidered *c = g_ptr_array_index(s->considered, i);
			AxisQualityContext own = context;
			AxisQualityTitle own_title = title;

			own_title.runtime_minutes = c->runtime_minutes;
			own_title.units = c->units;
			if (c->noun != NULL)
				own_title.noun = c->noun;
			own.title = &own_title;
			own.disk = c->disk;
			own.wait_since_us = c->wait_since_us;
			c->own_verdict = axis_quality_decide_one(&own, &input[i]);
			c->own_verdict->keys.index = i;
			c->verdict = c->own_verdict;
			if (c->verdict->accepted)
				s->n_accepted++;
			c->accepted = c->verdict->accepted && !c->blocklisted && !c->rejected;
			if (c->accepted)
				g_ptr_array_add(accepted, c);
		}
		g_ptr_array_sort(accepted, compare_rank);
		for (i = 0; i < accepted->len; i++)
			((AxisAcquireConsidered *)g_ptr_array_index(accepted, i))->rank = i + 1;
	}
	around_clear(&around);
}

static const gchar *
release_quality(
	const AxisAcquire           *self,
	const AxisAcquireConsidered *c
){
	if (self->info->own != NULL)
		return self->info->own->quality(self->data, c);
	return axis_quality_name(c->verdict != NULL ? c->verdict->quality : axis_quality_of_release(c->parsed));
}

static GPtrArray *
reasons_of(
	const Search                *s,
	const AxisAcquireConsidered *c
){
	GPtrArray *reasons = g_ptr_array_new_with_free_func((GDestroyNotify)axis_acquire_reason_free);
	guint i;

	if (c->blocklisted) {
		g_autofree gchar *whose = possessive(s->self);
		g_autofree gchar *why = axis_acquire_block_words(c->block_reason, c->block_by);
		g_autofree gchar *text = g_strdup_printf("It is on this %s blocklist: %s.", whose, why);

		g_ptr_array_add(reasons, axis_acquire_reason_new("blocklist", "blocklisted", text));
	}
	if (c->rejected)
		g_ptr_array_add(reasons, axis_acquire_reason_new("wanted", c->reject_code != NULL ? c->reject_code :
			"not_wanted", c->reject_text != NULL ? c->reject_text : "It is not wanted."));
	for (i = 0; c->verdict != NULL && i < c->verdict->reasons->len; i++) {
		const AxisQualityReason *r = g_ptr_array_index(c->verdict->reasons, i);

		g_ptr_array_add(reasons, axis_acquire_reason_new(r->kind == AXIS_QUALITY_REASON_SAFETY ? "safety" :
			r->kind == AXIS_QUALITY_REASON_UPGRADE ? "upgrade" : "profile", r->code, r->text));
	}
	return reasons;
}

/* ── Storing the search ─────────────────────────────────────────── */

static gboolean
store_search(
	Search      *s,
	AxisDbConn  *conn,
	const gchar *outcome,
	const gchar *outcome_text,
	GError     **error
){
	g_autoptr(AxisDbResult) inserted = NULL;
	g_autofree gchar *owner = axis_acquire_int_text(s->want->owner_id);
	g_autofree gchar *sources = axis_acquire_int_text(s->n_sources);
	g_autofree gchar *found = axis_acquire_int_text(s->considered != NULL ? s->considered->len : 0);
	g_autofree gchar *compared = axis_acquire_int_text(s->n_compared);
	g_autofree gchar *how = s->how != NULL && s->how->len > 0 ? axis_acquire_text_cut(s->how->str, 1000) : NULL;
	g_autofree gchar *text = axis_acquire_text_cut(outcome_text, 2000);
	g_autofree gchar *sql = axis_acquire_sql(s->self, "INSERT INTO %S (%O, cause, requested_by, how, n_sources,"
		" n_found, n_compared, outcome, outcome_text, finished_at) VALUES ($1::bigint, $2, $3, $4, $5::integer,"
		" $6::integer, $7::integer, $8, $9, CASE WHEN $8::text IS NULL THEN NULL ELSE now() END) RETURNING id");
	const gchar *params[9];

	params[0] = owner;
	params[1] = s->cause;
	params[2] = s->user;
	params[3] = how;
	params[4] = sources;
	params[5] = found;
	params[6] = compared;
	params[7] = outcome;
	params[8] = text;
	if (!axis_db_conn_exec(conn, sql, 9, params, &inserted, error))
		return FALSE;
	axis_db_result_get_int64(inserted, 0, 0, &s->search_id);
	if (s->self->info->search_stored != NULL &&
	    !s->self->info->search_stored(s->self->data, conn, s->want, s->search_id, error))
		return FALSE;
	return TRUE;
}

gchar *
axis_acquire_candidates_sql(const gchar *table)
{
	return g_strconcat("INSERT INTO ", table, " (search_id, position, release_id, source_id,"
		" name, protocol, size_bytes, published_at, seeders, indexer, indexer_id, info_hash, name_key, quality, match,"
		" match_text, accepted, safety, blocklisted, rank, score, reasons) SELECT $1::bigint, x.position,"
		" x.release_id, x.source_id, x.name, x.protocol, x.size_bytes, to_timestamp(x.published_us / 1000000.0),"
		" x.seeders, x.indexer, x.indexer_id, x.info_hash, x.name_key, x.quality, x.match, x.match_text, x.accepted,"
		" x.safety, x.blocklisted, x.rank, x.score, x.reasons FROM jsonb_to_recordset($2::jsonb) AS x(position integer,"
		" release_id bigint, source_id bigint, name text, protocol text, size_bytes bigint, published_us bigint,"
		" seeders integer, indexer text, indexer_id bigint, info_hash text, name_key text, quality text, match text,"
		" match_text text, accepted boolean, safety boolean, blocklisted boolean, rank integer, score integer,"
		" reasons jsonb) RETURNING id, position", NULL);
}

static void
member_text(
	JsonBuilder *builder,
	const gchar *name,
	const gchar *value
){
	json_builder_set_member_name(builder, name);
	if (value != NULL)
		json_builder_add_string_value(builder, value);
	else
		json_builder_add_null_value(builder);
}

static void
member_int(
	JsonBuilder *builder,
	const gchar *name,
	gint64       value
){
	json_builder_set_member_name(builder, name);
	json_builder_add_int_value(builder, value);
}

static void
member_bool(
	JsonBuilder *builder,
	const gchar *name,
	gboolean     value
){
	json_builder_set_member_name(builder, name);
	json_builder_add_boolean_value(builder, value);
}

/* The releases @first to @first + @n - 1 of the search, in one statement:
 * each one's row, and its id taken back by its position. */
static gboolean
store_candidate_rows(
	Search      *s,
	AxisDbConn  *conn,
	const gchar *search,
	guint        first,
	guint        n,
	GError     **error
){
	g_autofree gchar *table = axis_acquire_sql(s->self, "%C");
	g_autofree gchar *sql = axis_acquire_candidates_sql(table);
	g_autoptr(JsonBuilder) builder = json_builder_new();
	g_autoptr(JsonNode) root = NULL;
	g_autoptr(AxisDbResult) inserted = NULL;
	g_autofree gchar *rows = NULL;
	const gchar *params[2];
	guint i;

	json_builder_begin_array(builder);
	for (i = 0; i < n; i++) {
		const AxisAcquireConsidered *c = g_ptr_array_index(s->considered, first + i);
		const AxisIndexerRelease *r = c->release;
		g_autoptr(GPtrArray) reasons = reasons_of(s, c);
		g_autofree gchar *json = axis_acquire_reasons_to_json(reasons);
		g_autofree gchar *match_text = axis_acquire_text_cut(c->match_text, 1000);
		g_autofree gchar *indexer = axis_acquire_text_cut(r->indexer_name, 100);
		JsonNode *why = json != NULL ? json_from_string(json, NULL) : NULL;

		json_builder_begin_object(builder);
		member_int(builder, "position", s->first_position + first + i);
		member_int(builder, "release_id", r->id);
		member_int(builder, "source_id", c->source_id);
		member_text(builder, "name", r->name);
		member_text(builder, "protocol", axis_download_protocol_to_string(r->protocol));
		if (r->size_bytes >= 0)
			member_int(builder, "size_bytes", r->size_bytes);
		if (r->published_us > 0)
			member_int(builder, "published_us", r->published_us);
		if (r->seeders >= 0)
			member_int(builder, "seeders", r->seeders);
		member_text(builder, "indexer", indexer);
		member_int(builder, "indexer_id", r->indexer_id);
		member_text(builder, "info_hash", r->info_hash != NULL && axis_download_hash_valid(r->info_hash) ?
			r->info_hash : NULL);
		member_text(builder, "name_key", c->name_key);
		member_text(builder, "quality", release_quality(s->self, c));
		member_text(builder, "match", c->match == AXIS_RELEASE_MATCH_YES ? "match" :
			c->match == AXIS_RELEASE_MATCH_AMBIGUOUS ? "ambiguous" : "none");
		member_text(builder, "match_text", match_text);
		member_bool(builder, "accepted", c->accepted);
		member_bool(builder, "safety", c->verdict != NULL && c->verdict->safety);
		member_bool(builder, "blocklisted", c->blocklisted);
		member_int(builder, "rank", c->rank);
		member_int(builder, "score", c->verdict != NULL ? c->verdict->score : 0);
		/* (The reasons as they are: an array inside the row, not a text.) */
		json_builder_set_member_name(builder, "reasons");
		if (why != NULL)
			json_builder_add_value(builder, why);
		else
			json_builder_add_null_value(builder);
		json_builder_end_object(builder);
	}
	json_builder_end_array(builder);
	root = json_builder_get_root(builder);
	rows = json_to_string(root, FALSE);
	params[0] = search;
	params[1] = rows;
	if (!axis_db_conn_exec(conn, sql, 2, params, &inserted, error))
		return FALSE;
	if (axis_db_result_get_n_rows(inserted) != n) {
		g_set_error(error, G_IO_ERROR, G_IO_ERROR_FAILED, "%u releases were to be stored and %u were",
			n, axis_db_result_get_n_rows(inserted));
		return FALSE;
	}
	for (i = 0; i < n; i++) {
		gint64 id = 0;
		gint64 position = -1;

		axis_db_result_get_int64(inserted, i, 0, &id);
		axis_db_result_get_int64(inserted, i, 1, &position);
		position -= s->first_position;
		if (position < (gint64)first || position >= (gint64)first + n) {
			g_set_error_literal(error, G_IO_ERROR, G_IO_ERROR_FAILED,
				"a stored release came back with a position that was not sent");
			return FALSE;
		}
		((AxisAcquireConsidered *)g_ptr_array_index(s->considered, (guint)position))->candidate_id = id;
	}
	return TRUE;
}

/*
 * The releases a search considered, stored AXIS_ACQUIRE_CANDIDATES_A_STATEMENT
 * rows a statement (one INSERT a row was a round trip a release, and took
 * several times as long for a thousand releases), in the search's
 * transaction.  A row that cannot be stored fails its statement and with it
 * the transaction, as a single row's INSERT did.
 */
static gboolean
store_candidates(
	Search      *s,
	AxisDbConn  *conn,
	GError     **error
){
	g_autofree gchar *search = axis_acquire_int_text(s->search_id);
	g_autofree gchar *count_sql = axis_acquire_sql(s->self, "UPDATE %S SET n_accepted = $2::integer"
		" WHERE id = $1::bigint");
	guint accepted = 0;
	guint i;

	for (i = 0; i < s->considered->len; i += AXIS_ACQUIRE_CANDIDATES_A_STATEMENT) {
		if (!store_candidate_rows(s, conn, search, i, MIN(s->considered->len - i,
		        (guint)AXIS_ACQUIRE_CANDIDATES_A_STATEMENT), error))
			return FALSE;
	}
	for (i = 0; i < s->considered->len; i++) {
		if (((const AxisAcquireConsidered *)g_ptr_array_index(s->considered, i))->accepted)
			accepted++;
	}
	if (s->considered->len > 0 && s->self->info->candidates_stored != NULL &&
	    !s->self->info->candidates_stored(s->self->data, conn, s->want, s->search_id, s->considered, error))
		return FALSE;
	{
		g_autofree gchar *n = axis_acquire_int_text(accepted);
		const gchar *params[2];

		params[0] = search;
		params[1] = n;
		if (!axis_db_conn_exec(conn, count_sql, 2, params, NULL, error))
			return FALSE;
	}
	return TRUE;
}

/* The rows of the want that wait for the profile, each with the next step of
 * its wait still ahead (AxisAcquireWait, since_us the step's moment). */
static GArray *
wait_steps(const Search *s)
{
	GArray *steps = g_array_new(FALSE, FALSE, sizeof(AxisAcquireWait));
	AxisQualityWaits waits;
	guint i;

	if (s->want != NULL && (s->plugin_later_us > 0 || s->source_later_us > 0) && s->want->pace_ids != NULL) {
		for (i = 0; i < s->want->pace_ids->len; i++) {
			AxisAcquireWait step;

			step.id = g_array_index(s->want->pace_ids, gint64, i);
			step.since_us = s->plugin_later_us > 0 ? s->plugin_later_us : s->source_later_us;
			g_array_append_val(steps, step);
		}
		return steps;
	}
	if (s->want == NULL || s->want->waits == NULL || !s->want->profile_usable)
		return steps;
	axis_quality_waits_of(&s->profile, &waits);
	if (!axis_quality_waits_any(&waits))
		return steps;
	for (i = 0; i < s->want->waits->len; i++) {
		const AxisAcquireWait *wait = &g_array_index(s->want->waits, AxisAcquireWait, i);
		AxisAcquireWait step;

		step.id = wait->id;
		step.since_us = axis_quality_waits_next(&waits, wait->since_us, s->now_us);
		if (step.since_us > 0)
			g_array_append_val(steps, step);
	}
	return steps;
}

/* The search's end: its outcome, the notes of its candidates, the pacing
 * and the history, in one transaction. */
static gboolean
finish_search(
	Search      *s,
	const gchar *outcome,
	const gchar *outcome_text,
	gint64       grab_id,
	GError     **error
){
	g_autofree gchar *search = axis_acquire_int_text(s->search_id);
	g_autofree gchar *text = axis_acquire_text_cut(outcome_text, 2000);
	g_autofree gchar *finish_sql = axis_acquire_sql(s->self, "UPDATE %S SET finished_at = now(), outcome = $2,"
		" outcome_text = $3 WHERE id = $1::bigint");
	g_autofree gchar *note_sql = axis_acquire_sql(s->self, "UPDATE %C SET note = $2 WHERE id = $1::bigint");
	AxisDbConn *conn = axis_db_pool_acquire(s->self->pool, error);
	const gchar *params[3];
	gboolean ok;
	guint i;

	if (conn == NULL)
		return FALSE;
	ok = axis_db_conn_begin(conn, error);
	if (ok && s->search_id == 0) {
		ok = store_search(s, conn, outcome, text, error);
	} else if (ok) {
		params[0] = search;
		params[1] = outcome;
		params[2] = text;
		ok = axis_db_conn_exec(conn, finish_sql, 3, params, NULL, error);
	}
	for (i = 0; ok && s->considered != NULL && i < s->considered->len; i++) {
		const AxisAcquireConsidered *c = g_ptr_array_index(s->considered, i);
		g_autofree gchar *id = NULL;
		g_autofree gchar *note = NULL;

		if (c->note == NULL || c->candidate_id == 0)
			continue;
		id = axis_acquire_int_text(c->candidate_id);
		note = axis_acquire_text_cut(c->note, 1000);
		params[0] = id;
		params[1] = note;
		ok = axis_db_conn_exec(conn, note_sql, 2, params, NULL, error);
	}
	/* A person's look moves no schedule.  A row that waits for the
	 * profile is searched again no later than the next step of its wait. */
	if (g_strcmp0(s->cause, "list") != 0) {
		g_autoptr(GArray) steps = wait_steps(s);

		ok = ok && (g_strcmp0(s->cause, "arrived") == 0 ?
			axis_acquire_pace_arrived(s->self, conn, s->want->pace_ids, steps, outcome, error) :
			axis_acquire_pace_steps(s->self, conn, s->want->pace_ids, steps, outcome, error));
	}
	ok = ok && axis_acquire_eventf(s->self, conn, s->want->owner_id, s->want, "searched", s->user, s->search_id, grab_id,
		error, "%s%s%s%s", g_strcmp0(s->cause, "scheduled") == 0 ? "Scheduled search. " :
		g_strcmp0(s->cause, "retry") == 0 ? "Search for the next best. " : g_strcmp0(s->cause, "added") == 0 ?
		"Search on adding. " : g_strcmp0(s->cause, "profile") == 0 ? "Search after the quality profile changed. " :
		g_strcmp0(s->cause, "list") == 0 ? "Manual search. " :
		g_strcmp0(s->cause, "arrived") == 0 ? "Search after a source's list came. " :
		"", s->how != NULL && s->how->len > 0 ? s->how->str : "",
		s->how != NULL && s->how->len > 0 ? ". " : "", text != NULL ? text : outcome);
	for (i = 0; ok && s->deferred != NULL && i < s->deferred->len; i++) {
		const Deferred *d = g_ptr_array_index(s->deferred, i);

		ok = s->self->info->event(s->self->data, conn, s->want->owner_id, s->want, d->kind, s->user, s->search_id,
			d->grab_id, d->text, error);
	}
	ok = ok && axis_db_conn_commit(conn, error);
	axis_db_conn_rollback(conn, NULL);
	axis_db_pool_release(s->self->pool, conn);
	return ok;
}

/* ── Summaries ──────────────────────────────────────────────────── */

static const gchar *
code_phrase(
	const Search *s,
	const gchar  *code
){
	static const struct
	{
		const gchar *code;
		const gchar *phrase;
	} phrases[] = {
		{ "no_title", "no readable title" },
		{ "sample", "a sample" },
		{ "password", "password-protected" },
		{ "archive", "an archive" },
		{ "executable", "a program" },
		{ "post_subject", "one part of a Usenet post" },
		{ "unwanted", "a recording or pre-release copy" },
		{ "not_allowed", "a quality the profile does not allow" },
		{ "unknown_quality", "unknown quality" },
		{ "too_large", "too large" },
		{ "too_small", "too small" },
		{ "over_limit", "over the size limit" },
		{ "rule_require", "without what the profile requires" },
		{ "rule_reject", "with what the profile rejects" },
		{ "language", "not in a wanted language" },
		{ "retention", "older than the Usenet retention" },
		{ "wait", "taken only after the profile's wait" },
		{ "profile_invalid", "an unusable profile" },
		{ "upgrades_off", "not wanted over the file on disk" },
		{ "upgrades_never", "not wanted over the file on disk" },
		{ "cutoff", "not wanted over the file on disk" },
		{ "not_better", "not better than the file on disk" },
		{ "blocklisted", "on the blocklist" },
		/* A book's (add-books-module). */
		{ "book_format", "a format the profile does not take" },
		{ "book_no_format", "no format stated" },
		{ "book_pack", "a pack of several books" },
		{ "book_summary", "a summary" },
		{ "book_study", "a study guide" },
		{ "book_audio", "an audio release" },
		{ "book_category", "not in a book category" },
		{ "book_refused_word", "with a word the profile refuses" },
		{ AXIS_ACQUIRE_REASON_SOURCE_WAITS, "at a direct source that cannot give it now" },
		{ NULL, NULL }
	};
	guint i;

	if (g_strcmp0(code, "no_match") == 0)
		return s->phrase_no_match;
	if (g_strcmp0(code, "ambiguous") == 0)
		return s->phrase_ambiguous;
	if (s->clients.judged_source && g_strcmp0(code, AXIS_ACQUIRE_REASON_SOURCE_WAITS) == 0)
		return "held back while a better format is asked for";
	for (i = 0; code != NULL && phrases[i].code != NULL; i++) {
		if (strcmp(phrases[i].code, code) == 0)
			return phrases[i].phrase;
	}
	return "other reasons";
}

/* After "No release was found.": that results were left out for their
 * addresses, when any were, and where to see why ("" when none were). */
static const gchar *
off_origin_note(const Search *s)
{
	guint i;

	for (i = 0; s->results != NULL && i < s->results->len; i++) {
		const AxisIndexerSearchResult *result = g_ptr_array_index(s->results, i);

		if (result->n_off_origin > 0)
			return " Results were left out because they named a download address that is not their indexer's own: "
				"test the indexer under Indexers to see why.";
	}
	return "";
}

/* "not this film (3), too large (2)": the first reason of each rejected one. */
static gchar *
rejection_summary(const Search *s)
{
	g_autoptr(GHashTable) counts = g_hash_table_new(g_str_hash, g_str_equal);
	g_autoptr(GPtrArray) order = g_ptr_array_new();
	g_autoptr(GString) text = g_string_new(NULL);
	guint i;

	for (i = 0; i < s->considered->len; i++) {
		const AxisAcquireConsidered *c = g_ptr_array_index(s->considered, i);
		const gchar *phrase;
		guint n;

		if (c->accepted)
			continue;
		if (c->blocklisted)
			phrase = code_phrase(s, "blocklisted");
		else if (c->reject_phrase != NULL && (c->rejected || c->match != AXIS_RELEASE_MATCH_YES))
			phrase = c->reject_phrase;
		else if (c->rejected)
			phrase = "not wanted";
		else if (c->verdict != NULL && c->verdict->reasons->len > 0)
			phrase = code_phrase(s, ((const AxisQualityReason *)g_ptr_array_index(c->verdict->reasons, 0))->code);
		else
			phrase = code_phrase(s, NULL);
		n = GPOINTER_TO_UINT(g_hash_table_lookup(counts, phrase));
		if (n == 0)
			g_ptr_array_add(order, (gpointer)phrase);
		g_hash_table_insert(counts, (gpointer)phrase, GUINT_TO_POINTER(n + 1));
	}
	for (i = 0; i < order->len; i++)
		g_string_append_printf(text, "%s%s (%u)", i > 0 ? ", " : "", (const gchar *)g_ptr_array_index(order, i),
			GPOINTER_TO_UINT(g_hash_table_lookup(counts, g_ptr_array_index(order, i))));
	return g_string_free(g_steal_pointer(&text), FALSE);
}

/* Whether some release was rejected for the profile's wait and nothing
 * else (not on the blocklist, nor left by the module): how many, and the
 * earliest moment one of them is accepted from.  With @code another reason's
 * (a direct source that cannot give it now). */
static gboolean
waiting_for(
	const Search *s,
	const gchar  *code,
	guint        *n,
	gint64       *until
){
	guint i;
	guint k;

	*n = 0;
	*until = 0;
	for (i = 0; i < s->considered->len; i++) {
		const AxisAcquireConsidered *c = g_ptr_array_index(s->considered, i);
		gboolean only = c->verdict != NULL && !c->accepted && !c->blocklisted && !c->rejected &&
			c->verdict->wait_until_us > 0 && c->verdict->reasons->len > 0;

		for (k = 0; only && k < c->verdict->reasons->len; k++) {
			const AxisQualityReason *r = g_ptr_array_index(c->verdict->reasons, k);

			only = g_strcmp0(r->code, code) == 0;
		}
		if (!only)
			continue;
		(*n)++;
		if (*until == 0 || c->verdict->wait_until_us < *until)
			*until = c->verdict->wait_until_us;
	}
	return *n > 0;
}

static gboolean
waiting_only(
	const Search *s,
	guint        *n,
	gint64       *until
){
	return waiting_for(s, "wait", n, until);
}

/*
 * Whether @c is a release of something else than what was searched for, of
 * which nothing was judged: one the module left as holding no more than a
 * part of what the search is for (@elsewhere: other episodes on a search of
 * an episode, single episodes on a search of a season or of the series), or
 * another title by its name that its indexer does not say is this one.
 * Never a release on the blocklist, one the profile
 * accepts or waits for, one that is only not certainly this title (a person
 * may tell that it is, and grab it by force), one whose name fits this title
 * by itself (its indexer's identifier said otherwise, and indexers
 * mislabel), nor one the module refused for anything else (numbered for no
 * episode of the series' data, several seasons, holding an episode not
 * wanted or in flight, downloaded before, a plugin's refusal...): those keep
 * the outcome a search had before.
 */
static gboolean
elsewhere(
	const Search                *s,
	const AxisAcquireConsidered *c
){
	const AxisQualityReason *first;

	if (c->accepted || c->blocklisted || c->verdict == NULL)
		return FALSE;
	if (c->rejected)
		return c->elsewhere;
	if (c->match != AXIS_RELEASE_MATCH_NONE || c->reject_phrase != NULL || c->stated == AXIS_ACQUIRE_STATED_THIS ||
	    c->verdict->reasons->len == 0)
		return FALSE;
	first = g_ptr_array_index(c->verdict->reasons, 0);
	/* (A name the module reads itself is never taken for something else.) */
	if (g_strcmp0(first->code, "no_match") != 0 || c->parsed == NULL)
		return FALSE;
	return axis_release_match(c->parsed, (const AxisMetaTitle *const *)s->titles->pdata, 1, NULL, NULL) ==
		AXIS_RELEASE_MATCH_NONE;
}

/* Whether every release the search considered is of something else
 * (elsewhere()): nothing of what was searched for was found, and the profile
 * judged nothing. */
static gboolean
all_elsewhere(const Search *s)
{
	guint i;

	for (i = 0; i < s->considered->len; i++) {
		if (!elsewhere(s, g_ptr_array_index(s->considered, i)))
			return FALSE;
	}
	return s->considered->len > 0;
}

/* ── The search ─────────────────────────────────────────────────── */

static gboolean
skip(
	AxisAcquire              *self,
	const AxisAcquireWant    *want,
	const gchar              *cause,
	const gchar              *user,
	const gchar              *why,
	AxisAcquireSearchReport  *report,
	GError                  **error
){
	AxisDbConn *conn;
	gboolean ok;

	report->skipped = why;
	/* Asked for by a person, on adding or by a new profile: the history says
	 * why nothing came of it. */
	if (g_strcmp0(cause, "manual") != 0 && g_strcmp0(cause, "added") != 0 && g_strcmp0(cause, "profile") != 0 &&
	    g_strcmp0(cause, "list") != 0) {
		/* A scheduled search that is refused waits the floor: it must not come
		 * due again at the next run, first in line. */
		if (g_strcmp0(cause, "scheduled") != 0 || want->pace_ids == NULL || want->pace_ids->len == 0)
			return TRUE;
		conn = axis_db_pool_acquire(self->pool, error);
		if (conn == NULL)
			return FALSE;
		ok = axis_acquire_pace(self, conn, want->pace_ids, "skipped", error);
		axis_db_pool_release(self->pool, conn);
		return ok;
	}
	conn = axis_db_pool_acquire(self->pool, error);
	if (conn == NULL)
		return FALSE;
	ok = axis_acquire_eventf(self, conn, want->owner_id, want, "skipped", user, 0, 0, error, "Not searched for: %s.",
		why);
	axis_db_pool_release(self->pool, conn);
	return ok;
}

/* The searches' summary for the history: "Prowlarr by IMDb identifier". */
static void
note_how(
	Search                      *s,
	const AxisIndexerSearchPart *part
){
	if (s->how->len > 0 && !s->how_begun)
		g_string_append(s->how, "; ");
	s->how_begun = FALSE;
	g_string_append_printf(s->how, "%s by %s%s%s: %u %s", part->name, axis_indexer_mode_label(part->mode),
		part->fell_back ? " (the identifier found nothing)" : "", part->cached ? ", from a search a moment ago" : "",
		part->n_releases, part->n_releases == 1 ? "release" : "releases");
}

/* The same for an indexer that had nothing for this kind of search and was
 * not asked: "EZTV not asked, it has no movies". */
static void
note_not_asked(
	Search                      *s,
	const AxisIndexerSearchPart *part
){
	if (s->how->len > 0 && !s->how_begun)
		g_string_append(s->how, "; ");
	s->how_begun = FALSE;
	g_string_append_printf(s->how, "%s not asked, %s", part->name, part->not_asked);
}

/* With several requests, each one's share of the summary begins with what
 * was asked: "Asked by season 6 episode 12: ...". */
static void
note_asked(
	Search      *s,
	const gchar *label
){
	g_string_append_printf(s->how, "%sAsked %s: ", s->how->len > 0 ? ". " : "", label);
	s->how_begun = TRUE;
}

/*
 * One more request of the search (an anime series': the words of its name and
 * an absolute number, or its name in the anime category), made as the first
 * is: every enabled indexer, each within its own limits and holds, the answer
 * kept and reused as any search's.  What it cannot be asked of costs the
 * search nothing: the first request's answer stands.
 */
static gboolean
ask_more(
	Search                *s,
	const AxisAcquireAsk  *ask,
	GError               **error
){
	AxisIndexerRequest request = ask->request;
	AxisIndexerSearchResult *result = NULL;
	g_autoptr(GError) local = NULL;
	guint i;

	request.automatic = s->request.automatic;
	note_asked(s, ask->label);
	if (!axis_indexers_search(s->self->indexers, 0, &request, s->cancellable, &result, &local)) {
		if (g_error_matches(local, AXIS_INDEXER_ERROR, AXIS_INDEXER_ERROR_CANCELLED)) {
			g_propagate_error(error, g_steal_pointer(&local));
			return FALSE;
		}
		s->how_begun = FALSE;
		if (g_error_matches(local, AXIS_INDEXER_ERROR, AXIS_INDEXER_ERROR_INVALID)) {
			/* (One indexer alone, which takes no words: it says so itself.) */
			g_string_append(s->how, "not asked, no indexer here can be searched by these words");
		} else {
			g_string_append(s->how, "no indexer answered");
			if (strstr(s->source_errors->str, local->message) == NULL)
				g_string_append_printf(s->source_errors, "%s%s", s->source_errors->len > 0 ? "; " : "", local->message);
		}
		return TRUE;
	}
	for (i = 0; result->parts != NULL && i < result->parts->len; i++) {
		const AxisIndexerSearchPart *part = g_ptr_array_index(result->parts, i);

		if (part->asked && part->problem == NULL) {
			note_how(s, part);
		} else if (part->not_asked != NULL) {
			note_not_asked(s, part);
		} else if (part->problem != NULL) {
			g_autofree gchar *said = g_strdup_printf("%s: %s", part->name, part->problem);

			if (strstr(s->source_errors->str, said) == NULL)
				g_string_append_printf(s->source_errors, "%s%s", s->source_errors->len > 0 ? "; " : "", said);
		}
	}
	if (s->how_begun) {
		s->how_begun = FALSE;
		g_string_append(s->how, "no indexer answered");
	}
	g_ptr_array_add(s->results, result);
	return TRUE;
}

/* The words that are searched for, where a plugin has better ones.  They
 * live as long as the search; identifiers are left as they are. */
static void
ask_for_words(Search *s)
{
	g_auto(AxisPluginDecision) decision = { 0 };
	const gchar *words;

	if (s->request.title == NULL || !axis_plugin_has_hook("search.query"))
		return;
	axis_plugin_ask("search.query", &decision, "title", s->want->label, "title_kind", noun(s->self), "query", s->request.title,
		NULL);
	words = decision.set != NULL ? g_hash_table_lookup(decision.set, "query") : NULL;
	if (words == NULL || *words == '\0' || strlen(words) > 200 || strpbrk(words, "\r\n") != NULL)
		return;
	g_free(s->plugin_words);
	s->plugin_words = g_strdup(words);
	s->request.title = s->plugin_words;
}

/* Asks a source that is told what the indexers have: their releases are read
 * and judged for it, and again afterwards, with what its answer changed. */
static gboolean
ask_judged_source(
	Search                   *s,
	AxisIndexerSearchResult **result,
	GError                  **error
){
	g_autoptr(GPtrArray) takeable = g_ptr_array_new();
	AxisAcquireSourceAsk ask;
	gboolean ok;
	guint i;

	read_releases(s);
	decide(s);
	for (i = 0; i < s->considered->len; i++) {
		AxisAcquireConsidered *c = g_ptr_array_index(s->considered, i);

		if (c->accepted && axis_acquire_clients_take(&s->clients, c->release->protocol))
			g_ptr_array_add(takeable, c);
	}
	memset(&ask, 0, sizeof(ask));
	ask.request = &s->request;
	ask.cause = s->cause;
	ask.user = s->user;
	ask.takeable = takeable;
	ok = s->self->info->sources->search_judged(s->self->data, s->want, &ask, s->cancellable, result, error);
	g_clear_pointer(&s->considered, g_ptr_array_unref);
	s->n_accepted = 0;
	return ok;
}

/*
 * The module's own sources of releases (a book's direct sources), after the
 * indexers: with none on, nothing is asked and the search is as it is
 * without them.  What each found is read as one more answer.
 */
static gboolean
ask_own_sources(
	Search  *s,
	GError **error
){
	AxisIndexerSearchResult *result = NULL;
	gboolean answered = FALSE;
	gboolean later = FALSE;
	gboolean judged = s->clients.judged_source;
	const gchar *what = judged ? "" : ", a direct source";
	guint i;

	if (s->self->info->sources == NULL || (!s->clients.direct && !judged))
		return TRUE;
	if (judged ? !ask_judged_source(s, &result, error) :
	    !s->self->info->sources->search(s->self->data, s->want, &s->request, s->cancellable, &result, error))
		return FALSE;
	for (i = 0; result->parts != NULL && i < result->parts->len; i++) {
		const AxisIndexerSearchPart *part = g_ptr_array_index(result->parts, i);

		/* (A source that only steps in for the indexers is no source of this
		 * search while it is not asked.) */
		if (!judged || part->not_asked == NULL)
			s->n_sources++;
		if (part->asked && part->problem == NULL) {
			g_string_append_printf(s->how, "%s%s%s%s: %u %s", s->how->len > 0 ? "; " : "", part->name, what,
				part->cached ? ", from a search a moment ago" : part->kept ? ", from an answer that was kept" : "",
				part->n_releases, part->n_releases == 1 ? "release" : "releases");
			answered = TRUE;
			s->answered = s->answered || !part->kept;
			/* (What was kept is read, and it is asked anew.) */
			if (part->later) {
				g_string_append_printf(s->how, "; %s" AXIS_ACQUIRE_ANSWERS_LATER, part->name);
				later = TRUE;
			}
		} else if (part->not_asked != NULL) {
			g_string_append_printf(s->how, "%s%s not asked, %s", s->how->len > 0 ? "; " : "", part->name,
				part->not_asked);
			later = later || part->later;
		} else if (part->problem != NULL) {
			g_string_append_printf(s->source_errors, "%s%s: %s", s->source_errors->len > 0 ? "; " : "", part->name,
				part->problem);
		} else if (part->later) {
			g_string_append_printf(s->how, "%s%s%s", s->how->len > 0 ? "; " : "", part->name, judged ?
				AXIS_ACQUIRE_ANSWERS_LATER : ", a direct source that answers later");
			later = TRUE;
		}
	}
	/* One that answers later is an answer without releases when nothing else
	 * was there to ask.  When something was, and failed, the search has failed:
	 * that says nothing of what is searched for. */
	if (later && s->results->len == 0 && s->source_errors->len == 0)
		answered = TRUE;
	/* (One that was not asked, or did not answer, is no answer: a search that
	 * nothing answered is not "nothing found".) */
	if (answered)
		g_ptr_array_add(s->results, result);
	else
		axis_indexer_search_result_free(result);
	return TRUE;
}

/* Every enabled indexer and source at once (the layer asks them each within
 * its own limits and merges what they found); an automatic search leaves
 * out an indexer near its daily allowance. */
static gboolean
ask_indexers(
	Search  *s,
	GError **error
){
	AxisIndexerSearchResult *result = NULL;
	g_autoptr(GError) local = NULL;
	gboolean more;
	guint i;

	ask_for_words(s);
	s->results = g_ptr_array_new_with_free_func((GDestroyNotify)axis_indexer_search_result_free);
	s->how = g_string_new(NULL);
	s->source_errors = g_string_new(NULL);
	/* A person's search (Search now, a manual search) asks every indexer. */
	s->request.automatic = g_strcmp0(s->cause, "manual") != 0 && g_strcmp0(s->cause, "list") != 0;
	more = s->want->asks != NULL && s->want->asks->len > 0;
	if (s->want->ask_label != NULL)
		note_asked(s, s->want->ask_label);
	if (!axis_indexers_search(s->self->indexers, 0, &s->request, s->cancellable, &result, &local)) {
		g_autoptr(GPtrArray) sources = NULL;

		if (s->how_begun) {
			s->how_begun = FALSE;
			g_string_append(s->how, "no indexer answered");
		}
		if (g_error_matches(local, AXIS_INDEXER_ERROR, AXIS_INDEXER_ERROR_CANCELLED)) {
			g_propagate_error(error, g_steal_pointer(&local));
			return FALSE;
		}
		if (g_error_matches(local, AXIS_INDEXER_ERROR, AXIS_INDEXER_ERROR_NO_SOURCE))
			return TRUE;
		/* None answered: how many were there, and what they said. */
		if (!axis_indexers_list_sources(s->self->indexers, &sources, error))
			return FALSE;
		for (i = 0; i < sources->len; i++) {
			const AxisIndexerSourceInfo *source = g_ptr_array_index(sources, i);

			if (source->enabled)
				s->n_sources++;
		}
		s->n_sources = MAX(s->n_sources, 1);
		g_string_append(s->source_errors, local->message);
		return TRUE;
	}
	for (i = 0; result->parts != NULL && i < result->parts->len; i++) {
		const AxisIndexerSearchPart *part = g_ptr_array_index(result->parts, i);

		s->n_sources++;
		if (part->asked && part->problem == NULL)
			note_how(s, part);
		else if (part->not_asked != NULL)
			note_not_asked(s, part);
		else if (part->problem != NULL)
			g_string_append_printf(s->source_errors, "%s%s: %s", s->source_errors->len > 0 ? "; " : "", part->name,
				part->problem);
	}
	if (s->how_begun) {
		s->how_begun = FALSE;
		g_string_append(s->how, "no indexer answered");
	}
	g_ptr_array_add(s->results, result);
	s->answered = TRUE;
	/* What else the module asks for (none, for every search but an anime
	 * series'): after the first request, and only when it could be made. */
	for (i = 0; more && i < s->want->asks->len; i++) {
		if (g_cancellable_set_error_if_cancelled(s->cancellable, error))
			return FALSE;
		if (!ask_more(s, g_ptr_array_index(s->want->asks, i), error))
			return FALSE;
	}
	return TRUE;
}

static gchar *
why_chosen(
	const Search                *s,
	const AxisAcquireConsidered *best,
	guint                        n_accepted
){
	const AxisAcquireConsidered *next = NULL;
	g_autofree gchar *versus = NULL;
	g_autofree gchar *matches = g_strdup_printf("it matches the %s", noun(s->self));
	guint i;

	for (i = 0; i < s->considered->len && next == NULL; i++) {
		const AxisAcquireConsidered *c = g_ptr_array_index(s->considered, i);

		if (c->accepted && c->rank == best->rank + 1)
			next = c;
	}
	if (next == NULL)
		return g_strdup_printf("It is the one acceptable release of %u found; %s.", s->considered->len,
			best->match_text != NULL ? best->match_text : matches);
	versus = s->self->info->own != NULL ? s->self->info->own->versus(s->self->data, best, next) :
		axis_quality_explain_rank(&s->profile, best->verdict, next->verdict);
	return g_strdup_printf("Ranked %u of %u acceptable, above the next for %s; %s.", best->rank, n_accepted, versus,
		best->match_text != NULL ? best->match_text : matches);
}

static gint
compare_order(
	gconstpointer a,
	gconstpointer b
){
	const AxisAcquireConsidered *x = *(const AxisAcquireConsidered *const *)a;
	const AxisAcquireConsidered *y = *(const AxisAcquireConsidered *const *)b;

	return x->rank < y->rank ? -1 : x->rank > y->rank;
}

/* What plugins say of sending this release (no connection is held); %TRUE
 * when one of them is against it or wants it later. */
static gboolean
plugin_holds_back(
	AxisAcquire           *self,
	const AxisAcquireWant *want,
	const GrabSpec        *g,
	gchar                **text,
	gint64                *later_s
){
	g_auto(AxisPluginDecision) decision = { 0 };
	g_autofree gchar *size = NULL;
	g_autofree gchar *item = NULL;

	if (!axis_plugin_has_hook("grab.before"))
		return FALSE;
	size = axis_acquire_int_text(MAX(g->spec.size_bytes, 0));
	item = axis_acquire_int_text(want->owner_id);
	axis_plugin_ask("grab.before", &decision, "title", want->label, "title_kind", noun(self), "item_id", item, "release",
		g->spec.name, "quality", g->spec.quality, "size_bytes", size, "indexer", g->spec.indexer, "protocol",
		axis_download_protocol_to_string(g->spec.protocol), "manual", g->spec.manual ? "true" : "false", "user", g->spec.user,
		NULL);
	if (decision.verdict == AXIS_PLUGIN_ALLOW)
		return FALSE;
	*text = g_strdup_printf("the plugin %s says %s: %s", decision.name, decision.verdict == AXIS_PLUGIN_DELAY ? "later" : "no",
		decision.reason);
	if (later_s != NULL)
		*later_s = decision.verdict == AXIS_PLUGIN_DELAY ? MAX(decision.delay_s, 1) : 0;
	return TRUE;
}

/* Whether a plugin's rank may order @x and @y: the same quality in the same
 * tier of the profile (for a film one follows from the other; a book's
 * format is its tier), and both or neither a torrent with no seeders (the
 * last resort stays last). */
static gboolean
same_run(
	const AxisAcquireConsidered *x,
	const AxisAcquireConsidered *y
){
	return x->verdict->quality == y->verdict->quality && x->verdict->keys.tier == y->verdict->keys.tier &&
		x->verdict->keys.last_resort == y->verdict->keys.last_resort;
}

static gint
compare_preferred(
	gconstpointer a,
	gconstpointer b
){
	const AxisAcquireConsidered *x = *(AxisAcquireConsidered *const *)a;
	const AxisAcquireConsidered *y = *(AxisAcquireConsidered *const *)b;
	gboolean same = same_run(x, y);

	/* A plugin's preference, between two of the same quality only (and
	 * never a torrent with no seeders over one that is not). */
	if (same && x->plugin_rank != y->plugin_rank)
		return x->plugin_rank > y->plugin_rank ? -1 : 1;
	return x->rank < y->rank ? -1 : x->rank > y->rank;
}

/* Plugins see what Axis itself would take: they refuse some of it, or prefer
 * some, and never get what Axis refused. */
static void
ask_plugins(Search *s)
{
	g_autoptr(GPtrArray) accepted = NULL;
	gboolean preferred = FALSE;
	guint i;

	if (!axis_plugin_has_hook("release.judge"))
		return;
	accepted = g_ptr_array_new();
	for (i = 0; i < s->considered->len; i++) {
		AxisAcquireConsidered *c = g_ptr_array_index(s->considered, i);
		g_auto(AxisPluginDecision) decision = { 0 };
		g_autofree gchar *size = NULL;
		g_autofree gchar *age = NULL;
		g_autofree gchar *seeders = NULL;
		const gchar *rank;

		if (!c->accepted || g_cancellable_is_cancelled(s->cancellable))
			continue;
		size = c->release->size_bytes > 0 ? axis_acquire_int_text(c->release->size_bytes) : NULL;
		age = c->release->published_us > 0 ? axis_acquire_int_text(MAX((s->now_us - c->release->published_us) /
			(G_GINT64_CONSTANT(86400) * G_USEC_PER_SEC), 0)) : NULL;
		seeders = c->release->seeders >= 0 ? axis_acquire_int_text(c->release->seeders) : NULL;
		axis_plugin_ask("release.judge", &decision, "title", s->want->label, "title_kind", noun(s->self), "release",
			c->release->name, "size_bytes", size, "age_days", age, "indexer", c->release->indexer_name, "protocol",
			axis_download_protocol_to_string(c->release->protocol), "group", c->parsed != NULL ? c->parsed->group : NULL,
			"seeders", seeders, "quality", release_quality(s->self, c), NULL);
		if (decision.verdict == AXIS_PLUGIN_DENY) {
			c->rejected = TRUE;
			c->reject_code = "plugin";
			g_free(c->reject_text);
			c->reject_text = g_strdup_printf("The plugin %s refuses it: %s", decision.name, decision.reason);
			c->reject_phrase = "refused by a plugin";
			c->accepted = FALSE;
			c->rank = 0;
			continue;
		}
		rank = decision.set != NULL ? g_hash_table_lookup(decision.set, "rank") : NULL;
		if (rank != NULL) {
			c->plugin_rank = (gint)CLAMP(g_ascii_strtoll(rank, NULL, 10), -1000, 1000);
			preferred = preferred || c->plugin_rank != 0;
		}
		g_ptr_array_add(accepted, c);
	}
	g_ptr_array_sort(accepted, compare_order);
	if (preferred) {
		guint from;
		guint to;

		/* Runs of one quality, each put in order: the ranks of different
		 * qualities are never compared by it, so the order stays whole.  A
		 * torrent with no seeders is a run of its own, so it stays last. */
		for (from = 0; from < accepted->len; from = to) {
			const AxisAcquireConsidered *first = g_ptr_array_index(accepted, from);

			for (to = from + 1; to < accepted->len; to++) {
				if (!same_run(g_ptr_array_index(accepted, to), first))
					break;
			}
			qsort(accepted->pdata + from, to - from, sizeof(gpointer), compare_preferred);
		}
	}
	for (i = 0; i < accepted->len; i++)
		((AxisAcquireConsidered *)g_ptr_array_index(accepted, i))->rank = i + 1;
}

/* Tries the acceptable releases best first.  Sets *@outcome (static) and
 * *@text. */
static gboolean
try_grabs(
	Search        *s,
	const gchar  **outcome,
	gchar        **text,
	gint64        *grab_id,
	guint         *tries,
	GError       **error
){
	g_autoptr(GPtrArray) order = g_ptr_array_new();
	g_autoptr(GString) failures = g_string_new(NULL);
	gboolean no_client = FALSE;
	g_autofree gchar *plugin_text = NULL;
	guint i;

	for (i = 0; i < s->considered->len; i++) {
		AxisAcquireConsidered *c = g_ptr_array_index(s->considered, i);

		if (c->accepted)
			g_ptr_array_add(order, c);
	}
	/* By rank (stable: ranks are distinct). */
	g_ptr_array_sort(order, compare_order);
	for (i = 0; i < order->len; i++) {
		AxisAcquireConsidered *c = g_ptr_array_index(order, i);
		g_autofree gchar *why = NULL;
		g_autofree gchar *problem = NULL;
		GrabSpec g;
		AxisAcquireGrabResult result = AXIS_ACQUIRE_GRAB_SOURCE_ERROR;

		if (!axis_acquire_clients_take(&s->clients, c->release->protocol)) {
			c->note = g_strdup_printf("Passed over: no usable download client takes %s releases.",
				axis_download_protocol_label(c->release->protocol));
			no_client = TRUE;
			continue;
		}
		if (*tries >= AXIS_ACQUIRE_MAX_TRIES) {
			c->note = g_strdup("Not tried: the search stopped after too many releases that could not be had.");
			continue;
		}
		if (g_cancellable_set_error_if_cancelled(s->cancellable, error))
			return FALSE;
		{
			g_autofree gchar *held = NULL;

			memset(&g, 0, sizeof(g));
			g.spec.name = c->release->name;
			g.spec.protocol = c->release->protocol;
			g.spec.size_bytes = c->release->size_bytes;
			g.spec.indexer = c->release->indexer_name;
			g.spec.quality = release_quality(s->self, c);
			g.spec.user = s->user;
			gint64 later_s = 0;

			if (plugin_holds_back(s->self, s->want, &g, &held, &later_s)) {
				c->note = g_strdup_printf("Not grabbed: %s", held);
				g_free(plugin_text);
				plugin_text = g_steal_pointer(&held);
				/* "Later" is not "no": a release ranked below this one is
				 * not taken in its place, since Axis never upgrades. */
				if (later_s > 0) {
					s->plugin_later_us = s->now_us + later_s * G_USEC_PER_SEC;
					break;
				}
				continue;
			}
		}
		(*tries)++;
		why = why_chosen(s, c, s->n_accepted);
		memset(&g, 0, sizeof(g));
		g.deferred = s->deferred;
		g.want = s->want;
		g.cancellable = s->cancellable;
		g.spec.considered = c;
		g.spec.search_id = s->search_id;
		g.spec.candidate_id = c->candidate_id;
		g.spec.release_id = c->release->id;
		g.spec.source_id = c->source_id;
		g.spec.name = c->release->name;
		g.spec.protocol = c->release->protocol;
		g.spec.size_bytes = c->release->size_bytes;
		g.spec.indexer = c->release->indexer_name;
		g.spec.indexer_id = c->release->indexer_id;
		g.spec.quality = release_quality(s->self, c);
		g.spec.name_key = c->name_key;
		g.spec.info_hash = c->release->info_hash;
		g.spec.why = why;
		g.spec.manual = FALSE;
		g.spec.user = s->user;
		if (!grab_release(s->self, &g, &result, grab_id, &problem, error))
			return FALSE;
		switch (result) {
		case AXIS_ACQUIRE_GRAB_SENT:
			c->note = g_strdup("Grabbed.");
			*outcome = "grabbed";
			if (c->rank == 1 && order->len == 1)
				*text = g_strdup_printf("Grabbed %s, the one acceptable release of %u found.", c->release->name,
					s->considered->len);
			else
				*text = g_strdup_printf("Grabbed %s, ranked %u of %u acceptable releases of %u found.",
					c->release->name, c->rank, order->len, s->considered->len);
			return TRUE;
		case AXIS_ACQUIRE_GRAB_CLAIMED:
			c->note = g_strdup("Grabbed: it is sent when its turn comes.");
			*outcome = "grabbed";
			*text = g_strdup_printf("Grabbed %s, ranked %u of %u acceptable releases of %u found. It is sent when its "
				"turn comes.", c->release->name, c->rank, order->len, s->considered->len);
			return TRUE;
		case AXIS_ACQUIRE_GRAB_IN_FLIGHT:
		case AXIS_ACQUIRE_GRAB_GONE:
			c->note = g_strdup_printf("Not grabbed: %s.", problem);
			*outcome = "in_flight";
			*text = g_strdup_printf("Nothing was grabbed: %s.", problem);
			return TRUE;
		case AXIS_ACQUIRE_GRAB_NO_CLIENT:
			c->note = g_strdup_printf("Not sent: %s", problem);
			if (c->release->protocol == AXIS_DOWNLOAD_USENET)
				s->clients.usenet = FALSE;
			else if (c->release->protocol == AXIS_DOWNLOAD_TORRENT)
				s->clients.torrent = FALSE;
			else if (c->release->protocol == AXIS_DOWNLOAD_SOULSEEK)
				s->clients.soulseek = FALSE;
			else
				s->clients.direct = FALSE;
			no_client = TRUE;
			break;
		case AXIS_ACQUIRE_GRAB_BAD_RELEASE:
			c->note = g_strdup_printf("Not sent: %s", problem);
			g_string_append_printf(failures, "%s%s: %s", failures->len > 0 ? "; " : "", c->release->name, problem);
			break;
		case AXIS_ACQUIRE_GRAB_CLIENT_ERROR:
			c->note = g_strdup_printf("Not sent: %s", problem);
			*outcome = "client_error";
			*text = g_strdup_printf("%s was not sent: %s Nothing else is tried until the client works again.",
				c->release->name, problem);
			return TRUE;
		default:
			c->note = g_strdup_printf("Not sent: %s", problem);
			*outcome = "indexer_error";
			*text = g_strdup_printf("%s could not be fetched: %s", c->release->name, problem);
			return TRUE;
		}
	}
	if (s->plugin_later_us > 0) {
		/* Waits as for the profile: no person is needed, and it is searched
		 * again when the plugin said (no sooner than an hour). */
		*outcome = "waiting";
		*text = g_strdup_printf("Nothing was grabbed yet: %s", plugin_text);
	} else if (*tries == 0 && plugin_text != NULL) {
		*outcome = "none_acceptable";
		*text = g_strdup_printf("Nothing was grabbed: %s", plugin_text);
	} else if (*tries > 0) {
		guint held = 0;
		gint64 until = 0;

		if (waiting_only(s, &held, &until)) {
			/* A later step of the wait will accept a release it holds
			 * back: the title waits, whatever failed above it. */
			g_autofree gchar *day = axis_quality_day_text(until);

			*outcome = "waiting";
			*text = g_strdup_printf("Every acceptable release that was tried could not be had (%s). %u %s held "
				"back by the profile %s, which waits for a better quality first: from %s %s accepted, if nothing "
				"better comes.", failures->str, held, held == 1 ? "release is" : "releases are", s->want->profile_name,
				day, held == 1 ? "it is" : "the first of them is");
		} else {
			*outcome = "exhausted";
			*text = g_strdup_printf("Every acceptable release that was tried could not be had (%s).%s", failures->str,
				no_client ? " The others are of a kind no usable download client takes." : "");
		}
	} else {
		gboolean torrents = FALSE;
		gboolean usenet = FALSE;
		gboolean soulseek = FALSE;
		g_autofree gchar *kinds = NULL;

		for (i = 0; i < order->len; i++) {
			const AxisAcquireConsidered *c = g_ptr_array_index(order, i);

			if (c->release->protocol == AXIS_DOWNLOAD_TORRENT)
				torrents = TRUE;
			else if (c->release->protocol == AXIS_DOWNLOAD_USENET)
				usenet = TRUE;
			else if (c->release->protocol == AXIS_DOWNLOAD_SOULSEEK)
				soulseek = TRUE;
		}
		kinds = g_strdup_printf("%s%s%s", torrents && usenet ? "torrents or Usenet" : torrents ? "torrents" : usenet ?
			"Usenet" : soulseek ? "" : "its kind of release", soulseek && (torrents || usenet) ? " or " : "",
			soulseek ? "Soulseek" : "");
		*outcome = "no_client";
		*text = g_strdup_printf("%u acceptable %s found, but no usable download client takes %s: set up or switch "
			"on a client for %s. Nothing was sent.", order->len, order->len == 1 ? "release was" : "releases were",
			order->len == 1 ? "it" : "them", kinds);
	}
	return TRUE;
}

static gchar *
listed_text(
	const AxisAcquireWant *want,
	guint                  n,
	guint                  acceptable
){
	return g_strdup_printf("%u %s found, %u acceptable under the profile %s. Nothing is grabbed by itself: "
		"an administrator chooses one.", n, n == 1 ? "release was" : "releases were", acceptable, want->profile_name);
}

gboolean
axis_acquire_run_search(
	AxisAcquire              *self,
	const AxisAcquireTarget  *target,
	const gchar              *cause,
	const gchar              *user,
	GCancellable             *cancellable,
	AxisAcquireSearchReport  *report_out,
	GError                  **error
){
	Search s;
	AxisAcquireSearchReport report;
	AxisAcquireTarget own = *target;
	g_autoptr(GError) local = NULL;
	g_autofree gchar *text = NULL;
	g_autofree gchar *summary = NULL;
	g_autofree gchar *problem = NULL;
	g_autoptr(AxisVolumeInfo) volume = NULL;
	const gchar *outcome = NULL;
	const gchar *skipped = NULL;
	AxisDbConn *conn;
	gint64 grab_id = 0;
	gboolean ok = TRUE;
	gboolean list = g_strcmp0(cause, "list") == 0;
	guint blocked_accepted = 0;
	guint waiting = 0;
	gint64 until = 0;
	guint i;

	/* A manual search is a person's look: whatever is wanted now. */
	if (list)
		own.by_hand = TRUE;
	target = &own;
	memset(&s, 0, sizeof(s));
	memset(&report, 0, sizeof(report));
	s.self = self;
	s.cause = cause;
	s.user = user;
	s.cancellable = cancellable;
	s.now_us = g_get_real_time();
	s.deferred = g_ptr_array_new_with_free_func((GDestroyNotify)deferred_free);
	s.phrase_no_match = g_strdup_printf("not this %s", noun(self));
	s.phrase_ambiguous = g_strdup_printf("not certainly this %s", noun(self));

	/* 1. What can be decided without asking anyone. */
	conn = axis_db_pool_acquire(self->pool, error);
	if (conn == NULL) {
		search_clear(&s);
		return FALSE;
	}
	ok = self->info->load(self->data, conn, target, &s.want, &skipped, error);
	if (ok && s.want != NULL)
		ok = axis_acquire_store_block_keys(self, conn, s.want->owner_id, &s.blocklist, error) &&
			(self->info->read_disk == NULL || self->info->read_disk(self->data, conn, s.want, error));
	/* (A module that decides its releases itself read its own profile in
	 * load().) */
	if (ok && s.want != NULL && s.want->profile_usable && self->info->own == NULL &&
	    !axis_quality_store_load(conn, s.want->profile_id, &s.profile, &local))
		s.want->profile_usable = FALSE;
	/* The decision and the steps of a wait are read on the database's clock,
	 * the one the schedules are written by (see axis_acquire_schedule_clock()):
	 * a daemon's clock that differs would hold a release the database counts as
	 * released, or lift a step the database has not reached.  When it cannot be
	 * read, the daemon's stands. */
	if (ok) {
		g_autoptr(AxisDbResult) clock = NULL;
		g_autoptr(GError) clock_error = NULL;

		if (axis_db_conn_exec(conn, "SELECT (extract(epoch FROM now()) * 1000000)::bigint", 0, NULL, &clock,
		        &clock_error) && axis_db_result_get_n_rows(clock) > 0)
			s.now_us = g_ascii_strtoll(axis_db_result_get_text(clock, 0, 0), NULL, 10);
	}
	axis_db_pool_release(self->pool, conn);
	if (!ok)
		goto out;
	if (s.want != NULL)
		report.profile_id = s.want->profile_id;
	if (s.want == NULL) {
		report.skipped = skipped != NULL ? skipped : "it was removed";
		goto out;
	}
	if (skipped != NULL) {
		ok = skip(self, s.want, cause, user, skipped, &report, error);
		goto out;
	}
	if (!s.want->profile_usable) {
		outcome = "profile_unusable";
		text = g_strdup_printf("Its %s, %s, cannot be used: %s", profile_noun(self), s.want->profile_name,
			local != NULL ? local->message : "its definition does not validate.");
		goto finish;
	}
	if (s.want->root_id == 0) {
		outcome = "root_offline";
		text = g_strdup("It has no destination root (the one it had was removed): nothing was searched for or "
			"sent. Choose another on its page.");
		goto finish;
	}
	/* The storage's own view of the volume is the freshest. */
	volume = axis_storage_get_volume(self->storage, s.want->volume_id);
	if (volume == NULL || !axis_volume_state_is_usable(volume->state)) {
		outcome = "root_offline";
		text = g_strdup_printf("Its destination, %s, is on %s, which is not online: nothing was searched for or "
			"sent.", s.want->root_name != NULL ? s.want->root_name : "its root",
			volume != NULL ? volume->name : s.want->volume_name != NULL ? s.want->volume_name : "a volume");
		goto finish;
	}
	if (!axis_acquire_read_clients(self, &s.clients, error)) {
		ok = FALSE;
		goto out;
	}
	if (!s.clients.usenet && !s.clients.torrent && !s.clients.direct && !s.clients.soulseek) {
		outcome = "no_client";
		text = g_strdup("No download client is set up and switched on (or every one refused its secret, or cannot take "
			"Axis's downloads as it is set up): nothing was searched for or sent. Add one, or see what it says, under "
			"Download clients.");
		goto finish;
	}

	/* 2. The record of what is wanted, and every title of its name. */
	axis_indexer_request_init(&s.request, AXIS_INDEXER_QUERY_FILM);
	if (!self->info->prepare(self->data, s.want, cancellable, &s.request, &s.titles, &problem, error)) {
		ok = FALSE;
		goto out;
	}
	if (problem != NULL || s.titles == NULL || s.titles->len == 0) {
		outcome = "metadata_missing";
		text = g_steal_pointer(&problem);
		if (text == NULL)
			text = g_strdup("Its record could not be read from the metadata store.");
		goto finish;
	}
	if (g_cancellable_set_error_if_cancelled(cancellable, error)) {
		ok = FALSE;
		goto out;
	}

	/* 3. The indexers. */
	if (!ask_indexers(&s, error) || !ask_own_sources(&s, error)) {
		ok = FALSE;
		goto out;
	}
	if (s.n_sources == 0) {
		outcome = "no_indexer";
		text = g_strdup("No indexer is set up and switched on: nothing was searched for. Add one under "
			"Indexers.");
		goto finish;
	}
	if (s.results->len == 0) {
		outcome = "indexer_error";
		text = g_strdup_printf("The indexers could not be searched: %s.", s.source_errors->str);
		goto finish;
	}
	report.answered = TRUE;

	/* 4. Read, match, judge, blocklist, decide, rank. */
	read_releases(&s);
	decide(&s);
	ask_plugins(&s);
	for (i = 0; i < s.considered->len; i++) {
		const AxisAcquireConsidered *c = g_ptr_array_index(s.considered, i);

		if ((c->blocklisted || c->rejected) && c->verdict->accepted)
			blocked_accepted++;
	}

	/* 5. Every release, with its verdict. */
	conn = axis_db_pool_acquire(self->pool, error);
	if (conn == NULL) {
		ok = FALSE;
		goto out;
	}
	ok = axis_db_conn_begin(conn, error) && store_search(&s, conn, NULL, NULL, error) &&
		store_candidates(&s, conn, error) && axis_db_conn_commit(conn, error);
	axis_db_conn_rollback(conn, NULL);
	axis_db_pool_release(self->pool, conn);
	if (!ok)
		goto out;
	report.search_id = s.search_id;

	/* 6. The best that can be had; a manual search stops here, and a person
	 * chooses. */
	if (list) {
		guint acceptable = 0;

		for (i = 0; i < s.considered->len; i++)
			acceptable += ((const AxisAcquireConsidered *)g_ptr_array_index(s.considered, i))->accepted ? 1 : 0;
		outcome = "listed";
		if (s.considered->len == 0)
			text = g_strdup_printf("No release was found.%s A manual search grabs nothing by itself.",
				off_origin_note(&s));
		else
			text = listed_text(s.want, s.considered->len, acceptable);
	} else if (s.considered->len == 0) {
		outcome = "nothing_found";
		text = g_strdup_printf("No release was found.%s", off_origin_note(&s));
	} else if (s.n_accepted - MIN(blocked_accepted, s.n_accepted) == 0 && all_elsewhere(&s)) {
		/* Only releases of something else (an indexer that answers a search
		 * by an identifier with every episode of the series, an episode that
		 * aired today): nothing of it was found, and the profile rejected
		 * nothing.  It is searched again as any search that found nothing. */
		summary = rejection_summary(&s);
		outcome = "nothing_found";
		text = g_strdup_printf("No release of it was found.%s The indexers answered with %u %s of something else: "
			"%s.", off_origin_note(&s), s.considered->len, s.considered->len == 1 ? "release" : "releases", summary);
	} else if (s.n_accepted - MIN(blocked_accepted, s.n_accepted) == 0) {
		guint blocked = 0;
		guint by_person = 0;

		for (i = 0; i < s.considered->len; i++) {
			const AxisAcquireConsidered *c = g_ptr_array_index(s.considered, i);

			if (c->blocklisted && c->verdict->accepted) {
				blocked++;
				if (g_strcmp0(c->block_reason, AXIS_ACQUIRE_BLOCK_PERSON) == 0)
					by_person++;
			}
		}
		summary = rejection_summary(&s);
		if (s.clients.judged_source && waiting_for(&s, AXIS_ACQUIRE_REASON_SOURCE_WAITS, &waiting, &until)) {
			/* Accepted, and held back while the module's source is asked for
			 * better: the module searches again when it answers. */
			g_autoptr(GDateTime) when = g_date_time_new_from_unix_utc(until / G_USEC_PER_SEC);
			g_autofree gchar *at = when != NULL ? g_date_time_format(when, "%H:%M UTC") : g_strdup("later");

			outcome = "waiting";
			text = g_strdup_printf("%u %s found, and none is taken yet: a source that answers later is asked for a "
				"preferred format first. Without one by %s, the best of the %u %s held back is taken. Of the %u found: "
				"%s.", s.considered->len, s.considered->len == 1 ? "release was" : "releases were", at, waiting,
				waiting == 1 ? "release" : "releases", s.considered->len, summary);
		} else if (waiting_only(&s, &waiting, &until)) {
			/* A release the profile takes once its wait is over, and none it
			 * takes now: the title waits, and nothing needs a person.  This
			 * outranks the blocklist: a later step settles a title whatever
			 * failed above it. */
			g_autofree gchar *day = axis_quality_day_text(until);
			g_autofree gchar *held = waiting == 1 ? g_strdup("the release it holds back is") :
				g_strdup_printf("the first of the %u releases it holds back is", waiting);
			g_autofree gchar *failed = blocked > 0 ? g_strdup_printf(" %u acceptable %s on its blocklist.", blocked,
				blocked == 1 ? "release is" : "releases are") : g_strdup("");

			outcome = "waiting";
			text = g_strdup_printf("%u %s found, and none is taken yet: the profile %s waits for a better quality "
				"first. From %s %s accepted, if nothing better comes.%s Of the %u found: %s.", s.considered->len,
				s.considered->len == 1 ? "release was" : "releases were", s.want->profile_name, day, held, failed,
				s.considered->len, summary);
		} else if (waiting_for(&s, AXIS_ACQUIRE_REASON_SOURCE_WAITS, &waiting, &until)) {
			/* What the profile accepts is at a direct source that cannot give
			 * it now: the title waits, and is searched for again then. */
			g_autoptr(GDateTime) when = g_date_time_new_from_unix_utc(until / G_USEC_PER_SEC);
			g_autofree gchar *at = when != NULL ? g_date_time_format(when, "%Y-%m-%d %H:%M UTC") : g_strdup("later");

			s.source_later_us = until;
			outcome = "waiting";
			text = g_strdup_printf("%u %s found, and what the profile %s accepts is at a direct source that cannot give "
				"it now (%u %s): it is searched for again from %s. Of the %u found: %s.", s.considered->len,
				s.considered->len == 1 ? "release was" : "releases were", s.want->profile_name, waiting,
				waiting == 1 ? "release" : "releases", at, s.considered->len, summary);
		} else if (blocked > 0 && by_person > 0) {
			/* Not all of them failed: a person put some there. */
			outcome = "exhausted";
			text = g_strdup_printf("Every acceptable release is on its blocklist: %u %s, %u of them put there by a "
				"person. Of the %u found: %s. Take a release off the blocklist, or wait for new releases.", blocked,
				blocked == 1 ? "is" : "are", by_person, s.considered->len, summary);
		} else if (blocked > 0) {
			outcome = "exhausted";
			text = g_strdup_printf("Every acceptable release has failed before: %u %s on its blocklist. Of the %u "
				"found: %s. Clear the blocklist, or wait for new releases.", blocked, blocked == 1 ? "is" : "are",
				s.considered->len, summary);
		} else if (s.want->on_disk && s.decision != NULL) {
			/* In the library already: nothing found is wanted over it. */
			outcome = "none_acceptable";
			text = g_strdup_printf("%u %s found, and with the profile %s none is wanted over the file in the "
				"library, %s: %s.", s.considered->len, s.considered->len == 1 ? "release was" : "releases were",
				s.want->profile_name, s.decision->disk_text != NULL ? s.decision->disk_text : "of unknown quality",
				summary);
		} else {
			outcome = "none_acceptable";
			text = g_strdup_printf("%u %s found and the profile %s rejected %s: %s.", s.considered->len,
				s.considered->len == 1 ? "release was" : "releases were", s.want->profile_name,
				s.considered->len == 1 ? "it" : "them all", summary);
		}
	} else if (!try_grabs(&s, &outcome, &text, &grab_id, &report.tries, error)) {
		ok = FALSE;
		goto out;
	}
	/* What a source kept of an earlier day, with nothing in it to take, is no
	 * answer of today: with every other one failed, this is a search that could
	 * not be made, and it says nothing of what is searched for. */
	if (!list && !s.answered && s.source_errors->len > 0 && report.tries == 0 && (strcmp(outcome, "nothing_found") == 0 ||
	    strcmp(outcome, "none_acceptable") == 0 || strcmp(outcome, "exhausted") == 0)) {
		g_autofree gchar *kept = g_steal_pointer(&text);

		report.answered = FALSE;
		outcome = "indexer_error";
		text = g_strdup_printf("The indexers could not be searched: %s. An answer that was kept has nothing to take: %s",
			s.source_errors->str, kept);
	} else if (s.source_errors->len > 0) {
		g_autofree gchar *more = g_strdup_printf("%s (Not every indexer answered: %s.)", text, s.source_errors->str);

		g_free(text);
		text = g_steal_pointer(&more);
	}

finish:
	report.searched = TRUE;
	report.outcome = outcome;
	report.grab_id = grab_id;
	ok = finish_search(&s, outcome, text, grab_id, error);
	report.search_id = s.search_id;
out:
	search_clear(&s);
	if (report_out != NULL)
		*report_out = report;
	return ok;
}

/* ── What came after a list was made ────────────────────────────── */

static AxisAcquireConsidered *
considered_of(
	AxisAcquire                *self,
	AxisAcquireWant            *want,
	const GPtrArray            *blocklist,
	const AxisAcquireCandidate *candidate,
	AxisIndexerRelease         *release
);

/* The owner's newest list: its id, 0 for none, and the place after its last. */
static gboolean
newest_list(
	Search     *s,
	AxisDbConn *conn,
	gchar     **outcome_text,
	gboolean   *listed,
	GError    **error
){
	g_autoptr(AxisDbResult) row = NULL;
	g_autofree gchar *owner = axis_acquire_int_text(s->want->owner_id);
	g_autofree gchar *sql = axis_acquire_sql(s->self, "SELECT l.id, (SELECT coalesce(max(c.position) + 1, 0) FROM %C c"
		" WHERE c.search_id = l.id), l.outcome_text, l.outcome = 'listed' FROM %S l WHERE l.%O = $1::bigint"
		" AND l.cause = 'list' AND l.finished_at IS NOT NULL ORDER BY l.id DESC LIMIT 1 FOR UPDATE OF l");
	const gchar *params[1];
	gint64 first = 0;

	params[0] = owner;
	if (!axis_db_conn_exec(conn, sql, 1, params, &row, error))
		return FALSE;
	if (axis_db_result_get_n_rows(row) == 0)
		return TRUE;
	axis_db_result_get_int64(row, 0, 0, &s->search_id);
	axis_db_result_get_int64(row, 0, 1, &first);
	s->first_position = (guint)first;
	*outcome_text = g_strdup(axis_db_result_get_text(row, 0, 2));
	axis_db_result_get_boolean(row, 0, 3, listed);
	return TRUE;
}

/* A release that was stored, read and decided again for its ranking keys
 * alone: its verdict stays what its list says. */
static AxisAcquireConsidered *
stored_keys(
	Search                      *s,
	const AxisAcquireCandidate  *candidate,
	const AxisAcquireOwnContext *own,
	AxisIndexerRelease          *release
){
	AxisAcquireConsidered *c = considered_of(s->self, s->want, s->blocklist, candidate, release);

	g_clear_pointer(&c->match_text, g_free);
	g_clear_pointer(&c->name_key, g_free);
	s->self->info->own->read(s->self->data, s->want, s->titles, c);
	c->own_verdict = s->self->info->own->decide(s->self->data, s->want, c, (guint)candidate->position, own);
	c->verdict = c->own_verdict;
	c->candidate_id = candidate->id;
	c->rank = candidate->rank;
	return c;
}

static gint
compare_stored_rank(
	gconstpointer a,
	gconstpointer b
){
	const AxisAcquireConsidered *x = *(const AxisAcquireConsidered *const *)a;
	const AxisAcquireConsidered *y = *(const AxisAcquireConsidered *const *)b;

	return x->rank < y->rank ? -1 : x->rank > y->rank ? 1 : 0;
}

/* Every accepted release of the list with its rank: those it had keep their
 * order, and each new one comes before the first that it is better than. */
static gboolean
rank_again(
	Search          *s,
	AxisDbConn      *conn,
	GPtrArray       *ranked,
	guint           *n_accepted,
	GError         **error
){
	g_autoptr(GPtrArray) fresh = g_ptr_array_new();
	g_autofree gchar *sql = axis_acquire_sql(s->self, "UPDATE %C SET rank = $2::integer WHERE id = $1::bigint");
	guint i;
	guint k;

	for (i = 0; i < s->considered->len; i++) {
		AxisAcquireConsidered *c = g_ptr_array_index(s->considered, i);

		if (c->accepted)
			g_ptr_array_add(fresh, c);
	}
	g_ptr_array_sort(ranked, compare_stored_rank);
	g_ptr_array_sort(fresh, compare_rank);
	for (i = 0, k = 0; i < fresh->len; i++, k++) {
		AxisAcquireConsidered *c = g_ptr_array_index(fresh, i);

		for (; k < ranked->len && compare_rank(&c, &g_ptr_array_index(ranked, k)) > 0; k++)
			;
		g_ptr_array_insert(ranked, (gint)k, c);
	}
	for (i = 0; i < ranked->len; i++) {
		AxisAcquireConsidered *c = g_ptr_array_index(ranked, i);
		g_autofree gchar *id = axis_acquire_int_text(c->candidate_id);
		g_autofree gchar *rank = axis_acquire_int_text(i + 1);
		const gchar *params[2];

		params[0] = id;
		params[1] = rank;
		if (!axis_db_conn_exec(conn, sql, 2, params, NULL, error))
			return FALSE;
	}
	*n_accepted = ranked->len;
	return TRUE;
}

/* The list's own words, with what it said of an indexer that did not answer. */
static gchar *
extended_text(
	const AxisAcquireWant *want,
	guint                  n,
	guint                  acceptable,
	const gchar           *before,
	gboolean               listed
){
	static const gchar other[] = " (Not every indexer answered: ";
	g_autofree gchar *text = listed_text(want, n, acceptable);
	const gchar *more = before != NULL ? strstr(before, other) : NULL;

	if (more != NULL)
		return g_strconcat(text, more, NULL);
	/* (A list that failed for its indexers' sake has some now.) */
	return listed || before == NULL ? g_steal_pointer(&text) : g_strdup_printf("%s (%s)", text, before);
}

gboolean
axis_acquire_extend_list(
	AxisAcquire              *self,
	const AxisAcquireTarget  *target,
	const GPtrArray          *releases,
	guint                    *n_added,
	GError                  **error
){
	g_autoptr(GPtrArray) stored = NULL;
	g_autoptr(GPtrArray) ranked = g_ptr_array_new();
	g_autoptr(GPtrArray) old = g_ptr_array_new_with_free_func((GDestroyNotify)considered_free);
	g_autofree AxisIndexerRelease *rebuilt = NULL;
	g_autofree gchar *problem = NULL;
	g_autofree gchar *before = NULL;
	AxisIndexerSearchResult *result;
	AxisAcquireTarget own = *target;
	AxisAcquireOwnContext context;
	const gchar *skipped = NULL;
	gboolean listed = FALSE;
	gboolean ok;
	guint n_accepted = 0;
	AxisDbConn *conn;
	Around around;
	Search s;
	guint i;
	guint k;

	*n_added = 0;
	g_return_val_if_fail(self->info->own != NULL, FALSE);
	own.by_hand = TRUE;
	memset(&s, 0, sizeof(s));
	s.self = self;
	s.cause = "list";
	s.now_us = g_get_real_time();
	s.results = g_ptr_array_new_with_free_func((GDestroyNotify)axis_indexer_search_result_free);
	conn = axis_db_pool_acquire(self->pool, error);
	if (conn == NULL) {
		search_clear(&s);
		return FALSE;
	}
	ok = self->info->load(self->data, conn, &own, &s.want, &skipped, error) && (s.want == NULL ||
		axis_acquire_store_block_keys(self, conn, s.want->owner_id, &s.blocklist, error));
	axis_db_pool_release(self->pool, conn);
	if (!ok || s.want == NULL || skipped != NULL || !s.want->profile_usable)
		goto out;
	axis_indexer_request_init(&s.request, AXIS_INDEXER_QUERY_FILM);
	ok = self->info->prepare(self->data, s.want, NULL, &s.request, &s.titles, &problem, error);
	if (!ok || problem != NULL || s.titles == NULL || s.titles->len == 0)
		goto out;
	conn = axis_db_pool_acquire(self->pool, error);
	if (conn == NULL) {
		ok = FALSE;
		goto out;
	}
	ok = axis_db_conn_begin(conn, error) && newest_list(&s, conn, &before, &listed, error) && (s.search_id == 0 ||
		axis_acquire_store_candidates(self, conn, s.search_id, &stored, error));
	if (!ok || s.search_id == 0)
		goto undo;
	/* What it has already is not added twice. */
	result = g_new0(AxisIndexerSearchResult, 1);
	result->releases = g_ptr_array_new();
	g_ptr_array_add(s.results, result);
	for (i = 0; i < releases->len; i++) {
		AxisIndexerRelease *release = g_ptr_array_index(releases, i);
		gboolean known = FALSE;

		for (k = 0; k < stored->len && !known; k++) {
			const AxisAcquireCandidate *c = g_ptr_array_index(stored, k);

			known = c->protocol == release->protocol && c->release_id == release->id;
		}
		if (!known)
			g_ptr_array_add(result->releases, release);
	}
	if (result->releases->len == 0)
		goto undo;
	read_releases(&s);
	decide(&s);
	around_init(self, s.now_us, &around);
	memset(&context, 0, sizeof(context));
	context.order = around.order;
	context.retention_days = around.retention_days;
	context.now_us = s.now_us;
	around_clear(&around);
	rebuilt = g_new0(AxisIndexerRelease, MAX(stored->len, 1));
	for (i = 0; i < stored->len; i++) {
		const AxisAcquireCandidate *c = g_ptr_array_index(stored, i);

		if (!c->accepted)
			continue;
		g_ptr_array_add(old, stored_keys(&s, c, &context, &rebuilt[i]));
		g_ptr_array_add(ranked, g_ptr_array_index(old, old->len - 1));
	}
	ok = store_candidates(&s, conn, error) && rank_again(&s, conn, ranked, &n_accepted, error);
	if (ok) {
		g_autofree gchar *sql = axis_acquire_sql(self, "UPDATE %S SET n_found = $2::integer, n_accepted = $3::integer,"
			" outcome = 'listed', outcome_text = $4 WHERE id = $1::bigint");
		g_autofree gchar *id = axis_acquire_int_text(s.search_id);
		g_autofree gchar *found = axis_acquire_int_text(stored->len + s.considered->len);
		g_autofree gchar *accepted = axis_acquire_int_text(n_accepted);
		g_autofree gchar *whole = extended_text(s.want, stored->len + s.considered->len, n_accepted, before, listed);
		g_autofree gchar *text = axis_acquire_text_cut(whole, 2000);
		const gchar *params[4];

		params[0] = id;
		params[1] = found;
		params[2] = accepted;
		params[3] = text;
		ok = axis_db_conn_exec(conn, sql, 4, params, NULL, error);
	}
	ok = ok && axis_db_conn_commit(conn, error);
	if (ok)
		*n_added = s.considered->len;
undo:
	axis_db_conn_rollback(conn, NULL);
	axis_db_pool_release(self->pool, conn);
out:
	search_clear(&s);
	return ok;
}

/* ── An administrator's grab ────────────────────────────────────── */

/* The release of the owner's newest open grab (%NULL: none), for the words
 * of a replace that a search's claim came before. */
static gboolean
open_release(
	AxisAcquire  *self,
	gint64        owner_id,
	gchar       **release,
	GError      **error
){
	g_autoptr(AxisDbResult) row = NULL;
	g_autofree gchar *owner = axis_acquire_int_text(owner_id);
	g_autofree gchar *sql = axis_acquire_sql(self, "SELECT release_name FROM %G WHERE %O = $1::bigint"
		" AND closed_at IS NULL ORDER BY id DESC LIMIT 1");
	const gchar *params[1];

	*release = NULL;
	params[0] = owner;
	if (!axis_db_pool_exec(self->pool, sql, 1, params, &row, error))
		return FALSE;
	if (axis_db_result_get_n_rows(row) > 0)
		*release = g_strdup(axis_db_result_get_text(row, 0, 0));
	return TRUE;
}

gboolean
axis_acquire_grab(
	AxisAcquire              *self,
	const AxisAcquireTarget  *target,
	gint64                    candidate_id,
	const gchar              *user,
	gint64                   *grab_id,
	AxisAcquireGrabResult    *result,
	gchar                   **problem,
	GError                  **error
){
	AxisAcquireHow how;

	memset(&how, 0, sizeof(how));
	return axis_acquire_grab_stored(self, target, candidate_id, user, &how, grab_id, result, problem, error);
}

gboolean
axis_acquire_grab_address(
	AxisAcquire                   *self,
	AxisAcquireWant               *want,
	const AxisAcquireAddressSpec  *spec,
	gint64                        *grab_id_out,
	gint64                        *download_id_out,
	AxisAcquireGrabResult         *result,
	gchar                        **problem,
	GError                       **error
){
	g_autofree gchar *name_key = axis_acquire_name_key(0, 0, spec->source, spec->name);
	g_autoptr(GError) failure = NULL;
	AxisDownloadRequest request;
	GrabSpec g;
	gint64 grab_id = 0;
	gint64 download_id = 0;
	gboolean sent;

	g_return_val_if_fail(self != NULL && want != NULL && spec != NULL && spec->name != NULL && spec->address != NULL,
		FALSE);

	*result = AXIS_ACQUIRE_GRAB_NOT_FOUND;
	*problem = NULL;
	if (grab_id_out != NULL)
		*grab_id_out = 0;
	if (download_id_out != NULL)
		*download_id_out = 0;
	memset(&g, 0, sizeof(g));
	g.want = want;
	g.spec.name = spec->name;
	g.spec.protocol = spec->protocol;
	g.spec.size_bytes = spec->size_bytes;
	g.spec.indexer = spec->source;
	g.spec.quality = spec->quality;
	g.spec.name_key = name_key;
	g.spec.why = spec->why;
	g.spec.manual = TRUE;
	/* A person's own, bound to what they named: its import sets the profile
	 * aside and does not judge the name of the file. */
	g.spec.set_aside = "hand";
	g.spec.bound = TRUE;
	g.spec.user = spec->user;
	/* As any release that a person chose. */
	if (plugin_holds_back(self, want, &g, problem, NULL)) {
		*result = AXIS_ACQUIRE_GRAB_BAD_RELEASE;
		return TRUE;
	}
	if (!claim(self, &g, &grab_id, result, error))
		return FALSE;
	if (*result != AXIS_ACQUIRE_GRAB_SENT) {
		*problem = *result == AXIS_ACQUIRE_GRAB_GONE ? g_strdup_printf("the %s was removed meanwhile", noun(self)) :
			g_strdup_printf("another grab of the %s is in flight", noun(self));
		return TRUE;
	}
	if (grab_id_out != NULL)
		*grab_id_out = grab_id;

	memset(&request, 0, sizeof(request));
	request.protocol = spec->protocol;
	request.address = spec->address;
	request.release_name = spec->name;
	request.title_id = want->title_id;
	request.title_label = want->label;
	request.module = self->info->module;
	sent = axis_downloads_add(self->downloads, &request, &download_id, &failure);
	if (download_id_out != NULL)
		*download_id_out = download_id;
	if (sent || g_error_matches(failure, AXIS_DOWNLOAD_ERROR, AXIS_DOWNLOAD_ERROR_UNCERTAIN)) {
		/* Uncertain counts as sent, as for any grab: the downloads layer
		 * settles it. */
		*result = AXIS_ACQUIRE_GRAB_SENT;
		return record_outcome(self, &g, grab_id, AXIS_ACQUIRE_GRAB_SENT, download_id, NULL, NULL, NULL, !sent, error);
	}
	if (g_error_matches(failure, AXIS_DOWNLOAD_ERROR, AXIS_DOWNLOAD_ERROR_NO_CLIENT)) {
		*result = AXIS_ACQUIRE_GRAB_NO_CLIENT;
		*problem = sentence("no download client takes it: ", failure->message);
	} else if (g_error_matches(failure, AXIS_DOWNLOAD_ERROR, AXIS_DOWNLOAD_ERROR_INVALID) ||
	           g_error_matches(failure, AXIS_DOWNLOAD_ERROR, AXIS_DOWNLOAD_ERROR_REFUSED) ||
	           g_error_matches(failure, AXIS_DOWNLOAD_ERROR, AXIS_DOWNLOAD_ERROR_EXISTS)) {
		*result = AXIS_ACQUIRE_GRAB_BAD_RELEASE;
		*problem = sentence("it could not be queued: ", failure->message);
	} else {
		*result = AXIS_ACQUIRE_GRAB_CLIENT_ERROR;
		*problem = sentence("it could not be queued: ", failure != NULL ? failure->message : NULL);
	}
	/* (No blocklist: it is no indexer's release.) */
	return record_outcome(self, &g, grab_id, *result, download_id, NULL, *problem, NULL, FALSE, error);
}

gboolean
axis_acquire_grab_stored(
	AxisAcquire              *self,
	const AxisAcquireTarget  *target,
	gint64                    candidate_id,
	const gchar              *user,
	const AxisAcquireHow     *how,
	gint64                   *grab_id,
	AxisAcquireGrabResult    *result,
	gchar                   **problem,
	GError                  **error
){
	g_autoptr(AxisAcquireWant) want = NULL;
	g_autoptr(GPtrArray) blocklist = NULL;
	g_autoptr(AxisIndexerRelease) release = NULL;
	g_autoptr(AxisVolumeInfo) volume = NULL;
	g_autoptr(GError) local = NULL;
	g_autoptr(AxisAcquireHandPreview) preview = NULL;
	/* The files a one-click grab leaves in place (AxisAcquireReplaced,
	 * borrowed from @preview). */
	g_autoptr(GPtrArray) keeps = NULL;
	g_autofree gchar *why = NULL;
	g_autofree gchar *replaces = NULL;
	g_autofree gchar *forced = NULL;
	AxisAcquireTarget own = *target;
	AxisAcquireCandidate *candidate = NULL;
	const gchar *skipped = NULL;
	AxisAcquireClients clients;
	guint n_replaced = 0;
	guint n_forced = 0;
	gboolean kept_ticked = FALSE;
	gint64 sent_id = 0;
	const AxisAcquireReplaceTicks *asked = NULL;
	const AxisAcquireStanding *replacing = NULL;
	gboolean flying = FALSE;
	AxisDbConn *conn;
	GrabSpec g;
	gboolean ok;
	guint i;

	*result = AXIS_ACQUIRE_GRAB_NOT_FOUND;
	*problem = NULL;
	if (how->by_hand)
		own.by_hand = TRUE;
	conn = axis_db_pool_acquire(self->pool, error);
	if (conn == NULL)
		return FALSE;
	ok = self->info->load(self->data, conn, &own, &want, &skipped, error) &&
		(want == NULL || axis_acquire_store_candidate(self, conn, want->owner_id, candidate_id, &candidate, error)) &&
		(want == NULL || axis_acquire_store_block_keys(self, conn, want->owner_id, &blocklist, error));
	/* What the module refuses by hand, whether it would replace a better
	 * file, and whether it is numbered otherwise than the data (which only
	 * Grab this one takes, after its warning). */
	if (ok && want != NULL && candidate != NULL && (!candidate->safety || how->force != NULL)) {
		preview = g_new0(AxisAcquireHandPreview, 1);
		preview->force = how->force != NULL;
		ok = axis_acquire_preview_fill(self, conn, want, candidate, preview, error);
	}
	axis_db_pool_release(self->pool, conn);
	if (!ok)
		goto out;
	if (want == NULL || candidate == NULL) {
		*result = want == NULL ? AXIS_ACQUIRE_GRAB_NOT_FOUND : AXIS_ACQUIRE_GRAB_NO_CANDIDATE;
		goto out;
	}
	/* A file that no release may replace by itself (kept by hand, brought
	 * over, or every file while Settings say never: the one test,
	 * axis_library_release_may_replace()) is replaced only through a manual
	 * search's confirmation that names it: never by one click (Grab, Grab it
	 * anyway), whatever the profile says.  What the release would replace is
	 * the module's: a film's files, an episode's under a pack.
	 *
	 * A release that also holds a part with no file at all (a series'
	 * missing episode, beside one whose file is so) is taken by one click
	 * for that part, and replaces nothing at all: the grab records that each
	 * of those files stays ({"keep": id}), and its import, seeing any, keeps
	 * every file the parts have and places only files that fill a part with
	 * no file (grab-fills-missing-episode).  One that fills nothing new is
	 * refused as before; a film is one part, and never has a hole.
	 *
	 * A release its search judged for the parts with no file only, beside
	 * files that all stay, and stored so (AxisAcquireHandPreview.keeps_every:
	 * a series' season pack taken to fill a season, season-pack-fills-holes):
	 * Grab, and Grab it anyway when the profile rejected it, keep every one
	 * of those files, protected or not, so that the click does what the words
	 * said, and are refused when it fills nothing now. */
	if (!how->by_hand && how->force == NULL && preview != NULL && preview->keeps_every && preview->n_holes == 0) {
		*result = AXIS_ACQUIRE_GRAB_NEEDS_TICK;
		*problem = g_strdup("What it was found to fill has files now, or is not wanted, and it replaces nothing, so no "
			"single click takes it. Search again, or use Manual search: Grab this one shows what it replaces. Nothing "
			"was sent");
		goto out;
	}
	if (!how->by_hand && how->force == NULL && preview != NULL && preview->replaces != NULL) {
		gboolean never = axis_library_upgrades_never(self->settings);

		for (i = 0; i < preview->replaces->len; i++) {
			AxisAcquireReplaced *r = g_ptr_array_index(preview->replaces, i);
			AxisLibraryRelease refusal = axis_library_release_may_replace(never, r->kept_by != NULL,
				r->kept_from != NULL);
			g_autofree gchar *kept_words = NULL;

			if (preview->keeps_every) {
				if (keeps == NULL)
					keeps = g_ptr_array_new();
				g_ptr_array_add(keeps, r);
				continue;
			}
			if (refusal == AXIS_LIBRARY_RELEASE_MAY)
				continue;
			if (preview->n_holes > 0) {
				if (keeps == NULL)
					keeps = g_ptr_array_new();
				g_ptr_array_add(keeps, r);
				continue;
			}
			refusal = axis_library_release_said(refusal, never);
			kept_words = refusal == AXIS_LIBRARY_RELEASE_NEVER ? g_strdup(axis_library_release_words(refusal)) :
				axis_acquire_replaced_kept_words(r);
			*result = AXIS_ACQUIRE_GRAB_NEEDS_TICK;
			*problem = g_strdup_printf("%s%s is %s, so no single click replaces it. Use "
				"Manual search: it asks you to confirm replacing that file. Nothing was sent", r->label != NULL ?
				r->label : "a file", refusal == AXIS_LIBRARY_RELEASE_NEVER ? "" : " in the library", kept_words);
			goto out;
		}
		/* More files than the module read: those beyond were not looked at,
		 * so the files that stay cannot be recorded whole, nor the click's
		 * words be trusted.  Taken by hand instead. */
		if (preview->replaces_more && (keeps != NULL || preview->keeps_text != NULL)) {
			*result = AXIS_ACQUIRE_GRAB_NEEDS_TICK;
			*problem = g_strdup_printf("What it holds has more than %u files in the library, more than one click "
				"looks at, so no single click takes it. Use Manual search: Grab this one shows what it replaces. "
				"Nothing was sent", preview->replaces->len);
			goto out;
		}
	}
	if (how->force != NULL) {
		/* By force: only the fixed rules about its name are set aside, and
		 * only a release that has one is taken this way. */
		g_autofree gchar *kept = NULL;

		if (!candidate->safety) {
			*result = AXIS_ACQUIRE_GRAB_REFUSED;
			*problem = g_strdup("No fixed rule rules it out: use Grab this one.");
			goto out;
		}
		if (!axis_acquire_force_allowed(candidate, &kept)) {
			*result = AXIS_ACQUIRE_GRAB_REFUSED;
			*problem = g_steal_pointer(&kept);
			goto out;
		}
	} else if (candidate->safety) {
		g_autoptr(GString) reasons = g_string_new(NULL);

		for (i = 0; i < candidate->reasons->len; i++) {
			const AxisAcquireReason *r = g_ptr_array_index(candidate->reasons, i);

			if (g_strcmp0(r->kind, "safety") == 0)
				g_string_append_printf(reasons, "%s%s", reasons->len > 0 ? " " : "", r->text);
		}
		*result = AXIS_ACQUIRE_GRAB_REFUSED;
		*problem = reasons->len > 0 ? g_strdup(reasons->str) : NULL;
		goto out;
	}
	if (axis_acquire_blocked(blocklist, candidate->name_key, candidate->info_hash)) {
		*result = AXIS_ACQUIRE_GRAB_BLOCKLISTED;
		goto out;
	}
	/* The module's refusals are Grab this one's; Grab's are the claim's. */
	if (!how->by_hand && preview != NULL) {
		g_clear_pointer(&preview->refused, g_free);
		preview->in_flight = FALSE;
	}
	flying = want->in_flight || (preview != NULL && preview->in_flight);
	asked = how->force != NULL ? how->force->in_flight : how->ticks != NULL ? how->ticks->in_flight : NULL;
	if (asked != NULL && asked->grab_id <= 0)
		asked = NULL;
	/* A replace of the download in flight was asked for (the confirmation
	 * offered it): what stands in the way is read again, here, and must be
	 * what the page showed.  Another grab, a download that has arrived, an
	 * import, nothing in the way any more: nothing is written, and the page is
	 * shown again.  Then its ticks.  Every later check of the grab runs before
	 * anything is ended. */
	if (how->by_hand && asked != NULL) {
		const AxisAcquireStanding *s = preview != NULL && preview->replaceable && preview->standing != NULL &&
			preview->standing->len == 1 ? g_ptr_array_index(preview->standing, 0) : NULL;

		if (s == NULL || s->grab_id != asked->grab_id || asked->digest == NULL || preview->replace_digest == NULL ||
		    strcmp(asked->digest, preview->replace_digest) != 0) {
			*result = AXIS_ACQUIRE_GRAB_CHANGED;
			*problem = g_strdup_printf("%s Nothing was ended and nothing was sent", preview != NULL &&
				preview->standing_text != NULL ? preview->standing_text : "the download in flight is not what this page "
				"showed any more.");
			goto out;
		}
		if (!asked->ok) {
			*result = AXIS_ACQUIRE_GRAB_NEEDS_TICK;
			*problem = g_strdup_printf("%s is downloading: tick the box to replace the download in flight with this "
				"release. Nothing was ended and nothing was sent", s->release != NULL ? s->release : "a release");
			goto out;
		}
		if (s->others != NULL && !asked->others) {
			*result = AXIS_ACQUIRE_GRAB_NEEDS_TICK;
			*problem = g_strdup_printf("the download in flight also holds %s, which this release does not: tick the "
				"box that says they stop downloading too. Nothing was ended and nothing was sent", s->others);
			goto out;
		}
		replacing = s;
	}
	/* By force, a confirmation is only shown for what the module does not
	 * refuse: refused now (an episode named went in flight, the numbering
	 * changed, an import opened), what the page showed is no longer so. */
	if (replacing == NULL && how->force != NULL && !want->in_flight && preview != NULL &&
	    (preview->refused != NULL || preview->in_flight)) {
		*result = AXIS_ACQUIRE_GRAB_CHANGED;
		*problem = g_strdup(preview->refused != NULL ? preview->refused : preview->standing_text);
		goto out;
	}
	if (replacing == NULL && (flying || (preview != NULL && preview->refused != NULL))) {
		*result = AXIS_ACQUIRE_GRAB_IN_FLIGHT;
		*problem = preview != NULL ? g_strdup(preview->refused != NULL ? preview->refused : preview->standing_text) :
			NULL;
		goto out;
	}
	/* By force: what the confirmation showed must be what is so now (the
	 * claim's own checks guard what changes after this), the person must
	 * have ticked having checked the release, and every file it would
	 * replace needs its own tick, whether or not the release is better. */
	if (how->force != NULL) {
		g_autofree gchar *now = axis_acquire_force_digest(candidate, preview, want);

		/* Bound to nothing: the person named no part of the owner. */
		if (preview->unnamed) {
			*result = AXIS_ACQUIRE_GRAB_NEEDS_TICK;
			*problem = g_strdup_printf("%s Nothing was sent", preview->pick_help != NULL ? preview->pick_help :
				"say what this release is for first.");
			goto out;
		}
		if (how->force->digest == NULL || strcmp(now, how->force->digest) != 0) {
			*result = AXIS_ACQUIRE_GRAB_CHANGED;
			*problem = g_strdup("what this page showed has changed since it was opened. Nothing was sent");
			goto out;
		}
		if (!how->force->checked) {
			*result = AXIS_ACQUIRE_GRAB_NEEDS_TICK;
			*problem = g_strdup("tick the box that says you have checked that this release is what you say it is. "
				"Nothing was sent");
			goto out;
		}
		for (i = 0; i < preview->replaces->len; i++) {
			const AxisAcquireReplaced *r = g_ptr_array_index(preview->replaces, i);
			gboolean ticked = FALSE;
			guint k;

			for (k = 0; how->force->replace != NULL && k < how->force->replace->len; k++)
				ticked = ticked || g_array_index(how->force->replace, gint64, k) == r->file_id;
			if (!ticked) {
				*result = AXIS_ACQUIRE_GRAB_NEEDS_TICK;
				*problem = g_strdup_printf("it would replace %s in the library, which was not ticked: tick the box to "
					"replace it. Nothing was sent", r->label != NULL ? r->label : "a file");
				goto out;
			}
		}
	}
	/* Numbered otherwise than the data: never one click. */
	if (!how->by_hand && preview != NULL && preview->numbering != NULL) {
		*result = AXIS_ACQUIRE_GRAB_NEEDS_TICK;
		*problem = g_strdup("it numbers its episodes differently from the data: only Grab this one, from a manual "
			"search, takes it, after a warning. Nothing was sent");
		goto out;
	}
	/* By hand, a better file is replaced only when the person ticked it,
	 * and a release numbered otherwise than the data taken only so too. */
	if (how->by_hand && how->force == NULL && preview != NULL && preview->needs_tick &&
	    (how->ticks == NULL || !how->ticks->replace_better)) {
		*result = AXIS_ACQUIRE_GRAB_NEEDS_TICK;
		*problem = g_strdup("it would replace a file in the library that it is not better than: tick the box to "
			"replace it. Nothing was sent");
		goto out;
	}
	/* By hand, a file kept by hand is replaced only with the tick that names
	 * it, though the release be better: "Grab this one" asks for it on its
	 * confirmation instead of the import refusing it later. */
	for (i = 0; how->by_hand && how->force == NULL && preview != NULL && i < preview->replaces->len; i++) {
		const AxisAcquireReplaced *r = g_ptr_array_index(preview->replaces, i);
		gboolean ticked = FALSE;
		guint k;

		if (r->kept_by == NULL)
			continue;
		for (k = 0; how->ticks != NULL && how->ticks->replace != NULL && k < how->ticks->replace->len; k++)
			ticked = ticked || g_array_index(how->ticks->replace, gint64, k) == r->file_id;
		if (!ticked) {
			g_autofree gchar *kept_words = axis_acquire_replaced_kept_words(r);

			*result = AXIS_ACQUIRE_GRAB_NEEDS_TICK;
			*problem = g_strdup_printf("%s in the library is %s: tick the box that names it to replace "
				"it. Nothing was sent", r->label != NULL ? r->label : "a file", kept_words);
			goto out;
		}
	}
	if (how->by_hand && how->force == NULL && preview != NULL && preview->numbering != NULL &&
	    (how->ticks == NULL || !how->ticks->numbering)) {
		*result = AXIS_ACQUIRE_GRAB_NEEDS_TICK;
		*problem = g_strdup("it numbers its episodes differently from the data: tick the box to take it all the "
			"same. Nothing was sent");
		goto out;
	}
	if (want->root_id == 0 ||
	    (volume = axis_storage_get_volume(self->storage, want->volume_id)) == NULL ||
	    !axis_volume_state_is_usable(volume->state)) {
		*result = AXIS_ACQUIRE_GRAB_OFFLINE;
		goto out;
	}
	if (axis_acquire_own_source_gives(candidate->protocol)) {
		g_autofree gchar *reference = NULL;
		gboolean expired = FALSE;

		/* The module's own source's: still known, and to be had now. */
		if (self->info->sources == NULL || self->info->sources->reference == NULL) {
			*result = AXIS_ACQUIRE_GRAB_EXPIRED;
			goto out;
		}
		if (!self->info->sources->reference(self->data, candidate->release_id, &reference, &expired, problem, error)) {
			ok = FALSE;
			goto out;
		}
		if (reference == NULL) {
			*result = expired ? AXIS_ACQUIRE_GRAB_EXPIRED : AXIS_ACQUIRE_GRAB_SOURCE_ERROR;
			goto out;
		}
	} else if (!axis_indexers_get_release(self->indexers, candidate->release_id, &release, &local)) {
		if (g_error_matches(local, AXIS_INDEXER_ERROR, AXIS_INDEXER_ERROR_NOT_FOUND)) {
			*result = AXIS_ACQUIRE_GRAB_EXPIRED;
		} else {
			g_propagate_error(error, g_steal_pointer(&local));
			ok = FALSE;
		}
		goto out;
	}
	if (!axis_acquire_read_clients(self, &clients, error)) {
		ok = FALSE;
		goto out;
	}
	if (!axis_acquire_clients_take(&clients, candidate->protocol)) {
		*result = AXIS_ACQUIRE_GRAB_NO_CLIENT;
		*problem = g_strdup_printf("no usable download client takes %s releases",
			axis_download_protocol_label(candidate->protocol));
		goto out;
	}

	if (how->force != NULL) {
		/* Every file it replaces was ticked: each is recorded, the ones the
		 * release is better than too. */
		replaces = axis_acquire_replaces_json(preview, TRUE, &n_replaced);
		forced = axis_acquire_forced_json(candidate, how->force->one_file, &n_forced);
	} else if (how->by_hand && preview != NULL) {
		/* The files it is not better than, and every file kept by hand: each
		 * was ticked, or the grab was refused above. */
		replaces = axis_acquire_replaces_json(preview, FALSE, &n_replaced);
		for (i = 0; i < preview->replaces->len; i++)
			kept_ticked = kept_ticked || ((const AxisAcquireReplaced *)g_ptr_array_index(preview->replaces,
				i))->kept_by != NULL;
	}
	if (how->why != NULL) {
		why = g_strdup(how->why);
	} else if (how->force != NULL) {
		g_autofree gchar *rules = axis_acquire_safety_words(candidate);
		g_autofree gchar *this_one = g_strdup_printf("this %s", noun(self));

		/* What was recorded, and nothing else. */
		why = g_strdup_printf("Chosen by %s by force from a manual search, for %s and nothing else. Set aside: %s%s "
			"The %s %s is set aside too. Its import does not judge the name again%s.",
			user != NULL ? user : "an administrator", preview->bound_text != NULL ? preview->bound_text : this_one,
			rules, g_str_has_suffix(rules, ".") ? "" : ".", profile_noun(self),
			want->profile_name != NULL ? want->profile_name : "", n_replaced == 0 ? "" : n_replaced == 1 ?
			", and replaces the file ticked" : ", and replaces the files ticked");
	} else if (how->by_hand)
		/* What was recorded, and nothing else. */
		why = g_strdup_printf("Chosen by %s by hand from a manual search, the %s %s set aside%s%s%s.",
			user != NULL ? user : "an administrator", profile_noun(self),
			want->profile_name != NULL ? want->profile_name : "",
			n_replaced > 0 ? "; replacing " : "", n_replaced == 0 ? "" : kept_ticked ?
			"what was ticked (a file kept by hand, or one it is not better than)" : n_replaced == 1 ?
			"a file it is not better than, as ticked" : "files it is not better than, as ticked",
			preview != NULL && preview->numbering != NULL ? "; numbered differently from the data, as ticked" : "");
	else
		why = candidate->accepted ? g_strdup_printf("Chosen by %s; the profile ranked it %u.", user != NULL ? user :
			"an administrator", candidate->rank) :
			g_strdup_printf("Chosen by %s although the profile rejected it.", user != NULL ? user :
			"an administrator");
	/* One click, for the parts that have no file: the files that stay are
	 * recorded, and the history says so in the module's words. */
	if (keeps != NULL && keeps->len > 0) {
		g_autofree gchar *said = g_steal_pointer(&why);

		replaces = axis_acquire_keeps_json(keeps);
		why = g_strdup_printf("%s %s", said, preview->keeps_text != NULL ? preview->keeps_text :
			"Nothing is replaced: the files it would have replaced stay.");
	}
	memset(&g, 0, sizeof(g));
	g.want = want;
	g.spec.considered = NULL;
	g.spec.search_id = candidate->search_id;
	g.spec.candidate_id = candidate->id;
	g.spec.release_id = candidate->release_id;
	g.spec.source_id = candidate->source_id;
	g.spec.name = candidate->name;
	g.spec.protocol = candidate->protocol;
	g.spec.size_bytes = candidate->size_bytes;
	g.spec.indexer = candidate->indexer;
	g.spec.indexer_id = candidate->indexer_id;
	g.spec.quality = candidate->quality;
	g.spec.name_key = candidate->name_key;
	g.spec.info_hash = candidate->info_hash;
	g.spec.why = why;
	g.spec.manual = TRUE;
	g.spec.user = user;
	/* Before anything is ended or claimed. */
	{
		g_autofree gchar *held = NULL;

		if (plugin_holds_back(self, want, &g, &held, NULL)) {
			*result = AXIS_ACQUIRE_GRAB_BAD_RELEASE;
			*problem = g_steal_pointer(&held);
			ok = TRUE;
			goto out;
		}
	}
	/* The profile is set aside by Grab this one, and by Grab it anyway on a
	 * release it rejected; an accepted Grab keeps it.  The tick is recorded
	 * for the very files it was given for. */
	g.spec.set_aside = how->by_hand ? "hand" : candidate->accepted ? NULL : "anyway";
	g.spec.replaces_files = replaces;
	g.spec.numbering_ok = how->by_hand && how->force == NULL && preview != NULL && preview->numbering != NULL;
	g.spec.forced = forced;
	g.spec.bound = how->force != NULL;
	g.spec.user = user;
	/* The replace: every check above has passed, so the download in flight is
	 * ended now, and only when nothing of it is left at its client is the
	 * release claimed and sent.  (The claim comes after: it needs the old grab
	 * closed.  What cannot be checked before is the fetch from the indexer and
	 * the client's answer.) */
	if (replacing != NULL) {
		g_autofree gchar *old_release = g_strdup(replacing->release != NULL ? replacing->release : "the download");
		g_autofree gchar *with = NULL;
		g_autofree gchar *stuck = NULL;
		AxisAcquirePlace place = AXIS_ACQUIRE_PLACE_UNKNOWN;
		gint64 old_grab = replacing->grab_id;
		gboolean ended = FALSE;
		gboolean gone = FALSE;

		/* Where it is now, before anything is ended: a place Axis does not let
		 * the client delete, and a client that cannot be asked where it is,
		 * both leave the download in flight as it was.  (The removal judges
		 * the place itself each time it asks, for what changes after this
		 * look.) */
		if (!axis_acquire_removal_place(self, replacing->download_id, &place, &stuck, error)) {
			ok = FALSE;
			goto out;
		}
		if (place == AXIS_ACQUIRE_PLACE_REFUSED) {
			*result = AXIS_ACQUIRE_GRAB_REPLACE_STUCK;
			*problem = g_strdup_printf("%s is not replaced. Axis does not ask the client to delete it: %s Nothing was "
				"ended and nothing was sent. Remove it in the client, or give up on it on the Downloads page",
				old_release, stuck != NULL ? stuck : "where it is now cannot be judged.");
			goto out;
		}
		if (place == AXIS_ACQUIRE_PLACE_UNKNOWN) {
			*result = AXIS_ACQUIRE_GRAB_REPLACE_STUCK;
			*problem = g_strdup_printf("%s is not replaced. Its client could not be asked where it is: %s%s Nothing was "
				"ended and nothing was sent. Try again when the client answers", old_release,
				stuck != NULL ? stuck : "no reason was given.", stuck != NULL && !g_str_has_suffix(stuck, ".") ? "." : "");
			goto out;
		}
		g_clear_pointer(&stuck, g_free);
		run_replace_hook(self, want->owner_id);
		if (!axis_acquire_replace_end(self, want->owner_id, replacing, candidate->name, user, &ended, &gone, &stuck,
		        error)) {
			ok = FALSE;
			goto out;
		}
		/* Not taken: it arrived, or was dealt with, between the look above and
		 * the owner's lock.  Nothing was ended. */
		if (!ended) {
			*result = AXIS_ACQUIRE_GRAB_CHANGED;
			*problem = g_strdup_printf("%s is not downloading any more: it has arrived, or was dealt with meanwhile. "
				"Nothing was ended and nothing was sent", old_release);
			goto out;
		}
		if (!gone) {
			*result = AXIS_ACQUIRE_GRAB_REPLACE_STUCK;
			*problem = g_strdup_printf("%s was ended, but it is still at its client. %s%s Nothing was sent. Axis "
				"keeps asking the client; nothing else is grabbed for the %s until it is gone. Then grab this release "
				"again from the manual search, or leave it to the next search", old_release,
				stuck != NULL ? stuck : "The client could not remove it.",
				stuck != NULL && !g_str_has_suffix(stuck, ".") ? "." : "", noun(self));
			goto out;
		}
		with = g_strdup_printf("%s It is sent in place of %s, which was downloading.", why, old_release);
		g.spec.why = with;
		ok = grab_release(self, &g, result, &sent_id, problem, error);
		if (ok && *result == AXIS_ACQUIRE_GRAB_IN_FLIGHT) {
			/* A search claimed in the moment between the removal and this
			 * claim: one download, the search's. */
			g_autofree gchar *other = NULL;

			/* (An owner with parts has other open grabs, of other parts: the
			 * one that came first is not named then.) */
			if (self->info->standing == NULL)
				ok = open_release(self, want->owner_id, &other, error);
			g_free(*problem);
			*problem = g_strdup_printf("%s was removed, and a search grabbed %s for the %s in the same moment. Nothing "
				"else was sent. You can replace that one from the manual search", old_release,
				other != NULL ? other : "another release", noun(self));
		} else if (ok && *result != AXIS_ACQUIRE_GRAB_SENT && *result != AXIS_ACQUIRE_GRAB_CLAIMED) {
			g_autofree gchar *reason = g_steal_pointer(problem);

			*problem = g_strdup_printf("the download in flight (%s) was removed, but this release could not be sent: "
				"%s%s Nothing is downloading for the %s now. A scheduled search takes it up again if it is monitored; "
				"otherwise search for it yourself", old_release, reason != NULL ? reason : "it could not be had",
				reason != NULL && g_str_has_suffix(reason, ".") ? "" : ".", noun(self));
		} else if (!ok && error != NULL && *error != NULL) {
			/* The claim itself failed (the module's check refused with its own
			 * words, or the database did): the old download is gone all the
			 * same, and the page says both. */
			g_prefix_error(error, "the download in flight (%s) was removed from its client, and this release was not "
				"sent. Nothing is downloading for the %s now. Why it was not sent: ", old_release, noun(self));
		}
		if (ok && (*result == AXIS_ACQUIRE_GRAB_SENT || *result == AXIS_ACQUIRE_GRAB_CLAIMED) && how->grabbed != NULL)
			how->grabbed->replaced_grab = old_grab;
	} else {
		ok = grab_release(self, &g, result, &sent_id, problem, error);
	}
	if (grab_id != NULL)
		*grab_id = sent_id;
	if (ok && (*result == AXIS_ACQUIRE_GRAB_SENT || *result == AXIS_ACQUIRE_GRAB_CLAIMED) && how->grabbed != NULL) {
		how->grabbed->grab_id = sent_id;
		how->grabbed->n_replaced = n_replaced;
		how->grabbed->numbering = g.spec.numbering_ok;
		how->grabbed->n_forced = n_forced;
	}
out:
	axis_acquire_candidate_free(candidate);
	return ok;
}

/* ── Another profile, tried on what a search found ──────────────── */

void
axis_acquire_profile_try_free(AxisAcquireProfileTry *attempt)
{
	if (attempt == NULL)
		return;
	g_clear_pointer(&attempt->accepted, g_array_unref);
	g_free(attempt->reason);
	g_free(attempt);
}

/* A stored release as a search held it: the indexer's release (its fields
 * borrowed from @c), read again and matched as it was then. */
static AxisAcquireConsidered *
considered_of(
	AxisAcquire                *self,
	AxisAcquireWant            *want,
	const GPtrArray            *blocklist,
	const AxisAcquireCandidate *candidate,
	AxisIndexerRelease         *release
){
	AxisAcquireConsidered *c = g_new0(AxisAcquireConsidered, 1);

	memset(release, 0, sizeof(*release));
	release->id = candidate->release_id;
	release->name = candidate->name;
	release->size_bytes = candidate->size_bytes;
	release->protocol = candidate->protocol;
	release->indexer_id = candidate->indexer_id;
	release->indexer_name = candidate->indexer;
	release->published_us = candidate->published_us;
	release->seeders = candidate->seeders;
	release->leechers = -1;
	release->grabs = -1;
	release->info_hash = candidate->info_hash;
	release->source_id = candidate->source_id;
	c->release = release;
	c->source_id = candidate->source_id;
	c->matched = candidate->match == AXIS_RELEASE_MATCH_YES ? 0 : -1;
	c->parsed = axis_release_parse(candidate->name);
	/* The matcher's verdict as the search stored it (a fixed rule: no
	 * profile changes it); what the module wants is read again, now. */
	c->match = candidate->match;
	c->match_text = g_strdup(candidate->match_text);
	if (c->match == AXIS_RELEASE_MATCH_YES && self->info->judge != NULL)
		self->info->judge(self->data, want, c);
	c->name_key = g_strdup(candidate->name_key);
	{
		const AxisAcquireBlockKey *block = axis_acquire_blocked_by(blocklist, candidate->name_key,
			candidate->info_hash);

		c->blocklisted = block != NULL;
		c->block_reason = block != NULL ? block->reason : NULL;
		c->block_by = block != NULL ? block->created_by : NULL;
	}
	return c;
}

gboolean
axis_acquire_try_profiles(
	AxisAcquire              *self,
	const AxisAcquireTarget  *target,
	const GPtrArray          *candidates,
	const GArray             *profile_ids,
	GPtrArray               **tries,
	GError                  **error
){
	g_autoptr(AxisAcquireWant) want = NULL;
	g_autoptr(GPtrArray) blocklist = NULL;
	g_autoptr(GPtrArray) considered = g_ptr_array_new_with_free_func((GDestroyNotify)considered_free);
	g_autofree AxisIndexerRelease *releases = g_new0(AxisIndexerRelease, MAX(candidates->len, 1));
	g_autofree AxisQualityProfile *profiles = g_new0(AxisQualityProfile, MAX(profile_ids->len, 1));
	g_autofree gboolean *loaded = g_new0(gboolean, MAX(profile_ids->len, 1));
	const gchar *skipped = NULL;
	AxisDbConn *conn;
	Around around;
	gboolean ok;
	guint i;
	guint k;

	*tries = NULL;
	conn = axis_db_pool_acquire(self->pool, error);
	if (conn == NULL)
		return FALSE;
	/* What the owner wants now, as a search would load it; whether it may be
	 * searched now does not matter here. */
	ok = self->info->load(self->data, conn, target, &want, &skipped, error);
	if (ok && want == NULL) {
		g_set_error(error, G_IO_ERROR, G_IO_ERROR_NOT_FOUND, "%s", skipped != NULL ? skipped : "it was removed");
		ok = FALSE;
	}
	ok = ok && axis_acquire_store_block_keys(self, conn, want->owner_id, &blocklist, error) &&
		(self->info->read_disk == NULL || self->info->read_disk(self->data, conn, want, error));
	for (i = 0; ok && i < profile_ids->len; i++) {
		g_autoptr(GError) local = NULL;

		loaded[i] = axis_quality_store_load(conn, g_array_index(profile_ids, gint64, i), &profiles[i], &local) &&
			axis_quality_profile_check(&profiles[i], NULL);
	}
	axis_db_pool_release(self->pool, conn);
	if (!ok)
		return FALSE;

	for (i = 0; i < candidates->len; i++)
		g_ptr_array_add(considered, considered_of(self, want, blocklist, g_ptr_array_index(candidates, i),
			&releases[i]));
	around_init(self, g_get_real_time(), &around);
	*tries = g_ptr_array_new_with_free_func((GDestroyNotify)axis_acquire_profile_try_free);
	for (k = 0; k < profile_ids->len; k++) {
		AxisAcquireProfileTry *attempt = g_new0(AxisAcquireProfileTry, 1);

		attempt->profile_id = g_array_index(profile_ids, gint64, k);
		attempt->usable = loaded[k];
		attempt->accepted = g_array_new(FALSE, TRUE, sizeof(gboolean));
		for (i = 0; i < considered->len; i++) {
			AxisAcquireConsidered *c = g_ptr_array_index(considered, i);
			g_autoptr(AxisQualityVerdict) verdict = NULL;
			AxisQualityCandidate input;
			AxisQualityContext context;
			AxisQualityTitle title;
			gboolean accepted = FALSE;

			if (!loaded[k]) {
				g_array_append_val(attempt->accepted, accepted);
				if (attempt->reason == NULL)
					attempt->reason = g_strdup("The profile cannot be used: its definition does not validate.");
				continue;
			}
			/* As decide() does, each with its own file and runtime when the
			 * module decides each release so. */
			memset(&title, 0, sizeof(title));
			title.noun = self->info->decide_each && c->noun != NULL ? c->noun : noun(self);
			title.runtime_minutes = self->info->decide_each ? c->runtime_minutes : want->runtime_minutes;
			title.units = self->info->decide_each ? c->units : 0;
			around_context(&around, self, &profiles[k], &title, self->info->decide_each ? c->disk :
				want->on_disk ? &want->disk : NULL,
				self->info->decide_each ? c->wait_since_us : want->wait_since_us, &context);
			candidate_input(c, &input);
			verdict = axis_quality_decide_one(&context, &input);
			accepted = verdict != NULL && verdict->accepted && !c->blocklisted && !c->rejected;
			g_array_append_val(attempt->accepted, accepted);
			if (accepted) {
				attempt->n_accepted++;
			} else if (attempt->reason == NULL) {
				if (c->blocklisted) {
					g_autofree gchar *why = axis_acquire_block_words(c->block_reason, c->block_by);

					attempt->reason = g_strdup_printf("It is on the blocklist: %s.", why);
				}
				else if (c->rejected && c->reject_text != NULL)
					attempt->reason = g_strdup(c->reject_text);
				else if (verdict != NULL && verdict->reasons->len > 0)
					attempt->reason = g_strdup(((const AxisQualityReason *)
						g_ptr_array_index(verdict->reasons, 0))->text);
			}
		}
		g_ptr_array_add(*tries, attempt);
	}
	around_clear(&around);
	return TRUE;
}
