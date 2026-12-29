/*
 * test-books-kindle.c - Send to Kindle: the devices, the sends and their
 * job, the limits, "when it arrives" and the notice, with a database and a
 * stand-in mail server on loopback with the tests' own certificate
 * SPDX-License-Identifier: AGPL-3.0-or-later
 *
 * add-books-module, design.md, section 6c, "Tests": each /books/devices/...,
 * /books/kindle/... and /mail/... test below is one of its list, as far as
 * it is built (the repaired copy is not: a file is sent as it is).  Made-up
 * books, people and addresses only.
 */

#include <gio/gio.h>
#include <glib.h>
#include <glib/gstdio.h>
#include <string.h>

#include "axis-test-case.h"
#include "axis-test-jobs.h"
#include "axis-test-smtp.h"
#include "axis-test-sources.h"
#include "core/axis-outbound-connect.h"
#include "jobs/axis-history.h"
#include "jobs/axis-job-lifecycle.h"
#include "jobs/axis-job-queue.h"
#include "jobs/axis-job-registry.h"
#include "mail/axis-mail-smtp.h"
#include "modules/books/axis-books-mail.h"
#include "web/axis-user-store.h"

AXIS_TEST_SOURCES_MAIN

#define WAIT     15000
#define FROM     "axis-sender@example.com"
#define USER     "axis-sender@example.com"
#define PASSWORD "made-up-app-password"
#define DEVICE   "kitchen-tablet@kindle.example"

typedef struct
{
	AxisTestSources  s;
	AxisTestSmtp    *smtp;
	gint64           admin;
	gint64           reader;	/* a user who may take books */
	gint64           viewer;	/* a user who may not */
	gint64           asker;	/* a requester */
	gint64           book;	/* "The Saltmere Ledger", with an EPUB filed */
	gint64           book_file;
	GBytes          *epub;
	gint64           device;	/* the reader's approved Kitchen tablet */
	guint            counter;
} Fixture;

static const gchar *const LOOPBACK[] = { "127.0.0.1", NULL };

static gchar *
q(
	Fixture     *fx,
	const gchar *format,
	...
) G_GNUC_PRINTF(2, 3);

static gchar *
q(
	Fixture     *fx,
	const gchar *format,
	...
){
	g_autofree gchar *sql = NULL;
	va_list ap;

	va_start(ap, format);
	sql = g_strdup_vprintf(format, ap);
	va_end(ap);
	return axis_test_db_query(fx->s.t->db, sql);
}

static gint64
n(
	Fixture     *fx,
	const gchar *format,
	...
) G_GNUC_PRINTF(2, 3);

static gint64
n(
	Fixture     *fx,
	const gchar *format,
	...
){
	g_autofree gchar *sql = NULL;
	g_autofree gchar *text = NULL;
	va_list ap;

	va_start(ap, format);
	sql = g_strdup_vprintf(format, ap);
	va_end(ap);
	text = axis_test_db_query(fx->s.t->db, sql);
	return text != NULL ? g_ascii_strtoll(text, NULL, 10) : 0;
}

static void
x(
	Fixture     *fx,
	const gchar *format,
	...
) G_GNUC_PRINTF(2, 3);

static void
x(
	Fixture     *fx,
	const gchar *format,
	...
){
	g_autofree gchar *sql = NULL;
	va_list ap;

	va_start(ap, format);
	sql = g_strdup_vprintf(format, ap);
	va_end(ap);
	axis_test_db_exec(fx->s.t->db, sql);
}

static void
person(
	Fixture         *fx,
	gint64           id,
	AxisBooksPerson *who
){
	memset(who, 0, sizeof(*who));
	who->id = id;
	who->admin = id == fx->admin;
	who->may = id == fx->admin || id == fx->reader;
	who->name = id == fx->admin ? "root" : id == fx->reader ? "reader" : id == fx->viewer ? "viewer" : "asker";
}

static void
set(
	Fixture     *fx,
	const gchar *key,
	const gchar *value
){
	g_autoptr(GError) error = NULL;

	g_assert_true(axis_settings_set(fx->s.settings, key, value, &error));
	g_assert_no_error(error);
}

static void
tune(
	Fixture  *fx,
	void    (*before_ending)(gpointer data),
	gboolean  commit_lost,
	gboolean  fail_arrival
){
	AxisBooksMailTuning tuning;

	memset(&tuning, 0, sizeof(tuning));
	tuning.first = LOOPBACK;
	tuning.answer_ms = 2000;
	tuning.end_ms = 2000;
	tuning.before_ending = before_ending;
	tuning.before_ending_data = fx;
	tuning.commit_lost = commit_lost;
	tuning.fail_arrival = fail_arrival;
	axis_books_mail_set_tuning(fx->s.books, &tuning);
}

/* A book, stored by SQL: nobody is asked for it. */
static gint64
add_book(
	Fixture     *fx,
	const gchar *title
){
	g_autofree gchar *id = axis_test_sources_q(&fx->s, "WITH a AS (INSERT INTO meta_book_author (name) VALUES "
		"('Ann Example') RETURNING id), t AS (INSERT INTO meta_title (kind, title, provider, provider_id, "
		"detail_fetched_at) VALUES ('book', '%s', 'openlibrary', 'OL%uW', now()) RETURNING id), c AS (INSERT INTO "
		"meta_book_credit (title_id, position, author_id, role) SELECT t.id, 0, a.id, 'author' FROM t, a) INSERT INTO "
		"book (title_id, profile_id, root_id) SELECT t.id, (SELECT min(id) FROM book_profile), %" G_GINT64_FORMAT
		" FROM t RETURNING id", title, 7000 + fx->counter++, fx->s.books_root);

	return g_ascii_strtoll(id, NULL, 10);
}

/* Writes @bytes as a book's file in the books folder, scans it, and links
 * it to @book as @format (with its SHA-256 when @hashed); its book_file. */
static gint64
file_book(
	Fixture     *fx,
	gint64       book,
	const gchar *rel,
	GBytes      *bytes,
	const gchar *format,
	gboolean     hashed,
	const gchar *came
){
	g_autofree gchar *path = g_build_filename(fx->s.disk, "books", rel, NULL);
	g_autofree gchar *dir = g_path_get_dirname(path);
	g_autofree gchar *sum = g_compute_checksum_for_bytes(G_CHECKSUM_SHA256, bytes);
	g_autofree gchar *quoted = hashed ? g_strdup_printf("'%s'", sum) : g_strdup("NULL");
	g_autoptr(GError) error = NULL;
	gint64 file;

	g_assert_cmpint(g_mkdir_with_parents(dir, 0755), ==, 0);
	g_assert_true(g_file_set_contents(path, g_bytes_get_data(bytes, NULL), (gssize)g_bytes_get_size(bytes), &error));
	axis_scan_result_free(axis_test_library_scan(fx->s.t, fx->s.books_root));
	file = n(fx, "SELECT id FROM library_file WHERE root_id = %" G_GINT64_FORMAT " AND rel_path = '%s'",
		fx->s.books_root, rel);
	g_assert_cmpint(file, >, 0);
	return n(fx, "INSERT INTO book_file (book_id, file_id, format, size_bytes, sha256, came, language) SELECT %"
		G_GINT64_FORMAT ", id, '%s', size, %s, '%s', 'en' FROM library_file WHERE id = %" G_GINT64_FORMAT
		" RETURNING id", book, format, quoted, came, file);
}

static gint64
add_user(
	Fixture     *fx,
	const gchar *name,
	const gchar *role,
	gboolean     in_hand
){
	return n(fx, "INSERT INTO app_user (username, password_hash, role, books_in_hand) VALUES ('%s', "
		"'$argon2id$made-up', '%s', %s) RETURNING id", name, role, in_hand ? "true" : "false");
}

/* A device of @user, approved by the administrator unless @wait. */
static gint64
device_of(
	Fixture     *fx,
	gint64       user,
	const gchar *name,
	const gchar *address,
	gboolean     approve
){
	AxisBooksPerson who;
	AxisBooksPerson admin;
	g_autoptr(GError) error = NULL;
	g_autofree gchar *refused = NULL;
	gint64 id = 0;

	person(fx, user, &who);
	g_assert_true(axis_books_device_add(fx->s.books, &who, name, address, &id, &refused, &error));
	g_assert_no_error(error);
	g_assert_null(refused);
	g_assert_cmpint(id, >, 0);
	if (approve && user != fx->admin) {
		gboolean found = FALSE;

		person(fx, fx->admin, &admin);
		g_assert_true(axis_books_device_decide(fx->s.books, &admin, id, "approve", &found, &refused, &error));
		g_assert_no_error(error);
		g_assert_true(found);
		g_assert_null(refused);
	}
	return id;
}

static void
fixture_setup(
	Fixture       *fx,
	gconstpointer  data
){
	memset(fx, 0, sizeof(*fx));
	axis_test_sources_setup(&fx->s);
	if (fx->s.t == NULL)
		return;
	axis_outbound_connect_set_testing(TRUE, fx->s.authority);
	fx->smtp = axis_test_smtp_new(AXIS_TEST_SMTP_STARTTLS, NULL, NULL);
	fx->admin = add_user(fx, "root", "admin", FALSE);
	fx->reader = add_user(fx, "reader", "user", TRUE);
	fx->viewer = add_user(fx, "viewer", "user", FALSE);
	fx->asker = add_user(fx, "asker", "requester", FALSE);
	set(fx, AXIS_BOOKS_SETTING_MAIL_WAY, "smtp");
	set(fx, AXIS_BOOKS_SETTING_SMTP_HOST, "localhost");
	{
		g_autofree gchar *port = g_strdup_printf("%u", axis_test_smtp_port(fx->smtp));

		set(fx, AXIS_BOOKS_SETTING_SMTP_PORT, port);
	}
	set(fx, AXIS_BOOKS_SETTING_SMTP_SECURITY, "starttls");
	set(fx, AXIS_BOOKS_SETTING_SMTP_USER, USER);
	set(fx, AXIS_BOOKS_SETTING_SMTP_PASSWORD, PASSWORD);
	set(fx, AXIS_BOOKS_SETTING_MAIL_FROM, FROM);
	set(fx, AXIS_BOOKS_SETTING_DEVICE_DOMAINS, "kindle.example");
	tune(fx, NULL, FALSE, FALSE);
	fx->epub = axis_test_sources_epub();
	fx->book = add_book(fx, "The Saltmere Ledger");
	fx->book_file = file_book(fx, fx->book, "Ann Example/The Saltmere Ledger/The Saltmere Ledger - Ann Example.epub",
		fx->epub, "epub", TRUE, "import");
	fx->device = device_of(fx, fx->reader, "Kitchen tablet", DEVICE, TRUE);
}

static void
fixture_teardown(
	Fixture       *fx,
	gconstpointer  data
){
	if (fx->s.t != NULL)
		axis_test_sources_stop_queue(&fx->s);
	axis_test_sources_teardown(&fx->s);
	axis_outbound_connect_set_testing(FALSE, NULL);
	axis_test_smtp_free(fx->smtp);
	if (fx->epub != NULL)
		g_bytes_unref(fx->epub);
}

AXIS_TEST_DB_CASES(Fixture, fx->s.t != NULL)

#define ADD_CASE(path, func) AXIS_TEST_ADD_DB_CASE(path, Fixture, NULL, func)

/* ── Pieces ─────────────────────────────────────────────────────── */

/* A send by hand: its id, or 0 with *@refused. */
static gint64
ask(
	Fixture      *fx,
	gint64        user,
	gint64        book,
	gint64        device,
	gboolean      again,
	gchar       **refused,
	gboolean     *confirm
){
	AxisBooksPerson who;
	AxisBooksAskAnswer answer;
	g_autoptr(GError) error = NULL;
	gint64 id;

	person(fx, user, &who);
	g_assert_true(axis_books_send_ask(fx->s.books, book, &who, device, again, &answer, &error));
	g_assert_no_error(error);
	id = answer.id;
	if (refused != NULL)
		*refused = g_strdup(answer.refused);
	if (confirm != NULL)
		*confirm = answer.confirm;
	axis_books_ask_answer_clear(&answer);
	return id;
}

static gchar *
state_of(
	Fixture *fx,
	gint64   send
){
	return q(fx, "SELECT state FROM book_send WHERE id = %" G_GINT64_FORMAT, send);
}

/* Waits for @send to reach @state. */
static void
wait_state(
	Fixture     *fx,
	gint64       send,
	const gchar *state
){
	g_autofree gchar *sql = g_strdup_printf("SELECT state FROM book_send WHERE id = %" G_GINT64_FORMAT, send);

	if (!axis_test_wait_query(fx->s.t->db, sql, state, WAIT)) {
		g_autofree gchar *now = state_of(fx, send);
		g_autofree gchar *why = q(fx, "SELECT reason FROM book_send WHERE id = %" G_GINT64_FORMAT, send);

		g_error("send %" G_GINT64_FORMAT " is %s (%s), not %s", send, now, why != NULL ? why : "-", state);
	}
}

/* Waits for @send's job to end. */
static void
wait_job_ended(
	Fixture *fx,
	gint64   send
){
	g_autofree gchar *sql = g_strdup_printf("SELECT count(*) FROM job WHERE dedupe_key = 'books.send:%" G_GINT64_FORMAT
		"' AND state IN ('queued', 'running')", send);

	g_assert_true(axis_test_wait_query(fx->s.t->db, sql, "0", WAIT));
}

/* The module's jobs, run by a queue of the test's, its back-off short. */
static void
start(Fixture *fx)
{
	const AxisModuleInfo *module = axis_books_get_module();
	g_autoptr(GError) error = NULL;
	guint i;

	fx->s.job_registry = axis_job_registry_new();
	for (i = 0; module->job_handlers[i].kind != NULL; i++)
		g_assert_true(axis_job_registry_add(fx->s.job_registry, &module->job_handlers[i], fx->s.books, &error));
	fx->s.queue = axis_job_queue_new(fx->s.t->pool, fx->s.job_registry);
	axis_job_queue_set_poll_interval(fx->s.queue, 50);
	axis_job_queue_set_backoff(fx->s.queue, 20, 60);
	g_assert_true(axis_job_queue_start(fx->s.queue, &error));
	g_assert_no_error(error);
}

/* ── Devices ────────────────────────────────────────────────────── */

