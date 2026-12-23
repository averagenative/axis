/*
 * axis-meta-signin.c - signing Axis in to a provider by the device
 * authorization grant, keeping its rotating refresh token safe, its day's
 * budget, and its queries
 * SPDX-License-Identifier: AGPL-3.0-or-later
 *
 * (add-books-module, task 1.3.)  A provider with AxisMetaProviderInfo.signin
 * (Hardcover) is asked with an access token that Axis gets by a person's
 * approval (RFC 8628): Axis shows a code and the provider's address, a
 * person types the code there and approves Axis, and a thread of its own
 * polls the token endpoint until they have.  The answer holds an access
 * token, kept in memory only, and a refresh token, kept as the secret,
 * internal setting "metadata.<name>_refresh_token" (never on the Settings
 * page, never given by the environment).  Neither is ever put in a message,
 * a log line, a page or a job; both are wiped when dropped.  This file is the
 * only one that sends the sign-in's requests and the provider's queries
 * (tests/test-http.c's /http/oauth/one-call-site).
 *
 * The refresh token rotates: every renewal returns a new one, and a token
 * sent twice revokes the whole chain at the provider.  So a renewal goes:
 *
 *  1. A new refresh token already got but not stored yet (step 7's store
 *     failed) is stored first, and its access token taken, with no request.
 *  2. The stored refresh token is read.
 *  3. The provider's budget is waited for.
 *  4. meta_signin.renewing_since is set, durably.
 *  5. The token is taken out of the store (its setting cleared), durably.
 *     Either write failing: the mark is cleared, and nothing is sent.
 *  6. The refresh is sent, and not cancelled by the daemon's stop (its
 *     answer is waited for, within the request's deadline).
 *  7. A 2xx with both tokens: the new refresh token is stored, durably,
 *     before the new access token is used; then the mark is cleared.  When
 *     the store fails, both new tokens are kept in memory, unused, and step 1
 *     stores them with the next query (should the daemon stop first, the
 *     sign-in is lost).  Not sent at all (AxisHttpResponse.sent): the old
 *     token is put back and the mark cleared.  A 429, or a 503 with
 *     Retry-After: put back too (assumption 4 of
 *     axis-meta-hardcover-assumed.h), and the provider paused.  Any other
 *     4xx: refused: the sign-in ends, recorded so.  Sent but not answered, a
 *     408, a 5xx, or a 2xx that cannot be read: the token may have been
 *     spent, so it is never sent again: the sign-in is lost, recorded so.
 *  8. At the first use after the daemon starts, a mark with a token stored
 *     means step 6 never happened or step 7 stored the new token: the token
 *     stored is good, and the mark is cleared.  A mark without a token:
 *     lost.
 *  9. One renewal at a time in the daemon (AxisMetaSignin.busy): the others
 *     wait for it and take its outcome.
 * 10. A query answered 401 brings one renewal and one more try.
 *
 * The day's budget: the provider's RateLimit headers say what is left of the
 * day and of the minute; without them, Axis counts its own queries since
 * midnight UTC against AxisMetaSigninInfo.day_budget.  A spent day refuses
 * a query before anything is sent; a spent minute pauses the provider as a
 * Retry-After does.
 */

#include "meta/axis-meta-private.h"

#include <string.h>

#include "meta/axis-meta-json.h"
#include "meta/axis-meta-limit.h"
#include "meta/axis-meta-oauth-parse.h"

/* An access token is renewed this long before it expires. */
#define RENEW_MARGIN_US (G_GINT64_CONSTANT(3600) * G_USEC_PER_SEC)

/* A waiter takes the outcome of a renewal that failed this recently,
 * rather than sending another. */
#define FAILED_RECENTLY_US (G_GINT64_CONSTANT(5) * G_USEC_PER_SEC)

#define EPOCH_US(column) "(extract(epoch FROM " column ") * 1000000)::bigint"

struct _AxisMetaSignin
{
	GMutex        lock;
	GCond         changed;		/* (lock) busy ended, the poller stopped, a cancel */
	gboolean      busy;		/* (lock) a renewal, a sign-out, a sign-in being stored, the check */
	gboolean      checked;		/* (lock) the store's state was checked since the start (step 8) */
	gboolean      renewing;		/* (lock) a renewal is under way: the token is out of the store */
	/* The last renewal that failed: when (monotonic), its code, its message. */
	gint64        failed_us;	/* (lock) */
	gint          failed_code;	/* (lock) */
	gchar        *failed_text;	/* (lock) */
	/* A sign-in waiting for a person. */
	GThread      *poller;		/* (lock) */
	gboolean      poller_done;	/* (lock) */
	GCancellable *poll_cancel;	/* (lock) */
	gchar        *device_code;	/* (lock) SECRET, wiped */
	gchar        *user_code;	/* (lock) */
	gchar        *link;		/* (lock) */
	gchar        *link_complete;	/* (lock) */
	gint64        expires_us;	/* (lock) real time */
	gint64        interval_ms;	/* (lock) */
	gchar        *problem;		/* (lock) what ended the last sign-in, safe to show */
	/* The tokens in memory. */
	gchar        *access;		/* (lock) SECRET, wiped */
	gint64        access_until_us;	/* (lock) real time */
	gchar        *spare_refresh;	/* (lock) SECRET: got, not stored yet (step 1) */
	gchar        *spare_access;	/* (lock) SECRET, nullable */
	gint64        spare_until_us;	/* (lock) */
	/* The day's budget. */
	gint64        day_limit;	/* (lock) the provider's, or -1 */
	gint64        day_remaining;	/* (lock) the provider's, or -1 */
	gint64        day_reset_us;	/* (lock) real time, or 0 */
	gint64        day_number;	/* (lock) the UTC day of day_count */
	gint64        day_count;	/* (lock) queries sent that day */
	gint64        share_count;	/* (lock) of them, asked with a share (the refresh of follows) */
};

typedef struct _AxisMetaSignin AxisMetaSignin;

static void
wipe(gchar **secret)
{
	axis_meta_secret_free(*secret);
	*secret = NULL;
}

AxisMetaSignin *
axis_meta_signin_new(void)
{
	AxisMetaSignin *s = g_new0(AxisMetaSignin, 1);

	g_mutex_init(&s->lock);
	g_cond_init(&s->changed);
	s->day_limit = -1;
	s->day_remaining = -1;
	return s;
}

/* With the lock held. */
static void
forget_device(AxisMetaSignin *s)
{
	wipe(&s->device_code);
	g_clear_pointer(&s->user_code, g_free);
	g_clear_pointer(&s->link, g_free);
	g_clear_pointer(&s->link_complete, g_free);
	s->expires_us = 0;
}

/* With the lock held. */
static void
forget_tokens(AxisMetaSignin *s)
{
	wipe(&s->access);
	s->access_until_us = 0;
	wipe(&s->spare_refresh);
	wipe(&s->spare_access);
	s->spare_until_us = 0;
}

void
axis_meta_signin_free(AxisMetaSignin *s)
{
	if (s == NULL)
		return;
	if (s->poller != NULL)
		g_thread_join(s->poller);
	forget_device(s);
	forget_tokens(s);
	g_clear_object(&s->poll_cancel);
	g_free(s->problem);
	g_free(s->failed_text);
	g_mutex_clear(&s->lock);
	g_cond_clear(&s->changed);
	g_free(s);
}

