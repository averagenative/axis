/*
 * axis-books-mail.c - Send to Kindle: devices, sends, the job books.send,
 * books.send-check, the sends of an arrival, Check the server and the
 * notice of the mail server (see axis-books-mail.h)
 * SPDX-License-Identifier: AGPL-3.0-or-later
 */

#include "modules/books/axis-books-mail.h"

#include <errno.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#include <json-glib/json-glib.h>

#include "core/axis-settings.h"
#include "jobs/axis-history.h"
#include "jobs/axis-job-builtin.h"
#include "jobs/axis-job-error.h"
#include "jobs/axis-job-lifecycle.h"
#include "mail/axis-mail-address.h"
#include "mail/axis-mail-message.h"
#include "mail/axis-mail-smtp.h"
#include "modules/books/axis-books-convert.h"
#include "modules/books/axis-books-private.h"
#include "storage/axis-storage-error.h"
#include "storage/axis-storage-open.h"
#include "storage/axis-volume-guard.h"
#include "web/axis-secret.h"
#include "web/axis-web-attention.h"

/* The states of a send that are not final, and those a limit counts. */
#define OPEN_STATES    "('queued', 'preparing', 'sending', 'ending')"
#define COUNTED_STATES "('queued', 'preparing', 'sending', 'ending', 'sent', 'not_known')"
/* A send that may have reached the device: asks to confirm a second. */
#define MAY_HAVE_SENT  "(state IN " COUNTED_STATES " OR (state = 'failed' AND ending_at IS NOT NULL))"

#define READ_CHUNK     (256 * 1024)
#define RECORD_TRIES_MS (10 * 60 * 1000)

/* A send whose record the history's clean-up removed is not made again. */
G_STATIC_ASSERT(AXIS_BOOKS_ARRIVAL_CATCH_UP_DAYS < AXIS_HISTORY_MIN_DAYS);

struct _AxisBooksMail
{
	GMutex               lock;
	AxisBooksMailTuning  tuning;	/* (lock) */
	gchar              **first;	/* (lock) the tuning's own copy */
	gint64               last_check_us;	/* (lock) monotonic, of Check the server */
};

AxisBooksMail *
axis_books_mail_new(void)
{
	AxisBooksMail *mail = g_new0(AxisBooksMail, 1);

	g_mutex_init(&mail->lock);
	return mail;
}

void
axis_books_mail_free(AxisBooksMail *mail)
{
	if (mail == NULL)
		return;
	g_strfreev(mail->first);
	g_mutex_clear(&mail->lock);
	g_free(mail);
}

void
axis_books_mail_set_tuning(
	AxisBooks                 *self,
	const AxisBooksMailTuning *tuning
){
	AxisBooksMail *mail = self->mail;

	g_mutex_lock(&mail->lock);
	g_strfreev(mail->first);
	memset(&mail->tuning, 0, sizeof(mail->tuning));
	mail->first = NULL;
	if (tuning != NULL) {
		mail->tuning = *tuning;
		mail->first = g_strdupv((gchar **)tuning->first);
		mail->tuning.first = (const gchar *const *)mail->first;
	}
	mail->last_check_us = 0;
	g_mutex_unlock(&mail->lock);
}

static void
tuning_get(
	AxisBooks           *self,
	AxisBooksMailTuning *out,
	gchar             ***first
){
	g_mutex_lock(&self->mail->lock);
	*out = self->mail->tuning;
	*first = g_strdupv(self->mail->first);
	out->first = (const gchar *const *)*first;
	g_mutex_unlock(&self->mail->lock);
}

/* ── Settings ───────────────────────────────────────────────────── */

static const gchar *const way_choices[] = { "off", "smtp", NULL };
static const gchar *const way_labels[] = { "Off", "An SMTP server", NULL };
static const gchar *const security_choices[] = { "tls", "starttls", NULL };
static const gchar *const security_labels[] = { "TLS from the start (port 465)", "STARTTLS (port 587)", NULL };

const AxisSettingInfo axis_books_mail_settings[] = {
	{ AXIS_BOOKS_SETTING_MAIL_WAY, AXIS_SETTING_CHOICE, "Send books to a Kindle",
	  "Off: no Send is shown. An SMTP server: Axis mails a book to a person's approved device address through the "
	  "server below, over TLS only.", 0, "off", 0, 0, 0, 0, way_choices },
	{ AXIS_BOOKS_SETTING_SMTP_HOST, AXIS_SETTING_STRING, "Mail server",
	  "The server's name from your mail provider's help page for mail apps, such as smtp.gmail.com. A name, never an "
	  "IP address: its certificate is checked against it.", 0, "", 0, 253, 0, 0, NULL },
	{ AXIS_BOOKS_SETTING_SMTP_PORT, AXIS_SETTING_INTEGER, "Mail server's port",
	  "465 for TLS from the start, 587 for STARTTLS.", 0, "465", 1, 65535, 0, 0, NULL },
	{ AXIS_BOOKS_SETTING_SMTP_SECURITY, AXIS_SETTING_CHOICE, "How TLS begins",
	  "There is no way without TLS. Choose the one your provider gives for the port.", 0, "tls", 0, 0, 0, 0,
	  security_choices },
	{ AXIS_BOOKS_SETTING_SMTP_USER, AXIS_SETTING_STRING, "Mail user name",
	  "For a Gmail account, its address. Empty for a relay that takes mail without a sign-in, which is still sent "
	  "over TLS.", 0, "", 0, 254, 0, 0, NULL },
	{ AXIS_BOOKS_SETTING_SMTP_PASSWORD, AXIS_SETTING_STRING, "Mail password",
	  "For a Gmail account, an app password, not the account's own. It is never shown again. Better: give it to the "
	  "deployment from a file with AXIS_BOOKS_SMTP_PASSWORD_FILE, which keeps it out of the database and its "
	  "backups.", AXIS_SETTING_SECRET | AXIS_SETTING_DEPLOYMENT, NULL, 0, 255, 0, 0, NULL },
	{ AXIS_BOOKS_SETTING_MAIL_FROM, AXIS_SETTING_STRING, "Address Axis sends from",
	  "Each person adds this address to the approved list of their Amazon account. Leave it empty when it is the "
	  "same as the mail user name: Axis then sends from the user name, if that is a mail address.", 0, "", 0, 254, 0, 0, NULL },
	{ AXIS_BOOKS_SETTING_MAIL_MAX, AXIS_SETTING_INTEGER, "Largest message when the server announces no limit, in bytes",
	  "A server that says how large a message it takes is held to what it says. Gmail takes about 25 MB of "
	  "attachments.", 0, "25000000", 1000000, 100000000, 0, 0, NULL },
	{ AXIS_BOOKS_SETTING_DEVICE_DOMAINS, AXIS_SETTING_STRING_LIST, "Domains of device addresses",
	  "A device address is taken only at one of these domains, written without the @, one a line. Every address at "
	  "a domain added here can be approved, so never add a general mail domain.", 0, "kindle.com", 1, 20, 0, 0,
	  NULL },
	{ AXIS_BOOKS_SETTING_SENDS_PERSON, AXIS_SETTING_INTEGER, "Sends a person may make in 24 hours",
	  "Sends when a book arrives count too.", 0, "20", 1, 1000, 0, 0, NULL },
	{ AXIS_BOOKS_SETTING_SENDS_DAY, AXIS_SETTING_INTEGER, "Sends of every person in 24 hours",
	  "A personal Gmail account sends about 500 messages a day at most (believed).", 0, "100", 1, 10000, 0, 0, NULL },
	{ NULL, 0, NULL, NULL, 0, NULL, 0, 0, 0, 0, NULL }
};

static gboolean
host_validate(
	const gchar  *text,
	gchar       **reason
){
	g_autofree gchar *checked = axis_mail_domain_check(text, 1, reason);

	return checked != NULL;
}

static gboolean
address_validate(
	const gchar  *text,
	gchar       **reason
){
	g_autofree gchar *checked = axis_mail_address_check(text, reason);

	return checked != NULL;
}

static gboolean
domain_validate(
	const gchar  *text,
	gchar       **reason
){
	g_autofree gchar *checked = axis_mail_domain_check(text, 2, reason);

	if (checked != NULL && strcmp(checked, text) != 0) {
		*reason = g_strdup("must be written in lower case");
		return FALSE;
	}
	return checked != NULL;
}

/* A user name goes in AUTH: printable, no line break. */
static gboolean
user_validate(
	const gchar  *text,
	gchar       **reason
){
	const gchar *p;

	for (p = text; *p != '\0'; p++) {
		if ((guchar)*p < 0x20 || *p == 0x7f) {
			*reason = g_strdup("must be printable characters");
			return FALSE;
		}
	}
	return TRUE;
}

static gboolean
password_validate(
	const gchar  *text,
	gchar       **reason
){
	return user_validate(text, reason);
}

void
axis_books_mail_register_checks(void)
{
	axis_setting_set_validator(AXIS_BOOKS_SETTING_SMTP_HOST, host_validate);
	axis_setting_set_validator(AXIS_BOOKS_SETTING_MAIL_FROM, address_validate);
	axis_setting_set_validator(AXIS_BOOKS_SETTING_DEVICE_DOMAINS, domain_validate);
	axis_setting_set_validator(AXIS_BOOKS_SETTING_SMTP_USER, user_validate);
	axis_setting_set_validator(AXIS_BOOKS_SETTING_SMTP_PASSWORD, password_validate);
	axis_setting_set_choice_labels(AXIS_BOOKS_SETTING_MAIL_WAY, way_labels);
	axis_setting_set_choice_labels(AXIS_BOOKS_SETTING_SMTP_SECURITY, security_labels);
}

/* The settings of one try, read once when it begins. */
typedef struct
{
	gchar             *way;
	gchar             *host;
	guint16            port;
	AxisMailSecurity   security;
	gchar             *user;
	gchar             *password;	/* wiped */
	gchar             *from;
	gint64             max_bytes;
	gchar            **domains;
	gint64             per_person;
	gint64             per_day;
} MailSettings;

static void
mail_settings_clear(MailSettings *s)
{
	g_free(s->way);
	g_free(s->host);
	g_free(s->user);
	axis_secret_free(s->password);
	g_free(s->from);
	g_strfreev(s->domains);
	memset(s, 0, sizeof(*s));
}

static gboolean
declared(
	AxisBooks   *self,
	const gchar *key
){
	return self->settings != NULL && axis_settings_lookup(self->settings, key, NULL) != NULL;
}

gchar *
axis_books_mail_from_resolve(
	const gchar *from,
	const gchar *user,
	gboolean    *from_user
){
	g_autofree gchar *checked = NULL;

	if (from_user != NULL)
		*from_user = FALSE;
	if (from != NULL && from[0] != '\0')
		return g_strdup(from);
	if (user == NULL || user[0] == '\0')
		return NULL;
	checked = axis_mail_address_check(user, NULL);
	if (checked == NULL)
		return NULL;
	if (from_user != NULL)
		*from_user = TRUE;
	return g_steal_pointer(&checked);
}

gchar *
axis_books_mail_from_address(
	AxisBooks *self,
	gboolean  *from_user
){
	g_autofree gchar *from = NULL;
	g_autofree gchar *user = NULL;

	if (from_user != NULL)
		*from_user = FALSE;
	if (self->settings == NULL || !declared(self, AXIS_BOOKS_SETTING_MAIL_FROM))
		return NULL;
	from = axis_settings_get_string(self->settings, AXIS_BOOKS_SETTING_MAIL_FROM);
	user = axis_settings_get_string(self->settings, AXIS_BOOKS_SETTING_SMTP_USER);
	return axis_books_mail_from_resolve(from, user, from_user);
}

gchar *
axis_books_mail_from_problem(
	const gchar *way,
	const gchar *from,
	const gchar *user
){
	g_autofree gchar *resolved = NULL;

	if (g_strcmp0(way, "smtp") != 0)
		return NULL;
	resolved = axis_books_mail_from_resolve(from, user, NULL);
	if (resolved != NULL)
		return NULL;
	return g_strdup("Fill in \"Address Axis sends from\": the mail user name is not a mail address, so Axis has no "
		"address to send from.");
}

static void
mail_settings_read(
	AxisBooks    *self,
	MailSettings *s
){
	memset(s, 0, sizeof(*s));
	if (!declared(self, AXIS_BOOKS_SETTING_MAIL_WAY)) {
		s->way = g_strdup("off");
		return;
	}
	s->way = axis_settings_get_string(self->settings, AXIS_BOOKS_SETTING_MAIL_WAY);
	s->host = axis_settings_get_string(self->settings, AXIS_BOOKS_SETTING_SMTP_HOST);
	s->port = (guint16)axis_settings_get_integer(self->settings, AXIS_BOOKS_SETTING_SMTP_PORT);
	{
		g_autofree gchar *security = axis_settings_get_string(self->settings, AXIS_BOOKS_SETTING_SMTP_SECURITY);

		s->security = g_strcmp0(security, "starttls") == 0 ? AXIS_MAIL_SECURITY_STARTTLS : AXIS_MAIL_SECURITY_TLS;
	}
	s->user = axis_settings_get_string(self->settings, AXIS_BOOKS_SETTING_SMTP_USER);
	s->password = axis_settings_get_string(self->settings, AXIS_BOOKS_SETTING_SMTP_PASSWORD);
	/* The one resolved address: every reader of it (the message, the envelope) goes through here. */
	s->from = axis_books_mail_from_address(self, NULL);
	s->max_bytes = axis_settings_get_integer(self->settings, AXIS_BOOKS_SETTING_MAIL_MAX);
	s->domains = axis_settings_get_string_list(self->settings, AXIS_BOOKS_SETTING_DEVICE_DOMAINS);
	s->per_person = axis_settings_get_integer(self->settings, AXIS_BOOKS_SETTING_SENDS_PERSON);
	s->per_day = axis_settings_get_integer(self->settings, AXIS_BOOKS_SETTING_SENDS_DAY);
}

/* Whether sending is on and the server is set enough to try. */
static gboolean
mail_on(const MailSettings *s)
{
	g_autofree gchar *host = s->host != NULL ? axis_mail_domain_check(s->host, 1, NULL) : NULL;
	g_autofree gchar *from = s->from != NULL ? axis_mail_address_check(s->from, NULL) : NULL;

	return g_strcmp0(s->way, "smtp") == 0 && host != NULL && from != NULL && s->port > 0;
}

/* ── Small pieces ───────────────────────────────────────────────── */

static gchar *
int_text(gint64 n)
{
	return g_strdup_printf("%" G_GINT64_FORMAT, n);
}

static gint64
int_at(
	AxisDbResult *result,
	guint         row,
	guint         column
){
	gint64 n = 0;

	if (!axis_db_result_is_null(result, row, column))
		axis_db_result_get_int64(result, row, column, &n);
	return n;
}

static gchar *
text_at(
	AxisDbResult *result,
	guint         row,
	guint         column
){
	return axis_db_result_is_null(result, row, column) ? NULL : g_strdup(axis_db_result_get_text(result, row,
		column));
}

static gboolean
bool_at(
	AxisDbResult *result,
	guint         row,
	guint         column
){
	return !axis_db_result_is_null(result, row, column) && g_strcmp0(axis_db_result_get_text(result, row, column),
		"t") == 0;
}

/* Microseconds since the epoch of a column written as
 * (extract(epoch FROM x) * 1000000)::bigint. */
#define US(x) "(extract(epoch FROM " x ") * 1000000)::bigint"

static gboolean
with_conn(
	AxisBooks   *self,
	AxisDbConn **conn,
	GError     **error
){
	*conn = axis_db_pool_acquire(self->pool, error);
	return *conn != NULL;
}

void
axis_books_device_free(AxisBooksDevice *device)
{
	if (device == NULL)
		return;
	g_free(device->user_name);
	g_free(device->name);
	g_free(device->address);
	g_free(device->state);
	g_free(device->decided_by);
	g_free(device->also_of);
	g_free(device);
}

void
axis_books_send_free(AxisBooksSend *send)
{
	if (send == NULL)
		return;
	g_free(send->user_name);
	g_free(send->device);
	g_free(send->state);
	g_free(send->why);
	g_free(send->reason);
	g_free(send->server_status);
	g_free(send->server_text);
	g_free(send->book);
	g_free(send);
}

/* ── The reasons ────────────────────────────────────────────────── */

static const struct
{
	const gchar *code;
	const gchar *words;
} reasons[] = {
	{ "cancelled", "it was cancelled on the Jobs page" },
	{ "interrupted", "Axis stopped trying after it was interrupted" },
	{ "mail_off", "sending books is off" },
	{ "mail_settings", "the mail server is not set up on Sending books" },
	{ "way_changed", "the way of sending changed while it was being sent" },
	{ "person_removed", "the person was removed" },
	{ "person_disabled", "the person's account is disabled" },
	{ "person_may_not", "the person may no longer read and send books" },
	{ "device_removed", "the device was removed" },
	{ "device_waiting", "the address waits for an administrator's approval" },
	{ "device_refused", "an administrator refused the address" },
	{ "device_revoked", "an administrator revoked the address" },
	{ "device_domain", "the address's domain is no longer one that books are sent to" },
	{ "device_address", "the address does not pass the rule of an address" },
	{ "book_removed", "the book was removed" },
	{ "file_removed", "the book's file was removed" },
	{ "file_changed", "the book's file changed since Axis filed it" },
	{ "file_away", "the disk that holds the book's file is offline or does not answer" },
	{ "file_unreadable", "the book's file could not be read" },
	{ "handed_over", "the book was handed to an ingest folder, and Axis keeps no copy" },
	{ "format_kepub", "a KEPUB cannot be sent to a Kindle by e-mail as it is" },
	{ "format_copy", "the book's EPUB copy is not ready" },
	{ "format_other", "a file of this format is not sent to a Kindle" },
	{ "too_large_amazon", "the file is larger than the 50 MB that Amazon takes by e-mail" },
	{ "too_large", "the message is larger than the mail server takes" },
	{ "limit_person", "the person's sends of the last 24 hours reached the limit" },
	{ "limit_day", "the sends of the last 24 hours reached the installation's limit" },
	{ "end_not_begun", "the database did not answer before the end of the message was sent" },
	{ "before_end", "the mail server answered or closed the connection before the end of the message, so it took "
	  "nothing" },
	{ "already_open", "one to the same device was already on its way" },
	{ "no_answer", "the mail server did not answer in time" },
	{ "lost", "the connection to the mail server was lost" },
	{ "unreadable", "the mail server's answer could not be read" },
	{ "not_an_end", "the mail server's answer did not fit the end of a message" },
	{ "interface_down", "the outbound interface is down" },
	{ "no_connection", "Axis could not connect to the mail server" },
	{ "no_tls", "the mail server does not offer TLS, and Axis sends mail only over TLS" },
	{ "tls_version", "the mail server offers no TLS of version 1.2 or later" },
	{ "certificate", "the mail server's certificate is not valid for its name" },
	{ "injected", "text came before TLS began: someone may be in the way" },
	{ "no_mechanism", "the mail server offers no sign-in that Axis uses" },
	{ "auth_refused", "the mail server refused the sign-in" },
	{ "temporary", "the mail server said to try later" },
	{ "sender_refused", "the mail server refused the address Axis sends from" },
	{ "recipient_refused", "the mail server refused the device's address" },
	{ "refused", "the mail server refused it" },
	{ "end_refused", "the mail server said it did not take it" },
	{ "database", "the database did not answer" },
	{ "mail_error", "the mail server failed" }
};

