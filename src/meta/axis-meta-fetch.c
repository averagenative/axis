/*
 * axis-meta-fetch.c - asking providers: their requests, their threads, and
 * questions asked once however many wait for the answer
 * SPDX-License-Identifier: AGPL-3.0-or-later
 */

#include "meta/axis-meta-private.h"
#include "plugin/axis-plugin-manager.h"

#include <math.h>
#include <string.h>

#include "axis-version.h"
#include "core/axis-http.h"
#include "library/axis-library-name.h"

/* The fixed user agent: Axis and its version, nothing about the user. */
#define USER_AGENT "Axis/" AXIS_VERSION

/* ── Keys ───────────────────────────────────────────────────────── */

void
axis_meta_secret_free(gchar *secret)
{
	if (secret == NULL)
		return;
	memset(secret, 0, strlen(secret));
	g_free(secret);
}

gchar *
axis_meta_provider_key(
	AxisMeta                    *self,
	const AxisMetaProviderEntry *provider
){
	gchar *key;

	if (self->settings == NULL || provider->key_setting == NULL ||
	    axis_settings_lookup(self->settings, provider->key_setting, NULL) == NULL)
		return NULL;
	key = axis_settings_get_string(self->settings, provider->key_setting);
	if (key != NULL && key[0] == '\0') {
		axis_meta_secret_free(key);
		return NULL;
	}
	return key;
}

gchar *
axis_meta_fetch_get_setting(
	AxisMetaFetch *fetch,
	const gchar   *key
){
	const AxisSettingInfo *info;
	AxisSettings *settings;

	g_return_val_if_fail(fetch != NULL && key != NULL, NULL);

	settings = fetch->meta->settings;
	if (settings == NULL || (info = axis_settings_lookup(settings, key, NULL)) == NULL)
		return NULL;
	if (info->type == AXIS_SETTING_BOOLEAN)
		return g_strdup(axis_settings_get_boolean(settings, key) ? "true" : "false");
	if (info->type != AXIS_SETTING_STRING && info->type != AXIS_SETTING_CHOICE)
		return NULL;
	return axis_settings_get_string(settings, key);
}

gboolean
axis_meta_contact_valid(const gchar *contact)
{
	gsize n;
	gsize i;

	if (contact == NULL)
		return FALSE;
	n = strlen(contact);
	if (n < 3 || n > 100 || strchr(contact, '@') == NULL)
		return FALSE;
	for (i = 0; i < n; i++) {
		guchar c = (guchar)contact[i];

		if (c <= 0x20 || c >= 0x7f || strchr("()<>;,\"\\", c) != NULL)
			return FALSE;
	}
	return TRUE;
}

gboolean
axis_meta_contact_web_valid(const gchar *contact)
{
	const gchar *host;
	gsize n;
	gsize i;

	if (contact == NULL)
		return FALSE;
	if (g_str_has_prefix(contact, "https://"))
		host = contact + strlen("https://");
	else if (g_str_has_prefix(contact, "http://"))
		host = contact + strlen("http://");
	else
		return FALSE;
	n = strlen(contact);
	if (n > 100 || host[0] == '\0' || host[0] == '/' || host[0] == '.')
		return FALSE;
	for (i = 0; i < n; i++) {
		guchar c = (guchar)contact[i];

		if (c <= 0x20 || c >= 0x7f || strchr("()<>;,\"\\", c) != NULL)
			return FALSE;
	}
	return TRUE;
}

gchar *
axis_meta_contact_agent(const gchar *contact)
{
	g_return_val_if_fail(axis_meta_contact_valid(contact), NULL);

	return g_strdup_printf(USER_AGENT " (%s)", contact);
}

/* The provider's contact (AxisMetaProviderInfo.contact_setting), when one
 * is set and valid: an address, or a web address where the provider takes
 * one (AxisMetaProviderInfo.contact_web). */
static gchar *
contact_of(
	AxisMeta                    *self,
	const AxisMetaProviderEntry *provider
){
	const gchar *key = provider->info->contact_setting;
	gchar *contact;

	if (key == NULL || self->settings == NULL || axis_settings_lookup(self->settings, key, NULL) == NULL)
		return NULL;
	contact = axis_settings_get_string(self->settings, key);
	if (!axis_meta_contact_valid(contact) && !(provider->info->contact_web && axis_meta_contact_web_valid(contact)))
		g_clear_pointer(&contact, g_free);
	return contact;
}

/* The User-Agent: Axis and its version, and the provider's contact when it
 * asks for one and one is set, else its default contact (MusicBrainz's:
 * the project's repository address), in the form the provider asks for. */
gchar *
axis_meta_fetch_user_agent(
	AxisMeta                    *self,
	const AxisMetaProviderEntry *provider
){
	g_autofree gchar *contact = contact_of(self, provider);
	const gchar *named = contact != NULL ? contact : provider->info->contact_default;

	if (named == NULL)
		return g_strdup(USER_AGENT);
	if (provider->info->contact_spaced)
		return g_strdup_printf(USER_AGENT " ( %s )", named);
	if (contact == NULL)
		return g_strdup_printf(USER_AGENT " (%s)", named);
	return axis_meta_contact_agent(contact);
}

gdouble
axis_meta_provider_rate(
	AxisMeta                    *self,
	const AxisMetaProviderEntry *provider
){
	gdouble rate = provider->info->default_rate;

	if (self->settings != NULL && provider->rate_setting != NULL &&
	    axis_settings_lookup(self->settings, provider->rate_setting, NULL) != NULL)
		rate = axis_settings_get_decimal(self->settings, provider->rate_setting);
	/* Without its contact, no faster than the provider allows then. */
	if (provider->info->contact_setting != NULL && provider->info->rate_without_contact > 0) {
		g_autofree gchar *contact = contact_of(self, provider);

		if (contact == NULL)
			rate = MIN(rate, provider->info->rate_without_contact);
	}
	/* Never faster than the provider allows the whole installation. */
	if (provider->info->max_rate > 0)
		rate = MIN(rate, provider->info->max_rate);
	return rate;
}

/* The rate, applied to the limiter before each request. */
static void
apply_rate(
	AxisMeta                    *self,
	const AxisMetaProviderEntry *provider
){
	axis_meta_limiter_set_rate(provider->limiter, axis_meta_provider_rate(self, provider), provider->info->burst);
}

/* ── One request ────────────────────────────────────────────────── */

/* Why @provider is not asked before the real time @until. */
static void
set_held_error(
	const AxisMetaProviderEntry *provider,
	gint64                       until,
	gboolean                     paused,
	GError                     **error
){
	g_autoptr(GDateTime) when = g_date_time_new_from_unix_utc(until / G_USEC_PER_SEC);
	g_autofree gchar *text = when != NULL ? g_date_time_format(when, "%H:%M:%S UTC") : g_strdup("later");

	if (paused)
		g_set_error(error, AXIS_META_ERROR, AXIS_META_ERROR_RATE_LIMITED,
			"%s asked Axis to wait, so it is not asked again until %s", provider->info->label, text);
	else
		g_set_error(error, AXIS_META_ERROR, AXIS_META_ERROR_UNAVAILABLE,
			"%s did not answer the last times it was asked, so it is not asked again until %s",
			provider->info->label, text);
}

/* Whether @provider is held (paused or backing off) beyond @deadline_real;
 * if so, *@error says why. */
static gboolean
held_beyond(
	const AxisMetaProviderEntry *provider,
	gint64                       deadline_real,
	GError                     **error
){
	AxisMetaLimitStatus status;
	gint64 until;
	gboolean held;

	memset(&status, 0, sizeof(status));
	axis_meta_limiter_get_status(provider->limiter, &status);
	until = MAX(status.paused_until_us, status.backoff_until_us);
	held = until > deadline_real;
	if (held)
		set_held_error(provider, until, status.paused_until_us >= status.backoff_until_us, error);
	axis_meta_limit_status_clear(&status);
	return held;
}

/* With @alone, no other request of the provider's is out from then on, until
 * axis_meta_limiter_done(). */
static gboolean
take_token(
	AxisMetaFetch  *fetch,
	gboolean        alone,
	gint64          spare_until_us,
	GError        **error
){
	const AxisMetaProviderInfo *info = fetch->provider->info;
	AxisMetaLimitResult result;
	gint64 until = 0;

	if (fetch->request_cap > 0 && fetch->requests >= fetch->request_cap) {
		g_set_error(error, AXIS_META_ERROR, AXIS_META_ERROR_SHARE,
			"the %u requests that this read may send to %s are used", fetch->request_cap, info->label);
		return FALSE;
	}
	apply_rate(fetch->meta, fetch->provider);
	if (alone && fetch->last)
		result = axis_meta_limiter_acquire_alone_last(fetch->provider->limiter, fetch->deadline_us,
			fetch->cancellable, &until);
	else if (alone)
		result = axis_meta_limiter_acquire_alone(fetch->provider->limiter, fetch->first, fetch->deadline_us,
			fetch->free_by_us, fetch->cancellable, &until);
	else
		result = axis_meta_limiter_acquire_first(fetch->provider->limiter, fetch->first && spare_until_us == 0,
			spare_until_us, fetch->deadline_us, fetch->cancellable, &until);
	switch (result) {
	case AXIS_META_LIMIT_OK:
		fetch->requests++;
		return TRUE;
	case AXIS_META_LIMIT_CANCELLED:
		g_set_error_literal(error, AXIS_META_ERROR, AXIS_META_ERROR_CANCELLED, "cancelled");
		return FALSE;
	case AXIS_META_LIMIT_PAUSED:
		if (!held_beyond(fetch->provider, until - 1, error))
			set_held_error(fetch->provider, until, TRUE, error);
		return FALSE;
	default:
		g_set_error(error, AXIS_META_ERROR, AXIS_META_ERROR_RATE_LIMITED,
			"%s's request limit leaves no room for this in time", info->label);
		return FALSE;
	}
}

/* Waits for the provider's budget, as long as @fetch may. */
gboolean
axis_meta_fetch_take_token(
	AxisMetaFetch  *fetch,
	GError        **error
){
	return take_token(fetch, FALSE, 0, error);
}

/* The same for a picture, which leaves half of the burst to questions, so that
 * a page of covers never makes the next question wait; until it has waited
 * %AXIS_META_ART_PATIENCE_MS, or a job that keeps the budget low would keep
 * every picture away for as long as it runs. */
static gboolean
take_spare_token(
	AxisMetaFetch  *fetch,
	GError        **error
){
	guint patience = fetch->meta->tuning.art_patience_ms;

	return take_token(fetch, FALSE, g_get_monotonic_time() + (gint64)(patience != 0 ? patience : AXIS_META_ART_PATIENCE_MS) *
		1000, error);
}