void
axis_meta_signin_stop(AxisMetaProviderEntry *provider)
{
	AxisMetaSignin *s = provider->signin;
	GThread *poller;

	g_mutex_lock(&s->lock);
	if (s->poll_cancel != NULL)
		g_cancellable_cancel(s->poll_cancel);
	g_cond_broadcast(&s->changed);
	poller = g_steal_pointer(&s->poller);
	g_mutex_unlock(&s->lock);
	if (poller != NULL)
		g_thread_join(poller);
}

/* ── The store ──────────────────────────────────────────────────── */

/* The public client's id, or %NULL when none is set. */
static gchar *
client_id_of(
	AxisMeta                    *self,
	const AxisMetaProviderEntry *provider
){
	const AxisMetaSigninInfo *signin = provider->info->signin;
	gchar *id;

	/* The client's setting is the module's that has the provider (Books):
	 * without it, that module is not there, and there is no sign-in. */
	if (self->settings == NULL || axis_settings_lookup(self->settings, signin->client_setting, NULL) == NULL)
		return NULL;
	id = axis_settings_get_string(self->settings, signin->client_setting);
	if (id != NULL && id[0] != '\0')
		return id;
	g_free(id);
	return signin->client_default != NULL && signin->client_default[0] != '\0' ? g_strdup(signin->client_default) :
		NULL;
}

/* The stored refresh token, or %NULL; free with axis_meta_secret_free(). */
static gchar *
stored_refresh(
	AxisMeta                    *self,
	const AxisMetaProviderEntry *provider
){
	gchar *token;

	if (self->settings == NULL || axis_settings_lookup(self->settings, provider->refresh_setting, NULL) == NULL)
		return NULL;
	token = axis_settings_get_string(self->settings, provider->refresh_setting);
	if (token != NULL && token[0] == '\0') {
		axis_meta_secret_free(token);
		return NULL;
	}
	return token;
}

static gboolean
store_refresh(
	AxisMeta                    *self,
	const AxisMetaProviderEntry *provider,
	const gchar                 *token
){
	g_autoptr(GError) local = NULL;

	if (self->settings == NULL || axis_settings_lookup(self->settings, provider->refresh_setting, NULL) == NULL)
		return FALSE;
	if (!axis_settings_set(self->settings, provider->refresh_setting, token, &local)) {
		/* The message names no value: a secret's never is. */
		g_warning("%s: the sign-in could not be stored: %s", provider->info->label, local->message);
		return FALSE;
	}
	return TRUE;
}

static gboolean
forget_refresh(
	AxisMeta                    *self,
	const AxisMetaProviderEntry *provider
){
	g_autoptr(GError) local = NULL;

	if (self->settings == NULL || axis_settings_lookup(self->settings, provider->refresh_setting, NULL) == NULL)
		return TRUE;
	if (!axis_settings_clear(self->settings, provider->refresh_setting, &local)) {
		g_warning("%s: the sign-in could not be taken out of the store: %s", provider->info->label, local->message);
		return FALSE;
	}
	return TRUE;
}

typedef enum
{
	RECORD_RENEWING,	/* step 4 */
	RECORD_RENEWED,		/* the mark cleared */
	RECORD_SIGNED_IN,
	RECORD_REFUSED,
	RECORD_LOST,
	RECORD_SIGNED_OUT
} Record;

static const gchar *const record_sql[] = {
	"INSERT INTO meta_signin (provider, renewing_since) VALUES ($1, now()) ON CONFLICT (provider) DO UPDATE"
	" SET renewing_since = now(), updated_at = now()",
	"UPDATE meta_signin SET renewing_since = NULL, signed_in_at = coalesce(signed_in_at, now()), ended_at = NULL,"
	" ended_why = NULL, updated_at = now() WHERE provider = $1",
	"INSERT INTO meta_signin (provider, signed_in_at) VALUES ($1, now()) ON CONFLICT (provider) DO UPDATE"
	" SET signed_in_at = now(), renewing_since = NULL, ended_at = NULL, ended_why = NULL, updated_at = now()",
	"INSERT INTO meta_signin (provider, ended_at, ended_why) VALUES ($1, now(), 'refused') ON CONFLICT (provider)"
	" DO UPDATE SET signed_in_at = NULL, renewing_since = NULL, ended_at = now(), ended_why = 'refused',"
	" updated_at = now()",
	"INSERT INTO meta_signin (provider, ended_at, ended_why) VALUES ($1, now(), 'lost') ON CONFLICT (provider)"
	" DO UPDATE SET signed_in_at = NULL, renewing_since = NULL, ended_at = now(), ended_why = 'lost',"
	" updated_at = now()",
	"DELETE FROM meta_signin WHERE provider = $1",
};

/* Writes @what, durably; without a database (unit tests) there is nothing
 * to write. */
static gboolean
record(
	AxisMeta                    *self,
	const AxisMetaProviderEntry *provider,
	Record                       what
){
	g_autoptr(GError) local = NULL;
	const gchar *params[1];

	if (self->pool == NULL)
		return TRUE;
	params[0] = provider->info->name;
	if (!axis_db_pool_exec(self->pool, record_sql[what], 1, params, NULL, &local)) {
		g_warning("%s: the state of the sign-in could not be stored: %s", provider->info->label, local->message);
		return FALSE;
	}
	return TRUE;
}

/* With the lock held: waits until nothing else is busy, then is. */
static void
begin_busy(AxisMetaSignin *s)
{
	while (s->busy)
		g_cond_wait(&s->changed, &s->lock);
	s->busy = TRUE;
}

/* With the lock held. */
static void
end_busy(AxisMetaSignin *s)
{
	s->busy = FALSE;
	g_cond_broadcast(&s->changed);
}

/* Step 8, once after the start: a renewal the daemon stopped in. */
static void
check_once(
	AxisMeta              *self,
	AxisMetaProviderEntry *provider
){
	AxisMetaSignin *s = provider->signin;
	g_autoptr(AxisDbResult) result = NULL;
	g_autoptr(GError) local = NULL;
	const gchar *params[1];
	gboolean ok = TRUE;

	g_mutex_lock(&s->lock);
	if (s->checked) {
		g_mutex_unlock(&s->lock);
		return;
	}
	begin_busy(s);
	g_mutex_unlock(&s->lock);
	params[0] = provider->info->name;
	if (self->pool != NULL) {
		ok = axis_db_pool_exec(self->pool, "SELECT renewing_since IS NOT NULL FROM meta_signin WHERE provider = $1", 1,
			params, &result, &local);
		if (!ok)
			g_warning("%s: the state of the sign-in could not be read: %s", provider->info->label, local->message);
	}
	if (ok && result != NULL && axis_db_result_get_n_rows(result) > 0) {
		gboolean renewing = FALSE;

		axis_db_result_get_boolean(result, 0, 0, &renewing);
		if (renewing) {
			gchar *token = stored_refresh(self, provider);

			if (token != NULL) {
				ok = record(self, provider, RECORD_RENEWED);
			} else {
				g_warning("%s: the daemon stopped while the sign-in was being renewed, and the answer was lost: "
					"sign in again on the Book details page", provider->info->label);
				ok = record(self, provider, RECORD_LOST);
			}
			axis_meta_secret_free(token);
		}
	}
	g_mutex_lock(&s->lock);
	s->checked = ok;
	end_busy(s);
	g_mutex_unlock(&s->lock);
}

/* ── The day's budget ───────────────────────────────────────────── */