const gchar *
axis_books_send_reason_words(const gchar *reason)
{
	guint i;

	for (i = 0; reason != NULL && i < G_N_ELEMENTS(reasons); i++) {
		if (strcmp(reasons[i].code, reason) == 0)
			return reasons[i].words;
	}
	return "something went wrong";
}

/* ── Devices ────────────────────────────────────────────────────── */

static gboolean
bidirectional(gunichar c)
{
	return c == 0x061c || c == 0x200e || c == 0x200f || (c >= 0x202a && c <= 0x202e) || (c >= 0x2066 && c <= 0x2069);
}

gchar *
axis_books_device_name_clean(const gchar *name)
{
	GString *out;
	const gchar *p;

	if (name == NULL || !g_utf8_validate(name, -1, NULL))
		return NULL;
	out = g_string_new(NULL);
	for (p = name; *p != '\0'; p = g_utf8_next_char(p)) {
		gunichar c = g_utf8_get_char(p);

		if (bidirectional(c))
			continue;
		if (g_unichar_iscntrl(c)) {
			g_string_free(out, TRUE);
			return NULL;
		}
		g_string_append_unichar(out, c);
	}
	g_strstrip(out->str);
	out->len = strlen(out->str);
	if (out->len == 0 || g_utf8_strlen(out->str, -1) > AXIS_BOOKS_DEVICE_NAME_MAX) {
		g_string_free(out, TRUE);
		return NULL;
	}
	return g_string_free(out, FALSE);
}

/* The id of the person's default device: the one they chose, else the one
 * added first. */
#define DEFAULT_OF(user) \
	"(SELECT f.id FROM book_device f WHERE f.user_id = " user " ORDER BY f.is_default DESC, f.added_at, f.id LIMIT 1)"

#define DEVICE_COLUMNS \
	"d.id, d.user_id, u.username, d.name, d.address, d.state, " US("d.added_at") ", d.decided_by_name," \
	" " US("d.decided_at") ", (SELECT string_agg(o.username, ', ' ORDER BY o.username) FROM book_device x" \
	" JOIN app_user o ON o.id = x.user_id WHERE x.address = d.address AND x.user_id <> d.user_id)," \
	" d.id = " DEFAULT_OF("d.user_id")

static AxisBooksDevice *
device_from(
	AxisDbResult *result,
	guint         row
){
	AxisBooksDevice *d = g_new0(AxisBooksDevice, 1);

	d->id = int_at(result, row, 0);
	d->user_id = int_at(result, row, 1);
	d->user_name = text_at(result, row, 2);
	d->name = text_at(result, row, 3);
	d->address = text_at(result, row, 4);
	d->state = text_at(result, row, 5);
	d->added_us = int_at(result, row, 6);
	d->decided_by = text_at(result, row, 7);
	d->decided_us = int_at(result, row, 8);
	d->also_of = text_at(result, row, 9);
	d->is_default = bool_at(result, row, 10);
	return d;
}

gboolean
axis_books_devices_list(
	AxisBooks  *self,
	gint64      user_id,
	GPtrArray **devices,
	GError    **error
){
	g_autoptr(AxisDbResult) result = NULL;
	g_autofree gchar *user = int_text(user_id);
	const gchar *params[1];
	guint i;

	*devices = g_ptr_array_new_with_free_func((GDestroyNotify)axis_books_device_free);
	params[0] = user;
	if (!axis_db_pool_exec(self->pool, "SELECT " DEVICE_COLUMNS " FROM book_device d JOIN app_user u ON u.id = d.user_id"
	        " WHERE $1::bigint = 0 OR d.user_id = $1::bigint"
	        " ORDER BY d.state = 'waiting' DESC, u.username, lower(d.name), d.id", 1, params, &result, error))
		return FALSE;
	for (i = 0; i < axis_db_result_get_n_rows(result); i++)
		g_ptr_array_add(*devices, device_from(result, i));
	return TRUE;
}

typedef struct
{
	const AxisBooksPerson *who;
	gchar                 *name;
	gchar                 *address;
	gint64                 id;
	gchar                 *refused;
} AddDevice;

static gboolean
add_device_work(
	AxisDbConn  *conn,
	gpointer     data,
	GError     **error
){
	AddDevice *add = data;
	g_autoptr(AxisDbResult) result = NULL;
	g_autofree gchar *user = int_text(add->who->id);
	const gchar *params[5];

	g_clear_pointer(&add->refused, g_free);
	params[0] = user;
	/* The person's row first: two adds of one person wait for each other. */
	params[1] = add->address;
	params[2] = add->name;
	if (!axis_db_conn_exec(conn, "SELECT (SELECT count(*) FROM book_device WHERE user_id = u.id),"
	        " EXISTS (SELECT 1 FROM book_device WHERE user_id = u.id AND address = $2),"
	        " EXISTS (SELECT 1 FROM book_device WHERE user_id = u.id AND lower(name) = lower($3))"
	        " FROM app_user u WHERE u.id = $1::bigint FOR UPDATE", 3, params, &result, error))
		return FALSE;
	if (axis_db_result_get_n_rows(result) == 0) {
		add->refused = g_strdup("Your account no longer exists.");
		return TRUE;
	}
	if (int_at(result, 0, 0) >= AXIS_BOOKS_MAX_DEVICES) {
		add->refused = g_strdup_printf("You have %d devices already, which is the most. Remove one first.",
			AXIS_BOOKS_MAX_DEVICES);
		return TRUE;
	}
	if (bool_at(result, 0, 1)) {
		add->refused = g_strdup("You have a device with this address already.");
		return TRUE;
	}
	if (bool_at(result, 0, 2)) {
		add->refused = g_strdup("You have a device of this name already. Give this one another name.");
		return TRUE;
	}
	g_clear_pointer(&result, axis_db_result_free);
	params[0] = user;
	params[1] = add->name;
	params[2] = add->address;
	params[3] = add->who->admin ? "approved" : "waiting";
	params[4] = add->who->name;
	if (!axis_db_conn_exec(conn, "INSERT INTO book_device (user_id, name, address, state, decided_by, decided_by_name,"
	        " decided_at) VALUES ($1::bigint, $2, $3, $4, CASE WHEN $4 = 'approved' THEN $1::bigint END,"
	        " CASE WHEN $4 = 'approved' THEN left($5, 200) END, CASE WHEN $4 = 'approved' THEN now() END) RETURNING id",
	        5, params, &result, error))
		return FALSE;
	add->id = int_at(result, 0, 0);
	return TRUE;
}

gboolean
axis_books_device_add(
	AxisBooks              *self,
	const AxisBooksPerson  *who,
	const gchar            *name,
	const gchar            *address,
	gint64                 *id,
	gchar                 **refused,
	GError                **error
){
	g_autofree gchar *rule = NULL;
	g_auto(GStrv) domains = NULL;
	AddDevice add;
	gboolean ok;

	*id = 0;
	*refused = NULL;
	if (!who->may) {
		*refused = g_strdup("You may not read or send books. An administrator decides who may, under Users.");
		return TRUE;
	}
	memset(&add, 0, sizeof(add));
	add.who = who;
	add.name = axis_books_device_name_clean(name);
	if (add.name == NULL) {
		*refused = g_strdup("A device's name is 1 to 60 characters, such as Kitchen tablet, with no control "
			"characters.");
		return TRUE;
	}
	add.address = axis_mail_address_check(address, &rule);
	if (add.address == NULL) {
		*refused = g_strdup_printf("This is not an address Axis sends to: it %s.", rule);
		g_free(add.name);
		return TRUE;
	}
	domains = self->settings != NULL && declared(self, AXIS_BOOKS_SETTING_DEVICE_DOMAINS) ?
		axis_settings_get_string_list(self->settings, AXIS_BOOKS_SETTING_DEVICE_DOMAINS) : g_strsplit("kindle.com", ",",
		-1);
	if (!axis_mail_address_domain_listed(add.address, (const gchar *const *)domains)) {
		g_autofree gchar *list = g_strjoinv(", ", domains);

		*refused = g_strdup_printf("Axis sends books only to addresses at %s. An administrator can add a domain "
			"on Sending books.", list);
		g_free(add.name);
		g_free(add.address);
		return TRUE;
	}
	ok = axis_db_pool_transact(self->pool, "add a device address", add_device_work, &add, error);
	*id = add.id;
	*refused = add.refused;
	g_free(add.name);
	g_free(add.address);
	return ok;
}

gboolean
axis_books_device_remove(
	AxisBooks              *self,
	const AxisBooksPerson  *who,
	gint64                  device_id,
	gboolean               *found,
	GError                **error
){
	g_autoptr(AxisDbResult) result = NULL;
	g_autofree gchar *device = int_text(device_id);
	g_autofree gchar *user = int_text(who->id);
	const gchar *params[2];

	*found = FALSE;
	params[0] = device;
	params[1] = user;
	/* (Never another person's, an administrator's post included.) */
	if (!axis_db_pool_exec(self->pool, "DELETE FROM book_device WHERE id = $1::bigint AND user_id = $2::bigint"
	        " RETURNING id", 2, params, &result, error))
		return FALSE;
	*found = axis_db_result_get_n_rows(result) > 0;
	return TRUE;
}

typedef struct
{
	gchar    *user;
	gchar    *device;
	gboolean  found;
} MakeDefault;

static gboolean
make_default_work(
	AxisDbConn  *conn,
	gpointer     data,
	GError     **error
){
	MakeDefault *make = data;
	g_autoptr(AxisDbResult) result = NULL;
	const gchar *params[2] = { make->device, make->user };

	make->found = FALSE;
	/* The person's row first: two choices of one person wait for each other. */
	if (!axis_db_conn_exec(conn, "SELECT 1 FROM app_user WHERE id = $1::bigint FOR UPDATE", 1, params + 1, NULL,
	        error))
		return FALSE;
	/* (Never another person's, an administrator's post included.) */
	if (!axis_db_conn_exec(conn, "SELECT 1 FROM book_device WHERE id = $1::bigint AND user_id = $2::bigint FOR UPDATE",
	        2, params, &result, error))
		return FALSE;
	if (axis_db_result_get_n_rows(result) == 0)
		return TRUE;
	make->found = TRUE;
	/* The old one first: the index is checked row by row. */
	return axis_db_conn_exec(conn, "UPDATE book_device SET is_default = false WHERE user_id = $1::bigint AND is_default",
		1, params + 1, NULL, error) &&
		axis_db_conn_exec(conn, "UPDATE book_device SET is_default = true WHERE id = $1::bigint", 1, params, NULL,
		error);
}

gboolean
axis_books_device_make_default(
	AxisBooks              *self,
	const AxisBooksPerson  *who,
	gint64                  device_id,
	gboolean               *found,
	GError                **error
){
	g_autofree gchar *device = int_text(device_id);
	g_autofree gchar *user = int_text(who->id);
	MakeDefault make = { user, device, FALSE };
	gboolean ok;

	ok = axis_db_pool_transact(self->pool, "choose a default device", make_default_work, &make, error);
	*found = make.found;
	return ok;
}

gboolean
axis_books_device_rename(
	AxisBooks              *self,
	const AxisBooksPerson  *who,
	gint64                  device_id,
	const gchar            *name,
	gboolean               *found,
	gchar                 **refused,
	GError                **error
){
	g_autoptr(AxisDbResult) result = NULL;
	g_autofree gchar *device = int_text(device_id);
	g_autofree gchar *user = int_text(who->id);
	g_autofree gchar *clean = axis_books_device_name_clean(name);
	const gchar *params[3];

	*found = FALSE;
	*refused = NULL;
	if (clean == NULL) {
		*refused = g_strdup("A device's name is 1 to 60 characters, such as Kitchen tablet, with no control "
			"characters.");
		*found = TRUE;
		return TRUE;
	}
	params[0] = device;
	params[1] = user;
	params[2] = clean;
	/* Only the person's own; the name is unique with case ignored among their devices.  The address, the state
	 * and the names kept on past sends (book_send.device_label) are not touched. */
	if (!axis_db_pool_exec(self->pool, "UPDATE book_device SET name = $3 WHERE id = $1::bigint AND user_id = $2::bigint"
	        " AND NOT EXISTS (SELECT 1 FROM book_device o WHERE o.user_id = $2::bigint AND o.id <> $1::bigint"
	        " AND lower(o.name) = lower($3)) RETURNING id", 3, params, &result, error))
		return FALSE;
	if (axis_db_result_get_n_rows(result) > 0) {
		*found = TRUE;
		return TRUE;
	}
	g_clear_pointer(&result, axis_db_result_free);
	if (!axis_db_pool_exec(self->pool, "SELECT 1 FROM book_device WHERE id = $1::bigint AND user_id = $2::bigint", 2,
	        params, &result, error))
		return FALSE;
	if (axis_db_result_get_n_rows(result) > 0) {
		*found = TRUE;
		*refused = g_strdup("You have a device of this name already. Give this one another name.");
	}
	return TRUE;
}

gboolean
axis_books_device_decide(
	AxisBooks              *self,
	const AxisBooksPerson  *admin,
	gint64                  device_id,
	const gchar            *decision,
	gboolean               *found,
	gchar                 **refused,
	GError                **error
){
	g_autoptr(AxisDbResult) result = NULL;
	g_autofree gchar *device = int_text(device_id);
	g_autofree gchar *by = int_text(admin->id);
	g_auto(GStrv) domains = NULL;
	const gchar *state;
	const gchar *from;
	const gchar *params[4];

	*found = FALSE;
	*refused = NULL;
	if (!admin->admin)
		return TRUE;
	if (g_strcmp0(decision, "approve") == 0) {
		state = "approved";
		from = "('waiting', 'refused', 'revoked')";
	} else if (g_strcmp0(decision, "refuse") == 0) {
		state = "refused";
		from = "('waiting')";
	} else if (g_strcmp0(decision, "revoke") == 0) {
		state = "revoked";
		from = "('approved')";
	} else {
		return TRUE;
	}
	params[0] = device;
	if (!axis_db_pool_exec(self->pool, "SELECT address, state FROM book_device WHERE id = $1::bigint", 1, params,
	        &result, error))
		return FALSE;
	if (axis_db_result_get_n_rows(result) == 0)
		return TRUE;
	*found = TRUE;
	domains = axis_settings_get_string_list(self->settings, AXIS_BOOKS_SETTING_DEVICE_DOMAINS);
	if (strcmp(state, "approved") == 0 &&
	    !axis_mail_address_domain_listed(axis_db_result_get_text(result, 0, 0), (const gchar *const *)domains)) {
		*refused = g_strdup("This address is not at a domain of Domains of device addresses, so it cannot be "
			"approved.");
		return TRUE;
	}
	g_clear_pointer(&result, axis_db_result_free);
	params[1] = state;
	params[2] = by;
	params[3] = admin->name;
	{
		g_autofree gchar *sql = g_strdup_printf("UPDATE book_device SET state = $2, decided_by = $3::bigint,"
			" decided_by_name = left($4, 200), decided_at = now() WHERE id = $1::bigint AND state IN %s RETURNING id",
			from);

		if (!axis_db_pool_exec(self->pool, sql, 4, params, &result, error))
			return FALSE;
	}
	if (axis_db_result_get_n_rows(result) == 0)
		*refused = g_strdup("The address is not in a state this changes: the page may be out of date.");
	return TRUE;
}

/* ── Who may, and the book's file ───────────────────────────────── */

/* The reason a person's row gives, or %NULL when they may. */
static const gchar *
person_reason(
	gboolean     exists,
	gboolean     disabled,
	const gchar *role,
	gboolean     in_hand
){
	if (!exists)
		return "person_removed";
	if (disabled)
		return "person_disabled";
	if (g_strcmp0(role, "admin") == 0 || (g_strcmp0(role, "user") == 0 && in_hand))
		return NULL;
	return "person_may_not";
}

/* The reason a device's row gives, or %NULL when it is one to send to. */
static const gchar *
device_reason(
	gboolean            exists,
	const gchar        *state,
	const gchar        *address,
	const gchar *const *domains
){
	g_autofree gchar *checked = NULL;

	if (!exists)
		return "device_removed";
	if (g_strcmp0(state, "waiting") == 0)
		return "device_waiting";
	if (g_strcmp0(state, "refused") == 0)
		return "device_refused";
	if (g_strcmp0(state, "revoked") == 0)
		return "device_revoked";
	checked = axis_mail_address_check(address, NULL);
	if (checked == NULL || strcmp(checked, address) != 0)
		return "device_address";
	if (!axis_mail_address_domain_listed(address, domains))
		return "device_domain";
	return NULL;
}

/* The book's file that is sent: a present one in a folder Axis keeps, an
 * EPUB first, then a PDF, then one of the MOBI family (through its copy),
 * then a KEPUB (which is not sent). */
#define SEND_FILE_SQL \
	"SELECT f.id, f.format, f.size_bytes, f.sha256, lf.rel_path, lf.root_id, fr.volume_id" \
	" FROM book_file f JOIN library_file lf ON lf.id = f.file_id JOIN library_root fr ON fr.id = lf.root_id" \
	" WHERE f.book_id = $1::bigint AND lf.state = 'present' AND fr.mode = 'keep' AND fr.media_type = 'books'" \
	" ORDER BY f.format = 'epub' DESC, f.format = 'pdf' DESC, f.format IN ('mobi', 'azw', 'azw3') DESC, f.id LIMIT 1"