/* What a failed request means for the provider and the caller. */
void
axis_meta_fetch_report_failure(
	AxisMetaFetch          *fetch,
	const AxisHttpResponse *response,
	const GError           *local,
	GError                **error
){
	const AxisMetaProviderInfo *info = fetch->provider->info;
	AxisMetaLimiter *limiter = fetch->provider->limiter;
	guint status = response->status;

	fetch->failed_status = g_error_matches(local, AXIS_HTTP_ERROR, AXIS_HTTP_ERROR_STATUS) ? status : 0;
	fetch->unconnected = response->unconnected;
	fetch->failed_wait_s = response->retry_after_s;
	g_strlcpy(fetch->failed_zone, response->ratelimit_zone, sizeof(fetch->failed_zone));
	if (g_error_matches(local, AXIS_HTTP_ERROR, AXIS_HTTP_ERROR_CANCELLED)) {
		g_set_error_literal(error, AXIS_META_ERROR, AXIS_META_ERROR_CANCELLED, "cancelled");
		return;
	}
	if (g_error_matches(local, AXIS_HTTP_ERROR, AXIS_HTTP_ERROR_STATUS)) {
		if (status == 404) {
			axis_meta_limiter_answered(limiter);
			g_set_error(error, AXIS_META_ERROR, AXIS_META_ERROR_NOT_FOUND, "%s has no such title", info->label);
			return;
		}
		if (status == 429 || (status == 503 && response->retry_after_s >= 0)) {
			gint64 seconds = response->retry_after_s;
			g_autofree gchar *message = seconds >= 0 ?
				g_strdup_printf("%s answered %u and asked Axis to wait %" G_GINT64_FORMAT " s", info->label, status,
					seconds) :
				g_strdup_printf("%s answered %u (too many requests)", info->label, status);

			axis_meta_limiter_pause(limiter, seconds, message);
			g_set_error_literal(error, AXIS_META_ERROR, AXIS_META_ERROR_RATE_LIMITED, message);
			return;
		}
		if (status >= 400 && status < 500 && status != 401 && status != 403) {
			/* It answered; the question was one it does not take. */
			axis_meta_limiter_answered(limiter);
			g_set_error_literal(error, AXIS_META_ERROR, AXIS_META_ERROR_UNAVAILABLE, local->message);
			return;
		}
	}
	axis_meta_limiter_failed(limiter, local->message);
	g_set_error_literal(error, AXIS_META_ERROR, AXIS_META_ERROR_UNAVAILABLE, local->message);
}

/* The connection to @fetch's provider: its API origin (or its image origin,
 * which gets no credential), with @auth in its key header and @secret blanked
 * out of every message. */
AxisHttpConfig
axis_meta_fetch_config(
	AxisMetaFetch  *fetch,
	gboolean        image,
	const gchar    *auth,
	const gchar    *secret,
	const gchar    *agent
){
	const AxisMetaProviderInfo *info = fetch->provider->info;
	AxisHttpConfig config;

	memset(&config, 0, sizeof(config));
	config.origin = image ? &fetch->provider->image : &fetch->provider->api;
	config.auth_header = image || auth == NULL ? NULL : info->key_header;
	config.auth_value = image ? NULL : auth;
	config.token = secret;
	config.timeout_ms = fetch->meta->tuning.request_timeout_ms != 0 ? fetch->meta->tuning.request_timeout_ms :
		AXIS_META_REQUEST_TIMEOUT_MS;
	config.max_bytes = image ? AXIS_META_ART_MAX_BYTES : info->max_answer_bytes != 0 ? info->max_answer_bytes :
		AXIS_META_MAX_ANSWER_BYTES;
	config.cancellable = fetch->cancellable;
	config.peer = info->label;
	config.secret_name = "key";
	config.user_agent = agent;
	config.accept = image ? "image/jpeg, image/png, image/webp" : "application/json";
	config.traffic = AXIS_OUTBOUND_TRAFFIC_METADATA;
	/* An image (no credential) may be behind the provider's archive. */
	config.redirect_hosts = image ? info->image_hosts : NULL;
	/* The contact address is for the provider that asks for it: the host that
	 * it sends Axis on to gets Axis's name alone. */
	config.offsite_user_agent = USER_AGENT;
	return config;
}

guint
axis_meta_fetch_connect_ms(const AxisMetaFetch *fetch)
{
	return fetch->meta->tuning.request_timeout_ms != 0 ? fetch->meta->tuning.request_timeout_ms :
		AXIS_META_CONNECT_TIMEOUT_MS;
}

/* A request of a provider that is sent one at a time went out: the next
 * one's turn is counted from now, not from its own turn, which was before
 * the connection was opened. */
static void
on_sent(
	gint64   sent_us,
	gpointer user_data
){
	AxisMetaFetch *fetch = user_data;

	fetch->sent_us = sent_us;
	axis_meta_limiter_sent(fetch->provider->limiter, sent_us);
}

/* One GET within the budget, with @secret (the key or a token) in the key
 * header after the provider's prefix (none for an image).  With @quiet_401,
 * a 401 is not counted as a failure (the caller logs in again and asks once
 * more); *@status is the answer's status. */
static gboolean
send_one(
	AxisMetaFetch  *fetch,
	gboolean        image,
	const gchar    *path,
	const gchar    *secret,
	gboolean        quiet_401,
	GBytes        **body,
	gchar         **content_type,
	guint          *status,
	GError        **error
){
	const AxisMetaProviderInfo *info = fetch->provider->info;
	AxisHttpConfig config;
	AxisHttpResponse response;
	g_autoptr(GError) local = NULL;
	const gboolean alone = !image && info->keep_connection;
	gchar *auth = NULL;
	g_autofree gchar *agent = NULL;
	gboolean ok;

	*body = NULL;
	*status = 0;
	if (content_type != NULL)
		*content_type = NULL;
	if (!(image ? take_spare_token(fetch, error) : take_token(fetch, alone, 0, error)))
		return FALSE;
	if (!image && secret != NULL)
		auth = g_strconcat(info->key_prefix != NULL ? info->key_prefix : "", secret, NULL);
	agent = axis_meta_fetch_user_agent(fetch->meta, fetch->provider);
	config = axis_meta_fetch_config(fetch, image, auth, secret, agent);
	if (alone) {
		config.kept = fetch->provider->kept;
		config.connect_timeout_ms = axis_meta_fetch_connect_ms(fetch);
		if (fetch->connect_by_us != 0)
			config.connect_timeout_ms = (guint)CLAMP((fetch->connect_by_us - g_get_monotonic_time()) / 1000, 1,
				(gint64)config.connect_timeout_ms);
		config.interval_ms = (guint)ceil(1000.0 / axis_meta_provider_rate(fetch->meta, fetch->provider));
		config.sent = on_sent;
		config.sent_data = fetch;
	}
	fetch->unconnected = FALSE;
	ok = axis_http_get_full(&config, path, NULL, body, &response, &local);
	axis_meta_secret_free(auth);
	*status = response.status;
	/* (The next one's turn begins only once what this one was told is noted:
	 * a wait that the provider asked for holds for it too.) */
	if (ok) {
		axis_meta_limiter_answered(fetch->provider->limiter);
		if (alone)
			axis_meta_limiter_done(fetch->provider->limiter);
		if (content_type != NULL)
			*content_type = g_steal_pointer(&response.content_type);
		axis_http_response_clear(&response);
		return TRUE;
	}
	if (image && g_error_matches(local, AXIS_HTTP_ERROR, AXIS_HTTP_ERROR_TOO_LARGE)) {
		/* The image host answered; the image is not one Axis keeps. */
		axis_meta_limiter_answered(fetch->provider->limiter);
		g_set_error_literal(error, AXIS_META_ERROR, AXIS_META_ERROR_REFUSED, "it is larger than the limit");
		axis_http_response_clear(&response);
		return FALSE;
	}
	if (quiet_401 && response.status == 401 && g_error_matches(local, AXIS_HTTP_ERROR, AXIS_HTTP_ERROR_STATUS)) {
		axis_meta_limiter_answered(fetch->provider->limiter);
		if (alone)
			axis_meta_limiter_done(fetch->provider->limiter);
		g_propagate_error(error, g_steal_pointer(&local));
		axis_http_response_clear(&response);
		return FALSE;
	}
	axis_meta_fetch_report_failure(fetch, &response, local, error);
	if (alone)
		axis_meta_limiter_done(fetch->provider->limiter);
	axis_http_response_clear(&response);
	return FALSE;
}

/* ── Logins ─────────────────────────────────────────────────────── */

/* A random value of this process, so that the fingerprint of a key held in
 * memory is no plain hash of it. */
static const gchar *
fingerprint_salt(void)
{
	static gsize once = 0;
	static gchar salt[33];

	if (g_once_init_enter(&once)) {
		guint i;

		for (i = 0; i < 32; i += 8)
			g_snprintf(salt + i, 9, "%08x", (guint)g_random_int());
		g_once_init_leave(&once, 1);
	}
	return salt;
}

/* What tells one key and PIN from another without keeping them. */
static gchar *
fingerprint(
	const gchar *key,
	const gchar *pin
){
	g_autofree gchar *both = g_strconcat(key, "\n", pin != NULL ? pin : "", NULL);
	gchar *print = g_compute_hmac_for_string(G_CHECKSUM_SHA256, (const guchar *)fingerprint_salt(), 32, both, -1);

	memset(both, 0, strlen(both));
	return print;
}

/* The provider's PIN, or %NULL; free with axis_meta_secret_free(). */
static gchar *
provider_pin(
	AxisMeta                    *self,
	const AxisMetaProviderEntry *provider
){
	gchar *pin;

	if (self->settings == NULL || provider->pin_setting == NULL ||
	    axis_settings_lookup(self->settings, provider->pin_setting, NULL) == NULL)
		return NULL;
	pin = axis_settings_get_string(self->settings, provider->pin_setting);
	if (pin != NULL && pin[0] == '\0') {
		axis_meta_secret_free(pin);
		return NULL;
	}
	return pin;
}

static void
set_refused_error(
	AxisMetaFetch  *fetch,
	GError        **error
){
	const AxisMetaProviderInfo *info = fetch->provider->info;
	g_autofree gchar *given = fetch->meta->settings != NULL && fetch->provider->key_setting != NULL ?
		axis_settings_given_by(fetch->meta->settings, fetch->provider->key_setting) : NULL;
	g_autofree gchar *pin_given = fetch->meta->settings != NULL && fetch->provider->pin_setting != NULL ?
		axis_settings_given_by(fetch->meta->settings, fetch->provider->pin_setting) : NULL;

	/* A key or a PIN the environment gives changes there, with a restart. */
	if (given != NULL && pin_given != NULL)
		g_set_error(error, AXIS_META_ERROR, AXIS_META_ERROR_UNAVAILABLE,
			"%s refused the key given by %s and the PIN given by %s: nothing is sent to it until another is given "
			"there and Axis is restarted", info->label, given, pin_given);
	else if (given != NULL)
		g_set_error(error, AXIS_META_ERROR, AXIS_META_ERROR_UNAVAILABLE,
			"%s refused the key given by %s: nothing is sent to it until another key is given there and Axis is "
			"restarted, or the PIN is changed in Settings", info->label, given);
	else if (pin_given != NULL)
		g_set_error(error, AXIS_META_ERROR, AXIS_META_ERROR_UNAVAILABLE,
			"%s refused the key: nothing is sent to it until the key is changed in Settings, or another PIN is "
			"given by %s and Axis is restarted", info->label, pin_given);
	else
		g_set_error(error, AXIS_META_ERROR, AXIS_META_ERROR_UNAVAILABLE,
			"%s refused the key: nothing is sent to it until the key or the PIN is changed in Settings",
			info->label);
}