/* Spec: An address made to add a recipient */
static void
test_address_form(
	Fixture       *fx,
	gconstpointer  data
){
	static const gchar *const refused[] = { "a@kindle.example@evil.example", "\"a\"@kindle.example",
		"a@kindle.example.", "a@kindle.example,b@evil.example", "a(c)@kindle.example", "a%b@kindle.example",
		"a@kindle.example\r\nRCPT TO:<b@evil.example>", "a@evil.kindle.example", "a@xn--kndle-9ya.example", NULL };
	AxisBooksPerson who;
	g_autoptr(GError) error = NULL;
	gchar *why = NULL;
	gint64 id = 0;
	guint i;

	person(fx, fx->reader, &who);
	for (i = 0; refused[i] != NULL; i++) {
		g_assert_true(axis_books_device_add(fx->s.books, &who, "Lamp", refused[i], &id, &why, &error));
		g_assert_no_error(error);
		if (why == NULL)
			g_error("taken: %s", refused[i]);
		g_assert_cmpint(id, ==, 0);
		g_clear_pointer(&why, g_free);
	}
	/* Written in lower case. */
	g_assert_true(axis_books_device_add(fx->s.books, &who, "Lamp", "Lamp-Reader@KINDLE.EXAMPLE", &id, &why, &error));
	g_assert_null(why);
	{
		g_autofree gchar *address = q(fx, "SELECT address FROM book_device WHERE id = %" G_GINT64_FORMAT, id);

		g_assert_cmpstr(address, ==, "lamp-reader@kindle.example");
	}
	/* The column's CHECK refuses a row altered to hold CR and LF. */
	{
		g_autoptr(GError) refused_row = NULL;
		g_autofree gchar *sql = g_strdup_printf("UPDATE book_device SET address = E'a@kindle.example\\r\\nRCPT TO:<b@evil"
			".example>' WHERE id = %" G_GINT64_FORMAT, id);

		g_assert_false(axis_db_pool_exec(fx->s.t->pool, sql, 0, NULL, NULL, &refused_row));
		g_assert_nonnull(refused_row);
	}
	/* books.mail_from is held to the rule too. */
	{
		g_autoptr(GError) bad = NULL;

		g_assert_false(axis_settings_set(fx->s.settings, AXIS_BOOKS_SETTING_MAIL_FROM, "a@example.com\r\nBcc: b@evil.example",
			&bad));
		g_assert_nonnull(bad);
	}
	/* An IP address as the mail server's name is refused when saved. */
	{
		g_autoptr(GError) bad = NULL;

		g_assert_false(axis_settings_set(fx->s.settings, AXIS_BOOKS_SETTING_SMTP_HOST, "192.0.2.7", &bad));
		g_assert_nonnull(bad);
	}
}

/* Spec: A device is renamed, never re-addressed */
static void
test_device_rename(
	Fixture       *fx,
	gconstpointer  data
){
	AxisBooksPerson who;
	AxisBooksPerson admin;
	g_autoptr(GError) error = NULL;
	g_autofree gchar *why = NULL;
	g_autofree gchar *name = NULL;
	g_autofree gchar *address = NULL;
	g_autofree gchar *label = NULL;
	gint64 send = ask(fx, fx->reader, fx->book, fx->device, FALSE, NULL, NULL);
	gint64 other = 0;
	gboolean found = FALSE;

	g_assert_cmpint(send, >, 0);
	person(fx, fx->reader, &who);
	person(fx, fx->admin, &admin);
	g_assert_true(axis_books_device_add(fx->s.books, &who, "Den tablet", "den@kindle.example", &other, &why, &error));
	g_assert_null(why);
	/* The new name is kept; the address and the state stay. */
	g_assert_true(axis_books_device_rename(fx->s.books, &who, fx->device, "  Bedroom reader ", &found, &why, &error));
	g_assert_true(found);
	g_assert_null(why);
	name = q(fx, "SELECT name FROM book_device WHERE id = %" G_GINT64_FORMAT, fx->device);
	address = q(fx, "SELECT address || ' ' || state FROM book_device WHERE id = %" G_GINT64_FORMAT, fx->device);
	g_assert_cmpstr(name, ==, "Bedroom reader");
	g_assert_cmpstr(address, ==, DEVICE " approved");
	/* The name kept on the past send is history. */
	label = q(fx, "SELECT device_label FROM book_send WHERE id = %" G_GINT64_FORMAT, send);
	g_assert_cmpstr(label, ==, "Kitchen tablet");
	/* The rule of a name: not empty, not one of the person's other devices (case ignored), its own may change case. */
	g_assert_true(axis_books_device_rename(fx->s.books, &who, fx->device, "   ", &found, &why, &error));
	g_assert_nonnull(why);
	g_clear_pointer(&why, g_free);
	g_assert_true(axis_books_device_rename(fx->s.books, &who, fx->device, "DEN TABLET", &found, &why, &error));
	g_assert_true(found);
	g_assert_nonnull(why);
	g_clear_pointer(&why, g_free);
	g_assert_true(axis_books_device_rename(fx->s.books, &who, fx->device, "BEDROOM READER", &found, &why, &error));
	g_assert_null(why);
	/* Another person's device is not found, and not changed. */
	g_assert_true(axis_books_device_rename(fx->s.books, &admin, fx->device, "Mine now", &found, &why, &error));
	g_assert_false(found);
	g_free(name);
	name = q(fx, "SELECT name FROM book_device WHERE id = %" G_GINT64_FORMAT, fx->device);
	g_assert_cmpstr(name, ==, "BEDROOM READER");
}

/* Spec: The address Axis sends from may be left empty */
static void
test_from_is_the_user(
	Fixture       *fx,
	gconstpointer  data
){
	g_autoptr(GBytes) received = NULL;
	g_autoptr(GPtrArray) commands = NULL;
	g_autofree gchar *from = NULL;
	gboolean from_user = FALSE;
	gint64 send;
	guint i;
	gboolean envelope = FALSE;

	set(fx, AXIS_BOOKS_SETTING_MAIL_FROM, "");
	from = axis_books_mail_from_address(fx->s.books, &from_user);
	g_assert_cmpstr(from, ==, USER);
	g_assert_true(from_user);
	send = ask(fx, fx->reader, fx->book, fx->device, FALSE, NULL, NULL);
	g_assert_cmpint(send, >, 0);
	start(fx);
	wait_state(fx, send, "sent");
	received = axis_test_smtp_last_data(fx->smtp);
	{
		g_autofree gchar *text = g_strndup(g_bytes_get_data(received, NULL), g_bytes_get_size(received));

		g_assert_nonnull(strstr(text, "From: " USER "\r\n"));
	}
	commands = axis_test_smtp_commands(fx->smtp);
	for (i = 0; i < commands->len; i++)
		envelope = envelope || strstr(g_ptr_array_index(commands, i), "MAIL FROM:<" USER ">") != NULL;
	g_assert_true(envelope);
	/* A user name that is no address leaves nothing to send from; a typed address wins over the user name. */
	set(fx, AXIS_BOOKS_SETTING_SMTP_USER, "relay-user");
	g_clear_pointer(&from, g_free);
	from = axis_books_mail_from_address(fx->s.books, &from_user);
	g_assert_null(from);
	{
		g_autofree gchar *problem = axis_books_mail_from_problem("smtp", "", "relay-user");

		g_assert_nonnull(problem);
		g_assert_nonnull(strstr(problem, "Fill in"));
	}
	g_assert_null(axis_books_mail_from_problem("off", "", "relay-user"));
	g_assert_null(axis_books_mail_from_problem("smtp", FROM, "relay-user"));
	set(fx, AXIS_BOOKS_SETTING_MAIL_FROM, "other-sender@example.com");
	from = axis_books_mail_from_address(fx->s.books, &from_user);
	g_assert_cmpstr(from, ==, "other-sender@example.com");
	g_assert_false(from_user);
}

/* Spec: The card says which file is sent */
static void
test_sent_words(
	Fixture       *fx,
	gconstpointer  data
){
	const struct { const gchar *format; const gchar *words; } cases[] = {
		{ "epub", "Sends the EPUB file, 0.6 MB" },
		{ "pdf", "Sends the PDF file, 0.6 MB" },
		{ "mobi", "Sends the EPUB copy that Axis made, 0.6 MB" },
		{ "azw", "Sends the EPUB copy that Axis made, 0.6 MB" },
		{ "azw3", "Sends the EPUB copy that Axis made, 0.6 MB" },
	};
	guint i;

	for (i = 0; i < G_N_ELEMENTS(cases); i++) {
		g_autofree gchar *words = axis_books_mail_sent_words(cases[i].format, 600000);

		g_assert_cmpstr(words, ==, cases[i].words);
	}
}

/* Spec: A device name with a bidirectional control */
static void
test_name_form(
	Fixture       *fx,
	gconstpointer  data
){
	AxisBooksPerson who;
	g_autoptr(GError) error = NULL;
	g_autofree gchar *why = NULL;
	g_autofree gchar *name = NULL;
	gint64 id = 0;

	person(fx, fx->reader, &who);
	g_assert_true(axis_books_device_add(fx->s.books, &who, "Den \xe2\x80\xae" "tablet", "den@kindle.example", &id, &why,
		&error));
	g_assert_null(why);
	name = q(fx, "SELECT name FROM book_device WHERE id = %" G_GINT64_FORMAT, id);
	g_assert_cmpstr(name, ==, "Den tablet");
	/* One that differs only in case. */
	g_assert_true(axis_books_device_add(fx->s.books, &who, "KITCHEN TABLET", "other@kindle.example", &id, &why, &error));
	g_assert_nonnull(why);
	g_assert_nonnull(strstr(why, "name"));
}

/* Spec: An address waits */
static void
test_waits_for_approval(
	Fixture       *fx,
	gconstpointer  data
){
	gint64 waiting = device_of(fx, fx->reader, "Hall reader", "hall@kindle.example", FALSE);
	AxisBooksSendOffer offer;
	AxisBooksPerson who;
	g_autoptr(GError) error = NULL;
	g_autoptr(GPtrArray) all = NULL;
	g_autofree gchar *refused = NULL;
	guint i;
	gboolean listed = FALSE;

	g_assert_cmpint(n(fx, "SELECT count(*) FROM book_device WHERE id = %" G_GINT64_FORMAT " AND state = 'waiting'",
		waiting), ==, 1);
	person(fx, fx->reader, &who);
	g_assert_true(axis_books_send_offer(fx->s.books, fx->book, &who, &offer, &error));
	for (i = 0; i < offer.devices->len; i++)
		g_assert_cmpint(((AxisBooksDevice *)g_ptr_array_index(offer.devices, i))->id, !=, waiting);
	g_assert_cmpuint(offer.waiting->len, ==, 1);
	axis_books_send_offer_clear(&offer);
	g_assert_cmpint(ask(fx, fx->reader, fx->book, waiting, FALSE, &refused, NULL), ==, 0);
	g_assert_nonnull(strstr(refused, "waits for an administrator"));
	g_assert_true(axis_books_devices_list(fx->s.books, 0, &all, &error));
	for (i = 0; i < all->len; i++)
		listed = listed || ((AxisBooksDevice *)g_ptr_array_index(all, i))->id == waiting;
	g_assert_true(listed);
	/* Waiting ones first. */
	g_assert_cmpstr(((AxisBooksDevice *)g_ptr_array_index(all, 0))->state, ==, "waiting");
}

/* Spec: Another domain */
static void
test_domain_refused(
	Fixture       *fx,
	gconstpointer  data
){
	AxisBooksPerson who;
	AxisBooksPerson admin;
	g_autoptr(GError) error = NULL;
	g_autofree gchar *why = NULL;
	gboolean found = FALSE;
	gint64 id = 0;

	person(fx, fx->reader, &who);
	g_assert_true(axis_books_device_add(fx->s.books, &who, "Lamp", "lamp@mail.example", &id, &why, &error));
	g_assert_nonnull(why);
	g_assert_nonnull(strstr(why, "kindle.example"));
	g_clear_pointer(&why, g_free);
	/* A device whose domain left the list cannot be approved. */
	id = device_of(fx, fx->reader, "Lamp", "lamp@kindle.example", FALSE);
	set(fx, AXIS_BOOKS_SETTING_DEVICE_DOMAINS, "kindle.example.net");
	person(fx, fx->admin, &admin);
	g_assert_true(axis_books_device_decide(fx->s.books, &admin, id, "approve", &found, &why, &error));
	g_assert_true(found);
	g_assert_nonnull(why);
	/* A domain is refused that is not of two labels at least. */
	{
		g_autoptr(GError) bad = NULL;

		g_assert_false(axis_settings_set(fx->s.settings, AXIS_BOOKS_SETTING_DEVICE_DOMAINS, "kindle", &bad));
		g_assert_nonnull(bad);
	}
}

/* Spec: An address that another person holds */
static void
test_shared_address(
	Fixture       *fx,
	gconstpointer  data
){
	g_autoptr(GPtrArray) all = NULL;
	g_autoptr(GError) error = NULL;
	gint64 shared = device_of(fx, fx->admin, "Family Kindle", DEVICE, TRUE);
	guint i;
	gboolean marked = FALSE;

	g_assert_true(axis_books_devices_list(fx->s.books, 0, &all, &error));
	for (i = 0; i < all->len; i++) {
		const AxisBooksDevice *d = g_ptr_array_index(all, i);

		if (d->id == shared)
			marked = g_strcmp0(d->also_of, "reader") == 0;
	}
	g_assert_true(marked);
	/* An administrator's own address is approved by that act. */
	g_assert_cmpint(n(fx, "SELECT count(*) FROM book_device WHERE id = %" G_GINT64_FORMAT " AND state = 'approved'"
		" AND decided_by = %" G_GINT64_FORMAT, shared, fx->admin), ==, 1);
}

/* Spec: Another person's device */
static void
test_own_only(
	Fixture       *fx,
	gconstpointer  data
){
	AxisBooksPerson admin;
	AxisBooksAskAnswer answer;
	g_autoptr(GError) error = NULL;
	gboolean found = TRUE;
	g_autofree gchar *refused = NULL;

	/* An administrator's post to the reader's device is one to no device. */
	person(fx, fx->admin, &admin);
	g_assert_true(axis_books_send_ask(fx->s.books, fx->book, &admin, fx->device, FALSE, &answer, &error));
	g_assert_true(answer.not_found);
	g_assert_cmpint(answer.id, ==, 0);
	axis_books_ask_answer_clear(&answer);
	g_assert_true(axis_books_wish_set(fx->s.books, fx->book, 0, &admin, fx->device, TRUE, &found, &refused, &error));
	g_assert_false(found);
	g_assert_true(axis_books_device_remove(fx->s.books, &admin, fx->device, &found, &error));
	g_assert_false(found);
	g_assert_cmpint(n(fx, "SELECT count(*) FROM book_send"), ==, 0);
	g_assert_cmpint(n(fx, "SELECT count(*) FROM book_device WHERE id = %" G_GINT64_FORMAT, fx->device), ==, 1);
	/* A user who may not, and a requester, keep no devices. */
	{
		AxisBooksPerson viewer;
		g_autofree gchar *why = NULL;
		gint64 id = 0;

		person(fx, fx->viewer, &viewer);
		g_assert_true(axis_books_device_add(fx->s.books, &viewer, "Lamp", "lamp@kindle.example", &id, &why, &error));
		g_assert_nonnull(why);
		g_assert_cmpint(id, ==, 0);
	}
}