typedef struct
{
	gint64  id;
	gchar  *format;
	gint64  size;
	gchar  *sha256;
	gchar  *rel_path;
	gint64  root_id;
	gint64  volume_id;
} SendFile;

static void
send_file_clear(SendFile *f)
{
	g_free(f->format);
	g_free(f->sha256);
	g_free(f->rel_path);
	memset(f, 0, sizeof(*f));
}

static gboolean
send_file_read(
	AxisDbConn  *conn,
	const gchar *sql,
	const gchar *const *params,
	guint        n_params,
	SendFile    *f,
	GError     **error
){
	g_autoptr(AxisDbResult) result = NULL;

	memset(f, 0, sizeof(*f));
	if (!axis_db_conn_exec(conn, sql, n_params, params, &result, error))
		return FALSE;
	if (axis_db_result_get_n_rows(result) == 0)
		return TRUE;
	f->id = int_at(result, 0, 0);
	f->format = text_at(result, 0, 1);
	f->size = int_at(result, 0, 2);
	f->sha256 = text_at(result, 0, 3);
	f->rel_path = text_at(result, 0, 4);
	f->root_id = int_at(result, 0, 5);
	f->volume_id = int_at(result, 0, 6);
	return TRUE;
}

static gboolean
family(const gchar *format)
{
	return axis_books_convert_format(format);
}

/* The format's reason, or %NULL for one that is sent. */
static const gchar *
format_reason(const gchar *format)
{
	if (g_strcmp0(format, "epub") == 0 || g_strcmp0(format, "pdf") == 0 || family(format))
		return NULL;
	if (g_strcmp0(format, "kepub") == 0)
		return "format_kepub";
	return "format_other";
}

/* The size and SHA-256 of the ready EPUB copy of @book_file_id, and its id:
 * FALSE (no error) when there is none. */
static gboolean
copy_record(
	AxisDbConn  *conn,
	gint64       book_file_id,
	gint64      *conversion_id,
	gint64      *size,
	gchar      **sha256,
	GError     **error
){
	g_autoptr(AxisDbResult) result = NULL;
	g_autofree gchar *file = int_text(book_file_id);
	const gchar *params[1];

	*conversion_id = 0;
	*size = 0;
	*sha256 = NULL;
	params[0] = file;
	if (!axis_db_conn_exec(conn, "SELECT id, size_bytes, sha256 FROM book_conversion WHERE book_file_id = $1::bigint"
	        " AND state = 'ready' ORDER BY id DESC LIMIT 1", 1, params, &result, error))
		return FALSE;
	if (axis_db_result_get_n_rows(result) == 0)
		return TRUE;
	*conversion_id = int_at(result, 0, 0);
	*size = int_at(result, 0, 1);
	*sha256 = text_at(result, 0, 2);
	return TRUE;
}

/* ── The book's page ────────────────────────────────────────────── */

void
axis_books_send_offer_clear(AxisBooksSendOffer *offer)
{
	g_free(offer->format);
	g_free(offer->why_not);
	g_clear_pointer(&offer->devices, g_ptr_array_unref);
	g_clear_pointer(&offer->waiting, g_ptr_array_unref);
	g_clear_pointer(&offer->sends, g_ptr_array_unref);
	g_clear_pointer(&offer->wishes, g_ptr_array_unref);
	memset(offer, 0, sizeof(*offer));
}

#define SEND_COLUMNS \
	"s.id, s.user_label, coalesce(s.user_id, 0), s.device_label, s.state, s.why, s.reason, s.server_code," \
	" s.server_status, s.server_text, s.hash_checked, s.ending_at IS NOT NULL, " US("s.created_at") ", " \
	US("s.ended_at") ", s.tries," \
	" EXISTS (SELECT 1 FROM job j WHERE j.dedupe_key = 'books.send:' || s.id AND j.state IN ('queued', 'running'))," \
	" EXISTS (SELECT 1 FROM job j WHERE j.id = s.job_id AND j.state = 'cancelled')," \
	" (SELECT " US("j.run_at") " FROM job j WHERE j.id = s.job_id AND j.state = 'queued'), s.book_label"

static AxisBooksSend *
send_from(
	AxisDbResult *result,
	guint         row
){
	AxisBooksSend *s = g_new0(AxisBooksSend, 1);

	s->id = int_at(result, row, 0);
	s->user_name = text_at(result, row, 1);
	s->user_id = int_at(result, row, 2);
	s->device = text_at(result, row, 3);
	s->state = text_at(result, row, 4);
	s->why = text_at(result, row, 5);
	s->reason = text_at(result, row, 6);
	s->server_code = (guint)int_at(result, row, 7);
	s->server_status = text_at(result, row, 8);
	s->server_text = text_at(result, row, 9);
	s->hash_known = !axis_db_result_is_null(result, row, 10);
	s->hash_checked = bool_at(result, row, 10);
	s->ending_at = bool_at(result, row, 11);
	s->created_us = int_at(result, row, 12);
	s->ended_us = int_at(result, row, 13);
	s->tries = (gint)int_at(result, row, 14);
	s->job_alive = bool_at(result, row, 15);
	s->job_cancelled = bool_at(result, row, 16);
	s->retry_us = int_at(result, row, 17);
	s->book = text_at(result, row, 18);
	return s;
}

static gboolean
sends_of(
	AxisDbConn             *conn,
	gint64                  book_id,
	const AxisBooksPerson  *who,
	GPtrArray             **sends,
	gboolean               *open,
	GError                **error
){
	g_autoptr(AxisDbResult) result = NULL;
	g_autofree gchar *book = int_text(book_id);
	g_autofree gchar *user = int_text(who->id);
	g_autofree gchar *shown = int_text(AXIS_BOOKS_SENDS_SHOWN);
	const gchar *params[4];
	guint i;

	*sends = g_ptr_array_new_with_free_func((GDestroyNotify)axis_books_send_free);
	*open = FALSE;
	params[0] = book;
	params[1] = user;
	params[2] = who->admin ? "true" : "false";
	params[3] = shown;
	/* An administrator sees every person's; anyone else their own. */
	if (!axis_db_conn_exec(conn, "SELECT " SEND_COLUMNS " FROM book_send s WHERE s.book_id = $1::bigint"
	        " AND ($3::boolean OR s.user_id = $2::bigint) ORDER BY s.created_at DESC, s.id DESC LIMIT $4::integer",
	        4, params, &result, error))
		return FALSE;
	for (i = 0; i < axis_db_result_get_n_rows(result); i++) {
		AxisBooksSend *s = send_from(result, i);

		if (g_strcmp0(s->state, "queued") == 0 || g_strcmp0(s->state, "preparing") == 0 ||
		    g_strcmp0(s->state, "sending") == 0 || g_strcmp0(s->state, "ending") == 0)
			*open = TRUE;
		g_ptr_array_add(*sends, s);
	}
	return TRUE;
}

gboolean
axis_books_sends_list(
	AxisBooks              *self,
	gint64                  book_id,
	const AxisBooksPerson  *who,
	GPtrArray             **sends,
	gboolean               *open,
	GError                **error
){
	AxisDbConn *conn;
	gboolean ok;

	if (!with_conn(self, &conn, error))
		return FALSE;
	ok = sends_of(conn, book_id, who, sends, open, error);
	axis_db_pool_release(self->pool, conn);
	return ok;
}

gboolean
axis_books_sends_of_day(
	AxisBooks  *self,
	GPtrArray **sends,
	GError    **error
){
	g_autoptr(AxisDbResult) result = NULL;
	guint i;

	*sends = g_ptr_array_new_with_free_func((GDestroyNotify)axis_books_send_free);
	if (!axis_db_pool_exec(self->pool, "SELECT " SEND_COLUMNS " FROM book_send s"
	        " WHERE s.created_at > now() - interval '24 hours' ORDER BY s.created_at DESC, s.id DESC LIMIT 200", 0,
	        NULL, &result, error))
		return FALSE;
	for (i = 0; i < axis_db_result_get_n_rows(result); i++) {
		AxisBooksSend *s = send_from(result, i);

		/* (Here the device's name goes with the book's.) */
		g_ptr_array_add(*sends, s);
	}
	return TRUE;
}

static gboolean
counts_of(
	AxisDbConn  *conn,
	gint64       user_id,
	gint64       before_id,
	gint64      *person,
	gint64      *day,
	GError     **error
){
	g_autoptr(AxisDbResult) result = NULL;
	g_autofree gchar *user = int_text(user_id);
	g_autofree gchar *before = int_text(before_id);
	const gchar *params[2];

	params[0] = user;
	params[1] = before;
	if (!axis_db_conn_exec(conn, "SELECT count(*) FILTER (WHERE user_id = $1::bigint), count(*) FROM book_send"
	        " WHERE created_at > now() - interval '24 hours' AND state IN " COUNTED_STATES
	        " AND ($2::bigint = 0 OR id < $2::bigint)", 2, params, &result, error))
		return FALSE;
	*person = int_at(result, 0, 0);
	*day = int_at(result, 0, 1);
	return TRUE;
}

/* The SIZE a session saw in the last %AXIS_BOOKS_SIZE_SEEN_HOURS, or the
 * setting's limit; *@from_server which of them. */
static gint64
smallest_limit(
	AxisDbConn         *conn,
	const MailSettings *s,
	gboolean           *from_server
){
	g_autoptr(AxisDbResult) result = NULL;
	gint64 seen = 0;

	if (axis_db_conn_exec(conn, "SELECT size_seen FROM book_mail_status WHERE id = 1"
	        " AND size_seen_at > now() - interval '" G_STRINGIFY(AXIS_BOOKS_SIZE_SEEN_HOURS) " hours'", 0, NULL, &result,
	        NULL) && axis_db_result_get_n_rows(result) > 0)
		seen = int_at(result, 0, 0);
	if (from_server != NULL)
		*from_server = seen > 0;
	return seen > 0 ? seen : s->max_bytes;
}

/* Whether a file of @size passes both limits; *@reason the one that it does
 * not. */
static const gchar *
size_reason(
	gint64 size,
	gint64 message_limit
){
	if (size > AXIS_BOOKS_AMAZON_MAX_BYTES)
		return "too_large_amazon";
	if ((gint64)axis_mail_message_size_for((guint64)size) > message_limit)
		return "too_large";
	return NULL;
}

/* A limit as the page says it: in MB, as the settings and Amazon's are, or
 * in bytes when it is less than 0.1 MB (a server may announce so little). */
static gchar *
limit_words(gint64 bytes)
{
	return bytes < 100000 ? g_strdup_printf("%" G_GINT64_FORMAT " bytes", bytes) :
		g_strdup_printf("%.1f MB", (gdouble)bytes / 1e6);
}

static gchar *
format_word(const gchar *format)
{
	return format != NULL ? g_ascii_strup(format, -1) : g_strdup("?");
}

gboolean
axis_books_send_offer(
	AxisBooks              *self,
	gint64                  book_id,
	const AxisBooksPerson  *who,
	AxisBooksSendOffer     *offer,
	GError                **error
){
	g_autofree gchar *book = int_text(book_id);
	g_autofree gchar *user = int_text(who->id);
	const gchar *params[2];
	MailSettings s;
	SendFile f;
	AxisDbConn *conn;
	gboolean ok = FALSE;
	guint i;

	memset(offer, 0, sizeof(*offer));
	offer->may = who->may;
	if (!who->may)
		return TRUE;
	mail_settings_read(self, &s);
	offer->on = mail_on(&s);
	offer->per_person = s.per_person;
	offer->per_day = s.per_day;
	if (!with_conn(self, &conn, error)) {
		mail_settings_clear(&s);
		return FALSE;
	}
	params[0] = book;
	params[1] = user;
	if (!send_file_read(conn, SEND_FILE_SQL, params, 1, &f, error))
		goto out;
	{
		g_autoptr(AxisDbResult) result = NULL;

		if (!axis_db_conn_exec(conn, "SELECT EXISTS (SELECT 1 FROM book_handover WHERE book_id = $1::bigint"
		        " AND state IN ('handed', 'not_taken', 'taken'))", 1, params, &result, error))
			goto out;
		offer->handed_over = bool_at(result, 0, 0);
	}
	offer->has_file = f.id != 0;
	offer->format = g_strdup(f.format);
	offer->size = f.size;
	offer->limit_bytes = smallest_limit(conn, &s, &offer->limit_seen);
	if (!counts_of(conn, who->id, 0, &offer->person_day, &offer->installation_day, error))
		goto out;
	{
		g_autoptr(GPtrArray) all = NULL;

		if (!axis_books_devices_list(self, who->id, &all, error))
			goto out;
		offer->devices = g_ptr_array_new_with_free_func((GDestroyNotify)axis_books_device_free);
		offer->waiting = g_ptr_array_new_with_free_func((GDestroyNotify)axis_books_device_free);
		for (i = 0; i < all->len; i++) {
			AxisBooksDevice *d = g_ptr_array_index(all, i);

			if (device_reason(TRUE, d->state, d->address, (const gchar *const *)s.domains) == NULL)
				g_ptr_array_add(offer->devices, g_ptr_array_steal_index(all, i--));
			else if (g_strcmp0(d->state, "waiting") == 0)
				g_ptr_array_add(offer->waiting, g_ptr_array_steal_index(all, i--));
		}
	}
	{
		g_autoptr(AxisDbResult) result = NULL;

		offer->wishes = g_ptr_array_new_with_free_func((GDestroyNotify)axis_books_device_free);
		if (!axis_db_conn_exec(conn, "SELECT " DEVICE_COLUMNS " FROM book_send_wish w JOIN book_device d"
		        " ON d.id = w.device_id AND d.user_id = w.user_id JOIN app_user u ON u.id = d.user_id"
		        " WHERE w.book_id = $1::bigint AND w.user_id = $2::bigint ORDER BY lower(d.name)", 2, params, &result,
		        error))
			goto out;
		for (i = 0; i < axis_db_result_get_n_rows(result); i++)
			g_ptr_array_add(offer->wishes, device_from(result, i));
	}
	if (!sends_of(conn, book_id, who, &offer->sends, &offer->open, error))
		goto out;
	/* Why there is no Send, the first that holds. */
	if (!offer->on) {
		offer->why_not = g_strdup(g_strcmp0(s.way, "smtp") == 0 ? "The mail server is not set up yet: an "
			"administrator sets it on Sending books." : "Sending books to a Kindle is off: an administrator turns "
			"it on, on Sending books.");
	} else if (!offer->has_file) {
		offer->why_not = g_strdup(offer->handed_over ? "This book was handed to an ingest folder, and Axis keeps no "
			"copy of it to send." : NULL);
	} else if (format_reason(f.format) != NULL) {
		offer->why_not = g_strdup_printf("This book is a KEPUB, which cannot be sent to a Kindle by e-mail as it is. "
			"Download it instead.");
		if (g_strcmp0(f.format, "kepub") != 0) {
			g_autofree gchar *word = format_word(f.format);

			g_free(offer->why_not);
			offer->why_not = g_strdup_printf("A %s file is not sent to a Kindle.", word);
		}
	} else if (family(f.format)) {
		gint64 conversion = 0;
		gint64 size = 0;
		g_autofree gchar *sum = NULL;

		if (!copy_record(conn, f.id, &conversion, &size, &sum, error))
			goto out;
		if (conversion == 0) {
			g_autofree gchar *word = format_word(f.format);

			offer->why_not = g_strdup_printf("This book is a %s file, which is sent to a Kindle as its EPUB copy, and "
				"the copy is not ready. Its state is under Read.", word);
		} else {
			offer->size = size;
		}
	}
	if (offer->why_not == NULL && offer->has_file) {
		const gchar *too = size_reason(offer->size, offer->limit_bytes);

		if (too != NULL && strcmp(too, "too_large_amazon") == 0)
			offer->why_not = g_strdup_printf("The file is %.1f MB, and Amazon takes at most 50 MB by e-mail.",
				(gdouble)offer->size / 1e6);
		else if (too != NULL && offer->limit_seen) {
			g_autofree gchar *most = limit_words(offer->limit_bytes);

			offer->why_not = g_strdup_printf("The file is %.1f MB, and as a message it would be larger than the %s "
				"the mail server said it takes when Axis last connected to it. If it takes more now, an "
				"administrator uses Check the server on Sending books.", (gdouble)offer->size / 1e6, most);
		}
		else if (too != NULL)
			offer->why_not = g_strdup_printf("The file is %.1f MB, and as a message it would be larger than the %.1f "
				"MB the mail server takes.", (gdouble)offer->size / 1e6, (gdouble)offer->limit_bytes / 1e6);
		else if (offer->person_day >= s.per_person)
			offer->why_not = g_strdup_printf("You sent %" G_GINT64_FORMAT " books in the last 24 hours, which is the "
				"most. Send again later.", offer->person_day);
		else if (offer->installation_day >= s.per_day)
			offer->why_not = g_strdup_printf("%" G_GINT64_FORMAT " books were sent in the last 24 hours, which is "
				"the most for this Axis. Send again later.", offer->installation_day);
		else if (offer->devices->len == 0)
			offer->why_not = g_strdup(offer->waiting->len > 0 ? "Your device address waits for an administrator's "
				"approval." : "You have no device address yet: add one on your account page.");
	}
	ok = TRUE;
out:
	axis_db_pool_release(self->pool, conn);
	send_file_clear(&f);
	mail_settings_clear(&s);
	return ok;
}

/* ── A send asked for ───────────────────────────────────────────── */

static void
ask_device_free(AxisBooksAskDevice *device)
{
	if (device == NULL)
		return;
	g_free(device->name);
	g_free(device);
}

void
axis_books_ask_answer_clear(AxisBooksAskAnswer *answer)
{
	g_free(answer->refused);
	g_clear_pointer(&answer->devices, g_ptr_array_unref);
	memset(answer, 0, sizeof(*answer));
}