/* A token that may be sent: printable ASCII, no space, within its limit. */
static gboolean
token_usable(const gchar *token)
{
	const gchar *p;

	if (token == NULL || token[0] == '\0' || strlen(token) > AXIS_META_TOKEN_MAX_BYTES)
		return FALSE;
	for (p = token; *p != '\0'; p++) {
		if ((guchar)*p <= 0x20 || (guchar)*p >= 0x7f)
			return FALSE;
	}
	return TRUE;
}

static gint64
renew_us(AxisMeta *self)
{
	return (gint64)(self->tuning.token_renew_s != 0 ? self->tuning.token_renew_s : AXIS_META_TOKEN_RENEW_S) *
		G_USEC_PER_SEC;
}

/* With token_lock held: a copy of the token held for @print, unless it is
 * old or it is @stale (a token just refused). */
static gchar *
held_token(
	AxisMetaFetch *fetch,
	const gchar   *print,
	const gchar   *stale
){
	AxisMetaProviderEntry *provider = fetch->provider;

	if (provider->token == NULL || g_strcmp0(provider->token_for, print) != 0 ||
	    g_get_monotonic_time() - provider->token_us > renew_us(fetch->meta) ||
	    (stale != NULL && strcmp(provider->token, stale) == 0))
		return NULL;
	return g_strdup(provider->token);
}

/* With token_lock held. */
static void
drop_token(AxisMetaProviderEntry *provider)
{
	axis_meta_secret_free(provider->token);
	provider->token = NULL;
	g_clear_pointer(&provider->token_for, g_free);
	provider->token_us = 0;
}

void
axis_meta_fetch_login_status(
	AxisMeta               *self,
	AxisMetaProviderEntry  *provider,
	AxisMetaProviderStatus *status
){
	g_autofree gchar *print = NULL;
	gchar *key;
	gchar *pin;

	status->logs_in = provider->info->login != NULL;
	if (!status->logs_in && provider->info->test == NULL)
		return;
	key = axis_meta_provider_key(self, provider);
	pin = provider_pin(self, provider);
	if (key != NULL)
		print = fingerprint(key, pin);
	axis_meta_secret_free(pin);
	axis_meta_secret_free(key);
	g_mutex_lock(&provider->token_lock);
	status->key_refused = print != NULL && g_strcmp0(provider->refused, print) == 0;
	status->has_token = provider->token != NULL && print != NULL && g_strcmp0(provider->token_for, print) == 0;
	status->test_text = g_strdup(provider->test_text);
	status->test_ok = provider->test_ok;
	status->test_us = provider->test_us;
	g_mutex_unlock(&provider->token_lock);
}

void
axis_meta_fetch_clear_provider(AxisMetaProviderEntry *provider)
{
	drop_token(provider);
	g_clear_pointer(&provider->refused, g_free);
	g_clear_pointer(&provider->test_text, g_free);
	g_clear_pointer(&provider->unreadable_why, g_free);
	g_mutex_clear(&provider->token_lock);
	g_cond_clear(&provider->login_done);
}

/* How long a login may take, whoever waits for it: one request's deadline
 * and a second for the rest. */
static gint64
login_wait_us(AxisMeta *self)
{
	guint request = self->tuning.request_timeout_ms != 0 ? self->tuning.request_timeout_ms :
		AXIS_META_REQUEST_TIMEOUT_MS;

	return ((gint64)request + 1000) * 1000;
}

/* The provider's login, now, with @key and @pin. */
static gboolean
log_in(
	AxisMetaFetch  *fetch,
	const gchar    *key,
	const gchar    *pin,
	gchar         **token,
	GError        **error
){
	const AxisMetaProviderInfo *info = fetch->provider->info;
	g_autoptr(GError) local = NULL;
	gboolean ok;

	*token = NULL;
	fetch->login_key = key;
	fetch->login_pin = pin;
	fetch->login_refused = FALSE;
	ok = info->login(info, fetch, token, &local);
	fetch->login_key = NULL;
	fetch->login_pin = NULL;
	if (ok && !token_usable(*token)) {
		axis_meta_secret_free(*token);
		*token = NULL;
		g_set_error(error, AXIS_META_ERROR, AXIS_META_ERROR_UNREADABLE, "%s's login gave no token Axis can send",
			info->label);
		return FALSE;
	}
	if (!ok) {
		axis_meta_secret_free(*token);
		*token = NULL;
		g_propagate_error(error, g_steal_pointer(&local));
	}
	return ok;
}

/**
 * current_token:
 * @stale: (nullable): a token the provider has just refused: one other than
 *   it is wanted
 * @fresh: (out): the token was got by a login made for this call
 *
 * The token to send for the key and PIN set now: the one held, or one from a
 * new login (one at a time; whoever waited for it takes it).
 */
static gboolean
current_token(
	AxisMetaFetch  *fetch,
	const gchar    *stale,
	gchar         **token,
	gboolean       *fresh,
	GError        **error
){
	AxisMetaProviderEntry *provider = fetch->provider;
	const AxisMetaProviderInfo *info = provider->info;
	g_autofree gchar *print = NULL;
	gchar *key;
	gchar *pin;
	gchar *got = NULL;
	gboolean ok;

	*token = NULL;
	*fresh = FALSE;
	key = axis_meta_provider_key(fetch->meta, provider);
	if (key == NULL) {
		g_mutex_lock(&provider->token_lock);
		drop_token(provider);
		g_mutex_unlock(&provider->token_lock);
		g_set_error(error, AXIS_META_ERROR, AXIS_META_ERROR_NO_KEY,
			"no key is set for %s: set it in Settings, under Metadata", info->label);
		return FALSE;
	}
	pin = provider_pin(fetch->meta, provider);
	print = fingerprint(key, pin);

	g_mutex_lock(&provider->token_lock);
	if (provider->refused != NULL && strcmp(provider->refused, print) == 0) {
		g_mutex_unlock(&provider->token_lock);
		axis_meta_secret_free(pin);
		axis_meta_secret_free(key);
		set_refused_error(fetch, error);
		return FALSE;
	}
	/* The key or the PIN changed since a refusal: they are tried again. */
	g_clear_pointer(&provider->refused, g_free);
	*token = held_token(fetch, print, stale);
	if (*token == NULL && provider->logging_in) {
		/* Another's login: waited for, no longer than its deadline, and its
		 * outcome taken; this caller does not log in after it (review of
		 * V1/V2, fault 4). */
		gint64 until = MIN(fetch->deadline_us, g_get_monotonic_time() + login_wait_us(fetch->meta));
		gboolean refused;

		while (provider->logging_in && g_cond_wait_until(&provider->login_done, &provider->token_lock, until))
			;
		*token = held_token(fetch, print, stale);
		refused = provider->refused != NULL && strcmp(provider->refused, print) == 0;
		g_mutex_unlock(&provider->token_lock);
		axis_meta_secret_free(pin);
		axis_meta_secret_free(key);
		if (*token != NULL)
			return TRUE;
		if (refused)
			set_refused_error(fetch, error);
		else
			g_set_error(error, AXIS_META_ERROR, AXIS_META_ERROR_UNAVAILABLE,
				"%s's login did not succeed just now; it is tried again later", info->label);
		return FALSE;
	}
	if (*token != NULL) {
		g_mutex_unlock(&provider->token_lock);
		axis_meta_secret_free(pin);
		axis_meta_secret_free(key);
		return TRUE;
	}
	provider->logging_in = TRUE;
	g_mutex_unlock(&provider->token_lock);

	{
		/* The login has a deadline of its own, for itself and its waiters. */
		gint64 deadline = fetch->deadline_us;

		fetch->deadline_us = MIN(deadline, g_get_monotonic_time() + login_wait_us(fetch->meta));
		ok = log_in(fetch, key, pin, &got, error);
		fetch->deadline_us = deadline;
	}
	axis_meta_secret_free(pin);
	axis_meta_secret_free(key);
	g_mutex_lock(&provider->token_lock);
	if (ok) {
		drop_token(provider);
		provider->token = g_strdup(got);
		provider->token_for = g_strdup(print);
		provider->token_us = g_get_monotonic_time();
	} else if (fetch->login_refused) {
		drop_token(provider);
		provider->refused = g_strdup(print);
	}
	provider->logging_in = FALSE;
	g_cond_broadcast(&provider->login_done);
	g_mutex_unlock(&provider->token_lock);
	if (!ok)
		return FALSE;
	*token = got;
	*fresh = TRUE;
	return TRUE;
}

gboolean
axis_meta_fetch_login(
	AxisMetaFetch  *fetch,
	GBytes        **body,
	GError        **error
){
	const AxisMetaProviderInfo *info;
	AxisHttpConfig config;
	AxisHttpResponse response;
	g_autoptr(GError) local = NULL;
	g_autofree gchar *agent = NULL;
	gboolean ok;

	g_return_val_if_fail(fetch != NULL && body != NULL, FALSE);

	*body = NULL;
	info = fetch->provider->info;
	if (fetch->login_key == NULL || info->login == NULL) {
		g_set_error_literal(error, AXIS_META_ERROR, AXIS_META_ERROR_INVALID, "a login is made by the layer only");
		return FALSE;
	}
	if (!axis_meta_fetch_take_token(fetch, error))
		return FALSE;
	/* No credential header: the key and the PIN are in the body only. */
	agent = axis_meta_fetch_user_agent(fetch->meta, fetch->provider);
	config = axis_meta_fetch_config(fetch, FALSE, NULL, fetch->login_key, agent);
	config.max_bytes = AXIS_META_TOKEN_MAX_BYTES * 2;
	ok = axis_http_post_login(&config, fetch->login_key, fetch->login_pin, body, &response, &local);
	if (ok) {
		axis_meta_limiter_answered(fetch->provider->limiter);
		axis_http_response_clear(&response);
		return TRUE;
	}
	if (g_error_matches(local, AXIS_HTTP_ERROR, AXIS_HTTP_ERROR_STATUS) &&
	    (response.status == 401 || response.status == 403)) {
		/* It answered: the key (or the PIN) is not one it takes. */
		axis_meta_limiter_answered(fetch->provider->limiter);
		fetch->login_refused = TRUE;
		set_refused_error(fetch, error);
		axis_http_response_clear(&response);
		return FALSE;
	}
	if (g_error_matches(local, AXIS_HTTP_ERROR, AXIS_HTTP_ERROR_CONFIG)) {
		/* A key that no login can carry: refused here, nothing sent. */
		fetch->login_refused = TRUE;
		set_refused_error(fetch, error);
		axis_http_response_clear(&response);
		return FALSE;
	}
	axis_meta_fetch_report_failure(fetch, &response, local, error);
	axis_http_response_clear(&response);
	return FALSE;
}