/* Spec: An administrator's approval is recorded, and a send is then queued */
static void
test_approved_by_admin(
	Fixture       *fx,
	gconstpointer  data
){
	g_autofree gchar *who = q(fx, "SELECT decided_by_name FROM book_device WHERE id = %" G_GINT64_FORMAT, fx->device);
	gint64 send;

	g_assert_cmpstr(who, ==, "root");
	g_assert_cmpint(n(fx, "SELECT count(*) FROM book_device WHERE id = %" G_GINT64_FORMAT " AND decided_at IS NOT NULL",
		fx->device), ==, 1);
	send = ask(fx, fx->reader, fx->book, fx->device, FALSE, NULL, NULL);
	g_assert_cmpint(send, >, 0);
	g_assert_cmpint(n(fx, "SELECT count(*) FROM job WHERE kind = 'books.send' AND queue = 'books.mail'"
		" AND payload = '{\"send\": %" G_GINT64_FORMAT "}'::jsonb AND dedupe_key = 'books.send:%" G_GINT64_FORMAT "'"
		" AND max_attempts = 4", send, send), ==, 1);
	g_assert_cmpint(n(fx, "SELECT count(*) FROM book_send WHERE id = %" G_GINT64_FORMAT " AND state = 'queued'"
		" AND job_id IS NOT NULL", send), ==, 1);
}

/* Spec: An address revoked after a send was queued */
static void
test_revoked(
	Fixture       *fx,
	gconstpointer  data
){
	AxisBooksPerson admin;
	g_autoptr(GError) error = NULL;
	g_autofree gchar *refused = NULL;
	g_autofree gchar *reason = NULL;
	gboolean found = FALSE;
	gint64 send = ask(fx, fx->reader, fx->book, fx->device, FALSE, NULL, NULL);

	person(fx, fx->admin, &admin);
	g_assert_true(axis_books_device_decide(fx->s.books, &admin, fx->device, "revoke", &found, &refused, &error));
	g_assert_true(found);
	start(fx);
	wait_state(fx, send, "failed");
	reason = q(fx, "SELECT reason FROM book_send WHERE id = %" G_GINT64_FORMAT, send);
	g_assert_cmpstr(reason, ==, "device_revoked");
	g_assert_cmpuint(axis_test_smtp_sessions(fx->smtp), ==, 0);
}

/* Spec: An administrator made a user */
static void
test_demoted(
	Fixture       *fx,
	gconstpointer  data
){
	gint64 own = device_of(fx, fx->admin, "Desk reader", "desk@kindle.example", TRUE);
	g_autoptr(GError) error = NULL;
	AxisUser *user;

	/* (Another administrator, so that this one may be made a user.) */
	add_user(fx, "second", "admin", FALSE);

	user = axis_user_store_set_role(fx->s.t->pool, fx->admin, AXIS_USER_ROLE_USER, NULL, &error);
	g_assert_no_error(error);
	g_assert_nonnull(user);
	axis_user_free(user);
	g_assert_cmpint(n(fx, "SELECT count(*) FROM book_device WHERE id = %" G_GINT64_FORMAT " AND state = 'waiting'"
		" AND decided_at IS NULL", own), ==, 1);
	/* The reader's, which the administrator approved for them, stays. */
	g_assert_cmpint(n(fx, "SELECT count(*) FROM book_device WHERE id = %" G_GINT64_FORMAT " AND state = 'approved'",
		fx->device), ==, 1);
}

/* ── The schema ─────────────────────────────────────────────────── */

static void
refused_sql(
	Fixture     *fx,
	const gchar *sql
){
	g_autoptr(GError) error = NULL;

	if (axis_db_pool_exec(fx->s.t->pool, sql, 0, NULL, NULL, &error))
		g_error("taken: %s", sql);
}

/* Spec: The unique constraints and CHECKs of the migration */
static void
test_schema(
	Fixture       *fx,
	gconstpointer  data
){
	g_autofree gchar *send = NULL;
	gchar *sql = NULL;
	gint64 id;

	/* A second device of one person with the same address, or a name that
	 * differs only in case. */
	sql = g_strdup_printf("INSERT INTO book_device (user_id, name, address) VALUES (%" G_GINT64_FORMAT ", 'Other', '%s')",
		fx->reader, DEVICE);
	refused_sql(fx, sql);
	g_free(sql);
	sql = g_strdup_printf("INSERT INTO book_device (user_id, name, address) VALUES (%" G_GINT64_FORMAT ", 'KITCHEN "
		"TABLET', 'x@kindle.example')", fx->reader);
	refused_sql(fx, sql);
	g_free(sql);
	sql = g_strdup_printf("INSERT INTO book_device (user_id, name, address, state) VALUES (%" G_GINT64_FORMAT ", 'X', "
		"'x@kindle.example', 'odd')", fx->reader);
	refused_sql(fx, sql);
	g_free(sql);
	/* A send. */
	id = ask(fx, fx->reader, fx->book, fx->device, FALSE, NULL, NULL);
	g_assert_cmpint(id, >, 0);
	send = g_strdup_printf("%" G_GINT64_FORMAT, id);
	/* A second open send of the file to the address by the person. */
	sql = g_strdup_printf("INSERT INTO book_send (book_id, book_file_id, user_id, device_id, address_key, book_label,"
		" user_label, device_label, why) SELECT book_id, book_file_id, user_id, device_id, address_key, book_label,"
		" user_label, device_label, why FROM book_send WHERE id = %s", send);
	refused_sql(fx, sql);
	g_free(sql);
	/* A state outside the CHECK, a run's state without a lease, ending
	 * without ending_at, a code of 600 or 260, a key not of 32 bytes. */
	sql = g_strdup_printf("UPDATE book_send SET state = 'odd' WHERE id = %s", send);
	refused_sql(fx, sql);
	g_free(sql);
	sql = g_strdup_printf("UPDATE book_send SET state = 'preparing' WHERE id = %s", send);
	refused_sql(fx, sql);
	g_free(sql);
	sql = g_strdup_printf("UPDATE book_send SET state = 'ending', lease = gen_random_uuid() WHERE id = %s", send);
	refused_sql(fx, sql);
	g_free(sql);
	sql = g_strdup_printf("UPDATE book_send SET server_code = 600 WHERE id = %s", send);
	refused_sql(fx, sql);
	g_free(sql);
	sql = g_strdup_printf("UPDATE book_send SET server_code = 260 WHERE id = %s", send);
	refused_sql(fx, sql);
	g_free(sql);
	sql = g_strdup_printf("UPDATE book_send SET address_key = '\\x00' WHERE id = %s", send);
	refused_sql(fx, sql);
	g_free(sql);
	sql = g_strdup_printf("UPDATE book_send SET state = 'sent' WHERE id = %s", send);
	refused_sql(fx, sql);
	g_free(sql);
	/* A failed send with ending_at, and a queued one after the end not begun,
	 * are taken; tries past 10 too. */
	x(fx, "UPDATE book_send SET state = 'failed', ending_at = now(), ended_at = now(), tries = 11 WHERE id = %s", send);
	x(fx, "UPDATE book_send SET state = 'queued', ending_at = NULL, ended_at = NULL WHERE id = %s", send);
	/* A second wish of one person, device and book; a wish of nothing or of
	 * both. */
	x(fx, "INSERT INTO book_send_wish (user_id, device_id, book_id) VALUES (%" G_GINT64_FORMAT ", %" G_GINT64_FORMAT
		", %" G_GINT64_FORMAT ")", fx->reader, fx->device, fx->book);
	sql = g_strdup_printf("INSERT INTO book_send_wish (user_id, device_id, book_id) VALUES (%" G_GINT64_FORMAT ", %"
		G_GINT64_FORMAT ", %" G_GINT64_FORMAT ")", fx->reader, fx->device, fx->book);
	refused_sql(fx, sql);
	g_free(sql);
	sql = g_strdup_printf("INSERT INTO book_send_wish (user_id, device_id) VALUES (%" G_GINT64_FORMAT ", %"
		G_GINT64_FORMAT ")", fx->reader, fx->device);
	refused_sql(fx, sql);
	g_free(sql);
	/* A wish naming another person's device is refused at once. */
	sql = g_strdup_printf("INSERT INTO book_send_wish (user_id, device_id, book_id) VALUES (%" G_GINT64_FORMAT ", %"
		G_GINT64_FORMAT ", %" G_GINT64_FORMAT ")", fx->admin, fx->device, fx->book);
	refused_sql(fx, sql);
	g_free(sql);
	/* A send whose device is another person's is refused at the commit. */
	sql = g_strdup_printf("UPDATE book_send SET user_id = %" G_GINT64_FORMAT " WHERE id = %s", fx->admin, send);
	refused_sql(fx, sql);
	g_free(sql);
	/* Removing the person leaves no device number on the send. */
	x(fx, "DELETE FROM app_user WHERE id = %" G_GINT64_FORMAT, fx->reader);
	g_assert_cmpint(n(fx, "SELECT count(*) FROM book_send WHERE id = %s AND user_id IS NULL AND device_id IS NULL",
		send), ==, 1);
}

/* ── The sends ──────────────────────────────────────────────────── */

/* Spec: Taken by the server */
static void
test_accepted(
	Fixture       *fx,
	gconstpointer  data
){
	g_autoptr(GBytes) received = NULL;
	g_autofree gchar *events = NULL;
	gint64 send = ask(fx, fx->reader, fx->book, fx->device, FALSE, NULL, NULL);

	g_assert_cmpint(send, >, 0);
	start(fx);
	wait_state(fx, send, "sent");
	g_assert_cmpint(n(fx, "SELECT count(*) FROM book_send WHERE id = %" G_GINT64_FORMAT " AND server_code = 250"
		" AND ended_at IS NOT NULL AND ending_at IS NOT NULL AND hash_checked AND tries = 1 AND copy_bytes = %"
		G_GSIZE_FORMAT, send, g_bytes_get_size(fx->epub)), ==, 1);
	g_assert_cmpuint(axis_test_smtp_ends(fx->smtp), ==, 1);
	received = axis_test_smtp_last_data(fx->smtp);
	g_assert_nonnull(received);
	/* The history names neither the person nor the device. */
	events = q(fx, "SELECT string_agg(kind || ':' || text || ':' || coalesce(by_user, '-'), '|') FROM book_event"
		" WHERE book_id = %" G_GINT64_FORMAT " AND kind LIKE 'sen%%'", fx->book);
	g_assert_cmpstr(events, ==, "sent_to_device:A copy was sent to a Kindle by mail.:-");
	g_assert_null(strstr(events, "Kitchen"));
	g_assert_null(strstr(events, "reader"));
	wait_job_ended(fx, send);
	g_assert_cmpint(n(fx, "SELECT count(*) FROM job WHERE dedupe_key = 'books.send:%" G_GINT64_FORMAT "' AND state ="
		" 'succeeded'", send), ==, 1);
}

/* Spec: The answer to the end of the message (through the send) */
static void
test_final_answer(
	Fixture       *fx,
	gconstpointer  data
){
	static const struct
	{
		const gchar *final;
		gboolean     silent;
		const gchar *state;
		const gchar *code;
	} cases[] = {
		{ "451 4.3.0 Try again later\r\n", FALSE, "failed", "451" },
		{ "554 5.6.0 Message refused\r\n", FALSE, "failed", "554" },
		{ "354 more\r\n", FALSE, "not_known", "354" },
		{ "600 odd\r\n", FALSE, "not_known", NULL },
		{ NULL, TRUE, "not_known", NULL }
	};
	guint i;

	start(fx);
	for (i = 0; i < G_N_ELEMENTS(cases); i++) {
		AxisTestSmtpScript script;
		g_autofree gchar *code = NULL;
		gint64 send;

		memset(&script, 0, sizeof(script));
		script.final = cases[i].final;
		script.final_silent = cases[i].silent;
		axis_test_smtp_set_script(fx->smtp, &script);
		axis_test_smtp_reset(fx->smtp);
		send = ask(fx, fx->reader, fx->book, fx->device, TRUE, NULL, NULL);
		g_assert_cmpint(send, >, 0);
		wait_state(fx, send, cases[i].state);
		code = q(fx, "SELECT server_code FROM book_send WHERE id = %" G_GINT64_FORMAT, send);
		g_assert_cmpstr(code, ==, cases[i].code);
		wait_job_ended(fx, send);
		/* Never tried again: one session, one end of data. */
		g_assert_true(axis_test_smtp_wait_sessions(fx->smtp, 1, WAIT));
		g_assert_cmpuint(axis_test_smtp_sessions(fx->smtp), ==, 1);
		g_assert_cmpuint(axis_test_smtp_ends(fx->smtp), ==, 1);
		g_assert_cmpint(n(fx, "SELECT tries FROM book_send WHERE id = %" G_GINT64_FORMAT, send), ==, 1);
	}
}

/* Spec: A 4xx before the end of the message, tried again on the back-off,
 * then failed */
static void
test_temporary(
	Fixture       *fx,
	gconstpointer  data
){
	AxisTestSmtpScript script;
	g_autofree gchar *reason = NULL;
	gint64 send;

	memset(&script, 0, sizeof(script));
	script.rcpt = "450 4.2.1 Mailbox busy\r\n";
	axis_test_smtp_set_script(fx->smtp, &script);
	send = ask(fx, fx->reader, fx->book, fx->device, FALSE, NULL, NULL);
	start(fx);
	wait_state(fx, send, "failed");
	reason = q(fx, "SELECT reason FROM book_send WHERE id = %" G_GINT64_FORMAT, send);
	g_assert_cmpstr(reason, ==, "temporary");
	/* The job's four attempts, four sessions, no end of data. */
	g_assert_cmpint(n(fx, "SELECT tries FROM book_send WHERE id = %" G_GINT64_FORMAT, send), ==, 4);
	g_assert_cmpuint(axis_test_smtp_sessions(fx->smtp), ==, 4);
	g_assert_cmpuint(axis_test_smtp_ends(fx->smtp), ==, 0);
}