/* With the lock held: the count of today, a new day starting it again. */
static void
roll_day(AxisMetaSignin *s)
{
	gint64 now = g_get_real_time();
	gint64 today = now / (G_GINT64_CONSTANT(86400) * G_USEC_PER_SEC);

	if (today != s->day_number) {
		s->day_number = today;
		s->day_count = 0;
		s->share_count = 0;
	}
	if (s->day_reset_us != 0 && now >= s->day_reset_us) {
		/* The provider's day renewed: what it said is old. */
		s->day_limit = -1;
		s->day_remaining = -1;
		s->day_reset_us = 0;
	}
}

/* With the lock held. */
static void
budget_of(
	AxisMetaSignin             *s,
	const AxisMetaProviderInfo *info,
	gint64                     *limit,
	gint64                     *used,
	gint64                     *reset_us,
	gboolean                   *from_provider
){
	roll_day(s);
	*from_provider = s->day_remaining >= 0;
	*limit = s->day_limit >= 0 ? s->day_limit : info->signin->day_budget;
	if (*from_provider) {
		*used = MAX(*limit - s->day_remaining, 0);
		*reset_us = s->day_reset_us;
	} else {
		*used = s->day_count;
		*reset_us = (s->day_number + 1) * 86400 * G_USEC_PER_SEC;
	}
}

/* With the lock held. */
static gboolean
day_spent(
	AxisMetaSignin             *s,
	const AxisMetaProviderInfo *info
){
	gint64 limit;
	gint64 used;
	gint64 reset_us;
	gboolean from_provider;

	budget_of(s, info, &limit, &used, &reset_us, &from_provider);
	return from_provider ? s->day_remaining <= 0 : used >= limit;
}

/* What an answer's RateLimit headers say. */
static void
note_limits(
	AxisMetaFetch          *fetch,
	const AxisHttpResponse *response
){
	AxisMetaSignin *s = fetch->provider->signin;
	AxisMetaRatelimit limits;

	if (!axis_meta_ratelimit_parse(response->ratelimit_policy, response->ratelimit, &limits))
		return;
	g_mutex_lock(&s->lock);
	roll_day(s);
	if (limits.day_remaining >= 0) {
		s->day_remaining = limits.day_remaining;
		s->day_limit = limits.day_limit >= 0 ? limits.day_limit : s->day_limit;
		s->day_reset_us = limits.day_reset_s >= 0 ?
			g_get_real_time() + MIN(limits.day_reset_s, 86400) * G_USEC_PER_SEC : 0;
		if (s->day_reset_us == 0)
			s->day_reset_us = (s->day_number + 1) * 86400 * G_USEC_PER_SEC;
	}
	g_mutex_unlock(&s->lock);
	if (limits.minute_remaining == 0 && limits.minute_reset_s > 0) {
		g_autofree gchar *message = g_strdup_printf("%s's requests for this minute are used up",
			fetch->provider->info->label);

		axis_meta_limiter_pause(fetch->provider->limiter, MIN(limits.minute_reset_s, 3600), message);
	}
}

static gchar *
time_text(gint64 real_us)
{
	g_autoptr(GDateTime) when = g_date_time_new_from_unix_utc(real_us / G_USEC_PER_SEC);

	return when != NULL ? g_date_time_format(when, "%H:%M UTC") : g_strdup("later");
}

/* ── The sign-in's requests ─────────────────────────────────────── */

/* One request of the sign-in: the provider's budget is the caller's to
 * take.  With @keep_going, the daemon's stop does not cancel it. */
static gboolean
oauth_post(
	AxisMetaFetch     *fetch,
	AxisHttpOauthStep  step,
	const gchar       *client_id,
	const gchar       *value,
	gboolean           keep_going,
	GBytes           **body,
	AxisHttpResponse  *response,
	GError           **error
){
	g_autofree gchar *agent = axis_meta_fetch_user_agent(fetch->meta, fetch->provider);
	AxisHttpConfig config = axis_meta_fetch_config(fetch, FALSE, NULL, value, agent);

	config.secret_name = "sign-in";
	config.max_bytes = AXIS_META_OAUTH_MAX_SECRET_BYTES * 4;
	if (keep_going)
		config.cancellable = NULL;
	return axis_http_post_oauth(&config, step, client_id, value, body, response, error);
}

/* A fetch for the sign-in's own requests, outside any question. */
static void
fetch_init(
	AxisMetaFetch         *fetch,
	AxisMeta              *self,
	AxisMetaProviderEntry *provider,
	GCancellable          *cancellable
){
	guint request = self->tuning.request_timeout_ms != 0 ? self->tuning.request_timeout_ms :
		AXIS_META_REQUEST_TIMEOUT_MS;

	memset(fetch, 0, sizeof(*fetch));
	fetch->meta = self;
	fetch->provider = provider;
	fetch->cancellable = cancellable;
	fetch->deadline_us = g_get_monotonic_time() + ((gint64)request + 5000) * 1000;
}

/* ── Renewing ───────────────────────────────────────────────────── */

static void
ended(
	AxisMeta              *self,
	AxisMetaProviderEntry *provider,
	gboolean               refused
){
	AxisMetaSignin *s = provider->signin;

	g_mutex_lock(&s->lock);
	forget_tokens(s);
	g_mutex_unlock(&s->lock);
	if (refused)
		g_warning("%s refused Axis's sign-in: nothing is sent to it until a person signs in again on the Book details "
			"page", provider->info->label);
	else
		g_warning("%s: the answer to the renewal of Axis's sign-in was lost, so the sign-in may have been spent and is "
			"not used again: sign in again on the Book details page", provider->info->label);
	record(self, provider, refused ? RECORD_REFUSED : RECORD_LOST);
}

/* Puts a refresh token that was not spent back in the store, or keeps it
 * in memory for step 1 when the store fails. */
static void
put_back(
	AxisMeta              *self,
	AxisMetaProviderEntry *provider,
	gchar                 *token
){
	AxisMetaSignin *s = provider->signin;

	if (store_refresh(self, provider, token)) {
		record(self, provider, RECORD_RENEWED);
		axis_meta_secret_free(token);
		return;
	}
	g_mutex_lock(&s->lock);
	wipe(&s->spare_refresh);
	wipe(&s->spare_access);
	s->spare_refresh = token;
	g_mutex_unlock(&s->lock);
}

static void
set_not_kept(
	const AxisMetaProviderInfo  *info,
	GError                     **error
){
	g_set_error(error, AXIS_META_ERROR, AXIS_META_ERROR_UNAVAILABLE,
		"Axis could not keep its new sign-in to %s in the database; it tries again with the next question",
		info->label);
}