/* A GET to a provider that logs in: with its token, logging in when there is
 * none; a 401 to a token that worked before brings one new login and one
 * more try. */
static gboolean
token_request(
	AxisMetaFetch  *fetch,
	const gchar    *path,
	GBytes        **body,
	GError        **error
){
	g_autoptr(GError) local = NULL;
	gchar *token = NULL;
	gchar *renewed = NULL;
	gboolean fresh = FALSE;
	guint status = 0;
	gboolean ok;

	*body = NULL;
	if (!current_token(fetch, NULL, &token, &fresh, error))
		return FALSE;
	ok = send_one(fetch, FALSE, path, token, !fresh, body, NULL, &status, &local);
	if (!ok && !fresh && status == 401 && g_error_matches(local, AXIS_HTTP_ERROR, AXIS_HTTP_ERROR_STATUS)) {
		g_clear_error(&local);
		if (!current_token(fetch, token, &renewed, &fresh, error)) {
			axis_meta_secret_free(token);
			return FALSE;
		}
		ok = send_one(fetch, FALSE, path, renewed, FALSE, body, NULL, &status, &local);
		axis_meta_secret_free(renewed);
	}
	axis_meta_secret_free(token);
	if (!ok)
		g_propagate_error(error, g_steal_pointer(&local));
	return ok;
}

static gboolean
request(
	AxisMetaFetch  *fetch,
	gboolean        image,
	const gchar    *path,
	GBytes        **body,
	gchar         **content_type,
	GError        **error
){
	const AxisMetaProviderInfo *info = fetch->provider->info;
	gchar *key = NULL;
	guint status = 0;
	gboolean ok;

	*body = NULL;
	if (content_type != NULL)
		*content_type = NULL;
	if (axis_meta_provider_switched_off(fetch->meta, fetch->provider)) {
		axis_meta_set_switched_off(fetch->provider, AXIS_META_ERROR_UNAVAILABLE, error);
		return FALSE;
	}
	if (!image && info->login != NULL)
		return token_request(fetch, path, body, error);
	if (!image && info->key_header != NULL) {
		key = axis_meta_provider_key(fetch->meta, fetch->provider);
		if (key == NULL) {
			g_set_error(error, AXIS_META_ERROR, AXIS_META_ERROR_NO_KEY,
				"no key is set for %s: set it in Settings, under Metadata", info->label);
			return FALSE;
		}
	}
	ok = send_one(fetch, image, path, key, FALSE, body, content_type, &status, error);
	axis_meta_secret_free(key);
	return ok;
}

gboolean
axis_meta_fetch_get(
	AxisMetaFetch  *fetch,
	const gchar    *path,
	GBytes        **body,
	GError        **error
){
	g_return_val_if_fail(fetch != NULL && body != NULL, FALSE);

	return request(fetch, FALSE, path, body, NULL, error);
}

gboolean
axis_meta_fetch_image(
	AxisMetaFetch  *fetch,
	const gchar    *path,
	GBytes        **body,
	gchar         **content_type,
	GError        **error
){
	/* A provider Axis signs in to is sent nothing, not even a request for an
	 * image, while Axis is not signed in to it. */
	if (fetch->provider->signin != NULL && !axis_meta_signin_held(fetch->meta, fetch->provider)) {
		*body = NULL;
		if (content_type != NULL)
			*content_type = NULL;
		g_set_error(error, AXIS_META_ERROR, AXIS_META_ERROR_UNAVAILABLE, "%s's images are fetched only while Axis "
			"is signed in to it", fetch->provider->info->label);
		return FALSE;
	}
	return request(fetch, TRUE, path, body, content_type, error);
}

void
axis_meta_fetch_set_found(
	AxisMetaFetch *fetch,
	gint64         total,
	gboolean       more
){
	g_return_if_fail(fetch != NULL);

	fetch->found_total = total >= 0 ? total : -1;
	fetch->found_more = more;
}

void
axis_meta_fetch_note_left_out(
	AxisMetaFetch *fetch,
	guint          works
){
	g_return_if_fail(fetch != NULL);

	fetch->left_out = MIN((guint64)fetch->left_out + works, (guint64)G_MAXUINT);
}

void
axis_meta_fetch_note_partly(
	AxisMetaFetch *fetch,
	guint          books,
	const gchar   *why
){
	g_return_if_fail(fetch != NULL);

	if (books == 0)
		return;
	fetch->partly = MIN((guint64)fetch->partly + books, (guint64)G_MAXUINT);
	if (fetch->partly_why == NULL && why != NULL)
		fetch->partly_why = axis_library_text_clean(why, AXIS_META_UNREADABLE_WHY_MAX_CHARS);
}

/* ── Questions ──────────────────────────────────────────────────── */

AxisMetaPending *
axis_meta_pending_new(
	AxisMetaAsk            ask,
	AxisMetaProviderEntry *provider
){
	AxisMetaPending *pending = g_new0(AxisMetaPending, 1);

	pending->refs = 1;
	pending->ask = ask;
	pending->provider = provider;
	pending->began_us = g_get_monotonic_time();
	return pending;
}

static void
pending_free(AxisMetaPending *pending)
{
	g_free(pending->key);
	g_free(pending->text);
	g_free(pending->query);
	g_free(pending->partly_why);
	g_clear_error(&pending->error);
	g_free(pending);
}

void
axis_meta_pending_unref(
	AxisMeta        *self,
	AxisMetaPending *pending
){
	if (pending != NULL && g_atomic_int_dec_and_test(&pending->refs))
		pending_free(pending);
}

static gboolean
check_titles(
	GPtrArray    *titles,
	const gchar  *provider,
	gboolean      detail,
	GError      **error
){
	guint i;

	if (titles->len > AXIS_META_MAX_RESULTS) {
		g_set_error_literal(error, AXIS_META_ERROR, AXIS_META_ERROR_UNREADABLE, "the answer has too many results");
		return FALSE;
	}
	for (i = 0; i < titles->len; i++) {
		AxisMetaTitle *title = g_ptr_array_index(titles, i);
		g_autofree gchar *problem = NULL;

		title->detail = detail;
		if (!axis_meta_title_check(title, provider, &problem)) {
			g_set_error(error, AXIS_META_ERROR, AXIS_META_ERROR_UNREADABLE, "the answer cannot be used: %s", problem);
			return FALSE;
		}
	}
	return TRUE;
}

/* Stores a list of results as the lookup @lookup:@query. */
static gboolean
store_results(
	AxisMeta              *self,
	AxisMetaProviderEntry *provider,
	AxisMetaKind           kind,
	const gchar           *lookup,
	const gchar           *query,
	gint                   year,
	GPtrArray             *titles,
	gint64                 total,
	gboolean               more,
	gboolean               partly,
	GError               **error
){
	g_autoptr(GArray) ids = g_array_new(FALSE, FALSE, sizeof(gint64));
	g_autoptr(GError) local = NULL;
	AxisDbConn *conn;
	guint i;

	conn = axis_db_pool_acquire(self->pool, &local);
	if (conn == NULL) {
		axis_meta_set_failed(error, local);
		return FALSE;
	}
	for (i = 0; i < titles->len; i++) {
		const AxisMetaTitle *title = g_ptr_array_index(titles, i);
		gint64 id = 0;

		if (title->kind != kind)
			continue;
		if (!axis_meta_store_title_from(conn, title, provider->info->secondary, &id, &local)) {
			axis_db_pool_release(self->pool, conn);
			axis_meta_set_failed(error, local);
			return FALSE;
		}
		/* (A secondary provider's result about a title Axis does not hold
		 * is not kept.) */
		if (id != 0)
			g_array_append_val(ids, id);
	}
	if (!axis_meta_store_put_lookup(conn, provider->info->name, kind, lookup, query, year, ids, total, more, partly,
	        &local)) {
		axis_db_pool_release(self->pool, conn);
		axis_meta_set_failed(error, local);
		return FALSE;
	}
	axis_db_pool_release(self->pool, conn);
	return TRUE;
}

static gboolean
run_title(
	AxisMeta        *self,
	AxisMetaFetch   *fetch,
	AxisMetaPending *pending,
	GError         **error
){
	const AxisMetaProviderInfo *info = pending->provider->info;
	g_autoptr(AxisMetaTitle) title = NULL;
	g_autoptr(GArray) ids = g_array_new(FALSE, FALSE, sizeof(gint64));
	g_autoptr(GError) local = NULL;
	g_autofree gchar *problem = NULL;
	AxisDbConn *conn;
	gint64 id = 0;
	gboolean ok;

	ok = info->title(info, fetch, pending->kind, pending->text, &title, &local);
	if (!ok && !g_error_matches(local, AXIS_META_ERROR, AXIS_META_ERROR_NOT_FOUND)) {
		g_propagate_error(error, g_steal_pointer(&local));
		return FALSE;
	}
	if (ok) {
		if (title != NULL)
			title->detail = TRUE;
		/* (An album asked for by an id MusicBrainz merged into another is
		 * answered with that one, which names the id asked for: A5.) */
		if (title == NULL || !axis_meta_title_check(title, info->name, &problem) ||
		    title->kind != pending->kind || (g_strcmp0(title->provider_id, pending->text) != 0 &&
		    (title->album == NULL || g_strcmp0(title->album->merged_from, pending->text) != 0))) {
			g_set_error(error, AXIS_META_ERROR, AXIS_META_ERROR_UNREADABLE, "the answer cannot be used: %s",
				problem != NULL ? problem : "it is about another title");
			return FALSE;
		}
	}
	/* Its details as a person reads them; never what is matched by. */
	if (ok && axis_plugin_has_hook("metadata.title")) {
		g_auto(AxisPluginDecision) decision = { 0 };
		g_autofree gchar *year = g_strdup_printf("%d", title->year);
		const gchar *overview;

		axis_plugin_ask("metadata.title", &decision, "title", title->title, "title_kind", pending->kind == AXIS_META_KIND_SERIES ?
			"series" : pending->kind == AXIS_META_KIND_BOOK ? "book" : pending->kind == AXIS_META_KIND_ALBUM ? "album" :
			"movie", "year", year, "overview", title->overview, "provider", info->name, NULL);
		overview = decision.set != NULL ? g_hash_table_lookup(decision.set, "overview") : NULL;
		if (overview != NULL) {
			g_autofree gchar *before = title->overview;

			title->overview = g_strdup(overview);
			if (!axis_meta_title_check(title, info->name, NULL)) {
				g_free(title->overview);
				title->overview = g_steal_pointer(&before);
			}
		}
	}
	conn = axis_db_pool_acquire(self->pool, &local);
	if (conn == NULL) {
		axis_meta_set_failed(error, local);
		return FALSE;
	}
	if (ok && !axis_meta_store_title_from(conn, title, info->secondary, &id, &local)) {
		axis_db_pool_release(self->pool, conn);
		axis_meta_set_failed(error, local);
		return FALSE;
	}
	if (ok && id == 0) {
		/* A secondary provider's record of a series Axis does not hold: not
		 * kept, and no answer is remembered for it. */
		axis_db_pool_release(self->pool, conn);
		g_set_error(error, AXIS_META_ERROR, AXIS_META_ERROR_INVALID, "%s adds to a series TMDb knows; one Axis does "
			"not hold is not kept from %s alone", info->label, info->label);
		return FALSE;
	}
	if (ok)
		g_array_append_val(ids, id);
	/* A negative answer is remembered as an empty lookup, and a positive
	 * one replaces it.  Failing to note it is not worth failing for. */
	(void)axis_meta_store_put_lookup(conn, info->name, pending->kind, "title", pending->text, 0, ids, -1, FALSE, FALSE,
		NULL);
	axis_db_pool_release(self->pool, conn);
	if (!ok) {
		g_set_error(error, AXIS_META_ERROR, AXIS_META_ERROR_NOT_FOUND, "%s has no such title", info->label);
		return FALSE;
	}
	return TRUE;
}