/* Spec: A sign-in refused makes one notice that names the mail server; a
 * check that passes ends it */
static void
test_notice_mail_server(
	Fixture       *fx,
	gconstpointer  data
){
	AxisTestSmtpScript script;
	g_autoptr(GPtrArray) items = g_ptr_array_new_with_free_func((GDestroyNotify)axis_attention_item_free);
	g_autoptr(GError) error = NULL;
	AxisBooksServerCheck check;
	g_autofree gchar *reason = NULL;
	gint64 send;

	memset(&script, 0, sizeof(script));
	script.auth = "534 5.7.9 Application-specific password required\r\n";
	axis_test_smtp_set_script(fx->smtp, &script);
	send = ask(fx, fx->reader, fx->book, fx->device, FALSE, NULL, NULL);
	start(fx);
	wait_state(fx, send, "failed");
	reason = q(fx, "SELECT reason || ' ' || server_code || ' ' || server_status || ' ' || coalesce(server_text, '-')"
		" FROM book_send WHERE id = %" G_GINT64_FORMAT, send);
	/* Both codes, and no text of an answer to AUTH. */
	g_assert_cmpstr(reason, ==, "auth_refused 534 5.7.9 -");
	g_assert_cmpint(n(fx, "SELECT tries FROM book_send WHERE id = %" G_GINT64_FORMAT, send), ==, 1);
	g_assert_true(axis_books_mail_notice(fx->s.books, items, &error));
	g_assert_cmpuint(items->len, ==, 1);
	{
		const AxisAttentionItem *item = g_ptr_array_index(items, 0);

		g_assert_cmpstr(item->kind, ==, "books.mail");
		g_assert_nonnull(strstr(item->text, "localhost"));
		g_assert_cmpstr(item->href, ==, AXIS_BOOKS_SENDING_PATH);
		g_assert_null(strstr(item->text, PASSWORD));
	}
	/* Check the server passes: the notice ends. */
	axis_test_smtp_set_script(fx->smtp, NULL);
	g_assert_true(axis_books_mail_check_server(fx->s.books, &check, &error));
	g_assert_true(check.ran);
	g_assert_true(check.passed);
	g_assert_true(check.signed_in);
	g_assert_cmpstr(check.tls_version, !=, NULL);
	g_assert_true(check.size_listed);
	axis_books_server_check_clear(&check);
	g_ptr_array_set_size(items, 0);
	g_assert_true(axis_books_mail_notice(fx->s.books, items, &error));
	g_assert_cmpuint(items->len, ==, 0);
	/* Within a minute, a second check does not run, and sends nothing. */
	g_assert_true(axis_books_mail_check_server(fx->s.books, &check, &error));
	g_assert_false(check.ran);
	axis_books_server_check_clear(&check);
	/* A check sends no message. */
	g_assert_cmpuint(axis_test_smtp_ends(fx->smtp), ==, 0);
}

/* Spec: A person's failed, not-known or not-sent send makes no notice */
static void
test_no_notice_for_a_person(
	Fixture       *fx,
	gconstpointer  data
){
	AxisTestSmtpScript script;
	g_autoptr(GPtrArray) items = g_ptr_array_new_with_free_func((GDestroyNotify)axis_attention_item_free);
	g_autoptr(GError) error = NULL;
	gint64 send;

	memset(&script, 0, sizeof(script));
	script.final = "554 5.6.0 Message refused\r\n";
	axis_test_smtp_set_script(fx->smtp, &script);
	send = ask(fx, fx->reader, fx->book, fx->device, FALSE, NULL, NULL);
	start(fx);
	wait_state(fx, send, "failed");
	g_assert_true(axis_books_mail_notice(fx->s.books, items, &error));
	g_assert_cmpuint(items->len, ==, 0);
}

/* Spec: The limits of the last 24 hours */
typedef struct
{
	Fixture *fx;
	gint64   book;
	gint64   id;
} Racer;

static gpointer
race_ask(gpointer data)
{
	Racer *racer = data;

	racer->id = ask(racer->fx, racer->fx->reader, racer->book, racer->fx->device, TRUE, NULL, NULL);
	return NULL;
}

static void
test_per_person_day(
	Fixture       *fx,
	gconstpointer  data
){
	Racer racers[40];
	GThread *threads[40];
	guint made = 0;
	guint i;
	g_autofree gchar *refused = NULL;

	/* Every send counts, open or not, but for one that failed or was not
	 * sent: so the open-send index is passed by a send left final. */
	set(fx, AXIS_BOOKS_SETTING_SENDS_PERSON, "5");
	for (i = 0; i < G_N_ELEMENTS(racers); i++) {
		racers[i].fx = fx;
		racers[i].book = fx->book;
		racers[i].id = 0;
	}
	/* Each send is made final at once, so that the next is not "on its
	 * way already": the count alone holds them back. */
	for (i = 0; i < G_N_ELEMENTS(racers); i++) {
		threads[i] = g_thread_new("ask", race_ask, &racers[i]);
		g_thread_join(threads[i]);
		if (racers[i].id > 0) {
			made++;
			x(fx, "UPDATE book_send SET state = 'sent', lease = gen_random_uuid(), ending_at = now(), ended_at = now()"
				" WHERE id = %" G_GINT64_FORMAT, racers[i].id);
		}
	}
	g_assert_cmpuint(made, ==, 5);
	g_assert_cmpint(ask(fx, fx->reader, fx->book, fx->device, TRUE, &refused, NULL), ==, 0);
	g_assert_nonnull(strstr(refused, "reached the limit"));
	/* A failed one does not count. */
	x(fx, "UPDATE book_send SET state = 'failed' WHERE id = (SELECT max(id) FROM book_send)");
	g_assert_cmpint(ask(fx, fx->reader, fx->book, fx->device, TRUE, NULL, NULL), >, 0);
}

/* Spec: books.sends_per_day, of any person */
static void
test_per_installation_day(
	Fixture       *fx,
	gconstpointer  data
){
	gint64 own = device_of(fx, fx->admin, "Desk reader", "desk@kindle.example", TRUE);
	g_autofree gchar *refused = NULL;
	gint64 first;

	set(fx, AXIS_BOOKS_SETTING_SENDS_DAY, "1");
	first = ask(fx, fx->reader, fx->book, fx->device, FALSE, NULL, NULL);
	g_assert_cmpint(first, >, 0);
	/* Another person's send is past the installation's limit. */
	g_assert_cmpint(ask(fx, fx->admin, fx->book, own, FALSE, &refused, NULL), ==, 0);
	g_assert_nonnull(strstr(refused, "installation's limit"));
}

/* Spec: Too large */
static void
test_limits_before_send(
	Fixture       *fx,
	gconstpointer  data
){
	AxisBooksSendOffer offer;
	AxisBooksPerson who;
	g_autoptr(GError) error = NULL;
	g_autofree gchar *refused = NULL;

	/* The SIZE last seen is smaller than the message the book would make. */
	x(fx, "UPDATE book_mail_status SET size_seen = 2000, size_seen_at = now() WHERE id = 1");
	person(fx, fx->reader, &who);
	g_assert_true(axis_books_send_offer(fx->s.books, fx->book, &who, &offer, &error));
	g_assert_nonnull(offer.why_not);
	g_assert_nonnull(strstr(offer.why_not, "the mail server said it takes"));
	axis_books_send_offer_clear(&offer);
	g_assert_cmpint(ask(fx, fx->reader, fx->book, fx->device, FALSE, &refused, NULL), ==, 0);
	g_assert_nonnull(strstr(refused, "larger than the 2000 bytes that the mail server said it takes"));
	/* The setting's limit, when no SIZE was seen. */
	x(fx, "UPDATE book_mail_status SET size_seen = NULL, size_seen_at = NULL WHERE id = 1");
	set(fx, AXIS_BOOKS_SETTING_MAIL_MAX, "1000000");
	x(fx, "UPDATE book_file SET size_bytes = 900000 WHERE id = %" G_GINT64_FORMAT, fx->book_file);
	g_clear_pointer(&refused, g_free);
	g_assert_cmpint(ask(fx, fx->reader, fx->book, fx->device, FALSE, &refused, NULL), ==, 0);
	g_assert_nonnull(strstr(refused, "larger than the mail server takes"));
	set(fx, AXIS_BOOKS_SETTING_MAIL_MAX, "25000000");
	/* Amazon's 50 MB, by the recorded size, before anything is read. */
	x(fx, "UPDATE book_file SET size_bytes = 60000000 WHERE id = %" G_GINT64_FORMAT, fx->book_file);
	g_clear_pointer(&refused, g_free);
	g_assert_cmpint(ask(fx, fx->reader, fx->book, fx->device, FALSE, &refused, NULL), ==, 0);
	g_assert_nonnull(strstr(refused, "50 MB"));
}

/* Spec: Many posts at once make no more sends than the limit */
static void
test_posts_at_once(
	Fixture       *fx,
	gconstpointer  data
){
	Racer racers[36];
	GThread *threads[36];
	gint64 books[6];
	guint made = 0;
	guint i;

	/* Six books, six posts of each, all at once, with a limit of four: four
	 * sends, one of a book at most. */
	set(fx, AXIS_BOOKS_SETTING_SENDS_PERSON, "4");
	for (i = 0; i < G_N_ELEMENTS(books); i++) {
		g_autofree gchar *title = g_strdup_printf("Copper Lanterns %u", i);
		g_autofree gchar *rel = g_strdup_printf("Ann Example/%s/%s - Ann Example.epub", title, title);

		books[i] = add_book(fx, title);
		file_book(fx, books[i], rel, fx->epub, "epub", TRUE, "import");
	}
	for (i = 0; i < G_N_ELEMENTS(racers); i++) {
		racers[i].fx = fx;
		racers[i].book = books[i % G_N_ELEMENTS(books)];
		racers[i].id = 0;
	}
	for (i = 0; i < G_N_ELEMENTS(racers); i++)
		threads[i] = g_thread_new("ask", race_ask, &racers[i]);
	for (i = 0; i < G_N_ELEMENTS(racers); i++) {
		g_thread_join(threads[i]);
		made += racers[i].id > 0;
	}
	g_assert_cmpuint(made, ==, 4);
	g_assert_cmpint(n(fx, "SELECT count(*) FROM book_send"), ==, 4);
	g_assert_cmpint(n(fx, "SELECT count(DISTINCT book_id) FROM book_send"), ==, 4);
}

/* Spec: A second send of one book to one device within 24 hours asks to
 * confirm */
static void
test_again(
	Fixture       *fx,
	gconstpointer  data
){
	gboolean confirm = FALSE;
	gint64 first = ask(fx, fx->reader, fx->book, fx->device, FALSE, NULL, NULL);
	g_autofree gchar *refused = NULL;

	x(fx, "UPDATE book_send SET state = 'sent', lease = gen_random_uuid(), ending_at = now(), ended_at = now()"
		" WHERE id = %" G_GINT64_FORMAT, first);
	g_assert_cmpint(ask(fx, fx->reader, fx->book, fx->device, FALSE, &refused, &confirm), ==, 0);
	g_assert_true(confirm);
	g_assert_cmpint(ask(fx, fx->reader, fx->book, fx->device, TRUE, NULL, NULL), >, 0);
	/* A device removed and added again with the same address is the same
	 * address. */
	x(fx, "UPDATE book_send SET state = 'sent', lease = gen_random_uuid(), ending_at = now(), ended_at = now()"
		" WHERE state = 'queued'");
	{
		AxisBooksPerson who;
		g_autoptr(GError) error = NULL;
		gboolean found = FALSE;
		gint64 again;

		person(fx, fx->reader, &who);
		g_assert_true(axis_books_device_remove(fx->s.books, &who, fx->device, &found, &error));
		g_assert_true(found);
		again = device_of(fx, fx->reader, "Kitchen tablet", DEVICE, TRUE);
		confirm = FALSE;
		g_assert_cmpint(ask(fx, fx->reader, fx->book, again, FALSE, NULL, &confirm), ==, 0);
		g_assert_true(confirm);
	}
	/* Two persons who hold one address each send on their own. */
	{
		gint64 shared = device_of(fx, fx->admin, "Family Kindle", DEVICE, TRUE);

		confirm = TRUE;
		g_assert_cmpint(ask(fx, fx->admin, fx->book, shared, FALSE, NULL, &confirm), >, 0);
		g_assert_false(confirm);
	}
}

/* Spec: The file changed after it was filed, and a file with no SHA-256 */
static void
test_hash_check(
	Fixture       *fx,
	gconstpointer  data
){
	g_autofree gchar *reason = NULL;
	g_autofree gchar *sum = g_compute_checksum_for_bytes(G_CHECKSUM_SHA256, fx->epub);
	g_autofree gchar *recorded = NULL;
	gint64 send;

	/* Another SHA-256 recorded: not sent. */
	x(fx, "UPDATE book_file SET sha256 = repeat('a', 64) WHERE id = %" G_GINT64_FORMAT, fx->book_file);
	send = ask(fx, fx->reader, fx->book, fx->device, FALSE, NULL, NULL);
	start(fx);
	wait_state(fx, send, "failed");
	reason = q(fx, "SELECT reason FROM book_send WHERE id = %" G_GINT64_FORMAT, send);
	g_assert_cmpstr(reason, ==, "file_changed");
	g_assert_cmpuint(axis_test_smtp_sessions(fx->smtp), ==, 0);
	/* None recorded: sent, said, and recorded. */
	x(fx, "UPDATE book_file SET sha256 = NULL WHERE id = %" G_GINT64_FORMAT, fx->book_file);
	send = ask(fx, fx->reader, fx->book, fx->device, TRUE, NULL, NULL);
	wait_state(fx, send, "sent");
	g_assert_cmpint(n(fx, "SELECT count(*) FROM book_send WHERE id = %" G_GINT64_FORMAT " AND NOT hash_checked", send),
		==, 1);
	recorded = q(fx, "SELECT sha256 FROM book_file WHERE id = %" G_GINT64_FORMAT, fx->book_file);
	g_assert_cmpstr(recorded, ==, sum);
	/* The filed file is the same, byte for byte. */
	{
		g_autofree gchar *path = g_build_filename(fx->s.disk, "books", "Ann Example", "The Saltmere Ledger",
			"The Saltmere Ledger - Ann Example.epub", NULL);
		g_autofree gchar *bytes = NULL;
		gsize length = 0;
		g_autofree gchar *after = NULL;

		g_assert_true(g_file_get_contents(path, &bytes, &length, NULL));
		after = g_compute_checksum_for_data(G_CHECKSUM_SHA256, (const guchar *)bytes, length);
		g_assert_cmpstr(after, ==, sum);
	}
}