/* Steps 1 to 7, with s->busy owned. */
static gboolean
renew(
	AxisMetaFetch  *fetch,
	gchar         **access,
	GError        **error
){
	AxisMeta *self = fetch->meta;
	AxisMetaProviderEntry *provider = fetch->provider;
	const AxisMetaProviderInfo *info = provider->info;
	AxisMetaSignin *s = provider->signin;
	g_autoptr(GBytes) body = NULL;
	g_autoptr(GError) local = NULL;
	g_autofree gchar *client = NULL;
	AxisMetaOauthTokens tokens;
	AxisHttpResponse response;
	gchar *spare_refresh;
	gchar *spare_access;
	gint64 spare_until;
	gchar *token;
	gboolean ok;
	guint status;

	*access = NULL;
	/* 1. */
	g_mutex_lock(&s->lock);
	spare_refresh = g_steal_pointer(&s->spare_refresh);
	spare_access = g_steal_pointer(&s->spare_access);
	spare_until = s->spare_until_us;
	g_mutex_unlock(&s->lock);
	if (spare_refresh != NULL) {
		if (!store_refresh(self, provider, spare_refresh)) {
			g_mutex_lock(&s->lock);
			s->spare_refresh = spare_refresh;
			s->spare_access = spare_access;
			g_mutex_unlock(&s->lock);
			set_not_kept(info, error);
			return FALSE;
		}
		record(self, provider, RECORD_RENEWED);
		axis_meta_secret_free(spare_refresh);
		if (spare_access != NULL) {
			g_mutex_lock(&s->lock);
			wipe(&s->access);
			s->access = spare_access;
			s->access_until_us = spare_until;
			*access = g_strdup(spare_access);
			g_mutex_unlock(&s->lock);
			return TRUE;
		}
	}
	/* 2. */
	client = client_id_of(self, provider);
	token = stored_refresh(self, provider);
	if (client == NULL || token == NULL) {
		axis_meta_secret_free(token);
		g_set_error(error, AXIS_META_ERROR, AXIS_META_ERROR_NO_KEY,
			"Axis is not signed in to %s: sign in on the Book details page", info->label);
		return FALSE;
	}
	/* 3. */
	if (!axis_meta_fetch_take_token(fetch, error)) {
		axis_meta_secret_free(token);
		return FALSE;
	}
	/* 4. and 5. */
	if (!record(self, provider, RECORD_RENEWING)) {
		axis_meta_secret_free(token);
		g_set_error(error, AXIS_META_ERROR, AXIS_META_ERROR_FAILED,
			"Axis could not note the renewal of its sign-in to %s in the database, so it did not renew it",
			info->label);
		return FALSE;
	}
	g_mutex_lock(&s->lock);
	s->renewing = TRUE;
	g_mutex_unlock(&s->lock);
	if (!forget_refresh(self, provider)) {
		record(self, provider, RECORD_RENEWED);
		g_mutex_lock(&s->lock);
		s->renewing = FALSE;
		g_mutex_unlock(&s->lock);
		axis_meta_secret_free(token);
		g_set_error(error, AXIS_META_ERROR, AXIS_META_ERROR_FAILED,
			"Axis could not take its sign-in to %s out of the database before renewing it, so it did not renew it",
			info->label);
		return FALSE;
	}
	/* 6. */
	ok = oauth_post(fetch, AXIS_HTTP_OAUTH_REFRESH, client, token, TRUE, &body, &response, &local);
	note_limits(fetch, &response);
	status = response.status;
	/* 7. */
	if (ok) {
		gsize length = 0;
		const gchar *data = g_bytes_get_data(body, &length);

		axis_meta_limiter_answered(provider->limiter);
		axis_http_response_clear(&response);
		axis_meta_secret_free(token);
		if (!axis_meta_oauth_parse_tokens(data, length, &tokens)) {
			ended(self, provider, FALSE);
			g_mutex_lock(&s->lock);
			s->renewing = FALSE;
			g_mutex_unlock(&s->lock);
			g_set_error(error, AXIS_META_ERROR, AXIS_META_ERROR_NO_KEY,
				"%s's answer to the renewal of Axis's sign-in could not be read, so the sign-in is lost: sign in "
				"again on the Book details page", info->label);
			return FALSE;
		}
		if (!store_refresh(self, provider, tokens.refresh_token)) {
			g_mutex_lock(&s->lock);
			wipe(&s->spare_refresh);
			wipe(&s->spare_access);
			s->spare_refresh = g_steal_pointer(&tokens.refresh_token);
			s->spare_access = g_steal_pointer(&tokens.access_token);
			s->spare_until_us = g_get_real_time() + (gint64)tokens.expires_in * G_USEC_PER_SEC;
			wipe(&s->access);
			s->renewing = FALSE;
			g_mutex_unlock(&s->lock);
			axis_meta_oauth_tokens_clear(&tokens);
			set_not_kept(info, error);
			return FALSE;
		}
		record(self, provider, RECORD_RENEWED);
		g_mutex_lock(&s->lock);
		wipe(&s->access);
		s->access = g_steal_pointer(&tokens.access_token);
		s->access_until_us = g_get_real_time() + (gint64)tokens.expires_in * G_USEC_PER_SEC;
		s->renewing = FALSE;
		*access = g_strdup(s->access);
		g_mutex_unlock(&s->lock);
		axis_meta_oauth_tokens_clear(&tokens);
		return TRUE;
	}
	g_mutex_lock(&s->lock);
	wipe(&s->access);
	g_mutex_unlock(&s->lock);
	if (!response.sent && status == 0) {
		/* Certainly not sent: the token is good. */
		put_back(self, provider, token);
		axis_meta_fetch_report_failure(fetch, &response, local, error);
	} else if (status == 429 || (status == 503 && response.retry_after_s >= 0)) {
		put_back(self, provider, token);
		axis_meta_fetch_report_failure(fetch, &response, local, error);
	} else if (status >= 400 && status < 500 && status != 408) {
		axis_meta_secret_free(token);
		axis_meta_limiter_answered(provider->limiter);
		ended(self, provider, TRUE);
		g_set_error(error, AXIS_META_ERROR, AXIS_META_ERROR_NO_KEY,
			"%s refused Axis's sign-in: sign in again on the Book details page", info->label);
	} else {
		axis_meta_secret_free(token);
		ended(self, provider, FALSE);
		if (status != 0)
			axis_meta_limiter_answered(provider->limiter);
		else
			axis_meta_limiter_failed(provider->limiter, local != NULL ? local->message : "no answer");
		g_set_error(error, AXIS_META_ERROR, AXIS_META_ERROR_NO_KEY,
			"the answer to the renewal of Axis's sign-in to %s was lost, so the sign-in may have been spent and is "
			"not used again: sign in again on the Book details page", info->label);
	}
	axis_http_response_clear(&response);
	g_mutex_lock(&s->lock);
	s->renewing = FALSE;
	g_mutex_unlock(&s->lock);
	return FALSE;
}

/* With the lock held: a copy of the access token in memory, unless it is
 * old or it is @stale (one just refused). */
static gchar *
held_access(
	AxisMetaSignin *s,
	const gchar    *stale
){
	if (s->access == NULL || g_get_real_time() >= s->access_until_us - RENEW_MARGIN_US ||
	    (stale != NULL && strcmp(s->access, stale) == 0))
		return NULL;
	return g_strdup(s->access);
}

/* The access token to send: the one held, or one from a renewal (step 9:
 * one at a time; whoever waited for it takes its outcome). */
static gboolean
current_access(
	AxisMetaFetch  *fetch,
	const gchar    *stale,
	gchar         **access,
	gboolean       *fresh,
	GError        **error
){
	AxisMetaSignin *s = fetch->provider->signin;
	GError *local = NULL;
	gboolean waited = FALSE;
	gboolean ok;

	*access = NULL;
	*fresh = FALSE;
	g_mutex_lock(&s->lock);
	while (s->busy) {
		waited = TRUE;
		if (!g_cond_wait_until(&s->changed, &s->lock, fetch->deadline_us)) {
			g_mutex_unlock(&s->lock);
			g_set_error(error, AXIS_META_ERROR, AXIS_META_ERROR_UNAVAILABLE,
				"the renewal of Axis's sign-in to %s did not end in time", fetch->provider->info->label);
			return FALSE;
		}
	}
	*access = held_access(s, stale);
	if (*access != NULL) {
		g_mutex_unlock(&s->lock);
		return TRUE;
	}
	if (waited && s->failed_text != NULL && g_get_monotonic_time() - s->failed_us < FAILED_RECENTLY_US) {
		g_set_error_literal(error, AXIS_META_ERROR, s->failed_code, s->failed_text);
		g_mutex_unlock(&s->lock);
		return FALSE;
	}
	s->busy = TRUE;
	g_mutex_unlock(&s->lock);

	ok = renew(fetch, access, &local);

	g_mutex_lock(&s->lock);
	g_clear_pointer(&s->failed_text, g_free);
	if (!ok) {
		s->failed_us = g_get_monotonic_time();
		s->failed_code = local->code;
		s->failed_text = g_strdup(local->message);
	}
	end_busy(s);
	g_mutex_unlock(&s->lock);
	if (!ok) {
		g_propagate_error(error, local);
		return FALSE;
	}
	*fresh = TRUE;
	return TRUE;
}