static gboolean refuse_emptied(AxisMeta *self, const AxisMetaProviderInfo *info, const gchar *series_id,
	const gchar *source, gint number, GError **error);

static gboolean
run_season(
	AxisMeta        *self,
	AxisMetaFetch   *fetch,
	AxisMetaPending *pending,
	GError         **error
){
	const AxisMetaProviderInfo *info = pending->provider->info;
	g_autoptr(AxisMetaSeason) season = NULL;
	g_autoptr(GError) local = NULL;
	g_autofree gchar *problem = NULL;
	AxisDbConn *conn;
	gint64 title_id = 0;

	if (!info->season(info, fetch, pending->text, pending->number, &season, error))
		return FALSE;
	if (season == NULL || season->number != pending->number || !axis_meta_season_check(season, &problem)) {
		g_set_error(error, AXIS_META_ERROR, AXIS_META_ERROR_UNREADABLE, "the answer cannot be used: %s",
			problem != NULL ? problem : "it is about another season");
		return FALSE;
	}
	if ((season->episodes == NULL || season->episodes->len == 0) && refuse_emptied(self, info, pending->text,
	        pending->query != NULL ? pending->query : info->name, pending->number, error))
		return FALSE;
	conn = axis_db_pool_acquire(self->pool, &local);
	if (conn == NULL) {
		axis_meta_set_failed(error, local);
		return FALSE;
	}
	if (!axis_meta_store_find_id(conn, AXIS_META_KIND_SERIES, info->name, pending->text, &title_id, &local) ||
	    title_id == 0 || !axis_meta_store_season(conn, title_id, pending->query != NULL ? pending->query : info->name,
	        season, &local)) {
		axis_db_pool_release(self->pool, conn);
		if (local != NULL && local->domain == AXIS_META_ERROR)
			g_propagate_error(error, g_steal_pointer(&local));
		else if (local == NULL)
			g_set_error_literal(error, AXIS_META_ERROR, AXIS_META_ERROR_NOT_FOUND, "the series is not stored");
		else
			axis_meta_set_failed(error, local);
		return FALSE;
	}
	axis_db_pool_release(self->pool, conn);
	return TRUE;
}

/* Whether the store holds an episode of @source of @title_id (in season
 * @number, or any when it is -1). */
static gboolean
holds_episodes(
	AxisDbConn   *conn,
	gint64        title_id,
	const gchar  *source,
	gint          number,
	gboolean     *holds,
	GError      **error
){
	g_autofree gchar *id = g_strdup_printf("%" G_GINT64_FORMAT, title_id);
	g_autofree gchar *season = g_strdup_printf("%d", number);
	g_autoptr(AxisDbResult) result = NULL;
	const gchar *params[3];

	params[0] = id;
	params[1] = source;
	params[2] = season;
	*holds = FALSE;
	if (!axis_db_conn_exec(conn, "SELECT EXISTS (SELECT 1 FROM meta_episode WHERE title_id = $1::bigint AND source = $2"
	        " AND ($3::integer < 0 OR season_number = $3::integer))", 3, params, &result, error))
		return FALSE;
	axis_db_result_get_boolean(result, 0, 0, holds);
	return TRUE;
}

/* An answer with no episode for a source the store holds episodes of is the
 * provider's fault, never stored: it would remove them all (review of
 * V1/V2, fault 3). */
static gboolean
refuse_emptied(
	AxisMeta                   *self,
	const AxisMetaProviderInfo *info,
	const gchar                *series_id,
	const gchar                *source,
	gint                        number,
	GError                    **error
){
	g_autoptr(GError) local = NULL;
	AxisDbConn *conn = axis_db_pool_acquire(self->pool, &local);
	gint64 title_id = 0;
	gboolean holds = FALSE;
	gboolean ok;

	if (conn == NULL) {
		axis_meta_set_failed(error, local);
		return TRUE;
	}
	ok = axis_meta_store_find_id(conn, AXIS_META_KIND_SERIES, info->name, series_id, &title_id, &local) &&
		(title_id == 0 || holds_episodes(conn, title_id, source, number, &holds, &local));
	if (ok && holds) {
		/* The same empty answer on separate refreshes spread over a day is
		 * a real removal, taken; before that, the refusal is counted and the
		 * season waits its turn again (0058_empty_seasons.sql). */
		g_autofree gchar *id = g_strdup_printf("%" G_GINT64_FORMAT, title_id);
		g_autofree gchar *season = g_strdup_printf("%d", number);
		g_autofree gchar *needed = g_strdup_printf("%d", AXIS_META_EMPTY_ANSWERS);
		g_autoptr(AxisDbResult) taken = NULL;
		const gchar *params[4];

		params[0] = id;
		params[1] = source;
		params[2] = season;
		params[3] = needed;
		ok = axis_db_conn_exec(conn, "SELECT coalesce(bool_and(empty_answers + 1 >= $4::integer"
			" AND empty_since <= now() - interval '1 day'), false) FROM meta_season WHERE title_id = $1::bigint"
			" AND source = $2 AND ($3::integer < 0 OR number = $3::integer)", 4, params, &taken, &local);
		if (ok) {
			gboolean real = FALSE;

			axis_db_result_get_boolean(taken, 0, 0, &real);
			holds = !real;
		}
		if (ok && holds)
			ok = axis_db_conn_exec(conn, "UPDATE meta_season SET empty_answers = empty_answers + 1,"
				" empty_since = coalesce(empty_since, now()), fetched_at = now(), episodes_fetched_at = now()"
				" WHERE title_id = $1::bigint AND source = $2 AND ($3::integer < 0 OR number = $3::integer)", 3, params,
				NULL, &local);
	}
	axis_db_pool_release(self->pool, conn);
	if (!ok) {
		axis_meta_set_failed(error, local);
		return TRUE;
	}
	if (holds)
		g_set_error(error, AXIS_META_ERROR, AXIS_META_ERROR_UNREADABLE, "%s answered no episode for a series it listed "
			"episodes of before; that answer is not kept unless it is given again on later refreshes", info->label);
	return holds;
}

/* Every season of a source of numbering, from a provider that numbers a
 * series in several orders: read whole, checked whole, then stored apart
 * from every other source's seasons in one transaction. */
static gboolean
run_order(
	AxisMeta        *self,
	AxisMetaFetch   *fetch,
	AxisMetaPending *pending,
	GError         **error
){
	const AxisMetaProviderInfo *info = pending->provider->info;
	g_autoptr(GPtrArray) seasons = NULL;
	g_autoptr(GError) local = NULL;
	g_autofree gchar *problem = NULL;
	AxisDbConn *conn;
	gint64 title_id = 0;
	guint i;

	if (!info->order(info, fetch, pending->text, pending->query, &seasons, error))
		return FALSE;
	if (seasons == NULL || seasons->len > AXIS_META_MAX_SEASONS) {
		g_set_error_literal(error, AXIS_META_ERROR, AXIS_META_ERROR_UNREADABLE, "the answer cannot be used: "
			"it is no list of seasons");
		return FALSE;
	}
	{
		guint episodes = 0;

		for (i = 0; i < seasons->len; i++)
			episodes += ((const AxisMetaSeason *)g_ptr_array_index(seasons, i))->episodes != NULL ?
				((const AxisMetaSeason *)g_ptr_array_index(seasons, i))->episodes->len : 0;
		/* An empty order for a source with episodes: refused, until it is
		 * taken as a real removal. */
		if (episodes == 0 && refuse_emptied(self, info, pending->text, pending->query, -1, error))
			return FALSE;
	}
	for (i = 0; i < seasons->len; i++) {
		const AxisMetaSeason *season = g_ptr_array_index(seasons, i);
		guint j;

		if (!axis_meta_season_check(season, &problem) || season->episodes == NULL) {
			g_set_error(error, AXIS_META_ERROR, AXIS_META_ERROR_UNREADABLE, "the answer cannot be used: %s",
				problem != NULL ? problem : "a season has no episodes");
			return FALSE;
		}
		for (j = 0; j < i; j++) {
			if (((const AxisMetaSeason *)g_ptr_array_index(seasons, j))->number == season->number) {
				g_set_error_literal(error, AXIS_META_ERROR, AXIS_META_ERROR_UNREADABLE,
					"the answer cannot be used: a season is listed twice");
				return FALSE;
			}
		}
	}
	conn = axis_db_pool_acquire(self->pool, &local);
	if (conn == NULL) {
		axis_meta_set_failed(error, local);
		return FALSE;
	}
	if (!axis_meta_store_find_id(conn, AXIS_META_KIND_SERIES, info->name, pending->text, &title_id, &local) ||
	    title_id == 0 || !axis_meta_store_order(conn, title_id, pending->query, seasons, &local)) {
		axis_db_pool_release(self->pool, conn);
		if (local != NULL && local->domain == AXIS_META_ERROR)
			g_propagate_error(error, g_steal_pointer(&local));
		else if (local == NULL)
			g_set_error_literal(error, AXIS_META_ERROR, AXIS_META_ERROR_NOT_FOUND, "the series is not stored");
		else
			axis_meta_set_failed(error, local);
		return FALSE;
	}
	axis_db_pool_release(self->pool, conn);
	return TRUE;
}