/* Spec: A PDF is sent as it is; a KEPUB is not sent; a MOBI only as its
 * EPUB copy */
static void
test_pdf_as_it_is(
	Fixture       *fx,
	gconstpointer  data
){
	g_autoptr(GBytes) pdf = g_bytes_new_static("%PDF-1.4\nmade-up pages\n%%EOF\n", 30);
	g_autoptr(GBytes) received = NULL;
	g_autofree gchar *refused = NULL;
	gint64 lanterns = add_book(fx, "Copper Lanterns");
	gint64 kepub = add_book(fx, "The Gull Road");
	gint64 mobi = add_book(fx, "The Tidewater Clock");
	gint64 send;

	file_book(fx, lanterns, "Ann Example/Copper Lanterns/Copper Lanterns - Ann Example.pdf", pdf, "pdf", TRUE, "import");
	file_book(fx, kepub, "Ann Example/The Gull Road/The Gull Road - Ann Example.kepub.epub", fx->epub, "kepub", TRUE,
		"import");
	file_book(fx, mobi, "Ann Example/The Tidewater Clock/The Tidewater Clock - Ann Example.mobi", pdf, "mobi", TRUE,
		"import");
	send = ask(fx, fx->reader, lanterns, fx->device, FALSE, NULL, NULL);
	start(fx);
	wait_state(fx, send, "sent");
	received = axis_test_smtp_last_data(fx->smtp);
	{
		g_autofree gchar *text = g_strndup(g_bytes_get_data(received, NULL), g_bytes_get_size(received));

		g_assert_nonnull(strstr(text, "Content-Type: application/pdf\r\n"));
		g_assert_nonnull(strstr(text, "filename=\"Copper Lanterns - Ann Example.pdf\""));
		g_assert_null(strstr(text, "onvert"));
	}
	g_assert_cmpint(ask(fx, fx->reader, kepub, fx->device, FALSE, &refused, NULL), ==, 0);
	g_assert_nonnull(strstr(refused, "KEPUB"));
	g_clear_pointer(&refused, g_free);
	g_assert_cmpint(ask(fx, fx->reader, mobi, fx->device, FALSE, &refused, NULL), ==, 0);
	g_assert_nonnull(strstr(refused, "EPUB copy is not ready"));
}

/* Spec: Sending off */
static void
test_mail_off(
	Fixture       *fx,
	gconstpointer  data
){
	AxisBooksSendOffer offer;
	AxisBooksPerson who;
	g_autoptr(GError) error = NULL;
	g_autofree gchar *refused = NULL;
	g_autofree gchar *reason = NULL;
	gint64 arriving = add_book(fx, "Copper Lanterns");
	gint64 file;
	gint64 send;
	gboolean found = FALSE;

	/* A wish while sending is on, then sending turned off. */
	person(fx, fx->reader, &who);
	g_assert_true(axis_books_wish_set(fx->s.books, arriving, 0, &who, fx->device, TRUE, &found, &refused, &error));
	g_assert_true(found);
	g_assert_null(refused);
	set(fx, AXIS_BOOKS_SETTING_MAIL_WAY, "off");
	g_assert_true(axis_books_send_offer(fx->s.books, fx->book, &who, &offer, &error));
	g_assert_false(offer.on);
	g_assert_nonnull(offer.why_not);
	axis_books_send_offer_clear(&offer);
	g_assert_cmpint(ask(fx, fx->reader, fx->book, fx->device, FALSE, &refused, NULL), ==, 0);
	g_assert_nonnull(strstr(refused, "sending books is off"));
	/* The book arrives: its send is not sent, with the reason. */
	{
		AxisDbConn *conn = axis_db_pool_acquire(fx->s.t->pool, &error);

		g_assert_nonnull(conn);
		g_assert_true(axis_db_conn_begin(conn, &error));
		file = file_book(fx, arriving, "Ann Example/Copper Lanterns/Copper Lanterns - Ann Example.epub", fx->epub, "epub",
			TRUE, "import");
		axis_books_mail_arrived_in(fx->s.books, conn, arriving, file);
		g_assert_true(axis_db_conn_commit(conn, &error));
		axis_db_pool_release(fx->s.t->pool, conn);
	}
	send = n(fx, "SELECT id FROM book_send WHERE book_id = %" G_GINT64_FORMAT, arriving);
	g_assert_cmpint(send, >, 0);
	start(fx);
	wait_state(fx, send, "not_sent");
	reason = q(fx, "SELECT reason FROM book_send WHERE id = %" G_GINT64_FORMAT, send);
	g_assert_cmpstr(reason, ==, "mail_off");
	g_assert_cmpuint(axis_test_smtp_sessions(fx->smtp), ==, 0);
}

/* ── When it arrives ────────────────────────────────────────────── */

static gint64
arrive(
	Fixture     *fx,
	gint64       book,
	const gchar *rel,
	const gchar *came
){
	g_autoptr(GError) error = NULL;
	AxisDbConn *conn = axis_db_pool_acquire(fx->s.t->pool, &error);
	gint64 file;

	g_assert_nonnull(conn);
	file = file_book(fx, book, rel, fx->epub, "epub", TRUE, came);
	g_assert_true(axis_db_conn_begin(conn, &error));
	if (strcmp(came, "import") == 0)
		axis_books_mail_arrived_in(fx->s.books, conn, book, file);
	g_assert_true(axis_db_conn_commit(conn, &error));
	axis_db_pool_release(fx->s.t->pool, conn);
	return file;
}

/* Spec: Sent when it arrives */
static void
test_send_when_it_arrives(
	Fixture       *fx,
	gconstpointer  data
){
	AxisBooksPerson who;
	g_autoptr(GError) error = NULL;
	g_autofree gchar *refused = NULL;
	gint64 book = add_book(fx, "Copper Lanterns");
	gint64 send;
	gboolean found = FALSE;

	person(fx, fx->reader, &who);
	g_assert_true(axis_books_wish_set(fx->s.books, book, 0, &who, fx->device, TRUE, &found, &refused, &error));
	g_assert_true(found);
	g_assert_null(refused);
	/* A wish of a book that has a file is refused. */
	g_assert_true(axis_books_wish_set(fx->s.books, fx->book, 0, &who, fx->device, TRUE, &found, &refused, &error));
	g_assert_nonnull(refused);
	arrive(fx, book, "Ann Example/Copper Lanterns/Copper Lanterns - Ann Example.epub", "import");
	g_assert_cmpint(n(fx, "SELECT count(*) FROM book_send WHERE book_id = %" G_GINT64_FORMAT " AND why = 'arrived'",
		book), ==, 1);
	g_assert_cmpint(n(fx, "SELECT count(*) FROM book_send_wish WHERE book_id = %" G_GINT64_FORMAT, book), ==, 0);
	send = n(fx, "SELECT id FROM book_send WHERE book_id = %" G_GINT64_FORMAT, book);
	start(fx);
	wait_state(fx, send, "sent");
}

/* Spec: Off by default */
static void
test_send_when_it_arrives_off(
	Fixture       *fx,
	gconstpointer  data
){
	gint64 book = add_book(fx, "Copper Lanterns");

	arrive(fx, book, "Ann Example/Copper Lanterns/Copper Lanterns - Ann Example.epub", "import");
	g_assert_cmpint(n(fx, "SELECT count(*) FROM book_send"), ==, 0);
}

/* Spec: A file linked by identification or by hand fulfils no wish */
static void
test_arrival_only_import(
	Fixture       *fx,
	gconstpointer  data
){
	AxisBooksPerson who;
	g_autoptr(GError) error = NULL;
	g_autofree gchar *refused = NULL;
	gint64 book = add_book(fx, "Copper Lanterns");
	gboolean found = FALSE;

	person(fx, fx->reader, &who);
	g_assert_true(axis_books_wish_set(fx->s.books, book, 0, &who, fx->device, TRUE, &found, &refused, &error));
	arrive(fx, book, "Ann Example/Copper Lanterns/Copper Lanterns - Ann Example.epub", "identification");
	g_assert_cmpint(n(fx, "SELECT count(*) FROM book_send"), ==, 0);
	/* And books.send-check makes none for it either. */
	{
		AxisBooksSendCheckReport report;

		g_assert_true(axis_books_send_check(fx->s.books, &report, &error));
		g_assert_cmpuint(report.made, ==, 0);
	}
}

/* Spec: An arrival never fails its import */
static void
test_arrival_never_fails_import(
	Fixture       *fx,
	gconstpointer  data
){
	AxisBooksPerson who;
	g_autoptr(GError) error = NULL;
	g_autofree gchar *refused = NULL;
	AxisBooksSendCheckReport report;
	gint64 book = add_book(fx, "Copper Lanterns");
	gint64 file;
	gboolean found = FALSE;

	person(fx, fx->reader, &who);
	g_assert_true(axis_books_wish_set(fx->s.books, book, 0, &who, fx->device, TRUE, &found, &refused, &error));
	/* The sends' statements fail after the savepoint: the file is recorded,
	 * the wish kept. */
	tune(fx, NULL, FALSE, TRUE);
	file = arrive(fx, book, "Ann Example/Copper Lanterns/Copper Lanterns - Ann Example.epub", "import");
	g_assert_cmpint(n(fx, "SELECT count(*) FROM book_file WHERE id = %" G_GINT64_FORMAT, file), ==, 1);
	g_assert_cmpint(n(fx, "SELECT count(*) FROM book_send"), ==, 0);
	g_assert_cmpint(n(fx, "SELECT count(*) FROM book_send_wish WHERE book_id = %" G_GINT64_FORMAT, book), ==, 1);
	/* books.send-check makes the send. */
	tune(fx, NULL, FALSE, FALSE);
	g_assert_true(axis_books_send_check(fx->s.books, &report, &error));
	g_assert_no_error(error);
	g_assert_cmpuint(report.made, ==, 1);
	g_assert_cmpint(n(fx, "SELECT count(*) FROM book_send WHERE book_file_id = %" G_GINT64_FORMAT " AND why = 'arrived'",
		file), ==, 1);
	/* A second check makes no second send. */
	g_assert_true(axis_books_send_check(fx->s.books, &report, &error));
	g_assert_cmpuint(report.made, ==, 0);
	/* Two wishes of one person naming one device make one send. */
	{
		gint64 other = add_book(fx, "The Gull Road");
		gint64 follow = n(fx, "INSERT INTO book_follow (kind, author_id, name, mode, profile_id, root_id) SELECT 'author',"
			" (SELECT min(id) FROM meta_book_author), 'Ann Example', 'new', (SELECT min(id) FROM book_profile), %"
			G_GINT64_FORMAT " RETURNING id", fx->s.books_root);

		x(fx, "UPDATE book SET follow_id = %" G_GINT64_FORMAT " WHERE id = %" G_GINT64_FORMAT, follow, other);
		g_assert_true(axis_books_wish_set(fx->s.books, other, 0, &who, fx->device, TRUE, &found, &refused, &error));
		g_assert_true(axis_books_wish_set(fx->s.books, 0, follow, &who, fx->device, TRUE, &found, &refused, &error));
		g_assert_cmpint(n(fx, "SELECT count(*) FROM book_send_wish WHERE user_id = %" G_GINT64_FORMAT, fx->reader), ==, 2);
		arrive(fx, other, "Ann Example/The Gull Road/The Gull Road - Ann Example.epub", "import");
		g_assert_cmpint(n(fx, "SELECT count(*) FROM book_send WHERE book_id = %" G_GINT64_FORMAT, other), ==, 1);
		/* The follow's wish stays for its next books. */
		g_assert_cmpint(n(fx, "SELECT count(*) FROM book_send_wish WHERE follow_id = %" G_GINT64_FORMAT, follow), ==, 1);
	}
}

/* Spec: Not sent when it arrived */
static void
test_arrival_not_sent(
	Fixture       *fx,
	gconstpointer  data
){
	AxisBooksPerson who;
	AxisBooksPerson admin;
	g_autoptr(GError) error = NULL;
	g_autoptr(GPtrArray) items = g_ptr_array_new_with_free_func((GDestroyNotify)axis_attention_item_free);
	g_autofree gchar *refused = NULL;
	g_autofree gchar *reason = NULL;
	gint64 book = add_book(fx, "Copper Lanterns");
	gint64 send;
	gboolean found = FALSE;

	person(fx, fx->reader, &who);
	person(fx, fx->admin, &admin);
	g_assert_true(axis_books_wish_set(fx->s.books, book, 0, &who, fx->device, TRUE, &found, &refused, &error));
	g_assert_true(axis_books_device_decide(fx->s.books, &admin, fx->device, "revoke", &found, &refused, &error));
	arrive(fx, book, "Ann Example/Copper Lanterns/Copper Lanterns - Ann Example.epub", "import");
	send = n(fx, "SELECT id FROM book_send WHERE book_id = %" G_GINT64_FORMAT, book);
	start(fx);
	wait_state(fx, send, "not_sent");
	reason = q(fx, "SELECT reason FROM book_send WHERE id = %" G_GINT64_FORMAT, send);
	g_assert_cmpstr(reason, ==, "device_revoked");
	g_assert_cmpuint(axis_test_smtp_sessions(fx->smtp), ==, 0);
	g_assert_cmpint(n(fx, "SELECT count(*) FROM book_event WHERE book_id = %" G_GINT64_FORMAT " AND kind = "
		"'send_not_made'", book), ==, 1);
	g_assert_true(axis_books_mail_notice(fx->s.books, items, &error));
	g_assert_cmpuint(items->len, ==, 0);
}

/* ── The state table ────────────────────────────────────────────── */