/* The send's job, in the transaction that made the send. */
static gboolean
send_job(
	AxisDbConn  *conn,
	gint64       send_id,
	GError     **error
){
	g_autoptr(JsonObject) payload = json_object_new();
	g_autofree gchar *key = g_strdup_printf("books.send:%" G_GINT64_FORMAT, send_id);
	g_autofree gchar *send = int_text(send_id);
	g_autofree gchar *job_text = NULL;
	const gchar *params[2];
	AxisJobSpec spec;
	gint64 job = 0;
	gboolean created = FALSE;

	json_object_set_int_member(payload, "send", send_id);
	memset(&spec, 0, sizeof(spec));
	spec.kind = AXIS_BOOKS_SEND_KIND;
	spec.queue = AXIS_BOOKS_SEND_QUEUE;
	spec.payload = payload;
	spec.dedupe_key = key;
	spec.max_attempts = AXIS_BOOKS_SEND_MAX_ATTEMPTS;
	if (!axis_job_enqueue(conn, &spec, &job, &created, error))
		return FALSE;
	job_text = int_text(job);
	params[0] = send;
	params[1] = job_text;
	return axis_db_conn_exec(conn, "UPDATE book_send SET job_id = $2::bigint WHERE id = $1::bigint", 2, params, NULL,
		error);
}

/* A send of the same file to the same address by the same person whose job
 * ended without it: ended now, so that it holds nobody back ("Left
 * behind"). */
static gboolean
end_left_behind(
	AxisDbConn  *conn,
	const gchar *where,
	guint        n_params,
	const gchar *const *params,
	guint       *ended,
	GError     **error
){
	g_autoptr(AxisDbResult) result = NULL;
	g_autofree gchar *sql = g_strdup_printf(
		"UPDATE book_send s SET state = CASE WHEN s.state = 'ending' THEN 'not_known' ELSE 'failed' END,"
		" reason = CASE WHEN s.state = 'ending' THEN 'interrupted'"
		"  WHEN EXISTS (SELECT 1 FROM job j WHERE j.id = s.job_id AND j.state = 'cancelled') THEN 'cancelled'"
		"  ELSE 'interrupted' END,"
		" ended_at = now()"
		" WHERE s.state IN " OPEN_STATES " AND %s"
		" AND NOT EXISTS (SELECT 1 FROM job j WHERE j.dedupe_key = 'books.send:' || s.id"
		"  AND j.state IN ('queued', 'running'))"
		" RETURNING s.id, s.book_id, s.book_label, s.state, s.reason", where);
	guint i;

	if (!axis_db_conn_exec(conn, sql, n_params, params, &result, error))
		return FALSE;
	for (i = 0; i < axis_db_result_get_n_rows(result); i++) {
		gint64 book = int_at(result, i, 1);
		gboolean unknown = g_strcmp0(axis_db_result_get_text(result, i, 3), "not_known") == 0;
		const gchar *reason = axis_db_result_get_text(result, i, 4);
		g_autofree gchar *text = unknown ? g_strdup_printf("Axis cannot tell whether a send to a Kindle was taken: "
			"%s.", axis_books_send_reason_words(reason)) : g_strdup_printf("A send to a Kindle failed: %s.",
			axis_books_send_reason_words(reason));

		if (book != 0 && !axis_books_store_event(conn, book, 0, axis_db_result_get_text(result, i, 2),
		        unknown ? "send_not_known" : "send_failed", text, NULL, 0, 0, error))
			return FALSE;
	}
	if (ended != NULL)
		*ended += axis_db_result_get_n_rows(result);
	return TRUE;
}

typedef struct
{
	AxisBooks              *self;
	gint64                  book_id;
	const AxisBooksPerson  *who;
	gchar                  *devices;	/* the ids, each once, as an array's text: "{3,5}" */
	guint                   n_devices;
	gboolean                again;
	MailSettings           *s;
	AxisBooksAskAnswer     *answer;
} Ask;

static AxisBooksAskDevice *
ask_device_of(
	AxisBooksAskAnswer *answer,
	gint64              id
){
	guint i;

	for (i = 0; i < answer->devices->len; i++) {
		AxisBooksAskDevice *d = g_ptr_array_index(answer->devices, i);

		if (d->id == id)
			return d;
	}
	return NULL;
}

/* One transaction for every device asked for: each is checked, then the
 * sends are made, one for each device, or none (the savepoint takes back
 * those made when one cannot be). */
static gboolean
ask_work(
	AxisDbConn  *conn,
	gpointer     data,
	GError     **error
){
	Ask *ask = data;
	AxisBooksAskAnswer *answer = ask->answer;
	g_autoptr(AxisDbResult) result = NULL;
	g_autofree gchar *book = int_text(ask->book_id);
	g_autofree gchar *user = int_text(ask->who->id);
	g_autofree gchar *file = NULL;
	g_autofree gchar *label = NULL;
	const gchar *params[2];
	const gchar *why = NULL;
	gboolean several = ask->n_devices > 1;
	gboolean recent = FALSE;
	SendFile f;
	gint64 person = 0;
	gint64 day = 0;
	gint64 title_id = 0;
	gboolean ok = FALSE;
	guint i;

	/* (A transaction tried again begins from nothing.) */
	g_clear_pointer(&answer->refused, g_free);
	g_clear_pointer(&answer->devices, g_ptr_array_unref);
	answer->devices = g_ptr_array_new_with_free_func((GDestroyNotify)ask_device_free);
	answer->confirm = FALSE;
	answer->open = FALSE;
	answer->not_found = FALSE;
	answer->id = 0;
	memset(&f, 0, sizeof(f));
	/* Every send of the installation is counted and made under one lock. */
	if (!axis_db_conn_exec(conn, "SELECT pg_advisory_xact_lock(" AXIS_BOOKS_SEND_LOCK ")", 0, NULL, NULL, error))
		return FALSE;
	params[0] = book;
	params[1] = user;
	if (!axis_db_conn_exec(conn, "SELECT b.title_id, u.disabled, u.role, u.books_in_hand FROM book b, app_user u"
	        " WHERE b.id = $1::bigint AND u.id = $2::bigint", 2, params, &result, error))
		return FALSE;
	if (axis_db_result_get_n_rows(result) == 0) {
		answer->not_found = TRUE;
		return TRUE;
	}
	title_id = int_at(result, 0, 0);
	why = person_reason(TRUE, bool_at(result, 0, 1), axis_db_result_get_text(result, 0, 2), bool_at(result, 0, 3));
	if (why != NULL) {
		answer->refused = g_strdup_printf("Not sent: %s.", axis_books_send_reason_words(why));
		return TRUE;
	}
	/* Each device, the person's own: another person's is one that does not
	 * exist, and then none is sent. */
	g_clear_pointer(&result, axis_db_result_free);
	{
		const gchar *mine[2] = { user, ask->devices };

		if (!axis_db_conn_exec(conn, "SELECT d.id, d.name, d.state, d.address FROM book_device d"
		        " WHERE d.id = ANY($2::bigint[]) AND d.user_id = $1::bigint ORDER BY lower(d.name), d.id", 2, mine,
		        &result, error))
			return FALSE;
	}
	if (axis_db_result_get_n_rows(result) != ask->n_devices) {
		answer->not_found = TRUE;
		return TRUE;
	}
	for (i = 0; i < ask->n_devices; i++) {
		AxisBooksAskDevice *d = g_new0(AxisBooksAskDevice, 1);

		d->id = int_at(result, i, 0);
		d->name = text_at(result, i, 1);
		g_ptr_array_add(answer->devices, d);
		why = device_reason(TRUE, axis_db_result_get_text(result, i, 2), axis_db_result_get_text(result, i, 3),
			(const gchar *const *)ask->s->domains);
		if (why != NULL) {
			answer->refused = several ? g_strdup_printf("Nothing was sent. %s: %s. Untick it to send to the other "
				"devices.", d->name, axis_books_send_reason_words(why)) : g_strdup_printf("Not sent: %s.",
				axis_books_send_reason_words(why));
			return TRUE;
		}
	}
	if (!send_file_read(conn, SEND_FILE_SQL, params, 1, &f, error))
		return FALSE;
	if (f.id == 0) {
		answer->refused = g_strdup("Not sent: this book has no file in a folder Axis keeps.");
		ok = TRUE;
		goto out;
	}
	if ((why = format_reason(f.format)) != NULL) {
		answer->refused = g_strdup_printf("Not sent: %s.", axis_books_send_reason_words(why));
		ok = TRUE;
		goto out;
	}
	if (family(f.format)) {
		gint64 conversion = 0;
		g_autofree gchar *sum = NULL;

		if (!copy_record(conn, f.id, &conversion, &f.size, &sum, error))
			goto out;
		if (conversion == 0) {
			answer->refused = g_strdup_printf("Not sent: %s.", axis_books_send_reason_words("format_copy"));
			ok = TRUE;
			goto out;
		}
	}
	{
		gboolean seen = FALSE;
		gint64 limit = smallest_limit(conn, ask->s, &seen);

		if ((why = size_reason(f.size, limit)) != NULL) {
			if (strcmp(why, "too_large") == 0 && seen) {
				g_autofree gchar *most = limit_words(limit);

				answer->refused = g_strdup_printf("Not sent: the message is larger than the %s that the mail server "
					"said it takes when Axis last connected to it. If it takes more now, an administrator uses Check "
					"the server on Sending books, and you send it again.", most);
			} else
				answer->refused = g_strdup_printf("Not sent: %s.", axis_books_send_reason_words(why));
			ok = TRUE;
			goto out;
		}
	}
	file = int_text(f.id);
	/* A send of this file to one of these addresses by this person that its
	 * job left behind holds nobody back. */
	{
		const gchar *left[3] = { file, user, ask->devices };

		if (!end_left_behind(conn, "s.book_file_id = $1::bigint AND s.user_id = $2::bigint AND s.address_key IN"
		        " (SELECT sha256(convert_to(address, 'UTF8')) FROM book_device WHERE id = ANY($3::bigint[]))", 3, left,
		        NULL, error))
			goto out;
	}
	/* Each device is one send of the limits: all of them pass, or none is
	 * made. */
	if (!counts_of(conn, ask->who->id, 0, &person, &day, error))
		goto out;
	if (person >= ask->s->per_person || day >= ask->s->per_day) {
		answer->refused = g_strdup_printf("Not sent: %s. Send again later.",
			axis_books_send_reason_words(person >= ask->s->per_person ? "limit_person" : "limit_day"));
		ok = TRUE;
		goto out;
	}
	if (person + ask->n_devices > ask->s->per_person || day + ask->n_devices > ask->s->per_day) {
		gboolean own = ask->s->per_person - person <= ask->s->per_day - day;

		answer->refused = g_strdup_printf("Nothing was sent: you asked for %u sends, one to each device you ticked, "
			"and %s of sends in the last 24 hours allows %" G_GINT64_FORMAT " more. Tick fewer devices, or send "
			"again later.", ask->n_devices, own ? "your limit" : "this Axis's limit", own ? ask->s->per_person -
			person : ask->s->per_day - day);
		ok = TRUE;
		goto out;
	}
	/* Of each device: a send of the file on its way, and the last send of the
	 * book that may have reached it. */
	g_clear_pointer(&result, axis_db_result_free);
	{
		const gchar *mine[4] = { file, user, book, ask->devices };
		GString *open = g_string_new(NULL);
		guint n_open = 0;

		if (!axis_db_conn_exec(conn, "SELECT d.id,"
		        " EXISTS (SELECT 1 FROM book_send s WHERE s.book_file_id = $1::bigint AND s.user_id = $2::bigint"
		        "  AND s.state IN " OPEN_STATES " AND s.address_key = k.key),"
		        " (SELECT " US("max(s.created_at)") " FROM book_send s WHERE s.book_id = $3::bigint"
		        "  AND s.user_id = $2::bigint AND s.address_key = k.key AND " MAY_HAVE_SENT "),"
		        " EXISTS (SELECT 1 FROM book_send s WHERE s.book_id = $3::bigint AND s.user_id = $2::bigint"
		        "  AND s.address_key = k.key AND s.created_at > now() - interval '24 hours' AND " MAY_HAVE_SENT ")"
		        " FROM book_device d, LATERAL (SELECT sha256(convert_to(d.address, 'UTF8')) AS key) k"
		        " WHERE d.id = ANY($4::bigint[])", 4, mine, &result, error)) {
			g_string_free(open, TRUE);
			goto out;
		}
		for (i = 0; i < axis_db_result_get_n_rows(result); i++) {
			AxisBooksAskDevice *d = ask_device_of(answer, int_at(result, i, 0));

			if (d == NULL)
				continue;
			if (bool_at(result, i, 1)) {
				if (open->len > 0)
					g_string_append(open, ", ");
				g_string_append(open, d->name);
				n_open++;
			}
			d->last_us = int_at(result, i, 2);
			d->recent = bool_at(result, i, 3);
			recent = recent || d->recent;
		}
		if (n_open == ask->n_devices)
			answer->open = TRUE;
		else if (n_open == 1)
			answer->refused = g_strdup_printf("Nothing was sent: a send of this book to %s is already on its way. "
				"Untick it to send to the other devices.", open->str);
		else if (n_open > 1)
			answer->refused = g_strdup_printf("Nothing was sent: sends of this book to %s are already on their way. "
				"Untick them to send to the other devices.", open->str);
		g_string_free(open, TRUE);
		if (n_open > 0) {
			ok = TRUE;
			goto out;
		}
	}
	if (recent && !ask->again) {
		answer->confirm = TRUE;
		ok = TRUE;
		goto out;
	}
	label = axis_books_label_of(conn, title_id, error);
	if (label == NULL)
		goto out;
	if (!axis_db_conn_exec(conn, "SAVEPOINT book_send_ask", 0, NULL, NULL, error))
		goto out;
	for (i = 0; i < answer->devices->len; i++) {
		AxisBooksAskDevice *d = g_ptr_array_index(answer->devices, i);
		g_autofree gchar *device = int_text(d->id);
		const gchar *row[6] = { book, file, user, device, label, ask->who->name };

		g_clear_pointer(&result, axis_db_result_free);
		if (!axis_db_conn_exec(conn, "INSERT INTO book_send (book_id, book_file_id, user_id, device_id, address_key,"
		        " book_label, user_label, device_label, why, way)"
		        " SELECT $1::bigint, $2::bigint, d.user_id, d.id, sha256(convert_to(d.address, 'UTF8')), left($5, 600),"
		        " left($6, 200), left(d.name, 60), 'by_hand', 'smtp' FROM book_device d"
		        " WHERE d.id = $4::bigint AND d.user_id = $3::bigint RETURNING id", 6, row, &result, error))
			goto out;
		if (axis_db_result_get_n_rows(result) == 0) {
			guint k;

			/* Removed since it was read: the sends made are taken back. */
			if (!axis_db_conn_exec(conn, "ROLLBACK TO SAVEPOINT book_send_ask", 0, NULL, NULL, error))
				goto out;
			for (k = 0; k < answer->devices->len; k++)
				((AxisBooksAskDevice *)g_ptr_array_index(answer->devices, k))->send_id = 0;
			answer->id = 0;
			answer->not_found = TRUE;
			ok = TRUE;
			goto out;
		}
		d->send_id = int_at(result, 0, 0);
		if (answer->id == 0)
			answer->id = d->send_id;
		if (!send_job(conn, d->send_id, error))
			goto out;
	}
	ok = TRUE;
out:
	send_file_clear(&f);
	return ok;
}

gboolean
axis_books_send_ask(
	AxisBooks              *self,
	gint64                  book_id,
	const AxisBooksPerson  *who,
	gint64                  device_id,
	gboolean                again,
	AxisBooksAskAnswer     *answer,
	GError                **error
){
	return axis_books_send_ask_several(self, book_id, who, &device_id, 1, again, answer, error);
}

gboolean
axis_books_send_ask_several(
	AxisBooks              *self,
	gint64                  book_id,
	const AxisBooksPerson  *who,
	const gint64           *device_ids,
	guint                   n_devices,
	gboolean                again,
	AxisBooksAskAnswer     *answer,
	GError                **error
){
	g_autoptr(GArray) ids = g_array_new(FALSE, FALSE, sizeof(gint64));
	GString *text;
	MailSettings s;
	Ask ask;
	gboolean ok;
	guint i;

	memset(answer, 0, sizeof(*answer));
	if (!who->may) {
		answer->refused = g_strdup("You may not read or send books.");
		return TRUE;
	}
	/* Each device once; a person holds at most AXIS_BOOKS_MAX_DEVICES, so
	 * more are not all theirs. */
	for (i = 0; i < n_devices; i++) {
		guint k;
		gboolean known = FALSE;

		if (device_ids[i] <= 0) {
			answer->not_found = TRUE;
			return TRUE;
		}
		for (k = 0; k < ids->len && !known; k++)
			known = g_array_index(ids, gint64, k) == device_ids[i];
		if (!known)
			g_array_append_val(ids, device_ids[i]);
	}
	if (ids->len > AXIS_BOOKS_MAX_DEVICES) {
		answer->not_found = TRUE;
		return TRUE;
	}
	if (ids->len == 0) {
		answer->refused = g_strdup("Tick at least one device.");
		return TRUE;
	}
	mail_settings_read(self, &s);
	if (!mail_on(&s)) {
		answer->refused = g_strdup_printf("Not sent: %s.", axis_books_send_reason_words(g_strcmp0(s.way, "smtp") == 0 ?
			"mail_settings" : "mail_off"));
		mail_settings_clear(&s);
		return TRUE;
	}
	text = g_string_new("{");
	for (i = 0; i < ids->len; i++)
		g_string_append_printf(text, "%s%" G_GINT64_FORMAT, i > 0 ? "," : "", g_array_index(ids, gint64, i));
	g_string_append_c(text, '}');
	memset(&ask, 0, sizeof(ask));
	ask.self = self;
	ask.book_id = book_id;
	ask.who = who;
	ask.devices = text->str;
	ask.n_devices = ids->len;
	ask.again = again;
	ask.s = &s;
	ask.answer = answer;
	ok = axis_db_pool_transact(self->pool, "make a send to a Kindle", ask_work, &ask, error);
	g_string_free(text, TRUE);
	mail_settings_clear(&s);
	return ok;
}

/* ── Wishes ─────────────────────────────────────────────────────── */