/* ── Queries ────────────────────────────────────────────────────── */

static gboolean
query_once(
	AxisMetaFetch                  *fetch,
	const gchar                    *access,
	gboolean                        quiet_401,
	const gchar                    *document,
	const AxisHttpGraphqlVariable  *variables,
	guint                           n_variables,
	GBytes                        **body,
	guint                          *status,
	GError                        **error
){
	AxisMetaProviderEntry *provider = fetch->provider;
	const AxisMetaProviderInfo *info = provider->info;
	AxisMetaSignin *s = provider->signin;
	g_autofree gchar *agent = NULL;
	g_autoptr(GError) local = NULL;
	AxisHttpResponse response;
	AxisHttpConfig config;
	AxisMetaOauthError refusal;
	gchar *auth;
	gboolean ok;

	*status = 0;
	if (!axis_meta_fetch_take_token(fetch, error))
		return FALSE;
	auth = g_strconcat("Bearer ", access, NULL);
	agent = axis_meta_fetch_user_agent(fetch->meta, provider);
	config = axis_meta_fetch_config(fetch, FALSE, auth, access, agent);
	config.traffic = AXIS_OUTBOUND_TRAFFIC_METADATA;
	config.auth_header = "Authorization";
	config.secret_name = "access token";
	g_mutex_lock(&s->lock);
	roll_day(s);
	s->day_count++;
	if (fetch->share_limit > 0)
		s->share_count++;
	g_mutex_unlock(&s->lock);
	ok = axis_http_post_graphql(&config, document, variables, n_variables, body, &response, &local);
	axis_meta_secret_free(auth);
	note_limits(fetch, &response);
	*status = response.status;
	if (ok) {
		gsize length = 0;
		const gchar *data = g_bytes_get_data(*body, &length);
		AxisMetaGraphqlRefusal kind = AXIS_META_GRAPHQL_ANSWERED;
		gchar *refresh = stored_refresh(fetch->meta, provider);
		gchar *spare;
		const gchar *secrets[4];
		guint n = 0;
		gboolean answered;

		/* What the provider says in its errors may give back a token: none of
		 * Axis's is kept or shown, whole or in part (add-books-module, 12.5). */
		g_mutex_lock(&s->lock);
		spare = g_strdup(s->spare_refresh);
		g_mutex_unlock(&s->lock);
		secrets[n++] = access;
		if (refresh != NULL)
			secrets[n++] = refresh;
		if (spare != NULL)
			secrets[n++] = spare;
		secrets[n] = NULL;
		answered = axis_meta_json_graphql_answered(info->label, data, length, secrets, &kind, &local);
		axis_meta_secret_free(refresh);
		axis_meta_secret_free(spare);

		/* A 2xx is an answer for the limiter, whatever its "errors" say: an
		 * error that the question no longer fits the schema cannot be read;
		 * one that the sign-in was refused is as an HTTP 401; any other is
		 * the provider's trouble, tried again later but no back-off for every
		 * question (add-books-module, design.md, "Reading Hardcover's
		 * answers"). */
		axis_meta_limiter_answered(provider->limiter);
		if (!answered) {
			g_clear_pointer(body, g_bytes_unref);
			axis_http_response_clear(&response);
			if (kind != AXIS_META_GRAPHQL_SIGNIN) {
				g_propagate_error(error, g_steal_pointer(&local));
				return FALSE;
			}
			*status = 401;
			if (quiet_401)
				g_set_error(error, AXIS_HTTP_ERROR, AXIS_HTTP_ERROR_STATUS, "%s", local->message);
			else
				g_set_error(error, AXIS_META_ERROR, AXIS_META_ERROR_UNAVAILABLE,
					"%s refused the access token it had just given Axis; it is asked again later", info->label);
			return FALSE;
		}
		axis_http_response_clear(&response);
		return TRUE;
	}
	refusal = axis_meta_oauth_error_of(response.refusal);
	if (g_error_matches(local, AXIS_HTTP_ERROR, AXIS_HTTP_ERROR_STATUS) && response.status == 401) {
		axis_meta_limiter_answered(provider->limiter);
		if (quiet_401)
			g_propagate_error(error, g_steal_pointer(&local));
		else
			g_set_error(error, AXIS_META_ERROR, AXIS_META_ERROR_UNAVAILABLE,
				"%s refused the access token it had just given Axis; it is asked again later", info->label);
	} else if (g_error_matches(local, AXIS_HTTP_ERROR, AXIS_HTTP_ERROR_STATUS) && response.status == 403) {
		axis_meta_limiter_answered(provider->limiter);
		g_set_error(error, AXIS_META_ERROR, AXIS_META_ERROR_UNAVAILABLE, refusal == AXIS_META_OAUTH_ERROR_CAPACITY ?
			"%s found the question too large to answer" : refusal == AXIS_META_OAUTH_ERROR_SCOPE ?
			"%s says Axis's sign-in does not allow the question" : "%s refused the question (403)", info->label);
	} else {
		axis_meta_fetch_report_failure(fetch, &response, local, error);
	}
	axis_http_response_clear(&response);
	return FALSE;
}