/* Spec: A send left behind */
static void
test_left_behind(
	Fixture       *fx,
	gconstpointer  data
){
	AxisBooksSendCheckReport report;
	g_autoptr(GError) error = NULL;
	gint64 ending = ask(fx, fx->reader, fx->book, fx->device, FALSE, NULL, NULL);
	gint64 preparing;
	gint64 cancelled;
	g_autofree gchar *a = NULL;
	g_autofree gchar *b = NULL;
	g_autofree gchar *c = NULL;

	/* Jobs that ended without their sends. */
	x(fx, "DELETE FROM job WHERE kind = 'books.send'");
	x(fx, "UPDATE book_send SET state = 'ending', lease = gen_random_uuid(), ending_at = now() WHERE id = %"
		G_GINT64_FORMAT, ending);
	preparing = add_book(fx, "Copper Lanterns");
	file_book(fx, preparing, "Ann Example/Copper Lanterns/Copper Lanterns - Ann Example.epub", fx->epub, "epub", TRUE,
		"import");
	preparing = ask(fx, fx->reader, preparing, fx->device, FALSE, NULL, NULL);
	x(fx, "DELETE FROM job WHERE kind = 'books.send'");
	x(fx, "UPDATE book_send SET state = 'preparing', lease = gen_random_uuid() WHERE id = %" G_GINT64_FORMAT, preparing);
	cancelled = add_book(fx, "The Gull Road");
	file_book(fx, cancelled, "Ann Example/The Gull Road/The Gull Road - Ann Example.epub", fx->epub, "epub", TRUE,
		"import");
	cancelled = ask(fx, fx->reader, cancelled, fx->device, FALSE, NULL, NULL);
	x(fx, "UPDATE job SET state = 'cancelled', finished_at = now() WHERE dedupe_key = 'books.send:%" G_GINT64_FORMAT "'",
		cancelled);
	g_assert_true(axis_books_send_check(fx->s.books, &report, &error));
	g_assert_no_error(error);
	g_assert_cmpuint(report.ended, ==, 3);
	a = q(fx, "SELECT state || ' ' || reason FROM book_send WHERE id = %" G_GINT64_FORMAT, ending);
	b = q(fx, "SELECT state || ' ' || reason FROM book_send WHERE id = %" G_GINT64_FORMAT, preparing);
	c = q(fx, "SELECT state || ' ' || reason FROM book_send WHERE id = %" G_GINT64_FORMAT, cancelled);
	g_assert_cmpstr(a, ==, "not_known interrupted");
	g_assert_cmpstr(b, ==, "failed interrupted");
	g_assert_cmpstr(c, ==, "failed cancelled");
}

/* Spec: A restart while the end is being sent, and in sending */
static void
test_restart_in_each_state(
	Fixture       *fx,
	gconstpointer  data
){
	gint64 ending = ask(fx, fx->reader, fx->book, fx->device, FALSE, NULL, NULL);
	gint64 sending;
	g_autofree gchar *a = NULL;

	/* In `ending`, as a killed daemon left it: the next run records not
	 * known, and sends nothing. */
	x(fx, "UPDATE book_send SET state = 'ending', lease = gen_random_uuid(), ending_at = now() WHERE id = %"
		G_GINT64_FORMAT, ending);
	start(fx);
	wait_state(fx, ending, "not_known");
	a = q(fx, "SELECT reason FROM book_send WHERE id = %" G_GINT64_FORMAT, ending);
	g_assert_cmpstr(a, ==, "interrupted");
	g_assert_cmpuint(axis_test_smtp_sessions(fx->smtp), ==, 0);
	/* In `sending`: the next run sends the message again from its start, in a
	 * new session, once. */
	sending = add_book(fx, "Copper Lanterns");
	file_book(fx, sending, "Ann Example/Copper Lanterns/Copper Lanterns - Ann Example.epub", fx->epub, "epub", TRUE,
		"import");
	axis_test_sources_stop_queue(&fx->s);
	sending = ask(fx, fx->reader, sending, fx->device, FALSE, NULL, NULL);
	x(fx, "UPDATE book_send SET state = 'sending', lease = gen_random_uuid() WHERE id = %" G_GINT64_FORMAT, sending);
	start(fx);
	wait_state(fx, sending, "sent");
	g_assert_cmpuint(axis_test_smtp_ends(fx->smtp), ==, 1);
}

/* Spec: The end not begun */
static void
test_end_not_begun(
	Fixture       *fx,
	gconstpointer  data
){
	g_autofree gchar *after = NULL;
	gint64 send = ask(fx, fx->reader, fx->book, fx->device, FALSE, NULL, NULL);
	g_autofree gchar *tokens = NULL;

	tune(fx, NULL, TRUE, FALSE);
	start(fx);
	/* Every try's commit "is lost": back to queued each time, then failed on
	 * the last attempt, with no end of data at all. */
	wait_state(fx, send, "failed");
	after = q(fx, "SELECT reason || ' ' || (ending_at IS NULL) FROM book_send WHERE id = %" G_GINT64_FORMAT, send);
	g_assert_cmpstr(after, ==, "end_not_begun true");
	g_assert_cmpuint(axis_test_smtp_ends(fx->smtp), ==, 0);
	g_assert_cmpuint(axis_test_smtp_sessions(fx->smtp), ==, 4);
	/* One Message-ID for every try (each session got the message's data). */
	{
		g_autoptr(GBytes) data_bytes = axis_test_smtp_last_data(fx->smtp);
		g_autofree gchar *token = q(fx, "SELECT message_token FROM book_send WHERE id = %" G_GINT64_FORMAT, send);
		g_autofree gchar *text = data_bytes != NULL ? g_strndup(g_bytes_get_data(data_bytes, NULL),
			g_bytes_get_size(data_bytes)) : g_strdup("");
		g_autofree gchar *id = g_strdup_printf("Message-ID: <%s@example.com>", token);
		g_autofree gchar *all = axis_test_smtp_everything(fx->smtp);
		guint count = 0;
		const gchar *p;

		g_assert_nonnull(strstr(text, id));
		for (p = all; (p = strstr(p, id)) != NULL; p++)
			count++;
		g_assert_cmpuint(count, ==, 4);
	}
	(void)tokens;
}

static void
revoke_now(gpointer data)
{
	Fixture *fx = data;
	g_autoptr(GError) error = NULL;

	/* (On the job's thread: through the pool, not the test's own
	 * connection.) */
	g_assert_true(axis_db_pool_exec(fx->s.t->pool, "UPDATE book_device SET state = 'revoked', decided_at = now()"
		" WHERE name = 'Kitchen tablet'", 0, NULL, NULL, &error));
}

/* Spec: A device revoked while the message is written */
static void
test_revoked_during_session(
	Fixture       *fx,
	gconstpointer  data
){
	g_autofree gchar *after = NULL;
	gint64 send = ask(fx, fx->reader, fx->book, fx->device, FALSE, NULL, NULL);

	tune(fx, revoke_now, FALSE, FALSE);
	start(fx);
	wait_state(fx, send, "failed");
	after = q(fx, "SELECT reason || ' ' || (ending_at IS NULL) FROM book_send WHERE id = %" G_GINT64_FORMAT, send);
	g_assert_cmpstr(after, ==, "device_revoked true");
	/* The stand-in got the message, never its end. */
	g_assert_true(axis_test_smtp_wait_sessions(fx->smtp, 1, WAIT));
	g_assert_cmpuint(axis_test_smtp_ends(fx->smtp), ==, 0);
}

/* Spec: A Cancel while the end is answered */
static void
test_stop_while_ending(
	Fixture       *fx,
	gconstpointer  data
){
	AxisTestSmtpScript script;
	g_autoptr(GError) error = NULL;
	AxisJobCancelOutcome outcome;
	gint64 send = ask(fx, fx->reader, fx->book, fx->device, FALSE, NULL, NULL);
	gint64 job = n(fx, "SELECT job_id FROM book_send WHERE id = %" G_GINT64_FORMAT, send);

	memset(&script, 0, sizeof(script));
	script.final_hold = TRUE;
	axis_test_smtp_set_script(fx->smtp, &script);
	start(fx);
	g_assert_true(axis_test_smtp_wait_held(fx->smtp, WAIT));
	wait_state(fx, send, "ending");
	g_assert_true(axis_job_queue_cancel(fx->s.queue, job, &outcome, &error));
	g_assert_no_error(error);
	/* The run waits for the answer on its own: a 250 makes it sent. */
	axis_test_pump_for(300);
	axis_test_smtp_release(fx->smtp);
	wait_state(fx, send, "sent");
	g_assert_cmpuint(axis_test_smtp_ends(fx->smtp), ==, 1);
}

/* Spec: A Cancel before the end */
static void
test_cancel_before_ending(
	Fixture       *fx,
	gconstpointer  data
){
	g_autoptr(GError) error = NULL;
	AxisJobCancelOutcome outcome;
	g_autofree gchar *after = NULL;
	gint64 send = ask(fx, fx->reader, fx->book, fx->device, FALSE, NULL, NULL);
	gint64 job = n(fx, "SELECT job_id FROM book_send WHERE id = %" G_GINT64_FORMAT, send);
	AxisBooksSendCheckReport report;

	/* A Cancel of a job that no run holds ends the job; books.send-check ends
	 * the send, and a new one can be made at once. */
	start(fx);
	axis_test_sources_stop_queue(&fx->s);
	x(fx, "UPDATE book_send SET state = 'queued' WHERE id = %" G_GINT64_FORMAT " AND state = 'queued'", send);
	g_assert_true(axis_test_wait_query(fx->s.t->db, "SELECT 1", "1", WAIT));
	{
		AxisDbConn *conn = axis_db_pool_acquire(fx->s.t->pool, &error);

		g_assert_nonnull(conn);
		if (n(fx, "SELECT count(*) FROM job WHERE id = %" G_GINT64_FORMAT " AND state = 'queued'", job) == 1)
			g_assert_true(axis_job_cancel(conn, job, &outcome, &error));
		axis_db_pool_release(fx->s.t->pool, conn);
	}
	if (n(fx, "SELECT count(*) FROM book_send WHERE id = %" G_GINT64_FORMAT " AND state = 'queued'", send) == 1) {
		g_assert_true(axis_books_send_check(fx->s.books, &report, &error));
		after = q(fx, "SELECT state || ' ' || reason FROM book_send WHERE id = %" G_GINT64_FORMAT, send);
		g_assert_cmpstr(after, ==, "failed cancelled");
		g_assert_cmpint(ask(fx, fx->reader, fx->book, fx->device, TRUE, NULL, NULL), >, 0);
	}
}

/* Spec: Two sends queued together run one after the other */
static void
test_one_at_a_time(
	Fixture       *fx,
	gconstpointer  data
){
	AxisTestSmtpScript script;
	gint64 other = add_book(fx, "Copper Lanterns");
	gint64 first;
	gint64 second;

	file_book(fx, other, "Ann Example/Copper Lanterns/Copper Lanterns - Ann Example.epub", fx->epub, "epub", TRUE,
		"import");
	memset(&script, 0, sizeof(script));
	script.final_hold = TRUE;
	axis_test_smtp_set_script(fx->smtp, &script);
	first = ask(fx, fx->reader, fx->book, fx->device, FALSE, NULL, NULL);
	second = ask(fx, fx->reader, other, fx->device, FALSE, NULL, NULL);
	start(fx);
	g_assert_true(axis_test_smtp_wait_held(fx->smtp, WAIT));
	/* While one waits for its answer, the other is not begun. */
	axis_test_pump_for(500);
	g_assert_cmpuint(axis_test_smtp_sessions(fx->smtp), ==, 1);
	axis_test_smtp_set_script(fx->smtp, NULL);
	axis_test_smtp_release(fx->smtp);
	wait_state(fx, first, "sent");
	wait_state(fx, second, "sent");
	g_assert_cmpuint(axis_test_smtp_sessions(fx->smtp), ==, 2);
	/* (And the kind is not a remote one: only the daemon claims it.) */
	g_assert_cmpint(n(fx, "SELECT count(*) FROM job WHERE kind = 'books.send' AND queue <> 'books.mail'"), ==, 0);
}

/* Spec: Removed during a send */
static void
test_removed_during_send(
	Fixture       *fx,
	gconstpointer  data
){
	g_autofree gchar *after = NULL;
	gint64 send = ask(fx, fx->reader, fx->book, fx->device, FALSE, NULL, NULL);

	/* The device removed while it is queued: the send fails, kept with its
	 * names. */
	x(fx, "DELETE FROM book_device WHERE id = %" G_GINT64_FORMAT, fx->device);
	start(fx);
	wait_state(fx, send, "failed");
	after = q(fx, "SELECT reason || ' ' || device_label || ' ' || book_label FROM book_send WHERE id = %"
		G_GINT64_FORMAT, send);
	g_assert_cmpstr(after, ==, "device_removed Kitchen tablet The Saltmere Ledger by Ann Example");
}

/* Spec: The password, nowhere */
static void
test_secrets_nowhere(
	Fixture       *fx,
	gconstpointer  data
){
	AxisTestSmtpScript script;
	g_autofree gchar *b64 = g_base64_encode((const guchar *)PASSWORD, strlen(PASSWORD));
	g_autofree gchar *rows = NULL;
	gint64 send;

	axis_test_log_reset();
	memset(&script, 0, sizeof(script));
	script.rcpt = "550 5.1.1 no such user " PASSWORD "\r\n";
	axis_test_smtp_set_script(fx->smtp, &script);
	send = ask(fx, fx->reader, fx->book, fx->device, FALSE, NULL, NULL);
	start(fx);
	wait_state(fx, send, "failed");
	rows = q(fx, "SELECT concat((SELECT string_agg(b::text, '') FROM book_send b), (SELECT string_agg(j::text, '')"
		" FROM job j), (SELECT string_agg(e::text, '') FROM book_event e), (SELECT string_agg(s::text, '')"
		" FROM book_mail_status s))");
	g_assert_null(strstr(rows, PASSWORD));
	g_assert_null(strstr(rows, b64));
	{
		static const GLogLevelFlags levels[] = { G_LOG_LEVEL_CRITICAL, G_LOG_LEVEL_WARNING, G_LOG_LEVEL_MESSAGE,
			G_LOG_LEVEL_INFO, G_LOG_LEVEL_DEBUG };
		g_autofree gchar *plain = g_strdup_printf("*%s*", PASSWORD);
		g_autofree gchar *coded = g_strdup_printf("*%s*", b64);
		guint i;

		for (i = 0; i < G_N_ELEMENTS(levels); i++) {
			g_assert_cmpuint(axis_test_log_count(levels[i], plain), ==, 0);
			g_assert_cmpuint(axis_test_log_count(levels[i], coded), ==, 0);
		}
	}
}

/* ── The review's findings ──────────────────────────────────────── */