gboolean
axis_books_wish_set(
	AxisBooks              *self,
	gint64                  book_id,
	gint64                  follow_id,
	const AxisBooksPerson  *who,
	gint64                  device_id,
	gboolean                on,
	gboolean               *found,
	gchar                 **refused,
	GError                **error
){
	g_autoptr(AxisDbResult) result = NULL;
	g_autofree gchar *book = book_id > 0 ? int_text(book_id) : NULL;
	g_autofree gchar *follow = follow_id > 0 ? int_text(follow_id) : NULL;
	g_autofree gchar *user = int_text(who->id);
	g_autofree gchar *device = int_text(device_id);
	g_auto(GStrv) domains = NULL;
	const gchar *params[4];
	const gchar *why;

	*found = FALSE;
	*refused = NULL;
	if (!who->may)
		return TRUE;
	params[0] = device;
	params[1] = user;
	/* Another person's device is one that does not exist. */
	if (!axis_db_pool_exec(self->pool, "SELECT state, address FROM book_device WHERE id = $1::bigint"
	        " AND user_id = $2::bigint", 2, params, &result, error))
		return FALSE;
	if (axis_db_result_get_n_rows(result) == 0)
		return TRUE;
	params[2] = book;
	params[3] = follow;
	if (!on) {
		*found = TRUE;
		g_clear_pointer(&result, axis_db_result_free);
		return axis_db_pool_exec(self->pool, "DELETE FROM book_send_wish WHERE device_id = $1::bigint"
			" AND user_id = $2::bigint AND book_id IS NOT DISTINCT FROM $3::bigint"
			" AND follow_id IS NOT DISTINCT FROM $4::bigint", 4, params, NULL, error);
	}
	{
		g_autoptr(AxisDbResult) of = NULL;
		const gchar *of_params[2] = { book, follow };

		/* The book or the follow: one that does not exist is not found. */
		if (!axis_db_pool_exec(self->pool, "SELECT CASE WHEN $1::bigint IS NOT NULL"
		        " THEN EXISTS (SELECT 1 FROM book WHERE id = $1::bigint)"
		        " ELSE EXISTS (SELECT 1 FROM book_follow WHERE id = $2::bigint) END", 2, of_params, &of, error))
			return FALSE;
		if (!bool_at(of, 0, 0))
			return TRUE;
	}
	*found = TRUE;
	/* No wish is taken while no book can be sent: it would only end as not
	 * sent when the book arrives. */
	{
		MailSettings s;
		gboolean sending;

		mail_settings_read(self, &s);
		sending = mail_on(&s);
		if (!sending)
			*refused = g_strdup_printf("Not chosen: %s.", axis_books_send_reason_words(g_strcmp0(s.way, "smtp") == 0 ?
				"mail_settings" : "mail_off"));
		mail_settings_clear(&s);
		if (!sending)
			return TRUE;
	}
	domains = axis_settings_get_string_list(self->settings, AXIS_BOOKS_SETTING_DEVICE_DOMAINS);
	why = device_reason(TRUE, axis_db_result_get_text(result, 0, 0), axis_db_result_get_text(result, 0, 1),
		(const gchar *const *)domains);
	if (why != NULL) {
		*refused = g_strdup_printf("Not chosen: %s.", axis_books_send_reason_words(why));
		return TRUE;
	}
	g_clear_pointer(&result, axis_db_result_free);
	/* (A book's, only while it has no file and is not handed over.) */
	if (book != NULL) {
		const gchar *book_params[1] = { book };

		if (!axis_db_pool_exec(self->pool, "SELECT EXISTS (SELECT 1 FROM book_file f JOIN library_file lf"
		        " ON lf.id = f.file_id WHERE f.book_id = $1::bigint AND lf.state = 'present')", 1, book_params, &result,
		        error))
			return FALSE;
		if (bool_at(result, 0, 0)) {
			*refused = g_strdup("This book has a file already: send it now instead.");
			return TRUE;
		}
		g_clear_pointer(&result, axis_db_result_free);
	}
	return axis_db_pool_exec(self->pool, "INSERT INTO book_send_wish (user_id, device_id, book_id, follow_id)"
		" SELECT $2::bigint, $1::bigint, $3::bigint, $4::bigint WHERE ($3::bigint IS NULL OR EXISTS (SELECT 1 FROM book"
		" WHERE id = $3::bigint)) AND ($4::bigint IS NULL OR EXISTS (SELECT 1 FROM book_follow WHERE id = $4::bigint))"
		" ON CONFLICT DO NOTHING", 4, params, NULL, error);
}

gboolean
axis_books_wishes_of_follow(
	AxisBooks  *self,
	gint64      follow_id,
	gint64      user_id,
	GPtrArray **devices,
	GError    **error
){
	g_autoptr(AxisDbResult) result = NULL;
	g_autofree gchar *follow = int_text(follow_id);
	g_autofree gchar *user = int_text(user_id);
	const gchar *params[2];
	guint i;

	*devices = g_ptr_array_new_with_free_func((GDestroyNotify)axis_books_device_free);
	params[0] = follow;
	params[1] = user;
	if (!axis_db_pool_exec(self->pool, "SELECT " DEVICE_COLUMNS " FROM book_send_wish w JOIN book_device d"
	        " ON d.id = w.device_id AND d.user_id = w.user_id JOIN app_user u ON u.id = d.user_id"
	        " WHERE w.follow_id = $1::bigint AND w.user_id = $2::bigint ORDER BY lower(d.name)", 2, params, &result,
	        error))
		return FALSE;
	for (i = 0; i < axis_db_result_get_n_rows(result); i++)
		g_ptr_array_add(*devices, device_from(result, i));
	return TRUE;
}

void
axis_books_follow_send_clear(AxisBooksFollowSend *send)
{
	g_clear_pointer(&send->devices, g_ptr_array_unref);
	g_clear_pointer(&send->wishes, g_ptr_array_unref);
	memset(send, 0, sizeof(*send));
}

gboolean
axis_books_follow_send_read(
	AxisBooks            *self,
	gint64                follow_id,
	gint64                user_id,
	AxisBooksFollowSend  *send,
	GError              **error
){
	g_autoptr(GPtrArray) all = NULL;
	MailSettings s;
	guint i;

	memset(send, 0, sizeof(*send));
	mail_settings_read(self, &s);
	send->on = mail_on(&s);
	if (!axis_books_devices_list(self, user_id, &all, error) ||
	    !axis_books_wishes_of_follow(self, follow_id, user_id, &send->wishes, error)) {
		mail_settings_clear(&s);
		return FALSE;
	}
	send->devices = g_ptr_array_new_with_free_func((GDestroyNotify)axis_books_device_free);
	for (i = 0; i < all->len; i++) {
		AxisBooksDevice *d = g_ptr_array_index(all, i);

		if (device_reason(TRUE, d->state, d->address, (const gchar *const *)s.domains) == NULL)
			g_ptr_array_add(send->devices, g_ptr_array_steal_index(all, i--));
	}
	mail_settings_clear(&s);
	return TRUE;
}

/* ── An arrival ─────────────────────────────────────────────────── */

/* The sends of the wishes of @book_id's file @book_file_id (one for each
 * person and address), their jobs, and the wishes ended.  The statements
 * that no conflict can fail (design.md, "A send never fails an import"). */
static gboolean
make_arrival_sends(
	AxisDbConn  *conn,
	gint64       book_id,
	gint64       book_file_id,
	guint       *made,
	GError     **error
){
	g_autoptr(AxisDbResult) result = NULL;
	g_autofree gchar *book = int_text(book_id);
	g_autofree gchar *file = int_text(book_file_id);
	g_autofree gchar *label = NULL;
	const gchar *params[3];
	guint i;

	params[0] = book;
	params[1] = file;
	if (!axis_db_conn_exec(conn, "SELECT title_id FROM book WHERE id = $1::bigint", 1, params, &result, error))
		return FALSE;
	if (axis_db_result_get_n_rows(result) == 0)
		return TRUE;
	label = axis_books_label_of(conn, int_at(result, 0, 0), error);
	if (label == NULL)
		return FALSE;
	g_clear_pointer(&result, axis_db_result_free);
	params[2] = label;
	/* The wishes of the book, and of the follow that added it made before the
	 * file arrived: one send for each person and address. */
	if (!axis_db_conn_exec(conn,
	        "INSERT INTO book_send (book_id, book_file_id, user_id, device_id, address_key, book_label, user_label,"
	        " device_label, why, way)"
	        " SELECT DISTINCT ON (w.user_id, sha256(convert_to(d.address, 'UTF8'))) $1::bigint, $2::bigint, w.user_id,"
	        " d.id, sha256(convert_to(d.address, 'UTF8')), left($3, 600), left(u.username, 200), left(d.name, 60),"
	        " 'arrived', 'smtp'"
	        " FROM book_send_wish w JOIN book_device d ON d.id = w.device_id AND d.user_id = w.user_id"
	        " JOIN app_user u ON u.id = w.user_id"
	        " WHERE w.book_id = $1::bigint OR (w.follow_id IS NOT NULL AND w.follow_id ="
	        "  (SELECT follow_id FROM book WHERE id = $1::bigint) AND w.created_at <= now())"
	        " ORDER BY w.user_id, sha256(convert_to(d.address, 'UTF8')), w.id"
	        " ON CONFLICT (book_file_id, user_id, address_key) WHERE state IN " OPEN_STATES " DO NOTHING"
	        " RETURNING id", 3, params, &result, error))
		return FALSE;
	for (i = 0; i < axis_db_result_get_n_rows(result); i++) {
		if (!send_job(conn, int_at(result, i, 0), error))
			return FALSE;
	}
	if (made != NULL)
		*made += axis_db_result_get_n_rows(result);
	g_clear_pointer(&result, axis_db_result_free);
	/* A wish of the book that made no send: one was on its way already. */
	if (!axis_db_conn_exec(conn, "SELECT count(*) FROM book_send_wish w JOIN book_device d ON d.id = w.device_id"
	        " WHERE w.book_id = $1::bigint AND NOT EXISTS (SELECT 1 FROM book_send s WHERE s.book_file_id = $2::bigint"
	        " AND s.user_id = w.user_id AND s.why = 'arrived' AND s.created_at = now()"
	        " AND s.address_key = sha256(convert_to(d.address, 'UTF8')))", 2, params, &result, error))
		return FALSE;
	if (int_at(result, 0, 0) > 0 &&
	    !axis_books_store_event(conn, book_id, 0, label, "send_not_made", "A send when it arrived was not made: one to "
	        "the same device was already on its way.", NULL, 0, 0, error))
		return FALSE;
	return axis_db_conn_exec(conn, "DELETE FROM book_send_wish WHERE book_id = $1::bigint", 1, params, NULL, error);
}

void
axis_books_mail_arrived_in(
	AxisBooks  *self,
	AxisDbConn *conn,
	gint64      book_id,
	gint64      book_file_id
){
	g_autoptr(GError) error = NULL;
	gboolean fail = FALSE;

	if (self == NULL)
		return;
	if (self->mail != NULL) {
		g_mutex_lock(&self->mail->lock);
		fail = self->mail->tuning.fail_arrival;
		g_mutex_unlock(&self->mail->lock);
	}
	if (!axis_db_conn_exec(conn, "SAVEPOINT book_send_arrival", 0, NULL, NULL, &error)) {
		g_message("books: no send of a book that arrived now (books.send-check makes it): %s", error->message);
		return;
	}
	/* The device's tie to its person checked here, inside the savepoint,
	 * never at the import's commit. */
	if (!axis_db_conn_exec(conn, "SET CONSTRAINTS book_send_device_owner IMMEDIATE", 0, NULL, NULL, &error) ||
	    (fail && !axis_db_conn_exec(conn, "SELECT 1 / 0", 0, NULL, NULL, &error)) ||
	    !make_arrival_sends(conn, book_id, book_file_id, NULL, &error)) {
		g_autoptr(GError) back = NULL;

		g_message("books: no send of a book that arrived now (books.send-check makes it): %s", error->message);
		if (!axis_db_conn_exec(conn, "ROLLBACK TO SAVEPOINT book_send_arrival", 0, NULL, NULL, &back))
			g_warning("books: the savepoint of a send could not be gone back to: %s", back->message);
		return;
	}
	(void)axis_db_conn_exec(conn, "SET CONSTRAINTS book_send_device_owner DEFERRED", 0, NULL, NULL, NULL);
	(void)axis_db_conn_exec(conn, "RELEASE SAVEPOINT book_send_arrival", 0, NULL, NULL, NULL);
}

void
axis_books_mail_handed_in(
	AxisBooks  *self,
	AxisDbConn *conn,
	gint64      book_id
){
	g_autoptr(GError) error = NULL;
	g_autoptr(AxisDbResult) result = NULL;
	g_autofree gchar *book = int_text(book_id);
	g_autofree gchar *label = NULL;
	const gchar *params[1];

	if (self == NULL || !axis_db_conn_exec(conn, "SAVEPOINT book_send_handed", 0, NULL, NULL, &error))
		return;
	params[0] = book;
	if (!axis_db_conn_exec(conn, "DELETE FROM book_send_wish WHERE book_id = $1::bigint RETURNING"
	        " (SELECT title_id FROM book WHERE id = $1::bigint)", 1, params, &result, &error) ||
	    (axis_db_result_get_n_rows(result) > 0 &&
	     ((label = axis_books_label_of(conn, int_at(result, 0, 0), &error)) == NULL ||
	      !axis_books_store_event(conn, book_id, 0, label, "send_not_made", "A send when it arrived was not made: the "
	          "book was handed to an ingest folder, and Axis keeps no copy of it to send.", NULL, 0, 0, &error)))) {
		g_message("books: the wishes of a book handed over were not ended: %s", error->message);
		(void)axis_db_conn_exec(conn, "ROLLBACK TO SAVEPOINT book_send_handed", 0, NULL, NULL, NULL);
		return;
	}
	(void)axis_db_conn_exec(conn, "RELEASE SAVEPOINT book_send_handed", 0, NULL, NULL, NULL);
}

/* ── The job: the four statements ───────────────────────────────── */

#define JOB_IS_MINE \
	"EXISTS (SELECT 1 FROM job WHERE job.id = book_send.job_id AND job.state = 'running'" \
	" AND job.lease_token = $2::uuid)"

/* What a run reads of its send at its take. */
typedef struct
{
	gint64  id;
	gchar  *state;
	gchar  *why;
	gint64  book_id;
	gint64  book_file_id;
	gint64  user_id;
	gint64  device_id;
	gchar  *token;	/* the Message-ID's */
	gchar  *book_label;
	gchar  *device_label;
} SendRow;

static void
send_row_clear(SendRow *r)
{
	g_free(r->state);
	g_free(r->why);
	g_free(r->token);
	g_free(r->book_label);
	g_free(r->device_label);
	memset(r, 0, sizeof(*r));
}

#define SEND_ROW "id, state, why, coalesce(book_id, 0), coalesce(book_file_id, 0), coalesce(user_id, 0)," \
	" coalesce(device_id, 0), message_token, book_label, device_label"

static void
send_row_from(
	AxisDbResult *result,
	SendRow      *r
){
	r->id = int_at(result, 0, 0);
	r->state = text_at(result, 0, 1);
	r->why = text_at(result, 0, 2);
	r->book_id = int_at(result, 0, 3);
	r->book_file_id = int_at(result, 0, 4);
	r->user_id = int_at(result, 0, 5);
	r->device_id = int_at(result, 0, 6);
	r->token = text_at(result, 0, 7);
	r->book_label = text_at(result, 0, 8);
	r->device_label = text_at(result, 0, 9);
}

/* Statement 1, the take.  *@taken whether it changed the row. */
static gboolean
take(
	AxisDbConn  *conn,
	const gchar *send,
	const gchar *token,
	SendRow     *row,
	gboolean    *taken,
	GError     **error
){
	g_autoptr(AxisDbResult) result = NULL;
	const gchar *params[2];

	*taken = FALSE;
	params[0] = send;
	params[1] = token;
	if (!axis_db_conn_exec(conn, "UPDATE book_send SET state = 'preparing', lease = $2::uuid, tries = tries + 1,"
	        " started_at = coalesce(started_at, now())"
	        " WHERE id = $1::bigint AND state IN ('queued', 'preparing', 'sending') AND " JOB_IS_MINE
	        " RETURNING " SEND_ROW, 2, params, &result, error))
		return FALSE;
	if (axis_db_result_get_n_rows(result) > 0) {
		*taken = TRUE;
		send_row_from(result, row);
		return TRUE;
	}
	g_clear_pointer(&result, axis_db_result_free);
	if (!axis_db_conn_exec(conn, "SELECT " SEND_ROW " FROM book_send WHERE id = $1::bigint", 1, params, &result,
	        error))
		return FALSE;
	if (axis_db_result_get_n_rows(result) > 0)
		send_row_from(result, row);
	return TRUE;
}

/* The history's line of a send that became final, in its transaction. */
static gboolean
note_final(
	AxisDbConn   *conn,
	AxisDbResult *result,
	GError      **error
){
	gint64 book;
	const gchar *state;
	const gchar *reason;
	g_autofree gchar *text = NULL;
	const gchar *kind;

	if (result == NULL || axis_db_result_get_n_rows(result) == 0)
		return TRUE;
	book = int_at(result, 0, 0);
	state = axis_db_result_get_text(result, 0, 2);
	reason = axis_db_result_is_null(result, 0, 3) ? NULL : axis_db_result_get_text(result, 0, 3);
	if (book == 0)
		return TRUE;
	if (g_strcmp0(state, "sent") == 0) {
		kind = "sent_to_device";
		text = g_strdup("A copy was sent to a Kindle by mail.");
	} else if (g_strcmp0(state, "not_known") == 0) {
		kind = "send_not_known";
		text = g_strdup_printf("Axis cannot tell whether the mail server took a send to a Kindle: %s.",
			axis_books_send_reason_words(reason));
	} else if (g_strcmp0(state, "not_sent") == 0) {
		kind = "send_not_made";
		text = g_strdup_printf("A send when it arrived was not made: %s.", axis_books_send_reason_words(reason));
	} else if (g_strcmp0(state, "failed") == 0) {
		kind = "send_failed";
		text = g_strdup_printf("A send to a Kindle failed: %s.", axis_books_send_reason_words(reason));
	} else {
		return TRUE;
	}
	return axis_books_store_event(conn, book, 0, axis_db_result_get_text(result, 0, 1), kind, text, NULL, 0, 0, error);
}

/* The columns a change returns for its history. */
#define FINAL_RETURNING " RETURNING coalesce(book_id, 0), book_label, state, reason"