gboolean
axis_meta_fetch_graphql(
	AxisMetaFetch                  *fetch,
	const gchar                    *document,
	const AxisHttpGraphqlVariable  *variables,
	guint                           n_variables,
	GBytes                        **body,
	GError                        **error
){
	AxisMetaProviderEntry *provider;
	AxisMetaSignin *s;
	g_autoptr(GError) local = NULL;
	gchar *access = NULL;
	gchar *renewed = NULL;
	gboolean fresh = FALSE;
	guint status = 0;
	gboolean ok;

	g_return_val_if_fail(fetch != NULL && document != NULL && body != NULL, FALSE);

	*body = NULL;
	provider = fetch->provider;
	s = provider->signin;
	if (s == NULL) {
		g_set_error(error, AXIS_META_ERROR, AXIS_META_ERROR_INVALID, "%s is not asked with a sign-in",
			provider->info->label);
		return FALSE;
	}
	if (axis_meta_provider_switched_off(fetch->meta, provider)) {
		axis_meta_set_switched_off(provider, AXIS_META_ERROR_UNAVAILABLE, error);
		return FALSE;
	}
	check_once(fetch->meta, provider);
	g_mutex_lock(&s->lock);
	if (day_spent(s, provider->info)) {
		gint64 limit;
		gint64 used;
		gint64 reset_us;
		gboolean from_provider;
		g_autofree gchar *when = NULL;

		budget_of(s, provider->info, &limit, &used, &reset_us, &from_provider);
		g_mutex_unlock(&s->lock);
		when = time_text(reset_us);
		g_set_error(error, AXIS_META_ERROR, AXIS_META_ERROR_RATE_LIMITED,
			"%s's %" G_GINT64_FORMAT " questions for today are used up; it is asked again after %s",
			provider->info->label, limit, when);
		return FALSE;
	}
	/* The refresh of follows keeps to its share, so that a person's
	 * searches and adds keep the rest of the day (add-books-module). */
	if (fetch->share_limit > 0 && s->share_count >= fetch->share_limit) {
		g_autofree gchar *when = time_text((s->day_number + 1) * 86400 * G_USEC_PER_SEC);
		gint64 share = fetch->share_limit;

		g_mutex_unlock(&s->lock);
		g_set_error(error, AXIS_META_ERROR, AXIS_META_ERROR_RATE_LIMITED,
			"the refresh of follows has used its %" G_GINT64_FORMAT " questions of %s for today; it goes on after %s",
			share, provider->info->label, when);
		return FALSE;
	}
	g_mutex_unlock(&s->lock);
	if (!current_access(fetch, NULL, &access, &fresh, error))
		return FALSE;
	ok = query_once(fetch, access, !fresh, document, variables, n_variables, body, &status, &local);
	if (!ok && !fresh && status == 401 && g_error_matches(local, AXIS_HTTP_ERROR, AXIS_HTTP_ERROR_STATUS)) {
		g_clear_error(&local);
		if (!current_access(fetch, access, &renewed, &fresh, error)) {
			axis_meta_secret_free(access);
			return FALSE;
		}
		ok = query_once(fetch, renewed, FALSE, document, variables, n_variables, body, &status, &local);
		axis_meta_secret_free(renewed);
	}
	axis_meta_secret_free(access);
	if (!ok)
		g_propagate_error(error, g_steal_pointer(&local));
	return ok;
}

/* ── Waiting for a person ───────────────────────────────────────── */

/* An address of an answer that may be shown: https on the declared host,
 * with no user, no port and no fragment. */
static gboolean
link_ok(
	const gchar *link,
	const gchar *host
){
	g_autoptr(GUri) uri = link != NULL ? g_uri_parse(link, G_URI_FLAGS_NONE, NULL) : NULL;

	return uri != NULL && g_strcmp0(g_uri_get_scheme(uri), "https") == 0 && g_uri_get_userinfo(uri) == NULL &&
	       g_uri_get_port(uri) == -1 && g_uri_get_fragment(uri) == NULL &&
	       g_ascii_strcasecmp(g_uri_get_host(uri) != NULL ? g_uri_get_host(uri) : "", host) == 0;
}

typedef struct
{
	AxisMeta              *meta;
	AxisMetaProviderEntry *provider;
} Poller;

/* The sign-in approved: the refresh token stored, durably, then the access
 * token taken. */
static void
signed_in(
	AxisMeta              *self,
	AxisMetaProviderEntry *provider,
	AxisMetaOauthTokens   *tokens
){
	AxisMetaSignin *s = provider->signin;
	gint64 until = g_get_real_time() + (gint64)tokens->expires_in * G_USEC_PER_SEC;

	g_mutex_lock(&s->lock);
	begin_busy(s);
	g_mutex_unlock(&s->lock);
	if (store_refresh(self, provider, tokens->refresh_token)) {
		record(self, provider, RECORD_SIGNED_IN);
		g_mutex_lock(&s->lock);
		forget_tokens(s);
		s->access = g_steal_pointer(&tokens->access_token);
		s->access_until_us = until;
	} else {
		record(self, provider, RECORD_SIGNED_IN);
		g_mutex_lock(&s->lock);
		forget_tokens(s);
		s->spare_refresh = g_steal_pointer(&tokens->refresh_token);
		s->spare_access = g_steal_pointer(&tokens->access_token);
		s->spare_until_us = until;
	}
	g_clear_pointer(&s->failed_text, g_free);
	end_busy(s);
	g_mutex_unlock(&s->lock);
	g_message("Axis is signed in to %s", provider->info->label);
}

static gpointer
poll_thread(gpointer data)
{
	Poller *poller = data;
	AxisMeta *self = poller->meta;
	AxisMetaProviderEntry *provider = poller->provider;
	const AxisMetaProviderInfo *info = provider->info;
	AxisMetaSignin *s = provider->signin;
	g_autofree gchar *client = client_id_of(self, provider);
	GCancellable *cancel;
	gint64 next;

	g_free(poller);
	g_mutex_lock(&s->lock);
	cancel = g_object_ref(s->poll_cancel);
	next = g_get_monotonic_time() + s->interval_ms * 1000;
	for (;;) {
		g_autoptr(GBytes) body = NULL;
		g_autoptr(GError) local = NULL;
		AxisHttpResponse response;
		AxisMetaFetch fetch;
		gchar *code;
		gboolean ok;

		while (!g_cancellable_is_cancelled(cancel) && g_get_monotonic_time() < next)
			g_cond_wait_until(&s->changed, &s->lock, next);
		if (g_cancellable_is_cancelled(cancel))
			break;
		if (g_get_real_time() >= s->expires_us) {
			g_free(s->problem);
			s->problem = g_strdup("The code expired before Axis was approved. Start the sign-in again.");
			break;
		}
		if (client == NULL) {
			g_free(s->problem);
			s->problem = g_strdup("Axis has no client id for the sign-in.");
			break;
		}
		code = g_strdup(s->device_code);
		g_mutex_unlock(&s->lock);

		fetch_init(&fetch, self, provider, cancel);
		ok = axis_meta_fetch_take_token(&fetch, &local) &&
			oauth_post(&fetch, AXIS_HTTP_OAUTH_POLL, client, code, FALSE, &body, &response, &local);
		axis_meta_secret_free(code);
		if (ok) {
			gsize length = 0;
			const gchar *text = g_bytes_get_data(body, &length);
			AxisMetaOauthTokens tokens;

			axis_meta_limiter_answered(provider->limiter);
			axis_http_response_clear(&response);
			if (axis_meta_oauth_parse_tokens(text, length, &tokens)) {
				signed_in(self, provider, &tokens);
				axis_meta_oauth_tokens_clear(&tokens);
				g_mutex_lock(&s->lock);
				g_clear_pointer(&s->problem, g_free);
				break;
			}
			g_mutex_lock(&s->lock);
			g_free(s->problem);
			s->problem = g_strdup_printf("%s's answer could not be read. Start the sign-in again.", info->label);
			break;
		}
		if (local != NULL && local->domain == AXIS_META_ERROR) {
			/* The budget left no room: the next poll asks. */
			g_mutex_lock(&s->lock);
			next = g_get_monotonic_time() + s->interval_ms * 1000;
			continue;
		}
		{
			AxisMetaOauthError said = axis_meta_oauth_error_of(response.refusal);
			guint status = response.status;
			gint64 wait_s = response.retry_after_s;

			axis_http_response_clear(&response);
			if (status != 0)
				axis_meta_limiter_answered(provider->limiter);
			g_mutex_lock(&s->lock);
			if (g_error_matches(local, AXIS_HTTP_ERROR, AXIS_HTTP_ERROR_CANCELLED) ||
			    g_cancellable_is_cancelled(cancel))
				break;
			if (said == AXIS_META_OAUTH_ERROR_SLOW_DOWN || status == 429)
				s->interval_ms += self->tuning.signin_poll_ms != 0 ? self->tuning.signin_poll_ms :
					(gint64)info->signin->slow_down_s * 1000;
			if (status == 0 || status >= 500 || said == AXIS_META_OAUTH_ERROR_PENDING ||
			    said == AXIS_META_OAUTH_ERROR_SLOW_DOWN || status == 429) {
				/* Not yet, or not answered: asked again. */
				next = g_get_monotonic_time() + MAX(s->interval_ms, MAX(wait_s, 0) * 1000) * 1000;
				continue;
			}
			g_free(s->problem);
			if (said == AXIS_META_OAUTH_ERROR_DENIED)
				s->problem = g_strdup_printf("The sign-in was declined at %s.", info->label);
			else if (said == AXIS_META_OAUTH_ERROR_EXPIRED)
				s->problem = g_strdup("The code expired before Axis was approved. Start the sign-in again.");
			else
				s->problem = g_strdup_printf("%s refused the sign-in (it answered %u).", info->label, status);
			break;
		}
	}
	/* The lock is held. */
	forget_device(s);
	s->poller_done = TRUE;
	g_cond_broadcast(&s->changed);
	g_mutex_unlock(&s->lock);
	g_object_unref(cancel);
	return NULL;
}