/* Whether @text holds a part of @secret of %AXIS_MAIL_SECRET_PART bytes. */
static gboolean
holds_part(
	const gchar *text,
	const gchar *secret
){
	gsize n = strlen(secret);
	gsize i;

	for (i = 0; text != NULL && i + AXIS_MAIL_SECRET_PART <= n; i++) {
		g_autofree gchar *window = g_strndup(secret + i, AXIS_MAIL_SECRET_PART);

		if (strstr(text, window) != NULL)
			return TRUE;
	}
	return FALSE;
}

/* Spec: The password blanked out before the cut (in book_send.server_text) */
static void
test_secret_across_the_cut(
	Fixture       *fx,
	gconstpointer  data
){
	AxisTestSmtpScript script;
	g_autofree gchar *letters = g_strnfill(193, 'a');
	g_autofree gchar *mail = g_strdup_printf("550 5.1.0 %s%s rejected\r\n", letters, PASSWORD);
	g_autofree gchar *text = NULL;
	g_autofree gchar *rows = NULL;
	gint64 send;

	axis_test_log_reset();
	memset(&script, 0, sizeof(script));
	script.mail = mail;
	axis_test_smtp_set_script(fx->smtp, &script);
	send = ask(fx, fx->reader, fx->book, fx->device, FALSE, NULL, NULL);
	start(fx);
	wait_state(fx, send, "failed");
	text = q(fx, "SELECT server_text FROM book_send WHERE id = %" G_GINT64_FORMAT, send);
	g_assert_nonnull(text);
	g_assert_true(g_str_has_prefix(text, letters));
	g_assert_false(holds_part(text, PASSWORD));
	/* Blanked before the cut: not even the 7 bytes that the cut leaves. */
	g_assert_cmpstr(text + strlen(letters), ==, "*** rej");
	/* Nor anywhere else that the send writes, nor in a log line. */
	rows = q(fx, "SELECT concat((SELECT string_agg(b::text, '') FROM book_send b), (SELECT string_agg(j::text, '')"
		" FROM job j), (SELECT string_agg(e::text, '') FROM book_event e), (SELECT string_agg(s::text, '')"
		" FROM book_mail_status s))");
	g_assert_false(holds_part(rows, PASSWORD));
	{
		static const GLogLevelFlags levels[] = { G_LOG_LEVEL_CRITICAL, G_LOG_LEVEL_WARNING, G_LOG_LEVEL_MESSAGE,
			G_LOG_LEVEL_INFO, G_LOG_LEVEL_DEBUG };
		gsize i;

		for (i = 0; i + AXIS_MAIL_SECRET_PART <= strlen(PASSWORD); i++) {
			g_autofree gchar *window = g_strndup(PASSWORD + i, AXIS_MAIL_SECRET_PART);
			g_autofree gchar *pattern = g_strdup_printf("*%s*", window);
			guint k;

			for (k = 0; k < G_N_ELEMENTS(levels); k++)
				g_assert_cmpuint(axis_test_log_count(levels[k], pattern), ==, 0);
		}
	}
}

/* Spec: A followed author's book is not mailed again after the history's
 * clean-up removed its send */
static void
test_follow_after_retention(
	Fixture       *fx,
	gconstpointer  data
){
	AxisBooksPerson who;
	g_autoptr(GError) error = NULL;
	g_autofree gchar *refused = NULL;
	g_autoptr(AxisHistory) history = axis_history_new(NULL);
	AxisHistoryKeep keep;
	AxisHistoryReport pruned;
	AxisBooksSendCheckReport report;
	gint64 follow = n(fx, "INSERT INTO book_follow (kind, author_id, name, mode, profile_id, root_id) SELECT 'author',"
		" (SELECT min(id) FROM meta_book_author), 'Ann Example', 'new', (SELECT min(id) FROM book_profile), %"
		G_GINT64_FORMAT " RETURNING id", fx->s.books_root);
	gint64 book = add_book(fx, "The Gull Road");
	gint64 file;
	gint64 first;
	gboolean found = FALSE;

	x(fx, "UPDATE book SET follow_id = %" G_GINT64_FORMAT " WHERE id = %" G_GINT64_FORMAT, follow, book);
	person(fx, fx->reader, &who);
	g_assert_true(axis_books_wish_set(fx->s.books, 0, follow, &who, fx->device, TRUE, &found, &refused, &error));
	g_assert_true(found);
	g_assert_null(refused);
	x(fx, "UPDATE book_send_wish SET created_at = now() - interval '500 days'");
	file = arrive(fx, book, "Ann Example/The Gull Road/The Gull Road - Ann Example.epub", "import");
	first = n(fx, "SELECT id FROM book_send WHERE book_file_id = %" G_GINT64_FORMAT, file);
	g_assert_cmpint(first, >, 0);
	start(fx);
	wait_state(fx, first, "sent");
	wait_job_ended(fx, first);
	/* (The check that the module's start queued makes sends too: over before
	 * the test counts what its own checks make.) */
	g_assert_true(axis_test_wait_query(fx->s.t->db, "SELECT count(*) FROM job WHERE kind = 'books.send-check'"
		" AND state IN ('queued', 'running')", "0", WAIT));
	g_assert_cmpuint(axis_test_smtp_ends(fx->smtp), ==, 1);
	/* A year and more later, as the book was filed and sent then: the
	 * history's clean-up removes the final send (365 days by default). */
	x(fx, "UPDATE book_file SET linked_at = now() - interval '400 days' WHERE id = %" G_GINT64_FORMAT, file);
	x(fx, "UPDATE book_send SET created_at = now() - interval '400 days', ended_at = now() - interval '400 days',"
		" ending_at = now() - interval '400 days', started_at = now() - interval '400 days' WHERE id = %"
		G_GINT64_FORMAT, first);
	axis_history_read_keep(history, &keep);
	g_assert_true(axis_history_prune(history, fx->s.t->pool, &keep, NULL, &pruned, &error));
	g_assert_no_error(error);
	g_assert_cmpint(n(fx, "SELECT count(*) FROM book_send WHERE id = %" G_GINT64_FORMAT, first), ==, 0);
	/* The hourly check makes nothing of it: the follow's wish never ends, and
	 * only a file of the last two days is made up for. */
	g_assert_true(axis_books_send_check(fx->s.books, &report, &error));
	g_assert_no_error(error);
	g_assert_cmpuint(report.made, ==, 0);
	g_assert_cmpint(n(fx, "SELECT count(*) FROM book_send WHERE book_file_id = %" G_GINT64_FORMAT, file), ==, 0);
	/* (The same file filed three days ago with no send: not made either; filed
	 * a day ago: made, as an import's savepoint that failed asks.) */
	x(fx, "UPDATE book_file SET linked_at = now() - interval '3 days' WHERE id = %" G_GINT64_FORMAT, file);
	g_assert_true(axis_books_send_check(fx->s.books, &report, &error));
	g_assert_cmpuint(report.made, ==, 0);
	x(fx, "UPDATE book_file SET linked_at = now() - interval '1 day' WHERE id = %" G_GINT64_FORMAT, file);
	g_assert_true(axis_books_send_check(fx->s.books, &report, &error));
	g_assert_cmpuint(report.made, ==, 1);
}

/* Spec: A SIZE seen once is named in the refusal, and forgotten after a day */
static void
test_size_seen_forgotten(
	Fixture       *fx,
	gconstpointer  data
){
	AxisBooksSendOffer offer;
	AxisBooksMailStatus status;
	AxisBooksPerson who;
	g_autoptr(GError) error = NULL;
	g_autofree gchar *refused = NULL;

	person(fx, fx->reader, &who);
	/* Seen an hour ago: the refusal says to use Check the server. */
	x(fx, "UPDATE book_mail_status SET size_seen = 2000, size_seen_at = now() - interval '1 hour' WHERE id = 1");
	g_assert_true(axis_books_send_offer(fx->s.books, fx->book, &who, &offer, &error));
	g_assert_nonnull(offer.why_not);
	g_assert_nonnull(strstr(offer.why_not, "Check the server"));
	g_assert_true(offer.limit_seen);
	axis_books_send_offer_clear(&offer);
	g_assert_cmpint(ask(fx, fx->reader, fx->book, fx->device, FALSE, &refused, NULL), ==, 0);
	g_assert_nonnull(strstr(refused, "said it takes when Axis last connected"));
	g_assert_nonnull(strstr(refused, "Check the server on Sending books"));
	g_assert_true(axis_books_mail_status(fx->s.books, &status, &error));
	g_assert_cmpint(status.size_seen, ==, 2000);
	axis_books_mail_status_clear(&status);
	/* Seen more than a day ago: forgotten, and the setting's limit holds. */
	x(fx, "UPDATE book_mail_status SET size_seen_at = now() - interval '25 hours' WHERE id = 1");
	g_assert_true(axis_books_send_offer(fx->s.books, fx->book, &who, &offer, &error));
	g_assert_null(offer.why_not);
	g_assert_false(offer.limit_seen);
	axis_books_send_offer_clear(&offer);
	g_assert_true(axis_books_mail_status(fx->s.books, &status, &error));
	g_assert_cmpint(status.size_seen, ==, -1);
	axis_books_mail_status_clear(&status);
	g_assert_cmpint(ask(fx, fx->reader, fx->book, fx->device, FALSE, NULL, NULL), >, 0);
	/* A session's SIZE is recorded with its time. */
	start(fx);
	g_assert_true(axis_test_wait_query(fx->s.t->db, "SELECT size_seen || ' ' || (size_seen_at > now() - interval"
		" '1 minute') FROM book_mail_status", "35000000 true", WAIT));
}

/* Spec: No wish "when it arrives" while sending is off; none for a follow
 * that does not exist */
static void
test_wish_refused(
	Fixture       *fx,
	gconstpointer  data
){
	AxisBooksPerson who;
	g_autoptr(GError) error = NULL;
	g_autofree gchar *refused = NULL;
	gint64 book = add_book(fx, "Copper Lanterns");
	gboolean found = FALSE;

	person(fx, fx->reader, &who);
	/* A follow that does not exist is not found, whoever's the device is. */
	g_assert_true(axis_books_wish_set(fx->s.books, 0, 999999, &who, fx->device, TRUE, &found, &refused, &error));
	g_assert_no_error(error);
	g_assert_false(found);
	g_assert_null(refused);
	g_assert_true(axis_books_wish_set(fx->s.books, 999999, 0, &who, fx->device, TRUE, &found, &refused, &error));
	g_assert_false(found);
	/* Sending off, or the server not set: refused, and no wish made. */
	set(fx, AXIS_BOOKS_SETTING_MAIL_WAY, "off");
	g_assert_true(axis_books_wish_set(fx->s.books, book, 0, &who, fx->device, TRUE, &found, &refused, &error));
	g_assert_true(found);
	g_assert_cmpstr(refused, ==, "Not chosen: sending books is off.");
	g_clear_pointer(&refused, g_free);
	set(fx, AXIS_BOOKS_SETTING_MAIL_WAY, "smtp");
	set(fx, AXIS_BOOKS_SETTING_SMTP_HOST, "");
	g_assert_true(axis_books_wish_set(fx->s.books, book, 0, &who, fx->device, TRUE, &found, &refused, &error));
	g_assert_cmpstr(refused, ==, "Not chosen: the mail server is not set up on Sending books.");
	g_clear_pointer(&refused, g_free);
	g_assert_cmpint(n(fx, "SELECT count(*) FROM book_send_wish"), ==, 0);
	/* A wish is still taken away while it is off. */
	set(fx, AXIS_BOOKS_SETTING_SMTP_HOST, "localhost");
	g_assert_true(axis_books_wish_set(fx->s.books, book, 0, &who, fx->device, TRUE, &found, &refused, &error));
	g_assert_null(refused);
	set(fx, AXIS_BOOKS_SETTING_MAIL_WAY, "off");
	g_assert_true(axis_books_wish_set(fx->s.books, book, 0, &who, fx->device, FALSE, &found, &refused, &error));
	g_assert_true(found);
	g_assert_null(refused);
	g_assert_cmpint(n(fx, "SELECT count(*) FROM book_send_wish"), ==, 0);
}

/* Spec: A drop in the middle of the message, and an answer before its end:
 * tried again, never not known, one end at the server */
static void
test_before_the_end(
	Fixture       *fx,
	gconstpointer  data
){
	guint round;

	start(fx);
	for (round = 0; round < 2; round++) {
		AxisTestSmtpScript script;
		g_autofree gchar *reason = NULL;
		gint64 send;

		memset(&script, 0, sizeof(script));
		if (round == 0)
			script.data_close_after = 20;
		else
			script.data_early = "250 2.0.0 early\r\n";
		script.misbehave_sessions = 1;
		axis_test_smtp_set_script(fx->smtp, &script);
		axis_test_smtp_reset(fx->smtp);
		send = ask(fx, fx->reader, fx->book, fx->device, TRUE, NULL, NULL);
		g_assert_cmpint(send, >, 0);
		wait_state(fx, send, "sent");
		wait_job_ended(fx, send);
		/* Two sessions: the first ended nothing, the second the message. */
		g_assert_true(axis_test_smtp_wait_sessions(fx->smtp, 2, WAIT));
		g_assert_cmpuint(axis_test_smtp_sessions(fx->smtp), ==, 2);
		g_assert_cmpuint(axis_test_smtp_ends(fx->smtp), ==, 1);
		g_assert_cmpint(n(fx, "SELECT tries FROM book_send WHERE id = %" G_GINT64_FORMAT, send), ==, 2);
		reason = q(fx, "SELECT coalesce(reason, '-') FROM book_send WHERE id = %" G_GINT64_FORMAT, send);
		g_assert_cmpstr(reason, ==, "-");
		g_assert_cmpint(n(fx, "SELECT count(*) FROM book_event WHERE kind = 'send_not_known'"), ==, 0);
	}
}

/* Spec: Check the server within the time a page waits */
static void
test_check_in_time(
	Fixture       *fx,
	gconstpointer  data
){
	AxisTestSmtpScript script;
	AxisBooksMailTuning tuning;
	AxisBooksServerCheck check;
	g_autoptr(GError) error = NULL;
	gint64 start_us;

	/* Each answer within its own time; all of them past the check's. */
	memset(&script, 0, sizeof(script));
	script.dribble = AXIS_TEST_SMTP_STEP_GREETING | AXIS_TEST_SMTP_STEP_EHLO;
	script.dribble_ms = 40;
	axis_test_smtp_set_script(fx->smtp, &script);
	memset(&tuning, 0, sizeof(tuning));
	tuning.first = LOOPBACK;
	tuning.answer_ms = 5000;
	tuning.check_ms = 2000;
	axis_books_mail_set_tuning(fx->s.books, &tuning);
	start_us = g_get_monotonic_time();
	g_assert_true(axis_books_mail_check_server(fx->s.books, &check, &error));
	g_assert_no_error(error);
	g_assert_true(check.ran);
	g_assert_false(check.passed);
	g_assert_cmpstr(check.problem, ==, "the mail server did not answer in time");
	g_assert_cmpint((g_get_monotonic_time() - start_us) / 1000, <, 3000);
	axis_books_server_check_clear(&check);
	/* Its own time, by default: 30 seconds. */
	g_assert_cmpuint(AXIS_BOOKS_CHECK_SERVER_MS, ==, 30000);
}