/* Asks and stores with @fetch. */
static gboolean
ask_with(
	AxisMeta        *self,
	AxisMetaFetch   *fetch,
	AxisMetaPending *pending,
	GError         **error
){
	const AxisMetaProviderInfo *info = pending->provider->info;
	g_autoptr(GPtrArray) titles = NULL;
	gboolean ok = FALSE;

	switch (pending->ask) {
	case AXIS_META_ASK_SEARCH: {
		g_autofree gchar *lookup = axis_meta_search_lookup_name(MAX(pending->page, 1));

		if (!info->search(info, fetch, pending->kind, pending->text, pending->number, MAX(pending->page, 1), &titles,
		        error))
			return FALSE;
		if (titles == NULL)
			titles = g_ptr_array_new_with_free_func((GDestroyNotify)axis_meta_title_free);
		if (!check_titles(titles, info->name, FALSE, error))
			return FALSE;
		ok = store_results(self, pending->provider, pending->kind, lookup, pending->query, pending->number, titles,
			fetch->found_total, fetch->found_more, fetch->partly > 0, error);
		break;
	}
	case AXIS_META_ASK_FIND: {
		g_autofree gchar *query = g_strdup_printf("%s:%s", pending->text, pending->query);

		if (!info->find_by_external(info, fetch, pending->kind, pending->text, pending->query, &titles, error))
			return FALSE;
		if (titles == NULL)
			titles = g_ptr_array_new_with_free_func((GDestroyNotify)axis_meta_title_free);
		if (!check_titles(titles, info->name, FALSE, error))
			return FALSE;
		ok = store_results(self, pending->provider, pending->kind, "find", query, 0, titles, -1, FALSE,
			fetch->partly > 0, error);
		break;
	}
	case AXIS_META_ASK_TITLE:
		ok = run_title(self, fetch, pending, error);
		break;
	case AXIS_META_ASK_SEASON:
		ok = run_season(self, fetch, pending, error);
		break;
	case AXIS_META_ASK_ART:
		ok = axis_meta_art_fetch_now(self, fetch, pending->text, pending->size, NULL, error);
		break;
	case AXIS_META_ASK_ORDER:
		ok = run_order(self, fetch, pending, error);
		break;
	}
	return ok;
}

/* Asks and stores, on whatever thread calls it; what a search's or a
 * find's answer left out goes on @pending. */
static gboolean
run_ask(
	AxisMeta        *self,
	AxisMetaPending *pending,
	GCancellable    *cancellable,
	guint            budget_ms,
	GError         **error
){
	AxisMetaFetch fetch;
	gboolean ok;

	memset(&fetch, 0, sizeof(fetch));
	fetch.meta = self;
	fetch.provider = pending->provider;
	fetch.cancellable = cancellable;
	fetch.deadline_us = g_get_monotonic_time() + (gint64)budget_ms * 1000;
	fetch.found_total = -1;
	fetch.first = pending->first;
	fetch.last = pending->last;
	ok = ask_with(self, &fetch, pending, error);
	if (ok && fetch.partly > 0) {
		pending->partly = fetch.partly;
		g_free(pending->partly_why);
		pending->partly_why = g_steal_pointer(&fetch.partly_why);
	}
	g_free(fetch.partly_why);
	pending->requests = fetch.requests;
	pending->busy = !ok && fetch.busy;
	pending->unconnected = !ok && fetch.unconnected;
	return ok;
}

gchar *
axis_meta_fetch_unreadable_why(
	const GError                *error,
	const AxisMetaProviderInfo  *info
){
	static const gchar used[] = "the answer cannot be used: ";
	g_autofree gchar *own = NULL;
	const gchar *why;

	if (error == NULL || error->message == NULL)
		return g_strdup("it is not of the shape Axis reads");
	why = error->message;
	own = info != NULL ? g_strdup_printf("%s's answer cannot be read: ", info->label) : NULL;
	if (own != NULL && g_str_has_prefix(why, own))
		why += strlen(own);
	else if (g_str_has_prefix(why, used))
		why += sizeof(used) - 1;
	return axis_library_text_clean(why, AXIS_META_UNREADABLE_WHY_MAX_CHARS);
}

void
axis_meta_fetch_mark_readable(
	AxisMetaProviderEntry *provider,
	gboolean               readable,
	const GError          *why
){
	gchar *text = readable ? NULL : axis_meta_fetch_unreadable_why(why, provider->info);

	g_mutex_lock(&provider->token_lock);
	g_free(provider->unreadable_why);
	provider->unreadable_why = text;
	if (readable) {
		provider->unreadable_us = 0;
		provider->unreadable_runs = 0;
		provider->readable_us = g_get_real_time();
	} else {
		provider->unreadable_us = g_get_real_time();
		if (provider->unreadable_runs < G_MAXUINT)
			provider->unreadable_runs++;
	}
	g_mutex_unlock(&provider->token_lock);
}

/* Runs @pending, and remembers whether the provider's answer to a search, a
 * title or a lookup could be read (AxisMetaProviderStatus.unreadable_us and
 * the rest, the notice that its answers cannot be read).  An answer that did
 * not come changes neither. */
static gboolean
run(
	AxisMeta        *self,
	AxisMetaPending *pending,
	GCancellable    *cancellable,
	guint            budget_ms,
	GError         **error
){
	GError *local = NULL;
	gboolean ok = run_ask(self, pending, cancellable, budget_ms, &local);

	if (pending->ask == AXIS_META_ASK_SEARCH || pending->ask == AXIS_META_ASK_FIND ||
	    pending->ask == AXIS_META_ASK_TITLE) {
		if (ok)
			axis_meta_fetch_mark_readable(pending->provider, TRUE, NULL);
		else if (g_error_matches(local, AXIS_META_ERROR, AXIS_META_ERROR_UNREADABLE))
			axis_meta_fetch_mark_readable(pending->provider, FALSE, local);
	}
	if (local != NULL)
		g_propagate_error(error, local);
	return ok;
}

static guint
background_ms(AxisMeta *self)
{
	return self->tuning.background_ms != 0 ? self->tuning.background_ms : AXIS_META_BACKGROUND_MS;
}

/* A caller reads the store, finds nothing (or something stale), and only
 * then asks.  Between the two, another caller's identical question can be
 * answered and leave the in-flight table, and the provider would be asked
 * twice.  So the time each question was last answered is remembered for a
 * while, and a question that began (AxisMetaPending.began_us, taken before
 * the caller read the store) before that answer arrived is not sent: the
 * store already holds what it would fetch.  A question that began after
 * the answer is sent as usual. */
#define ANSWERED_US (60 * G_USEC_PER_SEC)
#define ANSWERED_MAX 1024

static gboolean
answered_is_old(
	gpointer key,
	gpointer value,
	gpointer user_data
){
	return *(const gint64 *)value + ANSWERED_US < *(const gint64 *)user_data;
}

/* With the lock held. */
static void
note_answered(
	AxisMeta    *self,
	const gchar *key
){
	gint64 now = g_get_monotonic_time();
	gint64 *when;

	g_hash_table_foreach_remove(self->answered, answered_is_old, &now);
	if (g_hash_table_size(self->answered) >= ANSWERED_MAX)
		g_hash_table_remove_all(self->answered);
	when = g_new(gint64, 1);
	*when = now;
	g_hash_table_replace(self->answered, g_strdup(key), when);
}

/* With the lock held. */
static gboolean
answered_since(
	AxisMeta    *self,
	const gchar *key,
	gint64       began_us
){
	const gint64 *when = g_hash_table_lookup(self->answered, key);

	return when != NULL && *when >= began_us;
}

/* A fetch thread: one question. */
static void
run_task(
	gpointer data,
	gpointer user_data
){
	AxisMetaPending *pending = data;
	AxisMeta *self = user_data;
	GError *error = NULL;
	gboolean ok;

	ok = run(self, pending, self->cancel, background_ms(self), &error);
	g_mutex_lock(&self->lock);
	pending->finished = TRUE;
	pending->ok = ok;
	pending->error = error;
	if (g_hash_table_lookup(self->inflight, pending->key) == pending)
		g_hash_table_remove(self->inflight, pending->key);
	if (ok)
		note_answered(self, pending->key);
	g_cond_broadcast(&self->done);
	g_mutex_unlock(&self->lock);
	axis_meta_pending_unref(self, pending);
}

void
axis_meta_fetch_init_provider(
	AxisMeta              *self,
	AxisMetaProviderEntry *provider
){
	provider->threads = g_thread_pool_new(run_task, self, AXIS_META_FETCH_THREADS, FALSE, NULL);
	provider->art_threads = g_thread_pool_new(run_task, self, AXIS_META_FETCH_THREADS, FALSE, NULL);
}

gboolean
axis_meta_ask(
	AxisMeta         *self,
	AxisMetaPending  *pending,
	guint             wait_ms,
	GError          **error
){
	return axis_meta_ask_partly(self, pending, wait_ms, NULL, NULL, error);
}