/* Whether Axis holds a sign-in to @provider (stored, or in memory). */
static gboolean
holds_signin(
	AxisMeta              *self,
	AxisMetaProviderEntry *provider
){
	AxisMetaSignin *s = provider->signin;
	gchar *token = stored_refresh(self, provider);
	gboolean held = token != NULL;

	axis_meta_secret_free(token);
	g_mutex_lock(&s->lock);
	held = held || s->spare_refresh != NULL || s->access != NULL || s->renewing;
	g_mutex_unlock(&s->lock);
	return held;
}

static AxisMetaProviderEntry *
signin_entry(
	AxisMeta     *self,
	const gchar  *name,
	GError      **error
){
	AxisMetaProviderEntry *entry = axis_meta_entry_find(self, name);

	if (entry == NULL || entry->signin == NULL) {
		g_set_error(error, AXIS_META_ERROR, AXIS_META_ERROR_INVALID, "there is no provider to sign in to called %s",
			name != NULL ? name : "(none)");
		return NULL;
	}
	return entry;
}

gboolean
axis_meta_signin_start(
	AxisMeta     *self,
	const gchar  *name,
	GError      **error
){
	AxisMetaProviderEntry *provider;
	const AxisMetaProviderInfo *info;
	AxisMetaSignin *s;
	g_autofree gchar *client = NULL;
	g_autoptr(GBytes) body = NULL;
	g_autoptr(GError) local = NULL;
	AxisMetaOauthDevice device;
	AxisHttpResponse response;
	AxisMetaFetch fetch;
	GThread *old = NULL;
	Poller *poller;
	const gchar *data;
	gsize length = 0;

	g_return_val_if_fail(self != NULL, FALSE);

	if ((provider = signin_entry(self, name, error)) == NULL)
		return FALSE;
	info = provider->info;
	s = provider->signin;
	if (g_atomic_int_get(&self->stopped)) {
		g_set_error_literal(error, AXIS_META_ERROR, AXIS_META_ERROR_CANCELLED, "the daemon is stopping");
		return FALSE;
	}
	if (axis_meta_provider_switched_off(self, provider)) {
		axis_meta_set_switched_off(provider, AXIS_META_ERROR_INVALID, error);
		return FALSE;
	}
	client = client_id_of(self, provider);
	if (client == NULL) {
		g_set_error(error, AXIS_META_ERROR, AXIS_META_ERROR_INVALID,
			"this build of Axis has no client id for %s, so it cannot sign in", info->label);
		return FALSE;
	}
	check_once(self, provider);
	if (holds_signin(self, provider)) {
		g_set_error(error, AXIS_META_ERROR, AXIS_META_ERROR_INVALID, "Axis is signed in to %s already",
			info->label);
		return FALSE;
	}
	g_mutex_lock(&s->lock);
	if (s->device_code != NULL && !s->poller_done && g_get_real_time() < s->expires_us) {
		g_mutex_unlock(&s->lock);
		return TRUE;
	}
	old = g_steal_pointer(&s->poller);
	if (s->poll_cancel != NULL)
		g_cancellable_cancel(s->poll_cancel);
	g_cond_broadcast(&s->changed);
	g_mutex_unlock(&s->lock);
	if (old != NULL)
		g_thread_join(old);

	fetch_init(&fetch, self, provider, self->cancel);
	if (!axis_meta_fetch_take_token(&fetch, error))
		return FALSE;
	if (!oauth_post(&fetch, AXIS_HTTP_OAUTH_DEVICE, client, info->signin->scope, FALSE, &body, &response, &local)) {
		AxisMetaOauthError said = axis_meta_oauth_error_of(response.refusal);

		if (said == AXIS_META_OAUTH_ERROR_INVALID_CLIENT) {
			axis_meta_limiter_answered(provider->limiter);
			g_set_error(error, AXIS_META_ERROR, AXIS_META_ERROR_UNAVAILABLE,
				"%s does not know Axis's client id, so Axis cannot sign in", info->label);
		} else if (said == AXIS_META_OAUTH_ERROR_SCOPE) {
			axis_meta_limiter_answered(provider->limiter);
			g_set_error(error, AXIS_META_ERROR, AXIS_META_ERROR_UNAVAILABLE,
				"%s refused the access Axis asks for (%s)", info->label, info->signin->scope);
		} else {
			axis_meta_fetch_report_failure(&fetch, &response, local, error);
		}
		axis_http_response_clear(&response);
		return FALSE;
	}
	axis_meta_limiter_answered(provider->limiter);
	axis_http_response_clear(&response);
	data = g_bytes_get_data(body, &length);
	if (!axis_meta_oauth_parse_device(data, length, &device)) {
		g_set_error(error, AXIS_META_ERROR, AXIS_META_ERROR_UNREADABLE,
			"%s's answer to the sign-in cannot be read", info->label);
		return FALSE;
	}

	g_mutex_lock(&s->lock);
	forget_device(s);
	s->device_code = g_steal_pointer(&device.device_code);
	s->user_code = g_steal_pointer(&device.user_code);
	s->link = link_ok(device.verification_uri, info->signin->link_host) ?
		g_steal_pointer(&device.verification_uri) : g_strdup(info->signin->link);
	s->link_complete = link_ok(device.verification_uri_complete, info->signin->link_host) ?
		g_steal_pointer(&device.verification_uri_complete) : NULL;
	s->expires_us = g_get_real_time() + (gint64)device.expires_in * G_USEC_PER_SEC;
	s->interval_ms = self->tuning.signin_poll_ms != 0 ? self->tuning.signin_poll_ms :
		(gint64)device.interval * 1000;
	g_clear_pointer(&s->problem, g_free);
	g_clear_object(&s->poll_cancel);
	s->poll_cancel = g_cancellable_new();
	s->poller_done = FALSE;
	poller = g_new0(Poller, 1);
	poller->meta = self;
	poller->provider = provider;
	s->poller = g_thread_new("axis-signin", poll_thread, poller);
	g_mutex_unlock(&s->lock);
	axis_meta_oauth_device_clear(&device);
	g_message("%s: a sign-in is waiting for a person's approval", info->label);
	return TRUE;
}

void
axis_meta_signin_cancel(
	AxisMeta    *self,
	const gchar *name
){
	AxisMetaProviderEntry *provider;
	AxisMetaSignin *s;

	g_return_if_fail(self != NULL);

	if ((provider = signin_entry(self, name, NULL)) == NULL)
		return;
	s = provider->signin;
	g_mutex_lock(&s->lock);
	if (s->poll_cancel != NULL)
		g_cancellable_cancel(s->poll_cancel);
	forget_device(s);
	g_clear_pointer(&s->problem, g_free);
	g_cond_broadcast(&s->changed);
	g_mutex_unlock(&s->lock);
}