/**
 * change_held:
 * @from: the state the run expects
 * @to: the new state
 * @sets: (nullable): more of "SET", after a comma
 *
 * Statement 2, a change under the lease, with the history's line when it
 * makes the send final.  *@changed whether a row changed.
 */
static gboolean
change_held(
	AxisDbConn           *conn,
	const gchar          *send,
	const gchar          *token,
	const gchar          *from,
	const gchar          *to,
	const gchar          *reason,
	const gchar          *sets,
	const AxisMailAnswer *answer,
	gboolean             *changed,
	GError              **error
){
	g_autoptr(AxisDbResult) result = NULL;
	gboolean final = strcmp(to, "failed") == 0 || strcmp(to, "not_sent") == 0;
	g_autofree gchar *sql = g_strdup_printf("UPDATE book_send SET state = $3, reason = $5, server_code = $6::smallint,"
		" server_status = $7, server_text = left($8, 200)%s%s%s"
		" WHERE id = $1::bigint AND state = $4 AND lease = $2::uuid AND " JOB_IS_MINE FINAL_RETURNING,
		final ? ", ended_at = now()" : "", sets != NULL ? ", " : "", sets != NULL ? sets : "");
	g_autofree gchar *code = answer != NULL && answer->code >= 200 && answer->code <= 559 && answer->code % 100 < 60 ?
		g_strdup_printf("%u", answer->code) : NULL;
	const gchar *params[8];
	gboolean ok;

	*changed = FALSE;
	params[0] = send;
	params[1] = token;
	params[2] = to;
	params[3] = from;
	params[4] = reason;
	params[5] = code;
	params[6] = answer != NULL && answer->status[0] != '\0' ? answer->status : NULL;
	params[7] = answer != NULL ? answer->text : NULL;
	if (!axis_db_conn_begin(conn, error))
		return FALSE;
	ok = axis_db_conn_exec(conn, sql, 8, params, &result, error) && note_final(conn, result, error);
	if (!ok) {
		(void)axis_db_conn_rollback(conn, NULL);
		return FALSE;
	}
	if (!axis_db_conn_commit(conn, error))
		return FALSE;
	*changed = axis_db_result_get_n_rows(result) > 0;
	return TRUE;
}

/* Statement 3, the end's record, by the run that wrote `ending`. */
static gboolean
record_end(
	AxisDbConn           *conn,
	const gchar          *send,
	const gchar          *token,
	AxisMailEnd           end,
	const AxisMailAnswer *answer,
	const gchar          *why,
	GError              **error
){
	g_autoptr(AxisDbResult) result = NULL;
	g_autofree gchar *code = answer->code >= 200 && answer->code <= 559 && answer->code % 100 < 60 ?
		g_strdup_printf("%u", answer->code) : NULL;
	const gchar *params[7];
	gboolean ok;

	params[0] = send;
	params[1] = token;
	params[2] = end == AXIS_MAIL_END_SENT ? "sent" : end == AXIS_MAIL_END_FAILED ? "failed" : "not_known";
	params[3] = end == AXIS_MAIL_END_FAILED ? "end_refused" : end == AXIS_MAIL_END_NOT_KNOWN ? why : NULL;
	params[4] = code;
	params[5] = answer->status[0] != '\0' ? answer->status : NULL;
	params[6] = answer->text;
	if (!axis_db_conn_begin(conn, error))
		return FALSE;
	ok = axis_db_conn_exec(conn, end == AXIS_MAIL_END_NOT_KNOWN ?
		"UPDATE book_send SET state = $3, reason = $4, server_code = $5::smallint, server_status = $6,"
		" server_text = left($7, 200), ended_at = now() WHERE id = $1::bigint AND lease = $2::uuid"
		" AND state = 'ending'" FINAL_RETURNING :
		"UPDATE book_send SET state = $3, reason = $4, server_code = $5::smallint, server_status = $6,"
		" server_text = left($7, 200), ended_at = now() WHERE id = $1::bigint AND lease = $2::uuid"
		" AND state IN ('ending', 'not_known')" FINAL_RETURNING, 7, params, &result, error) &&
		note_final(conn, result, error);
	if (!ok) {
		(void)axis_db_conn_rollback(conn, NULL);
		return FALSE;
	}
	return axis_db_conn_commit(conn, error);
}

/* Statement 4: not known, by a run whose take found `ending`, keeping the
 * lease it finds. */
static gboolean
not_known_by_take(
	AxisDbConn  *conn,
	const gchar *send,
	const gchar *token,
	GError     **error
){
	g_autoptr(AxisDbResult) result = NULL;
	const gchar *params[2];
	gboolean ok;

	params[0] = send;
	params[1] = token;
	if (!axis_db_conn_begin(conn, error))
		return FALSE;
	ok = axis_db_conn_exec(conn, "UPDATE book_send SET state = 'not_known', reason = 'interrupted', ended_at = now()"
		" WHERE id = $1::bigint AND state = 'ending' AND " JOB_IS_MINE FINAL_RETURNING, 2, params, &result, error) &&
		note_final(conn, result, error);
	if (!ok) {
		(void)axis_db_conn_rollback(conn, NULL);
		return FALSE;
	}
	return axis_db_conn_commit(conn, error);
}

/* ── The job: the run ───────────────────────────────────────────── */

typedef struct
{
	AxisBooks       *self;
	AxisJobContext  *context;
	gchar           *send;	/* the id as text */
	gchar           *token;	/* the run's lease token */
	SendRow          row;
	MailSettings     s;
	AxisBooksMailTuning tuning;
	gchar          **first;
	AxisDbConn      *conn;	/* held only between the steps that need it */
	gboolean         last;	/* the job's last attempt */
	GBytes          *copy;	/* the file, read once */
	gchar           *name;	/* its name as the attachment's */
	const gchar     *type;
	gboolean         hash_checked;
	gint64           conversion_id;
	gchar           *address;	/* the device's, as checked when the job began */
	const AxisMailAnswer *answer;	/* (nullable) the server's last, for a failure's record */
} Run;

static void
run_clear(Run *run)
{
	if (run->conn != NULL)
		axis_db_pool_release(run->self->pool, run->conn);
	g_free(run->send);
	g_free(run->token);
	send_row_clear(&run->row);
	mail_settings_clear(&run->s);
	g_strfreev(run->first);
	if (run->copy != NULL)
		g_bytes_unref(run->copy);
	g_free(run->name);
	g_free(run->address);
}

static gboolean
hold(
	Run     *run,
	GError **error
){
	if (run->conn == NULL)
		run->conn = axis_db_pool_acquire(run->self->pool, error);
	return run->conn != NULL;
}

static void
let_go(Run *run)
{
	if (run->conn != NULL)
		axis_db_pool_release(run->self->pool, run->conn);
	run->conn = NULL;
}

/* The mail server's state, which the notice is worked out from: failing
 * with @reason, or (@reason %NULL) not. */
static void
mail_status_set(
	AxisBooks   *self,
	const gchar *reason,
	gboolean     checked,
	gboolean     size_known,
	gint64       size
){
	g_autoptr(GError) error = NULL;
	g_autofree gchar *size_text = size_known ? int_text(size) : NULL;
	const gchar *params[5];

	/* (Only the SIZE seen: the state of the notice is left as it is.) */
	params[0] = reason;
	params[1] = checked ? "true" : "false";
	params[2] = size_known ? "true" : "false";
	params[3] = size_text;
	params[4] = reason == NULL && size_known && !checked ? "true" : "false";
	if (!axis_db_pool_exec(self->pool, "UPDATE book_mail_status SET"
	        " reason = CASE WHEN $5::boolean THEN reason ELSE $1 END,"
	        " failing_since = CASE WHEN $5::boolean THEN failing_since WHEN $1::text IS NULL THEN NULL"
	        "  ELSE coalesce(failing_since, now()) END,"
	        " checked_at = CASE WHEN $2::boolean THEN now() ELSE checked_at END,"
	        " size_seen = CASE WHEN $3::boolean THEN nullif($4::bigint, 0) ELSE size_seen END,"
	        " size_seen_at = CASE WHEN NOT $3::boolean THEN size_seen_at WHEN nullif($4::bigint, 0) IS NULL THEN NULL"
	        "  ELSE now() END WHERE id = 1",
	        5, params, NULL, &error))
		g_message("books: the mail server's state was not recorded: %s", error->message);
}

/* How a try that cannot go on ends, before the end is begun: queued for
 * another (a reason that may pass, not the last attempt), else failed, or
 * not_sent for a send when it arrived whose own checks failed.  The job's
 * result. */
static gboolean
end_try(
	Run         *run,
	const gchar *from,
	const gchar *reason,
	gboolean     may_pass,
	gboolean     own_check,
	GError     **error
){
	g_autoptr(GError) local = NULL;
	const gchar *to;
	gboolean changed = FALSE;

	if (may_pass && !run->last)
		to = "queued";
	else if (own_check && g_strcmp0(run->row.why, "arrived") == 0)
		to = "not_sent";
	else
		to = "failed";
	if (!hold(run, &local) || !change_held(run->conn, run->send, run->token, from, to, reason, NULL, run->answer,
	        &changed, &local)) {
		let_go(run);
		g_set_error(error, G_IO_ERROR, G_IO_ERROR_FAILED, "send %s: its try could not be recorded (%s)", run->send,
			local->message);
		return FALSE;
	}
	let_go(run);
	if (!changed) {
		/* Lost the send: the job's next run finds why. */
		g_set_error(error, G_IO_ERROR, G_IO_ERROR_FAILED, "send %s: it changed under the run", run->send);
		return FALSE;
	}
	if (strcmp(to, "queued") == 0) {
		g_set_error(error, G_IO_ERROR, G_IO_ERROR_FAILED, "send %s: %s; tried again later", run->send,
			axis_books_send_reason_words(reason));
		return FALSE;
	}
	g_set_error(error, AXIS_JOB_ERROR, AXIS_JOB_ERROR_PERMANENT, "send %s: %s", run->send,
		axis_books_send_reason_words(reason));
	return FALSE;
}

/* A stop before the end is begun: a Cancel ends the send at once; a shutdown
 * or a lost lock writes nothing (the queue hands the job back); a lost lease
 * writes nothing. */
static gboolean
stopped(
	Run         *run,
	const gchar *from,
	GError     **error
){
	AxisJobStopReason why = axis_job_context_get_stop_reason(run->context);

	if (why == AXIS_JOB_STOP_CANCELLED) {
		g_autoptr(GError) local = NULL;
		gboolean changed = FALSE;

		if (hold(run, &local))
			(void)change_held(run->conn, run->send, run->token, from, "failed", "cancelled", NULL, NULL, &changed,
				&local);
		let_go(run);
		g_set_error_literal(error, AXIS_JOB_ERROR, AXIS_JOB_ERROR_CANCELLED, "cancelled on the Jobs page");
		return FALSE;
	}
	g_set_error_literal(error, G_IO_ERROR, G_IO_ERROR_CANCELLED, "stopped before the end of the message was sent");
	return FALSE;
}

/* The checks of "At send time" without locks, when the job begins: the
 * reason, or %NULL. */
static const gchar *
check_now(
	Run     *run,
	GError **error
){
	g_autoptr(AxisDbResult) result = NULL;
	const gchar *params[1];
	const gchar *why;

	params[0] = run->send;
	if (!axis_db_conn_exec(run->conn, "SELECT u.id IS NOT NULL, coalesce(u.disabled, false), u.role,"
	        " coalesce(u.books_in_hand, false), d.id IS NOT NULL, d.state, d.address,"
	        " b.id IS NOT NULL, f.id IS NOT NULL"
	        " FROM book_send s LEFT JOIN app_user u ON u.id = s.user_id"
	        " LEFT JOIN book_device d ON d.id = s.device_id AND d.user_id = s.user_id"
	        " LEFT JOIN book b ON b.id = s.book_id LEFT JOIN book_file f ON f.id = s.book_file_id AND f.book_id = s.book_id"
	        " WHERE s.id = $1::bigint", 1, params, &result, error))
		return NULL;
	if (axis_db_result_get_n_rows(result) == 0)
		return "book_removed";
	why = person_reason(bool_at(result, 0, 0), bool_at(result, 0, 1), axis_db_result_get_text(result, 0, 2),
		bool_at(result, 0, 3));
	if (why == NULL)
		why = device_reason(bool_at(result, 0, 4), axis_db_result_get_text(result, 0, 5),
			axis_db_result_get_text(result, 0, 6), (const gchar *const *)run->s.domains);
	g_free(run->address);
	run->address = text_at(result, 0, 6);
	if (why == NULL && !bool_at(result, 0, 7))
		why = "book_removed";
	if (why == NULL && !bool_at(result, 0, 8))
		why = "file_removed";
	return why;
}

/* Reads @fd whole, up to @size and one byte more, hashing the same bytes. */
static GBytes *
read_whole(
	gint     fd,
	gint64   size,
	gchar  **sha256,
	gint64  *got,
	GCancellable *cancellable
){
	g_autoptr(GChecksum) sum = g_checksum_new(G_CHECKSUM_SHA256);
	GByteArray *bytes = g_byte_array_sized_new((guint)MIN(size + 1, G_MAXINT32));
	guint8 *chunk = g_malloc(READ_CHUNK);

	*got = 0;
	*sha256 = NULL;
	for (;;) {
		gssize n;

		if (g_cancellable_is_cancelled(cancellable))
			break;
		n = read(fd, chunk, READ_CHUNK);
		if (n < 0 && errno == EINTR)
			continue;
		if (n < 0) {
			g_free(chunk);
			g_byte_array_unref(bytes);
			return NULL;
		}
		if (n == 0)
			break;
		g_checksum_update(sum, chunk, n);
		g_byte_array_append(bytes, chunk, (guint)n);
		*got += n;
		/* (A file that grew is not the one recorded: no need to read it all.) */
		if (*got > size)
			break;
	}
	g_free(chunk);
	*sha256 = g_strdup(g_checksum_get_string(sum));
	return g_byte_array_free_to_bytes(bytes);
}

/* The filed file (or its EPUB copy), read once into memory and hashed from
 * the same bytes: the copy that everything after reads.  The reason when it
 * cannot be, or %NULL. */
static const gchar *
read_copy(
	Run      *run,
	gboolean *may_pass,
	GError  **error
){
	AxisBooks *self = run->self;
	g_autofree gchar *file = int_text(run->row.book_file_id);
	g_autofree gchar *sha256 = NULL;
	g_autofree gchar *want = NULL;
	const gchar *params[2];
	SendFile f;
	gint fd = -1;
	gint64 got = 0;
	gint64 size = 0;
	const gchar *why = NULL;

	*may_pass = FALSE;
	params[0] = file;
	if (!send_file_read(run->conn, "SELECT f.id, f.format, f.size_bytes, f.sha256, lf.rel_path, lf.root_id,"
	        " fr.volume_id FROM book_file f JOIN library_file lf ON lf.id = f.file_id JOIN library_root fr"
	        " ON fr.id = lf.root_id WHERE f.id = $1::bigint AND lf.state = 'present' AND fr.mode = 'keep'",
	        params, 1, &f, error))
		return NULL;
	if (f.id == 0) {
		send_file_clear(&f);
		return "file_removed";
	}
	if ((why = format_reason(f.format)) != NULL) {
		send_file_clear(&f);
		return why;
	}
	if (family(f.format)) {
		struct stat st;
		AxisBooksCopyStatus status = AXIS_BOOKS_COPY_NONE;
		gboolean unavailable = FALSE;
		gint64 conversion = 0;

		/* (The copy's own check of its rules may read the book's file.) */
		let_go(run);
		fd = axis_books_convert_open_copy(self, f.id, &conversion, &st, &status, &unavailable, error);
		if (fd < 0 && error != NULL && *error != NULL) {
			send_file_clear(&f);
			return NULL;
		}
		if (!hold(run, error)) {
			if (fd >= 0)
				close(fd);
			send_file_clear(&f);
			return NULL;
		}
		if (fd < 0) {
			*may_pass = unavailable;
			send_file_clear(&f);
			return unavailable ? "file_away" : "format_copy";
		}
		run->conversion_id = conversion;
		if (!copy_record(run->conn, f.id, &conversion, &size, &want, error) || conversion != run->conversion_id) {
			close(fd);
			send_file_clear(&f);
			return error != NULL && *error != NULL ? NULL : "format_copy";
		}
		run->type = "application/epub+zip";
		{
			const gchar *slash = strrchr(f.rel_path, '/');
			g_autofree gchar *base = g_strdup(slash != NULL ? slash + 1 : f.rel_path);
			gchar *dot = strrchr(base, '.');

			if (dot != NULL)
				*dot = '\0';
			run->name = g_strdup_printf("%s.epub", base);
		}
	} else {
		g_autoptr(AxisRootInfo) root = NULL;
		g_autoptr(AxisVolumeGuard) guard = NULL;
		g_autoptr(GError) local = NULL;
		struct stat st;
		gint saved = 0;
		const gchar *slash = strrchr(f.rel_path, '/');

		size = f.size;
		want = g_strdup(f.sha256);
		run->type = g_strcmp0(f.format, "pdf") == 0 ? "application/pdf" : "application/epub+zip";
		run->name = g_strdup(slash != NULL ? slash + 1 : f.rel_path);
		if (!axis_storage_get_root(self->storage, f.root_id, &root, &local) || root->volume_id != f.volume_id ||
		    root->mode != AXIS_ROOT_MODE_KEEP) {
			send_file_clear(&f);
			return "file_removed";
		}
		guard = axis_volume_guard_acquire(self->storage, f.volume_id, AXIS_VOLUME_INTENT_READ, &local);
		if (guard == NULL) {
			*may_pass = TRUE;
			send_file_clear(&f);
			return "file_away";
		}
		switch (axis_storage_open_file_beneath(axis_volume_guard_get_fd(guard), root->rel_path, f.rel_path, &fd, &st,
			&saved)) {
		case AXIS_STORAGE_OPEN_OK:
			break;
		case AXIS_STORAGE_OPEN_MISSING:
			*may_pass = !axis_volume_guard_check(guard, NULL);
			send_file_clear(&f);
			return *may_pass ? "file_away" : "file_removed";
		default:
			send_file_clear(&f);
			return "file_unreadable";
		}
	}
	send_file_clear(&f);
	/* Past Amazon's limit by its recorded size: never read into memory. */
	if (size > AXIS_BOOKS_AMAZON_MAX_BYTES) {
		close(fd);
		return "too_large_amazon";
	}
	/* Read once, from its start to its end; nothing reads the file again. */
	let_go(run);
	run->copy = read_whole(fd, size, &sha256, &got, axis_job_context_get_cancellable(run->context));
	close(fd);
	if (!hold(run, error))
		return NULL;
	if (run->copy == NULL)
		return "file_unreadable";
	if (axis_job_context_is_cancelled(run->context))
		return NULL;
	if (got != size || (want != NULL && strcmp(want, sha256) != 0))
		return "file_changed";
	run->hash_checked = want != NULL;
	if (want == NULL) {
		/* No SHA-256 recorded: the one just taken, for the next send. */
		params[0] = file;
		params[1] = sha256;
		(void)axis_db_conn_exec(run->conn, "UPDATE book_file SET sha256 = $2 WHERE id = $1::bigint AND sha256 IS NULL",
			2, params, NULL, NULL);
	}
	return NULL;
}