gboolean
axis_meta_ask_partly(
	AxisMeta         *self,
	AxisMetaPending  *pending,
	guint             wait_ms,
	guint            *partly,
	gchar           **partly_why,
	GError          **error
){
	AxisMetaPending *existing;
	g_autoptr(GError) held = NULL;
	gint64 deadline;
	gboolean ok;

	if (partly != NULL)
		*partly = 0;
	if (partly_why != NULL)
		*partly_why = NULL;

	/* A provider that asked to wait (or is backing off) for longer than
	 * the caller may wait is not waited for: the question is queued, and
	 * the caller is told at once. */
	if (wait_ms > 0)
		held_beyond(pending->provider, g_get_real_time() + (gint64)wait_ms * 1000, &held);
	g_mutex_lock(&self->lock);
	if (g_atomic_int_get(&self->stopped)) {
		g_mutex_unlock(&self->lock);
		axis_meta_pending_unref(self, pending);
		g_set_error_literal(error, AXIS_META_ERROR, AXIS_META_ERROR_CANCELLED, "the daemon is stopping");
		return FALSE;
	}
	existing = g_hash_table_lookup(self->inflight, pending->key);
	if (existing == NULL && answered_since(self, pending->key, pending->began_us)) {
		/* Answered for someone else since this caller looked: the store has it. */
		g_mutex_unlock(&self->lock);
		axis_meta_pending_unref(self, pending);
		return TRUE;
	}
	if (existing != NULL) {
		axis_meta_pending_unref(self, pending);
		pending = existing;
		g_atomic_int_inc(&pending->refs);
	} else {
		/* About to be sent: a question about a book or an album that a
		 * person who is not an administrator causes is within their share,
		 * or it is not sent (add-books-module, stage 7; add-music-module,
		 * stage 1a).  A search of albums is one request. */
		if (pending->asker != 0 && (pending->kind == AXIS_META_KIND_BOOK || pending->kind == AXIS_META_KIND_ALBUM)) {
			gboolean music = pending->kind == AXIS_META_KIND_ALBUM;
			gint64 wait = axis_meta_share_take(music ? self->music_share : self->share, pending->asker,
				pending->ask == AXIS_META_ASK_SEARCH && !music ? AXIS_META_SHARE_SEARCH : AXIS_META_SHARE_OTHER,
				self->share_clock_us != 0 ? self->share_clock_us : g_get_monotonic_time(),
				self->share_clock_us != 0 ? self->share_clock_us : g_get_real_time());

			if (wait > 0) {
				g_autofree gchar *words = axis_meta_share_words_of(wait, music ? "music" : "books");

				g_mutex_unlock(&self->lock);
				axis_meta_pending_unref(self, pending);
				g_set_error_literal(error, AXIS_META_ERROR, AXIS_META_ERROR_SHARE, words);
				return FALSE;
			}
		}
		/* A person waits for it: its requests go before the background's
		 * at a provider that keeps one queue (AxisMetaFetch.first). */
		if (wait_ms > 0 && pending->ask != AXIS_META_ASK_ART)
			pending->first = TRUE;
		/* The thread's reference; the table borrows it. */
		g_atomic_int_inc(&pending->refs);
		g_hash_table_insert(self->inflight, pending->key, pending);
		g_thread_pool_push(pending->ask == AXIS_META_ASK_ART ? pending->provider->art_threads : pending->provider->threads,
			pending, NULL);
	}
	if (held != NULL && !pending->finished) {
		g_mutex_unlock(&self->lock);
		axis_meta_pending_unref(self, pending);
		g_propagate_error(error, g_steal_pointer(&held));
		return FALSE;
	}
	deadline = g_get_monotonic_time() + (gint64)wait_ms * 1000;
	while (!pending->finished && wait_ms > 0) {
		if (!g_cond_wait_until(&self->done, &self->lock, deadline))
			break;
	}
	ok = pending->finished && pending->ok;
	if (ok && partly != NULL)
		*partly = pending->partly;
	if (ok && partly_why != NULL)
		*partly_why = g_strdup(pending->partly_why);
	if (!ok) {
		if (!pending->finished)
			g_set_error(error, AXIS_META_ERROR, AXIS_META_ERROR_UNAVAILABLE, "%s did not answer within %u s",
				pending->provider->info->label, (wait_ms + 999) / 1000);
		else if (pending->error != NULL)
			g_propagate_error(error, g_error_copy(pending->error));
		else
			g_set_error_literal(error, AXIS_META_ERROR, AXIS_META_ERROR_FAILED, "the question failed");
	}
	g_mutex_unlock(&self->lock);
	axis_meta_pending_unref(self, pending);
	return ok;
}

gboolean
axis_meta_ask_now(
	AxisMeta         *self,
	AxisMetaPending  *pending,
	GCancellable     *cancellable,
	GError          **error
){
	gboolean ok = run(self, pending, cancellable, background_ms(self), error);

	axis_meta_pending_unref(self, pending);
	return ok;
}

gboolean
axis_meta_ask_here(
	AxisMeta           *self,
	AxisMetaPending    *pending,
	GCancellable       *cancellable,
	guint              *partly,
	gchar             **partly_why,
	AxisMetaMusicRead  *read,
	GError            **error
){
	gboolean ok;

	*partly = 0;
	*partly_why = NULL;
	if (g_atomic_int_get(&self->stopped)) {
		axis_meta_pending_unref(self, pending);
		g_set_error_literal(error, AXIS_META_ERROR, AXIS_META_ERROR_CANCELLED, "the daemon is stopping");
		return FALSE;
	}
	pending->first = !read->last;
	pending->last = read->last;
	ok = run(self, pending, cancellable != NULL ? cancellable : self->cancel, read->last ? background_ms(self) :
		AXIS_META_MUSIC_PERSON_WAIT_MS, error);
	if (ok) {
		*partly = pending->partly;
		*partly_why = g_steal_pointer(&pending->partly_why);
		g_mutex_lock(&self->lock);
		note_answered(self, pending->key);
		g_mutex_unlock(&self->lock);
	}
	read->requests = pending->requests;
	read->busy = pending->busy;
	read->unconnected = pending->unconnected;
	axis_meta_pending_unref(self, pending);
	return ok;
}

/* ── Lists, asked for by a job ──────────────────────────────────── */

/* The provider called @name, offering @list for @kind (any list when @list
 * is -1), with its fetch handle filled in. */
static AxisMetaProviderEntry *
list_provider(
	AxisMeta       *self,
	const gchar    *name,
	AxisMetaKind    kind,
	gint            list,
	GCancellable   *cancellable,
	AxisMetaFetch  *fetch,
	GError        **error
){
	AxisMetaProviderEntry *entry = axis_meta_entry_find(self, name);
	guint offered;

	if (entry == NULL) {
		g_set_error_literal(error, AXIS_META_ERROR, AXIS_META_ERROR_INVALID, "there is no such metadata provider");
		return NULL;
	}
	offered = axis_meta_provider_lists(entry->info, kind);
	if (offered == 0 || (list >= 0 && (offered & AXIS_META_LIST_BIT(list)) == 0)) {
		g_set_error(error, AXIS_META_ERROR, AXIS_META_ERROR_INVALID, "%s offers no such list of %s", entry->info->label,
			kind == AXIS_META_KIND_SERIES ? "series" : kind == AXIS_META_KIND_BOOK ? "books" : "movies");
		return NULL;
	}
	if (g_atomic_int_get(&self->stopped)) {
		g_set_error_literal(error, AXIS_META_ERROR, AXIS_META_ERROR_CANCELLED, "the daemon is stopping");
		return NULL;
	}
	memset(fetch, 0, sizeof(*fetch));
	fetch->meta = self;
	fetch->provider = entry;
	fetch->cancellable = cancellable != NULL ? cancellable : self->cancel;
	fetch->deadline_us = g_get_monotonic_time() + (gint64)background_ms(self) * 1000;
	return entry;
}

gboolean
axis_meta_fetch_list(
	AxisMeta           *self,
	const gchar        *provider,
	AxisMetaKind        kind,
	AxisMetaList        list,
	const gchar        *id,
	guint               page,
	GCancellable       *cancellable,
	AxisMetaListPage  **out,
	GError            **error
){
	g_autoptr(AxisMetaListPage) answer = NULL;
	g_autoptr(GError) local = NULL;
	g_autofree gchar *problem = NULL;
	AxisMetaProviderEntry *entry;
	AxisMetaFetch fetch;
	AxisDbConn *conn;
	guint i;

	g_return_val_if_fail(self != NULL && out != NULL, FALSE);

	*out = NULL;
	if (axis_meta_list_to_string(list) == NULL) {
		g_set_error_literal(error, AXIS_META_ERROR, AXIS_META_ERROR_INVALID, "there is no such list");
		return FALSE;
	}
	entry = list_provider(self, provider, kind, (gint)list, cancellable, &fetch, error);
	if (entry == NULL)
		return FALSE;
	if (page < 1 || page > AXIS_META_LIST_MAX_PAGE) {
		g_set_error_literal(error, AXIS_META_ERROR, AXIS_META_ERROR_INVALID, "that is not a page of a list");
		return FALSE;
	}
	if ((list == AXIS_META_LIST_RECOMMENDED) != (id != NULL) ||
	    (id != NULL && !axis_meta_id_valid(entry->info->name, id))) {
		g_set_error_literal(error, AXIS_META_ERROR, AXIS_META_ERROR_INVALID,
			"recommendations are asked for one of the provider's titles, and only they");
		return FALSE;
	}
	if (!entry->info->list(entry->info, &fetch, kind, list, id, page, &answer, error))
		return FALSE;
	if (answer == NULL || !axis_meta_list_page_check(answer, kind, entry->info->name, &problem)) {
		g_set_error(error, AXIS_META_ERROR, AXIS_META_ERROR_UNREADABLE, "the answer cannot be used: %s",
			problem != NULL ? problem : "there is no list");
		return FALSE;
	}

	conn = axis_db_pool_acquire(self->pool, &local);
	if (conn == NULL) {
		axis_meta_set_failed(error, local);
		return FALSE;
	}
	for (i = 0; i < answer->entries->len; i++) {
		AxisMetaListEntry *item = g_ptr_array_index(answer->entries, i);
		gint64 stored = 0;

		if (!axis_meta_store_title_from(conn, item->title, entry->info->secondary, &stored, &local)) {
			axis_db_pool_release(self->pool, conn);
			axis_meta_set_failed(error, local);
			return FALSE;
		}
		item->title->id = stored;
	}
	axis_db_pool_release(self->pool, conn);
	*out = g_steal_pointer(&answer);
	return TRUE;
}

/* ── A series' works and an author's (add-books-module, stages 4 and 5) ── */

/* The most pages of an author's works read in one go. */
#define AXIS_META_FOLLOW_MAX_PAGES 10

/* The provider @name, with what a follow asks of it, and its fetch handle
 * filled in with @share. */
static AxisMetaProviderEntry *
follow_provider(
	AxisMeta       *self,
	const gchar    *name,
	gboolean        series,
	gint64          share,
	GCancellable   *cancellable,
	AxisMetaFetch  *fetch,
	GError        **error
){
	AxisMetaProviderEntry *entry = axis_meta_entry_find(self, name);

	if (entry == NULL || (series ? entry->info->series_works == NULL : entry->info->author_works == NULL)) {
		g_set_error(error, AXIS_META_ERROR, AXIS_META_ERROR_INVALID, "%s does not list the works of %s",
			entry != NULL ? entry->info->label : "that provider", series ? "a series" : "an author");
		return NULL;
	}
	if (g_atomic_int_get(&self->stopped)) {
		g_set_error_literal(error, AXIS_META_ERROR, AXIS_META_ERROR_CANCELLED, "the daemon is stopping");
		return NULL;
	}
	memset(fetch, 0, sizeof(*fetch));
	fetch->meta = self;
	fetch->provider = entry;
	fetch->cancellable = cancellable != NULL ? cancellable : self->cancel;
	fetch->deadline_us = g_get_monotonic_time() + (gint64)background_ms(self) * 1000;
	fetch->share_limit = MAX(share, 0);
	return entry;
}

/* Stores the brief records @titles, their ids in @ids (a work merged into
 * another stored work has that one's id). */
static gboolean
store_briefs(
	AxisMeta               *self,
	AxisMetaProviderEntry  *entry,
	GPtrArray              *titles,
	AxisDbConn             *conn,
	GArray                 *ids,
	GError                **error
){
	guint i;

	for (i = 0; i < titles->len; i++) {
		AxisMetaTitle *title = g_ptr_array_index(titles, i);
		gint64 stored = 0;

		if (!axis_meta_store_title_from(conn, title, entry->info->secondary, &stored, error))
			return FALSE;
		title->id = stored;
		g_array_append_val(ids, stored);
	}
	return TRUE;
}