gboolean
axis_meta_signin_sign_out(
	AxisMeta     *self,
	const gchar  *name,
	gboolean     *revoked,
	GError      **error
){
	AxisMetaProviderEntry *provider;
	AxisMetaSignin *s;
	g_autofree gchar *client = NULL;
	gchar *token;
	gboolean ok;

	g_return_val_if_fail(self != NULL, FALSE);

	if (revoked != NULL)
		*revoked = FALSE;
	if ((provider = signin_entry(self, name, error)) == NULL)
		return FALSE;
	s = provider->signin;
	axis_meta_signin_cancel(self, name);
	check_once(self, provider);
	g_mutex_lock(&s->lock);
	begin_busy(s);
	token = g_steal_pointer(&s->spare_refresh);
	forget_tokens(s);
	g_mutex_unlock(&s->lock);
	if (token == NULL)
		token = stored_refresh(self, provider);
	client = client_id_of(self, provider);
	if (token != NULL && client != NULL) {
		g_autoptr(GBytes) body = NULL;
		g_autoptr(GError) local = NULL;
		AxisHttpResponse response;
		AxisMetaFetch fetch;

		fetch_init(&fetch, self, provider, NULL);
		if (axis_meta_fetch_take_token(&fetch, &local) &&
		    oauth_post(&fetch, AXIS_HTTP_OAUTH_REVOKE, client, token, TRUE, &body, &response, &local)) {
			axis_meta_limiter_answered(provider->limiter);
			if (revoked != NULL)
				*revoked = TRUE;
			axis_http_response_clear(&response);
		} else if (local != NULL && local->domain == AXIS_HTTP_ERROR) {
			if (response.status != 0)
				axis_meta_limiter_answered(provider->limiter);
			g_warning("%s did not confirm that Axis's sign-in was revoked: %s", provider->info->label,
				local->message);
			axis_http_response_clear(&response);
		}
	}
	axis_meta_secret_free(token);
	ok = forget_refresh(self, provider) && record(self, provider, RECORD_SIGNED_OUT);
	if (!ok)
		g_set_error(error, AXIS_META_ERROR, AXIS_META_ERROR_FAILED,
			"Axis could not forget its sign-in to %s in the database; try again", provider->info->label);
	else
		g_message("Axis signed out of %s", provider->info->label);
	g_mutex_lock(&s->lock);
	g_clear_pointer(&s->failed_text, g_free);
	end_busy(s);
	g_mutex_unlock(&s->lock);
	return ok;
}

/* ── Status ─────────────────────────────────────────────────────── */

gboolean
axis_meta_signin_held(
	AxisMeta              *self,
	AxisMetaProviderEntry *provider
){
	g_autofree gchar *client = NULL;

	if (provider->signin == NULL)
		return FALSE;
	client = client_id_of(self, provider);
	return client != NULL && holds_signin(self, provider);
}

void
axis_meta_signin_fill_status(
	AxisMeta               *self,
	AxisMetaProviderEntry  *provider,
	AxisMetaProviderStatus *status
){
	AxisMetaSignin *s = provider->signin;
	g_autofree gchar *client = client_id_of(self, provider);

	status->signs_in = TRUE;
	status->signed_in = client != NULL && holds_signin(self, provider);
	g_mutex_lock(&s->lock);
	status->day_spent = day_spent(s, provider->info);
	g_mutex_unlock(&s->lock);
}

void
axis_meta_signin_get_status(
	AxisMeta             *self,
	const gchar          *name,
	AxisMetaSigninStatus *status
){
	AxisMetaProviderEntry *provider;
	AxisMetaSignin *s;
	g_autofree gchar *client = NULL;
	g_autoptr(AxisDbResult) result = NULL;
	gboolean held;
	gboolean recorded;

	memset(status, 0, sizeof(*status));
	g_return_if_fail(self != NULL);

	status->state = AXIS_META_SIGNIN_UNAVAILABLE;
	if ((provider = signin_entry(self, name, NULL)) == NULL)
		return;
	s = provider->signin;
	client = client_id_of(self, provider);
	g_mutex_lock(&s->lock);
	budget_of(s, provider->info, &status->budget_limit, &status->budget_used, &status->budget_reset_us,
		&status->budget_from_provider);
	status->share_used = s->share_count;
	status->problem = g_strdup(s->problem);
	g_mutex_unlock(&s->lock);
	if (client == NULL)
		return;
	check_once(self, provider);
	held = holds_signin(self, provider);
	if (self->pool != NULL) {
		const gchar *params[1];

		params[0] = provider->info->name;
		if (!axis_db_pool_exec(self->pool, "SELECT " EPOCH_US("signed_in_at") ", " EPOCH_US("ended_at") ", ended_why"
		        " FROM meta_signin WHERE provider = $1", 1, params, &result, NULL))
			g_clear_pointer(&result, axis_db_result_free);
	}
	/* A sign-in approved a moment ago holds its refresh token before its
	 * row says since when (signed_in() stores the one, then records the
	 * other): until then, and while its poller has not ended, it is still
	 * waiting, so that "signed in" is never said without its time. */
	recorded = result != NULL && axis_db_result_get_n_rows(result) > 0 && !axis_db_result_is_null(result, 0, 0);
	g_mutex_lock(&s->lock);
	if (s->device_code != NULL && (!held || !recorded)) {
		status->state = AXIS_META_SIGNIN_WAITING;
		status->user_code = g_strdup(s->user_code);
		status->link = g_strdup(s->link);
		status->link_complete = g_strdup(s->link_complete);
		status->expires_us = s->expires_us;
	}
	g_mutex_unlock(&s->lock);
	if (status->state == AXIS_META_SIGNIN_WAITING)
		return;
	status->state = held ? AXIS_META_SIGNIN_SIGNED_IN : AXIS_META_SIGNIN_SIGNED_OUT;
	if (result != NULL && axis_db_result_get_n_rows(result) > 0) {
		const gchar *why = axis_db_result_get_text(result, 0, 2);

		if (held && !axis_db_result_is_null(result, 0, 0))
			axis_db_result_get_int64(result, 0, 0, &status->signed_in_us);
		if (!held && why != NULL) {
			status->state = strcmp(why, "refused") == 0 ? AXIS_META_SIGNIN_REFUSED : AXIS_META_SIGNIN_LOST;
			axis_db_result_get_int64(result, 0, 1, &status->ended_us);
		}
	}
}

gint64
axis_meta_signin_share_used(
	AxisMeta    *self,
	const gchar *name
){
	AxisMetaProviderEntry *provider;
	gint64 used;

	g_return_val_if_fail(self != NULL, 0);

	if ((provider = signin_entry(self, name, NULL)) == NULL)
		return 0;
	g_mutex_lock(&provider->signin->lock);
	roll_day(provider->signin);
	used = provider->signin->share_count;
	g_mutex_unlock(&provider->signin->lock);
	return used;
}

void
axis_meta_signin_status_clear(AxisMetaSigninStatus *status)
{
	if (status == NULL)
		return;
	g_clear_pointer(&status->user_code, g_free);
	g_clear_pointer(&status->link, g_free);
	g_clear_pointer(&status->link_complete, g_free);
	g_clear_pointer(&status->problem, g_free);
}