/* The transaction that writes `ending`, with the checks of "At send time"
 * on what the send's own row names, read FOR SHARE in the order of a
 * removal's cascade (the person, the device, the file), and the two
 * settings.  *@reason when a check failed (nothing changed), *@changed when
 * the send became `ending`; FALSE with @error when the transaction did not
 * answer that it committed. */
static gboolean
write_ending(
	Run          *run,
	const gchar **reason,
	gboolean     *changed,
	GError      **error
){
	g_autoptr(AxisDbResult) result = NULL;
	g_autofree gchar *user = NULL;
	g_autofree gchar *device = NULL;
	g_autofree gchar *book = NULL;
	g_autofree gchar *file = NULL;
	const gchar *params[6];
	const gchar *why = NULL;
	AxisDbConn *conn = run->conn;
	gboolean ok;

	*reason = NULL;
	*changed = FALSE;
	if (!axis_db_conn_begin(conn, error))
		return FALSE;
	params[0] = run->send;
	ok = axis_db_conn_exec(conn, "SET LOCAL lock_timeout = '10s'", 0, NULL, NULL, error) &&
		axis_db_conn_exec(conn, "SET LOCAL statement_timeout = '30s'", 0, NULL, NULL, error) &&
		axis_db_conn_exec(conn, "SELECT coalesce(user_id, 0), coalesce(device_id, 0), coalesce(book_id, 0),"
			" coalesce(book_file_id, 0) FROM book_send WHERE id = $1::bigint", 1, params, &result, error);
	if (!ok)
		goto failed;
	if (axis_db_result_get_n_rows(result) == 0) {
		why = "book_removed";
		goto refused;
	}
	user = int_text(int_at(result, 0, 0));
	device = int_text(int_at(result, 0, 1));
	book = int_text(int_at(result, 0, 2));
	file = int_text(int_at(result, 0, 3));
	g_clear_pointer(&result, axis_db_result_free);
	params[0] = user;
	params[1] = device;
	params[2] = book;
	params[3] = file;
	if (!axis_db_conn_exec(conn, "SELECT disabled, role, books_in_hand FROM app_user WHERE id = $1::bigint FOR SHARE",
	        1, params, &result, error))
		goto failed;
	why = person_reason(axis_db_result_get_n_rows(result) > 0, bool_at(result, 0, 0),
		axis_db_result_get_n_rows(result) > 0 ? axis_db_result_get_text(result, 0, 1) : NULL, bool_at(result, 0, 2));
	if (why != NULL)
		goto refused;
	g_clear_pointer(&result, axis_db_result_free);
	if (!axis_db_conn_exec(conn, "SELECT state, address FROM book_device WHERE id = $2::bigint AND user_id = $1::bigint"
	        " FOR SHARE", 2, params, &result, error))
		goto failed;
	{
		gboolean exists = axis_db_result_get_n_rows(result) > 0;
		g_autofree gchar *state = exists ? text_at(result, 0, 0) : NULL;
		g_autofree gchar *address = exists ? text_at(result, 0, 1) : NULL;
		g_autoptr(AxisDbResult) settings = NULL;
		g_autofree gchar *way = NULL;
		g_auto(GStrv) domains = NULL;

		g_clear_pointer(&result, axis_db_result_free);
		{
			const gchar *file_params[2] = { file, book };

			if (!axis_db_conn_exec(conn, "SELECT id FROM book_file WHERE id = $1::bigint AND book_id = $2::bigint"
			        " FOR SHARE", 2, file_params, &result, error))
				goto failed;
		}
		if (axis_db_result_get_n_rows(result) == 0 && why == NULL)
			why = "file_removed";
		if (!axis_db_conn_exec(conn, "SELECT key, CASE WHEN jsonb_typeof(value) = 'string' THEN value #>> '{}' END,"
		        " CASE WHEN jsonb_typeof(value) = 'array' THEN (SELECT string_agg(x, ' ') FROM jsonb_array_elements_text(value) x)"
		        " END FROM setting WHERE key IN ('" AXIS_BOOKS_SETTING_MAIL_WAY "', '" AXIS_BOOKS_SETTING_DEVICE_DOMAINS "')"
		        " FOR SHARE", 0, NULL, &settings, error))
			goto failed;
		way = g_strdup("off");
		domains = g_strsplit("kindle.com", " ", -1);
		{
			guint i;

			for (i = 0; i < axis_db_result_get_n_rows(settings); i++) {
				const gchar *key = axis_db_result_get_text(settings, i, 0);

				if (strcmp(key, AXIS_BOOKS_SETTING_MAIL_WAY) == 0 && !axis_db_result_is_null(settings, i, 1)) {
					g_free(way);
					way = g_strdup(axis_db_result_get_text(settings, i, 1));
				} else if (strcmp(key, AXIS_BOOKS_SETTING_DEVICE_DOMAINS) == 0 && !axis_db_result_is_null(settings, i,
				               2)) {
					g_strfreev(domains);
					domains = g_strsplit(axis_db_result_get_text(settings, i, 2), " ", -1);
				}
			}
		}
		if (why == NULL)
			why = device_reason(exists, state, address, (const gchar *const *)domains);
		if (why == NULL && g_strcmp0(way, "smtp") != 0)
			why = g_strcmp0(way, "off") == 0 ? "mail_off" : "way_changed";
		if (why != NULL)
			goto refused;
	}
	g_clear_pointer(&result, axis_db_result_free);
	params[0] = run->send;
	params[1] = run->token;
	params[2] = user;
	params[3] = device;
	params[4] = file;
	if (!axis_db_conn_exec(conn, "UPDATE book_send SET state = 'ending', ending_at = now()"
	        " WHERE id = $1::bigint AND state = 'sending' AND lease = $2::uuid AND user_id = $3::bigint"
	        " AND device_id = $4::bigint AND book_file_id = $5::bigint AND " JOB_IS_MINE " RETURNING id", 5, params,
	        &result, error))
		goto failed;
	*changed = axis_db_result_get_n_rows(result) > 0;
	if (!*changed) {
		(void)axis_db_conn_rollback(conn, NULL);
		return TRUE;
	}
	if (!axis_db_conn_commit(conn, error))
		return FALSE;
	if (run->tuning.commit_lost) {
		*changed = FALSE;
		g_set_error_literal(error, G_IO_ERROR, G_IO_ERROR_FAILED, "the commit's answer was lost (a test's)");
		return FALSE;
	}
	return TRUE;
refused:
	(void)axis_db_conn_rollback(conn, NULL);
	*reason = why;
	return TRUE;
failed:
	(void)axis_db_conn_rollback(conn, NULL);
	return FALSE;
}

/* Statement 2 from `ending`, made only by the run that wrote it and never
 * began the final line: back to queued (failed on the last attempt), the
 * end not begun, ending_at made null. */
static gboolean
end_try_from_ending(
	Run         *run,
	const gchar *reason,
	GError     **error
){
	g_autoptr(GError) local = NULL;
	gboolean changed = FALSE;
	const gchar *to = run->last ? "failed" : "queued";

	if (!hold(run, &local) || !change_held(run->conn, run->send, run->token, "ending", to, reason,
	        "ending_at = NULL", NULL, &changed, &local)) {
		let_go(run);
		g_set_error(error, G_IO_ERROR, G_IO_ERROR_FAILED, "send %s: its try could not be recorded (%s)", run->send,
			local->message);
		return FALSE;
	}
	let_go(run);
	if (changed && run->last) {
		g_set_error(error, AXIS_JOB_ERROR, AXIS_JOB_ERROR_PERMANENT, "send %s: %s", run->send,
			axis_books_send_reason_words(reason));
		return FALSE;
	}
	g_set_error(error, G_IO_ERROR, G_IO_ERROR_FAILED, "send %s: %s; tried again later", run->send,
		axis_books_send_reason_words(reason));
	return FALSE;
}

/* "The end not begun": the transaction that writes `ending` did not answer
 * that it committed.  Once the database answers, the send is read: in
 * `sending` under the lease, the try failed for a reason that may pass; in
 * `ending` under the lease with the job still the run's, back to queued (or
 * failed on the last attempt), ending_at made null.  Else nothing. */
static gboolean
end_not_begun(
	Run     *run,
	GError **error
){
	g_autoptr(AxisDbResult) result = NULL;
	gint64 waited = 0;
	const gchar *params[2];

	let_go(run);
	params[0] = run->send;
	params[1] = run->token;
	for (;;) {
		g_autoptr(GError) local = NULL;

		if (hold(run, &local) && axis_db_conn_exec(run->conn, "SELECT state, lease = $2::uuid AND " JOB_IS_MINE
		        " FROM book_send WHERE id = $1::bigint", 2, params, &result, &local))
			break;
		let_go(run);
		if (waited >= RECORD_TRIES_MS || axis_job_context_wait(run->context, 1000)) {
			g_set_error_literal(error, G_IO_ERROR, G_IO_ERROR_FAILED, "the database did not answer after the end "
				"was not begun");
			return FALSE;
		}
		waited += 1000;
	}
	if (axis_db_result_get_n_rows(result) == 0 || !bool_at(result, 0, 1)) {
		let_go(run);
		g_set_error_literal(error, G_IO_ERROR, G_IO_ERROR_FAILED, "the send was lost before its end was begun");
		return FALSE;
	}
	if (g_strcmp0(axis_db_result_get_text(result, 0, 0), "sending") == 0)
		return end_try(run, "sending", "end_not_begun", TRUE, FALSE, error);
	if (g_strcmp0(axis_db_result_get_text(result, 0, 0), "ending") == 0)
		return end_try_from_ending(run, "end_not_begun", error);
	let_go(run);
	g_set_error_literal(error, AXIS_JOB_ERROR, AXIS_JOB_ERROR_PERMANENT, "the send is final");
	return FALSE;
}

/* A session's failure before the end is begun. */
static gboolean
session_failed(
	Run          *run,
	AxisMailSmtp *smtp,
	const GError *local,
	GError      **error
){
	gint code = local->domain == AXIS_MAIL_ERROR ? local->code : AXIS_MAIL_ERROR_LOST;
	AxisMailAnswer answer = *axis_mail_smtp_get_answer(smtp);
	gboolean ok;

	if (code == AXIS_MAIL_ERROR_CANCELLED || axis_job_context_is_cancelled(run->context))
		return stopped(run, "sending", error);
	if (axis_mail_error_is_server(code))
		mail_status_set(run->self, axis_mail_error_reason(code), FALSE, FALSE, 0);
	/* (An answer to AUTH keeps its codes and never its text: the client has
	 * not kept it.) */
	run->answer = answer.code != 0 ? &answer : NULL;
	ok = end_try(run, "sending", axis_mail_error_reason(code), axis_mail_error_may_pass(code), FALSE, error);
	run->answer = NULL;
	return ok;
}

/* Statement 3 until it is recorded, for up to 10 minutes: it needs no job,
 * so no stop request cuts it short. */
static void
record_end_for_sure(
	Run                  *run,
	AxisMailEnd           end,
	const AxisMailAnswer *answer,
	const gchar          *why
){
	gint64 until = g_get_monotonic_time() + (gint64)RECORD_TRIES_MS * 1000;

	for (;;) {
		g_autoptr(GError) local = NULL;

		if (hold(run, &local) && record_end(run->conn, run->send, run->token, end, answer, why, &local)) {
			let_go(run);
			return;
		}
		let_go(run);
		if (g_get_monotonic_time() >= until) {
			g_warning("books: the end of send %s could not be recorded: %s", run->send,
				local != NULL ? local->message : "no answer");
			return;
		}
		g_usleep(G_USEC_PER_SEC);
	}
}

static gboolean
payload_send(
	AxisJobContext *context,
	gint64         *id
){
	JsonObject *payload = axis_job_context_get_payload(context);
	JsonNode *node = payload != NULL ? json_object_get_member(payload, "send") : NULL;

	*id = 0;
	if (node == NULL || !JSON_NODE_HOLDS_VALUE(node) || json_node_get_value_type(node) != G_TYPE_INT64)
		return FALSE;
	*id = json_node_get_int(node);
	return *id > 0;
}

/* The reasons of a send's own checks: a send when it arrived that fails one
 * is not sent rather than failed. */
static gboolean
own_check(const gchar *reason)
{
	return g_str_has_prefix(reason, "person_") || g_str_has_prefix(reason, "device_") ||
		g_str_has_prefix(reason, "format_") || g_str_has_prefix(reason, "limit_") ||
		g_str_has_prefix(reason, "mail_") || strcmp(reason, "book_removed") == 0 ||
		strcmp(reason, "file_removed") == 0 || strcmp(reason, "too_large_amazon") == 0 ||
		strcmp(reason, "too_large") == 0;
}