/* ── One press, several devices (books-send-to-several) ─────────── */

/* A send by hand to each of @devices: the number of sends made; the
 * answer in *@answer when it is given (cleared by the caller). */
static guint
ask_several(
	Fixture             *fx,
	gint64               user,
	const gint64        *devices,
	guint                n_devices,
	gboolean             again,
	gchar              **refused,
	AxisBooksAskAnswer  *answer
){
	AxisBooksPerson who;
	AxisBooksAskAnswer mine;
	AxisBooksAskAnswer *a = answer != NULL ? answer : &mine;
	g_autoptr(GError) error = NULL;
	guint made = 0;
	guint i;

	person(fx, user, &who);
	g_assert_true(axis_books_send_ask_several(fx->s.books, fx->book, &who, devices, n_devices, again, a, &error));
	g_assert_no_error(error);
	for (i = 0; a->devices != NULL && i < a->devices->len; i++)
		made += ((AxisBooksAskDevice *)g_ptr_array_index(a->devices, i))->send_id > 0;
	if (refused != NULL)
		*refused = g_strdup(a->refused);
	if (answer == NULL)
		axis_books_ask_answer_clear(&mine);
	return made;
}

/* How many of the commands the stand-in server received hold @text. */
static guint
commands_with(
	Fixture     *fx,
	const gchar *text
){
	g_autoptr(GPtrArray) commands = axis_test_smtp_commands(fx->smtp);
	guint seen = 0;
	guint i;

	for (i = 0; i < commands->len; i++)
		seen += strstr(g_ptr_array_index(commands, i), text) != NULL;
	return seen;
}

/* Spec: Two devices in one press */
static void
test_several_sent(
	Fixture       *fx,
	gconstpointer  data
){
	gint64 hall = device_of(fx, fx->reader, "Hall reader", "hall@kindle.example", TRUE);
	gint64 devices[2] = { fx->device, hall };
	AxisBooksAskAnswer answer;
	guint i;

	g_assert_cmpuint(ask_several(fx, fx->reader, devices, 2, FALSE, NULL, &answer), ==, 2);
	g_assert_null(answer.refused);
	g_assert_false(answer.confirm);
	/* One row and one job for each device, made in one transaction. */
	g_assert_cmpint(n(fx, "SELECT count(*) FROM book_send WHERE state = 'queued' AND why = 'by_hand' AND job_id IS NOT"
		" NULL AND user_id = %" G_GINT64_FORMAT, fx->reader), ==, 2);
	g_assert_cmpint(n(fx, "SELECT count(DISTINCT device_id) FROM book_send"), ==, 2);
	g_assert_cmpint(n(fx, "SELECT count(DISTINCT created_at) FROM book_send"), ==, 1);
	g_assert_cmpint(n(fx, "SELECT count(*) FROM job WHERE kind = 'books.send'"), ==, 2);
	start(fx);
	for (i = 0; i < answer.devices->len; i++)
		wait_state(fx, ((AxisBooksAskDevice *)g_ptr_array_index(answer.devices, i))->send_id, "sent");
	/* Two messages, each to its own address and to no other. */
	g_assert_cmpuint(axis_test_smtp_ends(fx->smtp), ==, 2);
	g_assert_cmpuint(commands_with(fx, "RCPT TO:<" DEVICE ">"), ==, 1);
	g_assert_cmpuint(commands_with(fx, "RCPT TO:<hall@kindle.example>"), ==, 1);
	g_assert_cmpuint(commands_with(fx, "RCPT TO:"), ==, 2);
	axis_books_ask_answer_clear(&answer);
}

/* Spec: The day's sends leave room for fewer devices than were ticked */
static void
test_several_limit(
	Fixture       *fx,
	gconstpointer  data
){
	gint64 hall = device_of(fx, fx->reader, "Hall reader", "hall@kindle.example", TRUE);
	gint64 devices[2] = { fx->device, hall };
	g_autofree gchar *refused = NULL;
	gint64 first;

	/* One send counted, a limit of two: room for one of the two. */
	set(fx, AXIS_BOOKS_SETTING_SENDS_PERSON, "2");
	first = ask(fx, fx->reader, fx->book, fx->device, FALSE, NULL, NULL);
	g_assert_cmpint(first, >, 0);
	x(fx, "UPDATE book_send SET state = 'sent', lease = gen_random_uuid(), ending_at = now(), ended_at = now()"
		" WHERE id = %" G_GINT64_FORMAT, first);
	g_assert_cmpuint(ask_several(fx, fx->reader, devices, 2, TRUE, &refused, NULL), ==, 0);
	g_assert_cmpint(n(fx, "SELECT count(*) FROM book_send"), ==, 1);
	g_assert_cmpstr(refused, ==, "Nothing was sent: you asked for 2 sends, one to each device you ticked, and your "
		"limit of sends in the last 24 hours allows 1 more. Tick fewer devices, or send again later.");
	/* The installation's limit says so. */
	set(fx, AXIS_BOOKS_SETTING_SENDS_PERSON, "20");
	set(fx, AXIS_BOOKS_SETTING_SENDS_DAY, "2");
	g_clear_pointer(&refused, g_free);
	g_assert_cmpuint(ask_several(fx, fx->reader, devices, 2, TRUE, &refused, NULL), ==, 0);
	g_assert_nonnull(strstr(refused, "this Axis's limit of sends in the last 24 hours allows 1 more"));
	g_assert_cmpint(n(fx, "SELECT count(*) FROM book_send"), ==, 1);
	/* Room for both: both. */
	set(fx, AXIS_BOOKS_SETTING_SENDS_DAY, "3");
	g_assert_cmpuint(ask_several(fx, fx->reader, devices, 2, TRUE, NULL, NULL), ==, 2);
}

/* Spec: A device that cannot be sent to, among those ticked */
static void
test_several_revoked(
	Fixture       *fx,
	gconstpointer  data
){
	gint64 hall = device_of(fx, fx->reader, "Hall reader", "hall@kindle.example", TRUE);
	gint64 devices[2] = { fx->device, hall };
	g_autofree gchar *refused = NULL;
	g_autoptr(GError) error = NULL;
	AxisBooksPerson admin;
	gboolean found = FALSE;

	person(fx, fx->admin, &admin);
	g_assert_true(axis_books_device_decide(fx->s.books, &admin, hall, "revoke", &found, &refused, &error));
	g_assert_true(found);
	g_clear_pointer(&refused, g_free);
	g_assert_cmpuint(ask_several(fx, fx->reader, devices, 2, FALSE, &refused, NULL), ==, 0);
	/* Neither, not even the one that could be sent to. */
	g_assert_cmpint(n(fx, "SELECT count(*) FROM book_send"), ==, 0);
	g_assert_cmpint(n(fx, "SELECT count(*) FROM job WHERE kind = 'books.send'"), ==, 0);
	g_assert_cmpstr(refused, ==, "Nothing was sent. Hall reader: an administrator revoked the address. Untick it to "
		"send to the other devices.");
}

/* Spec: Another person's device among those ticked */
static void
test_several_others(
	Fixture       *fx,
	gconstpointer  data
){
	gint64 desk = device_of(fx, fx->admin, "Desk reader", "desk@kindle.example", TRUE);
	gint64 devices[2] = { fx->device, desk };
	gint64 twice[2] = { fx->device, fx->device };
	AxisBooksAskAnswer answer;

	g_assert_cmpuint(ask_several(fx, fx->reader, devices, 2, FALSE, NULL, &answer), ==, 0);
	g_assert_true(answer.not_found);
	g_assert_cmpint(answer.id, ==, 0);
	axis_books_ask_answer_clear(&answer);
	g_assert_cmpint(n(fx, "SELECT count(*) FROM book_send"), ==, 0);
	/* One device named twice is one send. */
	g_assert_cmpuint(ask_several(fx, fx->reader, twice, 2, FALSE, NULL, NULL), ==, 1);
	g_assert_cmpint(n(fx, "SELECT count(*) FROM book_send"), ==, 1);
}

/* Spec: Sent again to one device, and for the first time to another */
static void
test_several_again(
	Fixture       *fx,
	gconstpointer  data
){
	gint64 hall = device_of(fx, fx->reader, "Hall reader", "hall@kindle.example", TRUE);
	gint64 devices[2] = { fx->device, hall };
	gint64 first = ask(fx, fx->reader, fx->book, fx->device, FALSE, NULL, NULL);
	AxisBooksAskAnswer answer;
	guint i;

	x(fx, "UPDATE book_send SET state = 'sent', lease = gen_random_uuid(), ending_at = now(), ended_at = now()"
		" WHERE id = %" G_GINT64_FORMAT, first);
	g_assert_cmpuint(ask_several(fx, fx->reader, devices, 2, FALSE, NULL, &answer), ==, 0);
	g_assert_true(answer.confirm);
	g_assert_null(answer.refused);
	g_assert_cmpuint(answer.devices->len, ==, 2);
	for (i = 0; i < answer.devices->len; i++) {
		const AxisBooksAskDevice *d = g_ptr_array_index(answer.devices, i);

		g_assert_cmpint(d->send_id, ==, 0);
		if (d->id == fx->device) {
			g_assert_cmpint(d->last_us, >, 0);
			g_assert_true(d->recent);
		} else {
			g_assert_cmpint(d->last_us, ==, 0);
			g_assert_false(d->recent);
		}
	}
	axis_books_ask_answer_clear(&answer);
	/* Nothing before the confirmation. */
	g_assert_cmpint(n(fx, "SELECT count(*) FROM book_send"), ==, 1);
	g_assert_cmpuint(ask_several(fx, fx->reader, devices, 2, TRUE, NULL, NULL), ==, 2);
	g_assert_cmpint(n(fx, "SELECT count(*) FROM book_send WHERE state = 'queued'"), ==, 2);
}

int
main(int argc, char **argv)
{
	g_test_init(&argc, &argv, NULL);

	ADD_CASE("/books/devices/address-form", test_address_form);
	ADD_CASE("/books/devices/name-form", test_name_form);
	ADD_CASE("/books/devices/rename", test_device_rename);
	ADD_CASE("/books/kindle/card-says-what-is-sent", test_sent_words);
	ADD_CASE("/books/kindle/from-is-the-user", test_from_is_the_user);
	ADD_CASE("/books/devices/waits-for-approval", test_waits_for_approval);
	ADD_CASE("/books/devices/domain-refused", test_domain_refused);
	ADD_CASE("/books/devices/shared-address", test_shared_address);
	ADD_CASE("/books/devices/own-only", test_own_only);
	ADD_CASE("/books/devices/approved-by-admin", test_approved_by_admin);
	ADD_CASE("/books/devices/revoked", test_revoked);
	ADD_CASE("/books/devices/demoted", test_demoted);
	ADD_CASE("/books/kindle/schema", test_schema);
	ADD_CASE("/mail/smtp/accepted/send", test_accepted);
	ADD_CASE("/mail/smtp/final-answer/send", test_final_answer);
	ADD_CASE("/mail/smtp/temporary/send", test_temporary);
	ADD_CASE("/web/books/notice-mail-server", test_notice_mail_server);
	ADD_CASE("/web/books/notice-mail-server/person", test_no_notice_for_a_person);
	ADD_CASE("/books/kindle/per-person-day", test_per_person_day);
	ADD_CASE("/books/kindle/posts-at-once", test_posts_at_once);
	ADD_CASE("/books/kindle/per-installation-day", test_per_installation_day);
	ADD_CASE("/books/kindle/limits-before-send", test_limits_before_send);
	ADD_CASE("/books/kindle/again", test_again);
	ADD_CASE("/books/kindle/hash-check", test_hash_check);
	ADD_CASE("/books/kindle/pdf-as-it-is", test_pdf_as_it_is);
	ADD_CASE("/web/books/mail-off", test_mail_off);
	ADD_CASE("/books/kindle/send-when-it-arrives", test_send_when_it_arrives);
	ADD_CASE("/books/kindle/send-when-it-arrives-off", test_send_when_it_arrives_off);
	ADD_CASE("/books/kindle/arrival-only-import", test_arrival_only_import);
	ADD_CASE("/books/kindle/arrival-never-fails-import", test_arrival_never_fails_import);
	ADD_CASE("/books/kindle/arrival-not-sent", test_arrival_not_sent);
	ADD_CASE("/books/kindle/left-behind", test_left_behind);
	ADD_CASE("/books/kindle/restart-in-each-state", test_restart_in_each_state);
	ADD_CASE("/books/kindle/end-not-begun", test_end_not_begun);
	ADD_CASE("/books/kindle/revoked-during-session", test_revoked_during_session);
	ADD_CASE("/books/kindle/stop-while-ending", test_stop_while_ending);
	ADD_CASE("/books/kindle/cancel-before-ending", test_cancel_before_ending);
	ADD_CASE("/books/kindle/one-at-a-time", test_one_at_a_time);
	ADD_CASE("/books/kindle/removed-during-send", test_removed_during_send);
	ADD_CASE("/mail/secrets/nowhere", test_secrets_nowhere);
	ADD_CASE("/mail/secrets/nowhere/across-the-cut", test_secret_across_the_cut);
	ADD_CASE("/books/kindle/follow-after-retention", test_follow_after_retention);
	ADD_CASE("/books/kindle/size-seen-forgotten", test_size_seen_forgotten);
	ADD_CASE("/books/kindle/wish-refused", test_wish_refused);
	ADD_CASE("/books/kindle/before-the-end", test_before_the_end);
	ADD_CASE("/books/kindle/check-in-time", test_check_in_time);
	ADD_CASE("/books/kindle/several/sent", test_several_sent);
	ADD_CASE("/books/kindle/several/limit", test_several_limit);
	ADD_CASE("/books/kindle/several/revoked", test_several_revoked);
	ADD_CASE("/books/kindle/several/others", test_several_others);
	ADD_CASE("/books/kindle/several/again", test_several_again);

	return g_test_run();
}