gboolean
axis_meta_fetch_series_works(
	AxisMeta      *self,
	const gchar   *provider,
	const gchar   *key,
	gint64         share,
	GCancellable  *cancellable,
	gint64        *series_id,
	gboolean      *complete,
	GError       **error
){
	g_autoptr(AxisMetaSeriesList) list = NULL;
	g_autoptr(GArray) ids = g_array_new(FALSE, FALSE, sizeof(gint64));
	g_autoptr(GError) local = NULL;
	g_autofree gchar *problem = NULL;
	AxisMetaProviderEntry *entry;
	AxisMetaFetch fetch;
	AxisDbConn *conn;
	guint i;
	gboolean ok;

	g_return_val_if_fail(self != NULL && series_id != NULL, FALSE);

	*series_id = 0;
	if (complete != NULL)
		*complete = FALSE;
	entry = follow_provider(self, provider, TRUE, share, cancellable, &fetch, error);
	if (entry == NULL)
		return FALSE;
	if (key == NULL || !axis_meta_id_valid(entry->info->name, key)) {
		g_set_error_literal(error, AXIS_META_ERROR, AXIS_META_ERROR_INVALID, "that is not a series of the provider's");
		return FALSE;
	}
	if (!entry->info->series_works(entry->info, &fetch, key, &list, error))
		return FALSE;
	if (list == NULL || list->series->name == NULL || list->titles->len != list->places->len) {
		g_set_error_literal(error, AXIS_META_ERROR, AXIS_META_ERROR_UNREADABLE, "the answer cannot be used: there is "
			"no series");
		return FALSE;
	}
	/* A work its reader left out may be a member: none is taken out. */
	if (fetch.left_out > 0)
		list->cut = TRUE;
	for (i = 0; i < list->titles->len; i++) {
		if (!axis_meta_title_check(g_ptr_array_index(list->titles, i), entry->info->name, &problem)) {
			g_set_error(error, AXIS_META_ERROR, AXIS_META_ERROR_UNREADABLE, "the answer cannot be used: %s", problem);
			return FALSE;
		}
	}
	conn = axis_db_pool_acquire(self->pool, &local);
	if (conn == NULL) {
		axis_meta_set_failed(error, local);
		return FALSE;
	}
	/* Each work in a transaction of its own, as any answer's; then the
	 * series' members in one. */
	ok = store_briefs(self, entry, list->titles, conn, ids, &local) && axis_db_conn_begin(conn, &local);
	if (ok) {
		ok = axis_meta_store_series_members(conn, entry->info->name, list, ids, series_id, &local) &&
			axis_db_conn_commit(conn, &local);
		if (!ok)
			axis_db_conn_rollback(conn, NULL);
	}
	axis_db_pool_release(self->pool, conn);
	if (!ok) {
		*series_id = 0;
		axis_meta_set_failed(error, local);
		return FALSE;
	}
	if (complete != NULL)
		*complete = !list->cut;
	return TRUE;
}

gboolean
axis_meta_fetch_author_works(
	AxisMeta      *self,
	const gchar   *provider,
	const gchar   *key,
	gint64         share,
	GCancellable  *cancellable,
	GArray       **title_ids,
	gboolean      *complete,
	GError       **error
){
	g_autoptr(GArray) ids = g_array_new(FALSE, FALSE, sizeof(gint64));
	g_autoptr(GPtrArray) all = g_ptr_array_new_with_free_func((GDestroyNotify)axis_meta_title_free);
	g_autoptr(GError) local = NULL;
	AxisMetaProviderEntry *entry;
	AxisMetaFetch fetch;
	AxisDbConn *conn;
	gboolean more = TRUE;
	guint page;
	guint i;
	gboolean ok;

	g_return_val_if_fail(self != NULL && title_ids != NULL, FALSE);

	*title_ids = NULL;
	if (complete != NULL)
		*complete = FALSE;
	entry = follow_provider(self, provider, FALSE, share, cancellable, &fetch, error);
	if (entry == NULL)
		return FALSE;
	if (key == NULL || !axis_meta_id_valid(entry->info->name, key)) {
		g_set_error_literal(error, AXIS_META_ERROR, AXIS_META_ERROR_INVALID, "that is not an author of the "
			"provider's");
		return FALSE;
	}
	/* Every page first, then the store: a failure after the first page
	 * stores nothing.  The list is whole only when a page that is not full
	 * ends it: a full page at the most pages Axis reads, or a page after
	 * the first that adds no work not listed before (a provider that
	 * answers the same page again), cuts it. */
	for (page = 1; more; page++) {
		g_autoptr(GPtrArray) titles = NULL;
		g_autofree gchar *problem = NULL;
		guint before = all->len;

		more = FALSE;
		if (!entry->info->author_works(entry->info, &fetch, key, page, &titles, &more, error))
			return FALSE;
		for (i = 0; titles != NULL && i < titles->len; i++) {
			AxisMetaTitle *title = g_ptr_array_index(titles, i);
			gboolean twice = FALSE;
			guint j;

			if (!axis_meta_title_check(title, entry->info->name, &problem)) {
				g_set_error(error, AXIS_META_ERROR, AXIS_META_ERROR_UNREADABLE, "the answer cannot be used: %s",
					problem);
				return FALSE;
			}
			for (j = 0; j < all->len && !twice; j++)
				twice = g_strcmp0(((AxisMetaTitle *)g_ptr_array_index(all, j))->provider_id, title->provider_id) == 0;
			if (!twice)
				g_ptr_array_add(all, g_ptr_array_steal_index(titles, i--));
		}
		/* A page is fetched within the background's time, each one. */
		fetch.deadline_us = g_get_monotonic_time() + (gint64)background_ms(self) * 1000;
		if (!more) {
			/* Whole, unless its reader left a work out of a page. */
			if (complete != NULL)
				*complete = fetch.left_out == 0;
			break;
		}
		/* At most AXIS_META_FOLLOW_MAX_PAGES pages of one author; and no
		 * page again that brought nothing new. */
		if (page >= AXIS_META_FOLLOW_MAX_PAGES || (page > 1 && all->len == before))
			break;
	}
	conn = axis_db_pool_acquire(self->pool, &local);
	if (conn == NULL) {
		axis_meta_set_failed(error, local);
		return FALSE;
	}
	ok = store_briefs(self, entry, all, conn, ids, &local);
	axis_db_pool_release(self->pool, conn);
	if (!ok) {
		axis_meta_set_failed(error, local);
		return FALSE;
	}
	/* Each once: two records found to be one work are one id. */
	{
		GArray *once = g_array_new(FALSE, FALSE, sizeof(gint64));

		for (i = 0; i < ids->len; i++) {
			gint64 id = g_array_index(ids, gint64, i);
			gboolean twice = FALSE;
			guint j;

			for (j = 0; j < once->len && !twice; j++)
				twice = g_array_index(once, gint64, j) == id;
			if (!twice)
				g_array_append_val(once, id);
		}
		*title_ids = once;
	}
	return TRUE;
}

gboolean
axis_meta_fetch_genres(
	AxisMeta      *self,
	const gchar   *provider,
	AxisMetaKind   kind,
	GCancellable  *cancellable,
	GPtrArray    **genres,
	GError       **error
){
	g_autoptr(GPtrArray) answer = NULL;
	g_autofree gchar *problem = NULL;
	AxisMetaProviderEntry *entry;
	AxisMetaFetch fetch;

	g_return_val_if_fail(self != NULL && genres != NULL, FALSE);

	*genres = NULL;
	entry = list_provider(self, provider, kind, -1, cancellable, &fetch, error);
	if (entry == NULL)
		return FALSE;
	if (entry->info->genres == NULL) {
		g_set_error(error, AXIS_META_ERROR, AXIS_META_ERROR_INVALID, "%s names no genres", entry->info->label);
		return FALSE;
	}
	if (!entry->info->genres(entry->info, &fetch, kind, &answer, error))
		return FALSE;
	if (answer == NULL || !axis_meta_genres_check(answer, &problem)) {
		g_set_error(error, AXIS_META_ERROR, AXIS_META_ERROR_UNREADABLE, "the answer cannot be used: %s",
			problem != NULL ? problem : "there is no list of genres");
		return FALSE;
	}
	*genres = g_steal_pointer(&answer);
	return TRUE;
}

/* ── Testing a key ──────────────────────────────────────────────── */

/* Why the test did not work, safe to show: the layer's and the client's own
 * messages hold no key (they are written from fixed text and scrubbed). */
static gchar *
problem_line(
	const AxisMetaProviderInfo *info,
	const GError               *error
){
	if (error != NULL && (error->domain == AXIS_META_ERROR || error->domain == AXIS_HTTP_ERROR))
		return axis_library_text_clean(error->message, 300);
	return g_strdup_printf("%s could not be asked", info->label);
}

static void
note_test(
	AxisMetaProviderEntry *entry,
	gboolean               ok,
	const gchar           *text
){
	g_mutex_lock(&entry->token_lock);
	g_free(entry->test_text);
	entry->test_text = g_strdup(text);
	entry->test_ok = ok;
	entry->test_us = g_get_real_time();
	g_mutex_unlock(&entry->token_lock);
}

gboolean
axis_meta_test_key(
	AxisMeta      *self,
	const gchar   *provider,
	GCancellable  *cancellable,
	gchar        **summary,
	GError       **error
){
	AxisMetaProviderEntry *entry;
	g_autoptr(GError) local = NULL;
	g_autofree gchar *said = NULL;
	AxisMetaFetch fetch;

	g_return_val_if_fail(self != NULL && summary != NULL, FALSE);

	*summary = NULL;
	entry = axis_meta_entry_find(self, provider);
	if (entry == NULL || entry->info->test == NULL) {
		g_set_error_literal(error, AXIS_META_ERROR, AXIS_META_ERROR_INVALID, "that provider has no test of its key");
		return FALSE;
	}
	if (g_atomic_int_get(&self->stopped)) {
		g_set_error_literal(error, AXIS_META_ERROR, AXIS_META_ERROR_CANCELLED, "the daemon is stopping");
		return FALSE;
	}
	memset(&fetch, 0, sizeof(fetch));
	fetch.meta = self;
	fetch.provider = entry;
	fetch.cancellable = cancellable != NULL ? cancellable : self->cancel;
	fetch.deadline_us = g_get_monotonic_time() + (gint64)background_ms(self) * 1000;
	/* The key itself is tested: a new login, not the token held. */
	g_mutex_lock(&entry->token_lock);
	drop_token(entry);
	g_mutex_unlock(&entry->token_lock);
	if (!entry->info->test(entry->info, &fetch, &said, &local)) {
		g_autofree gchar *text = problem_line(entry->info, local);

		note_test(entry, FALSE, text);
		*summary = g_steal_pointer(&text);
		g_propagate_error(error, g_steal_pointer(&local));
		return FALSE;
	}
	note_test(entry, TRUE, said);
	*summary = g_steal_pointer(&said);
	return TRUE;
}