gboolean
axis_books_send_run(
	AxisBooks       *self,
	AxisJobContext  *context,
	GError         **error
){
	g_autoptr(AxisMailSmtp) smtp = NULL;
	g_autoptr(AxisMailMessage) message = NULL;
	g_autoptr(GError) local = NULL;
	AxisMailSmtpConfig config;
	AxisMailMessageSpec spec;
	AxisMailAnswer answer;
	g_autofree gchar *why_end = NULL;
	const gchar *why = NULL;
	gboolean may_pass = FALSE;
	gboolean taken = FALSE;
	gboolean changed = FALSE;
	gboolean ok = FALSE;
	AxisMailEnd end;
	gint64 id = 0;
	gint64 person = 0;
	gint64 day = 0;
	Run run;

	memset(&run, 0, sizeof(run));
	if (!payload_send(context, &id)) {
		g_set_error_literal(error, AXIS_JOB_ERROR, AXIS_JOB_ERROR_PERMANENT, "the job names no send");
		return FALSE;
	}
	run.self = self;
	run.context = context;
	run.send = int_text(id);
	run.token = g_strdup(axis_job_context_get_lease_token(context));
	run.last = axis_job_context_get_attempt(context) >= axis_job_context_get_max_attempts(context);
	tuning_get(self, &run.tuning, &run.first);
	if (!hold(&run, error))
		goto out;

	/* Statement 1.  A send that is `ending` is not known: its end may have
	 * been sent, and nothing is sent again. */
	if (!take(run.conn, run.send, run.token, &run.row, &taken, error))
		goto out;
	if (!taken) {
		if (g_strcmp0(run.row.state, "ending") == 0) {
			if (!not_known_by_take(run.conn, run.send, run.token, error))
				goto out;
			g_set_error(error, AXIS_JOB_ERROR, AXIS_JOB_ERROR_PERMANENT, "send %s was interrupted at its end, and "
				"Axis cannot tell whether the mail server took it", run.send);
		} else if (g_strcmp0(run.row.state, "sent") == 0) {
			ok = TRUE;
		} else {
			g_set_error(error, AXIS_JOB_ERROR, AXIS_JOB_ERROR_PERMANENT, "send %s is %s", run.send,
				run.row.state != NULL ? run.row.state : "gone");
		}
		goto out;
	}

	/* The settings of this try, read once. */
	mail_settings_read(self, &run.s);
	if (!mail_on(&run.s)) {
		ok = end_try(&run, "preparing", g_strcmp0(run.s.way, "smtp") == 0 ? "mail_settings" : "mail_off", FALSE, TRUE,
			error);
		goto out;
	}
	why = check_now(&run, &local);
	if (local != NULL) {
		ok = end_try(&run, "preparing", "database", TRUE, FALSE, error);
		goto out;
	}
	if (why != NULL) {
		ok = end_try(&run, "preparing", why, FALSE, TRUE, error);
		goto out;
	}
	/* The limits, again, over the sends made before it. */
	if (!counts_of(run.conn, run.row.user_id, id, &person, &day, &local)) {
		ok = end_try(&run, "preparing", "database", TRUE, FALSE, error);
		goto out;
	}
	if (person >= run.s.per_person || day >= run.s.per_day) {
		ok = end_try(&run, "preparing", person >= run.s.per_person ? "limit_person" : "limit_day", FALSE, TRUE, error);
		goto out;
	}
	if (axis_job_context_is_cancelled(context)) {
		ok = stopped(&run, "preparing", error);
		goto out;
	}
	why = read_copy(&run, &may_pass, &local);
	if (axis_job_context_is_cancelled(context)) {
		ok = stopped(&run, "preparing", error);
		goto out;
	}
	if (local != NULL) {
		ok = end_try(&run, "preparing", "database", TRUE, FALSE, error);
		goto out;
	}
	if (why != NULL) {
		/* (An arrival of the MOBI family waits, on the job's back-off, for its
		 * copy, which the import queued.) */
		if (strcmp(why, "format_copy") == 0 && g_strcmp0(run.row.why, "arrived") == 0)
			may_pass = TRUE;
		ok = end_try(&run, "preparing", why, may_pass, own_check(why), error);
		goto out;
	}
	if ((gint64)g_bytes_get_size(run.copy) > AXIS_BOOKS_AMAZON_MAX_BYTES) {
		ok = end_try(&run, "preparing", "too_large_amazon", FALSE, TRUE, error);
		goto out;
	}
	memset(&spec, 0, sizeof(spec));
	spec.from = run.s.from;
	spec.to = run.address;
	spec.token = run.row.token;
	spec.file_name = run.name;
	spec.content_type = run.type;
	spec.attachment = run.copy;
	message = axis_mail_message_new(&spec, &local);
	if (message == NULL) {
		ok = end_try(&run, "preparing", "device_address", FALSE, TRUE, error);
		goto out;
	}
	{
		g_autofree gchar *sets = g_strdup_printf("copy_bytes = %" G_GSIZE_FORMAT ", message_bytes = %" G_GUINT64_FORMAT
			", hash_checked = %s, conversion_id = %s", g_bytes_get_size(run.copy), axis_mail_message_size(message),
			run.hash_checked ? "true" : "false", run.conversion_id > 0 ? "conversion_id" : "NULL");
		g_autofree gchar *with_copy = run.conversion_id > 0 ? g_strdup_printf("copy_bytes = %" G_GSIZE_FORMAT
			", message_bytes = %" G_GUINT64_FORMAT ", hash_checked = %s, conversion_id = %" G_GINT64_FORMAT,
			g_bytes_get_size(run.copy), axis_mail_message_size(message), run.hash_checked ? "true" : "false",
			run.conversion_id) : NULL;

		if (!change_held(run.conn, run.send, run.token, "preparing", "sending", NULL, with_copy != NULL ? with_copy :
		        sets, NULL, &changed, &local)) {
			ok = end_try(&run, "preparing", "database", TRUE, FALSE, error);
			goto out;
		}
		if (!changed) {
			g_set_error(error, G_IO_ERROR, G_IO_ERROR_FAILED, "send %s changed under the run", run.send);
			goto out;
		}
	}
	let_go(&run);

	/* The session: no connection of the database is held meanwhile. */
	memset(&config, 0, sizeof(config));
	config.host = run.s.host;
	config.port = run.s.port;
	config.security = run.s.security;
	config.user = run.s.user;
	config.password = run.s.password;
	config.first = run.tuning.first;
	config.answer_ms = run.tuning.answer_ms;
	config.end_ms = run.tuning.end_ms;
	smtp = axis_mail_smtp_new(&config);
	if (!axis_mail_smtp_open(smtp, axis_job_context_get_cancellable(context), &local)) {
		ok = session_failed(&run, smtp, local, error);
		goto out;
	}
	{
		const AxisMailSmtpFacts *facts = axis_mail_smtp_get_facts(smtp);

		mail_status_set(self, NULL, FALSE, TRUE, facts->size_listed ? (gint64)MIN(facts->size, G_MAXINT64) : 0);
	}
	if (!axis_mail_smtp_envelope(smtp, run.s.from, run.address, axis_mail_message_size(message),
	        (guint64)run.s.max_bytes, axis_job_context_get_cancellable(context), &local) ||
	    !axis_mail_smtp_data(smtp, message, axis_job_context_get_cancellable(context), &local)) {
		ok = session_failed(&run, smtp, local, error);
		goto out;
	}
	if (run.tuning.before_ending != NULL)
		run.tuning.before_ending(run.tuning.before_ending_data);
	if (axis_job_context_is_cancelled(context)) {
		ok = stopped(&run, "sending", error);
		goto out;
	}

	/* `ending`, in the transaction that checks again, then the final line at
	 * once, with nothing between. */
	if (!hold(&run, &local) || !write_ending(&run, &why, &changed, &local)) {
		/* (The end is not begun: the session is closed without it.) */
		g_clear_pointer(&smtp, axis_mail_smtp_free);
		g_message("books: send %s: its end was not begun, for the database did not answer that it wrote it: %s",
			run.send, local != NULL ? local->message : "no answer");
		ok = end_not_begun(&run, error);
		goto out;
	}
	if (why != NULL) {
		g_clear_pointer(&smtp, axis_mail_smtp_free);
		ok = end_try(&run, "sending", why, FALSE, TRUE, error);
		goto out;
	}
	if (!changed) {
		g_clear_pointer(&smtp, axis_mail_smtp_free);
		let_go(&run);
		g_set_error(error, G_IO_ERROR, G_IO_ERROR_FAILED, "send %s changed under the run before its end", run.send);
		goto out;
	}
	let_go(&run);
	end = axis_mail_smtp_end(smtp, &why_end);
	if (end == AXIS_MAIL_END_NOT_BEGUN) {
		/* The server answered or closed before the final line, not a byte of
		 * which was written: nothing was ended, and the send is tried again. */
		g_clear_pointer(&smtp, axis_mail_smtp_free);
		ok = end_try_from_ending(&run, "before_end", error);
		goto out;
	}
	answer = *axis_mail_smtp_get_answer(smtp);
	record_end_for_sure(&run, end, &answer, why_end);
	axis_mail_smtp_quit(smtp);
	if (end == AXIS_MAIL_END_SENT) {
		mail_status_set(self, NULL, FALSE, FALSE, 0);
		ok = TRUE;
	} else {
		g_set_error(error, AXIS_JOB_ERROR, AXIS_JOB_ERROR_PERMANENT, "send %s: %s", run.send, end ==
			AXIS_MAIL_END_FAILED ? "the mail server said it did not take it" : "Axis cannot tell whether the mail "
			"server took it");
	}
out:
	run_clear(&run);
	return ok;
}

/* ── books.send-check ───────────────────────────────────────────── */

static gboolean
check_work(
	AxisDbConn  *conn,
	gpointer     data,
	GError     **error
){
	AxisBooksSendCheckReport *report = data;
	g_autoptr(AxisDbResult) result = NULL;
	guint i;

	report->ended = 0;
	report->made = 0;
	if (!end_left_behind(conn, "true", 0, NULL, &report->ended, error))
		return FALSE;
	/* The arrivals that an import's savepoint could not make: a wish whose
	 * book's file an import filed after it, and in the last
	 * %AXIS_BOOKS_ARRIVAL_CATCH_UP_DAYS days, with no send of that file to
	 * that device by that person.  (A follow's wish never ends: without the
	 * bound, a send that the history's clean-up removed would be made
	 * again.) */
	if (!axis_db_conn_exec(conn, "SELECT DISTINCT f.book_id, f.id FROM book_send_wish w"
	        " JOIN book_device d ON d.id = w.device_id AND d.user_id = w.user_id"
	        " JOIN book b ON (w.book_id IS NOT NULL AND b.id = w.book_id) OR (w.follow_id IS NOT NULL AND b.follow_id = w.follow_id)"
	        " JOIN book_file f ON f.book_id = b.id JOIN library_file lf ON lf.id = f.file_id"
	        " JOIN library_root r ON r.id = lf.root_id"
	        " WHERE f.came = 'import' AND f.linked_at > w.created_at AND lf.state = 'present' AND r.mode = 'keep'"
	        "  AND f.linked_at > now() - interval '" G_STRINGIFY(AXIS_BOOKS_ARRIVAL_CATCH_UP_DAYS) " days'"
	        " AND NOT EXISTS (SELECT 1 FROM book_send s WHERE s.book_file_id = f.id AND s.user_id = w.user_id"
	        "  AND s.address_key = sha256(convert_to(d.address, 'UTF8')))"
	        " ORDER BY f.id LIMIT 100", 0, NULL, &result, error))
		return FALSE;
	for (i = 0; i < axis_db_result_get_n_rows(result); i++) {
		if (!make_arrival_sends(conn, int_at(result, i, 0), int_at(result, i, 1), &report->made, error))
			return FALSE;
	}
	return TRUE;
}

gboolean
axis_books_send_check(
	AxisBooks                 *self,
	AxisBooksSendCheckReport  *report,
	GError                   **error
){
	memset(report, 0, sizeof(*report));
	return axis_db_pool_transact(self->pool, "check the sends to a Kindle", check_work, report, error);
}

void
axis_books_mail_started(AxisBooks *self)
{
	g_autoptr(GError) error = NULL;
	AxisDbConn *conn;

	if (self == NULL || self->pool == NULL)
		return;
	conn = axis_db_pool_acquire(self->pool, &error);
	if (conn != NULL) {
		AxisJobSpec spec;
		gint64 job = 0;
		gboolean created = FALSE;

		memset(&spec, 0, sizeof(spec));
		spec.kind = AXIS_BOOKS_SEND_CHECK_KIND;
		spec.queue = AXIS_JOB_MAINTENANCE_QUEUE;
		spec.dedupe_key = "books.send-check:start";
		spec.max_attempts = 1;
		(void)axis_job_enqueue(conn, &spec, &job, &created, &error);
		axis_db_pool_release(self->pool, conn);
	}
	if (error != NULL)
		g_message("books: the check of the sends to a Kindle was not queued at start (its schedule runs it later): "
			"%s", error->message);
}

/* ── Check the server ───────────────────────────────────────────── */

void
axis_books_server_check_clear(AxisBooksServerCheck *check)
{
	g_free(check->problem);
	g_free(check->tls_version);
	g_free(check->certificate);
	g_free(check->auth);
	g_free(check->status);
	memset(check, 0, sizeof(*check));
}

gboolean
axis_books_mail_check_server(
	AxisBooks             *self,
	AxisBooksServerCheck  *check,
	GError               **error
){
	g_autoptr(AxisDbResult) result = NULL;
	g_autoptr(AxisMailSmtp) smtp = NULL;
	g_autoptr(GError) local = NULL;
	AxisBooksMailTuning tuning;
	g_auto(GStrv) first = NULL;
	AxisMailSmtpConfig config;
	MailSettings s;
	gboolean ok;

	memset(check, 0, sizeof(*check));
	/* Once a minute at most, across restarts. */
	if (!axis_db_pool_exec(self->pool, "UPDATE book_mail_status SET checked_at = now() WHERE id = 1"
	        " AND (checked_at IS NULL OR checked_at <= now() - interval '" G_STRINGIFY(AXIS_BOOKS_CHECK_EVERY_S)
	        " seconds') RETURNING id", 0, NULL, &result, error))
		return FALSE;
	if (axis_db_result_get_n_rows(result) == 0) {
		g_clear_pointer(&result, axis_db_result_free);
		if (!axis_db_pool_exec(self->pool, "SELECT " US("checked_at + interval '" G_STRINGIFY(AXIS_BOOKS_CHECK_EVERY_S)
		        " seconds'") " FROM book_mail_status WHERE id = 1", 0, NULL, &result, error))
			return FALSE;
		check->next_us = axis_db_result_get_n_rows(result) > 0 ? int_at(result, 0, 0) : 0;
		return TRUE;
	}
	check->ran = TRUE;
	mail_settings_read(self, &s);
	tuning_get(self, &tuning, &first);
	memset(&config, 0, sizeof(config));
	config.host = s.host;
	config.port = s.port;
	config.security = s.security;
	config.user = s.user;
	config.password = s.password;
	config.first = tuning.first;
	config.answer_ms = tuning.answer_ms;
	/* What a page waits for, QUIT included (the session's one deadline). */
	config.session_ms = tuning.check_ms != 0 ? tuning.check_ms : AXIS_BOOKS_CHECK_SERVER_MS;
	check->user_set = s.user != NULL && s.user[0] != '\0';
	smtp = axis_mail_smtp_new(&config);
	ok = axis_mail_smtp_open(smtp, NULL, &local);
	{
		const AxisMailSmtpFacts *facts = axis_mail_smtp_get_facts(smtp);
		const AxisMailAnswer *answer = axis_mail_smtp_get_answer(smtp);

		check->tls_version = g_strdup(facts->tls_version);
		check->certificate = g_strdup(facts->certificate);
		check->size_listed = facts->size_listed;
		check->size = facts->size;
		check->auth = g_strdup(facts->auth);
		check->signed_in = facts->signed_in;
		check->code = answer->code;
		check->status = answer->status[0] != '\0' ? g_strdup(answer->status) : NULL;
	}
	if (ok) {
		axis_mail_smtp_quit(smtp);
		check->passed = TRUE;
		mail_status_set(self, NULL, TRUE, TRUE, check->size_listed ? (gint64)MIN(check->size, G_MAXINT64) : 0);
	} else {
		gint code = local->domain == AXIS_MAIL_ERROR ? local->code : AXIS_MAIL_ERROR_LOST;

		check->problem = g_strdup(local->message);
		if (axis_mail_error_is_server(code))
			mail_status_set(self, axis_mail_error_reason(code), FALSE, FALSE, 0);
	}
	mail_settings_clear(&s);
	return TRUE;
}

/* ── The mail server's state, and its notice ────────────────────── */

void
axis_books_mail_status_clear(AxisBooksMailStatus *status)
{
	g_free(status->reason);
	memset(status, 0, sizeof(*status));
}

gboolean
axis_books_mail_status(
	AxisBooks           *self,
	AxisBooksMailStatus *status,
	GError             **error
){
	g_autoptr(AxisDbResult) result = NULL;

	memset(status, 0, sizeof(*status));
	status->size_seen = -1;
	/* (A SIZE seen longer ago than a day is forgotten.) */
	if (!axis_db_pool_exec(self->pool, "SELECT " US("failing_since") ", reason, " US("checked_at") ","
	        " CASE WHEN size_seen_at > now() - interval '" G_STRINGIFY(AXIS_BOOKS_SIZE_SEEN_HOURS) " hours' THEN size_seen"
	        " END, " US("size_seen_at") " FROM book_mail_status WHERE id = 1", 0, NULL, &result, error))
		return FALSE;
	if (axis_db_result_get_n_rows(result) == 0)
		return TRUE;
	status->failing_us = int_at(result, 0, 0);
	status->reason = text_at(result, 0, 1);
	status->checked_us = int_at(result, 0, 2);
	status->size_seen = axis_db_result_is_null(result, 0, 3) ? -1 : int_at(result, 0, 3);
	status->size_seen_us = status->size_seen >= 0 ? int_at(result, 0, 4) : 0;
	return TRUE;
}

gboolean
axis_books_mail_notice(
	AxisBooks  *self,
	GPtrArray  *items,
	GError    **error
){
	AxisBooksMailStatus status;
	g_autofree gchar *host = NULL;
	g_autofree gchar *way = NULL;
	g_autofree gchar *text = NULL;
	AxisAttentionItem *item;

	if (self->pool == NULL || !declared(self, AXIS_BOOKS_SETTING_MAIL_WAY))
		return TRUE;
	way = axis_settings_get_string(self->settings, AXIS_BOOKS_SETTING_MAIL_WAY);
	if (g_strcmp0(way, "smtp") != 0)
		return TRUE;
	if (!axis_books_mail_status(self, &status, error))
		return FALSE;
	if (status.failing_us == 0) {
		axis_books_mail_status_clear(&status);
		return TRUE;
	}
	host = axis_settings_get_string(self->settings, AXIS_BOOKS_SETTING_SMTP_HOST);
	item = axis_attention_item_new("books.mail", host != NULL && host[0] != '\0' ? host : "mail server",
		AXIS_ATTENTION_WAITING, 1, status.failing_us / G_USEC_PER_SEC);
	text = g_strdup_printf("Books cannot be sent to a Kindle through the mail server %s: %s. Look at its settings on "
		"Sending books, then use Check the server.", host != NULL && host[0] != '\0' ? host : "that is set",
		axis_books_send_reason_words(status.reason));
	axis_attention_item_say(item, text, NULL, NULL);
	axis_attention_item_link(item, AXIS_BOOKS_SENDING_PATH, "Open Sending books");
	item->since_us = status.failing_us;
	g_ptr_array_add(items, item);
	axis_books_mail_status_clear(&status);
	return TRUE;
}

/* ── A send's sentence ──────────────────────────────────────────── */

static gchar *
clock_text(gint64 us)
{
	g_autoptr(GDateTime) at = us > 0 ? g_date_time_new_from_unix_local(us / G_USEC_PER_SEC) : NULL;

	return at != NULL ? g_date_time_format(at, "%H:%M") : g_strdup("?");
}

gchar *
axis_books_send_sentence(const AxisBooksSend *send)
{
	g_autofree gchar *at = clock_text(send->ended_us > 0 ? send->ended_us : send->created_us);
	const gchar *words = axis_books_send_reason_words(send->reason);
	g_autofree gchar *code = NULL;

	if (send->server_code != 0)
		code = send->server_status != NULL ? g_strdup_printf(" (%u %s)", send->server_code, send->server_status) :
			g_strdup_printf(" (%u)", send->server_code);
	if (g_strcmp0(send->state, "queued") == 0) {
		if (!send->job_alive)
			return g_strdup_printf("Axis stopped trying: %s.", send->job_cancelled ? "its job was cancelled" :
				"it was interrupted");
		if (send->tries > 0 && send->reason != NULL)
			return g_strdup_printf("Tried: %s%s. Axis tries again in a few minutes.", words, code != NULL ? code : "");
		return g_strdup("Waiting to be sent.");
	}
	if (g_strcmp0(send->state, "preparing") == 0)
		return g_strdup("Preparing the book for a Kindle.");
	if (g_strcmp0(send->state, "sending") == 0 || g_strcmp0(send->state, "ending") == 0)
		return g_strdup("Sending.");
	if (g_strcmp0(send->state, "sent") == 0)
		return g_strdup_printf("Sent to %s at %s: the mail server took it. Amazon delivers it to the device when the "
			"address Axis sends from is on your approved list. If it does not arrive, Amazon may have refused it, and "
			"says so by mail to the address Axis sends from.", send->device, at);
	if (g_strcmp0(send->state, "not_known") == 0)
		return g_strdup_printf("Axis cannot tell whether the mail server took it: %s. Look on the device before you "
			"send it again: if the server took it, Send again delivers a second copy.", words);
	if (g_strcmp0(send->state, "not_sent") == 0)
		return g_strdup_printf("Not sent to %s when it arrived: %s.", send->device, words);
	if (g_strcmp0(send->state, "failed") == 0 && send->ending_at)
		return g_strdup_printf("%s%s. If it took it anyway, Send again delivers a second copy: look on the device "
			"first.", send->server_code >= 500 ? "The mail server refused it" : "The mail server said it did not take "
			"it", code != NULL ? code : "");
	if (g_strcmp0(send->state, "failed") == 0) {
		/* Gmail's answer when an app password is needed (believed). */
		if (send->server_code == 534 && g_strcmp0(send->server_status, "5.7.9") == 0)
			return g_strdup("Not sent: the mail server refused the sign-in and asks for an app password (534 "
				"5.7.9): an administrator types an app password on Sending books.");
		return g_strdup_printf("Not sent: %s%s.", words, code != NULL ? code : "");
	}
	return g_strdup(send->state);
}
