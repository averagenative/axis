/*
 * test-mail.c - the mail client that sends books to a Kindle: the rule of an
 * address, the answers of a server, the message, and the session against a
 * stand-in mail server on loopback with the tests' own certificate; no
 * database
 * SPDX-License-Identifier: AGPL-3.0-or-later
 *
 * add-books-module, design.md, section 6c, "Tests": /books/devices/
 * address-form (the rule's part), and each /mail/... test of its list.
 * Made-up addresses only (example.com, example.net, kindle.example).
 */

#include <gio/gio.h>
#include <glib.h>
#include <string.h>

#include "axis-test-smtp.h"
#include "core/axis-outbound.h"
#include "core/axis-outbound-connect.h"
#include "mail/axis-mail-address.h"
#include "mail/axis-mail-message.h"
#include "mail/axis-mail-reply.h"
#include "mail/axis-mail-smtp.h"

#define FROM     "axis-sender@example.com"
#define TO       "kitchen-tablet@kindle.example"
#define USER     "axis-sender@example.com"
#define PASSWORD "made-up-app-password"
#define TOKEN    "0123456789abcdef0123456789abcdef"
#define SHORT_MS 1500

/* ── The rule of an address ─────────────────────────────────────── */

/* Spec: An address made to add a recipient (the rule's part) */
static void
test_address_form(void)
{
	static const gchar *const refused[] = {
		"a@kindle.example@evil.example", "\"a\"@kindle.example", "a@kindle.example.", "a@kindle.example,b@evil.example",
		"a(c)@kindle.example", "a%b@kindle.example", "a@kindle.example\r\nRCPT TO:<b@evil.example>",
		"a@kindle.example\n", "a\r@kindle.example", "<a@kindle.example>", "a b@kindle.example", ".a@kindle.example",
		"a.@kindle.example", "a..b@kindle.example", "a@-kindle.example", "a@kindle-.example", "a@kindle..example",
		"a@example", "@kindle.example", "a@", "", "a@k\xc3\xa9ndle.example", "a;b@kindle.example", NULL
	};
	g_autofree gchar *long_local = g_strnfill(65, 'a');
	g_autofree gchar *long_local_address = g_strconcat(long_local, "@kindle.example", NULL);
	g_autofree gchar *label = g_strnfill(60, 'b');
	g_autofree gchar *too_long = g_strdup_printf("abc@%s.%s.%s.%s.example", label, label, label, label);
	g_autofree gchar *upper = NULL;
	g_autofree gchar *idn = NULL;
	gchar *reason = NULL;
	guint i;

	for (i = 0; refused[i] != NULL; i++) {
		gchar *checked = axis_mail_address_check(refused[i], &reason);

		if (checked != NULL)
			g_error("taken: %s", refused[i]);
		g_assert_nonnull(reason);
		/* (The reason never holds what was typed.) */
		g_assert_null(strstr(reason, "evil"));
		g_clear_pointer(&reason, g_free);
	}
	g_assert_null(axis_mail_address_check(long_local_address, NULL));
	g_assert_cmpuint(strlen(too_long), ==, 255);
	g_assert_null(axis_mail_address_check(too_long, NULL));
	upper = axis_mail_address_check("A@KINDLE.EXAMPLE", NULL);
	g_assert_cmpstr(upper, ==, "a@kindle.example");
	idn = axis_mail_address_check("a@xn--kndle-9ya.example", NULL);
	g_assert_cmpstr(idn, ==, "a@xn--kndle-9ya.example");
	{
		const gchar *const domains[] = { "kindle.example", NULL };
		g_autofree gchar *sub = axis_mail_address_check("a@evil.kindle.example", NULL);

		g_assert_nonnull(sub);
		g_assert_false(axis_mail_address_domain_listed(sub, domains));
		g_assert_false(axis_mail_address_domain_listed(idn, domains));
		g_assert_true(axis_mail_address_domain_listed(upper, domains));
	}
}

/* Spec: An IP address as the mail server's name */
static void
test_host_name(void)
{
	static const gchar *const refused[] = { "192.0.2.7", "::1", "[2001:db8::1]", "192.0.2.7.", "smtp.example.com:465",
		"smtp example.com", "", "-smtp.example.com", "1.2.3.4", NULL };
	g_autofree gchar *one = axis_mail_domain_check("mailrelay", 1, NULL);
	g_autofree gchar *two = axis_mail_domain_check("SMTP.Example.COM", 1, NULL);
	guint i;

	for (i = 0; refused[i] != NULL; i++) {
		gchar *checked = axis_mail_domain_check(refused[i], 1, NULL);

		if (checked != NULL)
			g_error("taken: %s", refused[i]);
	}
	g_assert_cmpstr(one, ==, "mailrelay");
	g_assert_cmpstr(two, ==, "smtp.example.com");
	g_assert_null(axis_mail_domain_check("mailrelay", 2, NULL));
}

/* ── Answers ────────────────────────────────────────────────────── */

static AxisMailReplyResult
parse(
	const gchar    *text,
	AxisMailReply **reply
){
	AxisMailReplyReader reader;
	AxisMailReplyResult result;
	gsize used = 0;

	memset(&reader, 0, sizeof(reader));
	result = axis_mail_reply_take(&reader, (const guint8 *)text, strlen(text), &used, reply);
	axis_mail_reply_reader_clear(&reader);
	return result;
}

/* Spec: The codes that the parser reads */
static void
test_reply_codes(void)
{
	static const gchar *const unreadable[] = { "150 ok\r\n", "099 ok\r\n", "600 ok\r\n", "999 ok\r\n", "260 ok\r\n",
		"590 ok\r\n", "25 ok\r\n", "2500 ok\r\n", "250x\r\n", "250 ok\n", "250 o\rk\r\n", "250-a\r\n251 b\r\n",
		"abc\r\n", "\r\n", "250 a\0b\r\n", NULL };
	guint codes[] = { 200, 211, 250, 251, 259, 334, 354, 421, 451, 500, 535, 554, 559 };
	g_autoptr(GString) long_line = g_string_new("250 ");
	g_autoptr(GString) many = g_string_new(NULL);
	AxisMailReply *reply = NULL;
	guint i;

	for (i = 0; i < G_N_ELEMENTS(codes); i++) {
		g_autofree gchar *text = g_strdup_printf("%u fine\r\n", codes[i]);

		g_assert_cmpint(parse(text, &reply), ==, AXIS_MAIL_REPLY_DONE);
		g_assert_cmpuint(reply->code, ==, codes[i]);
		g_clear_pointer(&reply, axis_mail_reply_free);
	}
	for (i = 0; unreadable[i] != NULL; i++) {
		AxisMailReplyReader reader;
		gsize used = 0;
		/* (A NUL is in one of them: its length by hand.) */
		gsize length = strcmp(unreadable[i], "250 a") == 0 ? 9 : strlen(unreadable[i]);

		memset(&reader, 0, sizeof(reader));
		if (axis_mail_reply_take(&reader, (const guint8 *)unreadable[i], length, &used, &reply) ==
		    AXIS_MAIL_REPLY_DONE)
			g_error("read: %s", unreadable[i]);
		axis_mail_reply_reader_clear(&reader);
		g_clear_pointer(&reply, axis_mail_reply_free);
	}
	/* "250 a" NUL "b": cut at the NUL by strlen, the line has no end. */
	{
		AxisMailReplyReader reader;
		gsize used = 0;

		memset(&reader, 0, sizeof(reader));
		g_assert_cmpint(axis_mail_reply_take(&reader, (const guint8 *)"250 a\0b\r\n", 9, &used, &reply), ==,
			AXIS_MAIL_REPLY_BAD);
		axis_mail_reply_reader_clear(&reader);
	}
	/* 998 bytes and the CR LF: read; one more: not. */
	while (long_line->len < 998)
		g_string_append_c(long_line, 'x');
	g_string_append(long_line, "\r\n");
	g_assert_cmpint(parse(long_line->str, &reply), ==, AXIS_MAIL_REPLY_DONE);
	g_clear_pointer(&reply, axis_mail_reply_free);
	g_string_insert_c(long_line, 4, 'x');
	g_assert_cmpint(parse(long_line->str, &reply), ==, AXIS_MAIL_REPLY_BAD);
	/* 64 lines: read; 65: not. */
	for (i = 0; i < 63; i++)
		g_string_append(many, "250-line\r\n");
	g_string_append(many, "250 last\r\n");
	g_assert_cmpint(parse(many->str, &reply), ==, AXIS_MAIL_REPLY_DONE);
	g_assert_cmpuint(reply->lines->len, ==, 64);
	g_clear_pointer(&reply, axis_mail_reply_free);
	g_string_prepend(many, "250-one more\r\n");
	g_assert_cmpint(parse(many->str, &reply), ==, AXIS_MAIL_REPLY_BAD);

	/* The enhanced status code, and the text cleaned. */
	g_assert_cmpint(parse("534 5.7.9 Application-specific password required\r\n", &reply), ==, AXIS_MAIL_REPLY_DONE);
	g_assert_cmpstr(reply->status, ==, "5.7.9");
	g_assert_cmpstr(reply->whole_text, ==, "Application-specific password required");
	g_clear_pointer(&reply, axis_mail_reply_free);
	g_assert_cmpint(parse("451 5.7.9 not of its class\r\n", &reply), ==, AXIS_MAIL_REPLY_DONE);
	g_assert_cmpstr(reply->status, ==, "");
	g_clear_pointer(&reply, axis_mail_reply_free);
	g_assert_cmpint(parse("250 2.0.0\r\n", &reply), ==, AXIS_MAIL_REPLY_DONE);
	g_assert_cmpstr(reply->status, ==, "2.0.0");
	g_assert_null(reply->whole_text);
	g_clear_pointer(&reply, axis_mail_reply_free);
	g_assert_cmpint(parse("250 ok \xe2\x80\xae" "evil\x7f\r\n", &reply), ==, AXIS_MAIL_REPLY_DONE);
	g_assert_cmpstr(reply->whole_text, ==, "ok  evil");
	g_clear_pointer(&reply, axis_mail_reply_free);
	/* A bare code ends an answer (RFC 5321, section 4.2). */
	g_assert_cmpint(parse("250\r\n", &reply), ==, AXIS_MAIL_REPLY_DONE);
	g_clear_pointer(&reply, axis_mail_reply_free);
	/* Two answers at once: the second is left for the next. */
	{
		AxisMailReplyReader reader;
		const gchar *two = "250 first\r\n354 second\r\n";
		gsize used = 0;

		memset(&reader, 0, sizeof(reader));
		g_assert_cmpint(axis_mail_reply_take(&reader, (const guint8 *)two, strlen(two), &used, &reply), ==,
			AXIS_MAIL_REPLY_DONE);
		g_assert_cmpuint(used, ==, 11);
		g_clear_pointer(&reply, axis_mail_reply_free);
		g_assert_cmpint(axis_mail_reply_take(&reader, (const guint8 *)two + used, strlen(two) - used, &used, &reply),
			==, AXIS_MAIL_REPLY_DONE);
		g_assert_cmpuint(reply->code, ==, 354);
		g_clear_pointer(&reply, axis_mail_reply_free);
		axis_mail_reply_reader_clear(&reader);
	}
}

static void
test_capabilities(void)
{
	AxisMailReply *reply = NULL;
	AxisMailCapabilities caps;
	g_autofree gchar *words = NULL;

	g_assert_cmpint(parse("250-mail.example.com\r\n250-SIZE 35882577\r\n250-starttls\r\n250-AUTH LOGIN PLAIN XOAUTH2"
		"\r\n250 SMTPUTF8\r\n", &reply), ==, AXIS_MAIL_REPLY_DONE);
	axis_mail_capabilities_read(reply, &caps);
	g_assert_true(caps.starttls && caps.auth_plain && caps.auth_login && caps.size_listed);
	g_assert_cmpuint(caps.size, ==, 35882577);
	words = axis_mail_capabilities_auth_words(reply);
	g_assert_cmpstr(words, ==, "LOGIN PLAIN XOAUTH2");
	g_clear_pointer(&reply, axis_mail_reply_free);
	/* SIZE alone, SIZE 0, and SIZE that is not a number: no limit. */
	g_assert_cmpint(parse("250-x\r\n250 SIZE\r\n", &reply), ==, AXIS_MAIL_REPLY_DONE);
	axis_mail_capabilities_read(reply, &caps);
	g_assert_true(caps.size_listed);
	g_assert_cmpuint(caps.size, ==, 0);
	g_clear_pointer(&reply, axis_mail_reply_free);
	g_assert_cmpint(parse("250-x\r\n250 SIZE 0\r\n", &reply), ==, AXIS_MAIL_REPLY_DONE);
	axis_mail_capabilities_read(reply, &caps);
	g_assert_cmpuint(caps.size, ==, 0);
	g_clear_pointer(&reply, axis_mail_reply_free);
	g_assert_cmpint(parse("250-x\r\n250 SIZE 99999999999999999999999\r\n", &reply), ==, AXIS_MAIL_REPLY_DONE);
	axis_mail_capabilities_read(reply, &caps);
	g_assert_cmpuint(caps.size, ==, G_MAXUINT64);
	g_clear_pointer(&reply, axis_mail_reply_free);
	/* The greeting's line names no capability. */
	g_assert_cmpint(parse("250-STARTTLS\r\n250 AUTH-ME\r\n", &reply), ==, AXIS_MAIL_REPLY_DONE);
	axis_mail_capabilities_read(reply, &caps);
	g_assert_false(caps.starttls || caps.auth_plain);
	g_clear_pointer(&reply, axis_mail_reply_free);
}

/* ── The message ────────────────────────────────────────────────── */

static AxisMailMessage *
message_of(
	const gchar *name,
	gsize        attachment_bytes,
	const gchar *content_type
){
	g_autofree guint8 *data = g_malloc(attachment_bytes + 1);
	g_autoptr(GBytes) bytes = NULL;
	g_autoptr(GError) error = NULL;
	AxisMailMessageSpec spec;
	AxisMailMessage *message;
	gsize i;

	for (i = 0; i < attachment_bytes; i++)
		data[i] = (guint8)(i * 7 + 13);
	bytes = g_bytes_new(data, attachment_bytes);
	memset(&spec, 0, sizeof(spec));
	spec.from = FROM;
	spec.to = TO;
	spec.token = TOKEN;
	spec.file_name = name;
	spec.content_type = content_type;
	spec.attachment = bytes;
	message = axis_mail_message_new(&spec, &error);
	g_assert_no_error(error);
	return message;
}

static gchar *
message_text(const AxisMailMessage *message)
{
	g_autoptr(GBytes) bytes = axis_mail_message_bytes(message);
	gsize n = 0;
	const gchar *data = g_bytes_get_data(bytes, &n);

	return g_strndup(data, n);
}

/* Spec: The message's shape */
static void
test_message_shape(void)
{
	g_autoptr(AxisMailMessage) message = message_of("The Saltmere Ledger - Ann Example.epub", 10000,
		"application/epub+zip");
	g_autofree gchar *text = message_text(message);
	g_auto(GStrv) lines = g_strsplit(text, "\r\n", -1);
	guint i;
	guint to = 0;
	gboolean in_body = FALSE;
	guint base64 = 0;

	g_assert_cmpuint(axis_mail_message_size(message), ==, strlen(text));
	g_assert_cmpuint(axis_mail_message_size(message), <=, axis_mail_message_size_for(10000));
	g_assert_nonnull(strstr(text, "\r\nSubject: " AXIS_MAIL_SUBJECT "\r\n"));
	g_assert_nonnull(strstr(text, "\r\nMessage-ID: <" TOKEN "@example.com>\r\n"));
	g_assert_nonnull(strstr(text, "\r\nContent-Type: application/epub+zip\r\n"));
	g_assert_nonnull(strstr(text, "filename=\"The Saltmere Ledger - Ann Example.epub\";\r\n filename*0*=UTF-8''"
		"The%20Saltmere%20Ledger%20-%20Ann%20Example.epub\r\n"));
	g_assert_nonnull(strstr(text, "\r\n\r\n" AXIS_MAIL_TEXT "\r\n"));
	g_assert_true(g_str_has_prefix(text, "Date: "));
	g_assert_null(strstr(text, "Bcc"));
	g_assert_null(strstr(text, "Cc:"));
	g_assert_null(strstr(text, "Reply-To"));
	for (i = 0; lines[i] != NULL; i++) {
		g_assert_cmpuint(strlen(lines[i]), <=, AXIS_MAIL_MAX_LINE);
		if (g_str_has_prefix(lines[i], "To: "))
			to++;
		if (strlen(lines[i]) == AXIS_MAIL_BASE64_LINE && !strchr(lines[i], ' ') && !strchr(lines[i], ':')) {
			base64++;
			in_body = TRUE;
		}
	}
	g_assert_cmpuint(to, ==, 1);
	g_assert_true(in_body);
	/* 10,000 bytes: 13,336 characters, 175 full lines of 76. */
	g_assert_cmpuint(base64, ==, 175);
	/* The attachment comes back whole. */
	{
		const gchar *start = strstr(text, "\r\n\r\n");
		const gchar *body;
		g_autoptr(GString) joined = g_string_new(NULL);
		g_autofree guchar *decoded = NULL;
		gsize n = 0;
		gsize k;

		body = strstr(start + 4, "Content-Transfer-Encoding: base64");
		body = strstr(body, "\r\n\r\n") + 4;
		for (; *body != '-'; body++) {
			if (*body != '\r' && *body != '\n')
				g_string_append_c(joined, *body);
		}
		decoded = g_base64_decode(joined->str, &n);
		g_assert_cmpuint(n, ==, 10000);
		for (k = 0; k < n; k++)
			g_assert_cmpuint(decoded[k], ==, (guint8)(k * 7 + 13));
	}
	/* A PDF, and an empty attachment. */
	{
		g_autoptr(AxisMailMessage) pdf = message_of("Copper Lanterns.pdf", 0, "application/pdf");
		g_autofree gchar *pdf_text = message_text(pdf);

		g_assert_nonnull(strstr(pdf_text, "Content-Type: application/pdf\r\n"));
		g_assert_cmpuint(axis_mail_message_size(pdf), ==, strlen(pdf_text));
	}
}

/* Spec: A title made to add a header */
static void
test_message_header_injection(void)
{
	const gchar *name = "The \"Saltmere\"; Ledger\r\nBcc: someone@mail.example\r\n\\ - \xc3\x89" "dith "
		"Example\xe2\x80\xae.epub";
	g_autoptr(AxisMailMessage) message = message_of(name, 100, "application/epub+zip");
	g_autofree gchar *text = message_text(message);
	g_autofree gchar *ascii = NULL;
	g_autofree gchar *encoded = NULL;
	const gchar *p;

	axis_mail_file_names(name, &ascii, &encoded);
	g_assert_null(strpbrk(ascii, "\"\\;\r\n"));
	g_assert_null(strpbrk(encoded, "\"\\;\r\n '"));
	g_assert_null(strstr(text, "\nBcc"));
	g_assert_null(strstr(text, "someone@mail.example"));
	/* Every header line is one of Axis's or a continuation. */
	for (p = text; p != NULL && *p != '\0';) {
		const gchar *end = strstr(p, "\r\n");

		if (end == p)
			break;
		g_assert_true(g_str_has_prefix(p, "Date: ") || g_str_has_prefix(p, "From: ") || g_str_has_prefix(p, "To: ") ||
			g_str_has_prefix(p, "Subject: ") || g_str_has_prefix(p, "Message-ID: ") ||
			g_str_has_prefix(p, "MIME-Version: ") || g_str_has_prefix(p, "Content-Type: "));
		p = end + 2;
	}
	/* An address is refused that the rule refuses. */
	{
		g_autoptr(GBytes) bytes = g_bytes_new_static("x", 1);
		g_autoptr(GError) error = NULL;
		AxisMailMessageSpec spec;

		memset(&spec, 0, sizeof(spec));
		spec.from = FROM;
		spec.to = "a@kindle.example\r\nBcc: b@mail.example";
		spec.token = TOKEN;
		spec.content_type = "application/epub+zip";
		spec.attachment = bytes;
		g_assert_null(axis_mail_message_new(&spec, &error));
		g_assert_error(error, G_IO_ERROR, G_IO_ERROR_INVALID_ARGUMENT);
	}
	/* A long name: 120 characters, continuations of 60 bytes at most, no
	 * percent cut in two. */
	{
		g_autofree gchar *base = g_strnfill(200, 'x');
		g_autofree gchar *long_name = g_strdup_printf("%s\xc3\xa9\xc3\xa9.epub", base);
		g_autoptr(AxisMailMessage) m = message_of(long_name, 10, "application/epub+zip");
		g_autofree gchar *t = message_text(m);
		g_auto(GStrv) lines = g_strsplit(t, "\r\n", -1);
		guint i;
		guint parts = 0;

		for (i = 0; lines[i] != NULL; i++) {
			const gchar *eq;

			if (!g_str_has_prefix(lines[i], " filename*"))
				continue;
			parts++;
			eq = strchr(lines[i], '=') + 1;
			if (g_str_has_prefix(eq, "UTF-8''"))
				eq += 7;
			g_assert_cmpuint(strcspn(eq, ";"), <=, AXIS_MAIL_NAME_PART_BYTES);
		}
		g_assert_cmpuint(parts, >=, 2);
	}
}

/* ── The session ────────────────────────────────────────────────── */

typedef struct
{
	AxisTestSmtp *server;
	GTlsDatabase *authority;
} Fixture;

static void
fixture_setup(
	Fixture       *fx,
	gconstpointer  data
){
	g_autofree gchar *anchors = g_canonicalize_filename(AXIS_TEST_SMTP_CERTIFICATE, NULL);
	g_autoptr(GError) error = NULL;

	fx->authority = g_tls_file_database_new(anchors, &error);
	g_assert_no_error(error);
	axis_outbound_connect_set_testing(TRUE, fx->authority);
	fx->server = axis_test_smtp_new(GPOINTER_TO_UINT(data), NULL, NULL);
}

static void
fixture_teardown(
	Fixture       *fx,
	gconstpointer  data
){
	axis_test_smtp_free(fx->server);
	axis_outbound_connect_set_testing(FALSE, NULL);
	g_object_unref(fx->authority);
}

static const gchar *const LOOPBACK[] = { "127.0.0.1", NULL };

static void
config_for(
	Fixture            *fx,
	AxisMailSmtpConfig *config,
	const gchar        *host
){
	memset(config, 0, sizeof(*config));
	config->host = host != NULL ? host : "localhost";
	config->port = axis_test_smtp_port(fx->server);
	config->security = AXIS_MAIL_SECURITY_STARTTLS;
	config->user = USER;
	config->password = PASSWORD;
	config->first = LOOPBACK;
	config->answer_ms = SHORT_MS;
	config->end_ms = SHORT_MS;
}

/* A whole send; the end's outcome, or -1 when it failed before the end
 * (*@error then). */
static gint
send_one(
	Fixture             *fx,
	AxisMailSmtpConfig  *config,
	guint64              limit,
	gchar              **why,
	AxisMailAnswer      *answer,
	GError             **error
){
	g_autoptr(AxisMailSmtp) smtp = axis_mail_smtp_new(config);
	g_autoptr(AxisMailMessage) message = message_of("The Saltmere Ledger - Ann Example.epub", 3000,
		"application/epub+zip");
	gint end = -1;

	if (axis_mail_smtp_open(smtp, NULL, error) &&
	    axis_mail_smtp_envelope(smtp, FROM, TO, axis_mail_message_size(message), limit, NULL, error) &&
	    axis_mail_smtp_data(smtp, message, NULL, error)) {
		end = (gint)axis_mail_smtp_end(smtp, why);
		axis_mail_smtp_quit(smtp);
	}
	if (answer != NULL) {
		const AxisMailAnswer *last = axis_mail_smtp_get_answer(smtp);

		answer->code = last->code;
		g_strlcpy(answer->status, last->status, sizeof(answer->status));
		answer->text = g_strdup(last->text);
	}
	return end;
}

/* Whether any command was sent after one that begins with @word. */
static gboolean
sent_after(
	Fixture     *fx,
	const gchar *word
){
	g_autoptr(GPtrArray) commands = axis_test_smtp_commands(fx->server);
	guint i;

	for (i = 0; i < commands->len; i++) {
		if (strstr(g_ptr_array_index(commands, i), word) != NULL)
			return TRUE;
	}
	return FALSE;
}

/* Spec: Taken by the server */
static void
test_accepted(
	Fixture       *fx,
	gconstpointer  data
){
	AxisMailSmtpConfig config;
	g_autoptr(GError) error = NULL;
	g_autoptr(GPtrArray) commands = NULL;
	g_autoptr(GBytes) received = NULL;
	gint end;
	guint i;

	config_for(fx, &config, NULL);
	config.security = GPOINTER_TO_UINT(data) == AXIS_TEST_SMTP_TLS ? AXIS_MAIL_SECURITY_TLS :
		AXIS_MAIL_SECURITY_STARTTLS;
	end = send_one(fx, &config, 25000000, NULL, NULL, &error);
	g_assert_no_error(error);
	g_assert_cmpint(end, ==, AXIS_MAIL_END_SENT);
	g_assert_true(axis_test_smtp_wait_sessions(fx->server, 1, 5000));
	g_assert_cmpuint(axis_test_smtp_ends(fx->server), ==, 1);
	commands = axis_test_smtp_commands(fx->server);
	/* Nothing but the greeting and STARTTLS outside TLS; one recipient. */
	for (i = 0; i < commands->len; i++) {
		const gchar *line = g_ptr_array_index(commands, i);

		if (g_str_has_prefix(line, "CLEAR "))
			g_assert_true(strcmp(line, "CLEAR EHLO [127.0.0.1]") == 0 || strcmp(line, "CLEAR STARTTLS") == 0);
	}
	g_assert_true(sent_after(fx, "TLS MAIL FROM:<" FROM "> SIZE="));
	g_assert_true(sent_after(fx, "TLS RCPT TO:<" TO ">"));
	g_assert_true(sent_after(fx, "TLS AUTH PLAIN "));
	g_assert_true(sent_after(fx, "TLS QUIT"));
	received = axis_test_smtp_last_data(fx->server);
	g_assert_nonnull(received);
	g_assert_cmpuint(g_bytes_get_size(received), >, 4000);
}

/* Spec: No STARTTLS */
static void
test_no_starttls(
	Fixture       *fx,
	gconstpointer  data
){
	AxisMailSmtpConfig config;
	g_autoptr(GError) error = NULL;

	config_for(fx, &config, NULL);
	g_assert_cmpint(send_one(fx, &config, 0, NULL, NULL, &error), ==, -1);
	g_assert_error(error, AXIS_MAIL_ERROR, AXIS_MAIL_ERROR_NO_TLS);
	g_assert_nonnull(strstr(error->message, "does not offer TLS"));
	g_assert_true(axis_test_smtp_wait_sessions(fx->server, 1, 5000));
	g_assert_false(sent_after(fx, "AUTH"));
	g_assert_false(sent_after(fx, "MAIL"));
	g_assert_false(axis_mail_error_may_pass(error->code));
	g_assert_true(axis_mail_error_is_server(error->code));
	/* A STARTTLS refused is the same. */
	{
		AxisTestSmtpScript script;
		g_autoptr(GError) refused = NULL;
		AxisTestSmtp *other = fx->server;

		fx->server = axis_test_smtp_new(AXIS_TEST_SMTP_STARTTLS, NULL, NULL);
		memset(&script, 0, sizeof(script));
		script.starttls = "454 4.7.0 TLS not available now\r\n";
		axis_test_smtp_set_script(fx->server, &script);
		config_for(fx, &config, NULL);
		g_assert_cmpint(send_one(fx, &config, 0, NULL, NULL, &refused), ==, -1);
		g_assert_error(refused, AXIS_MAIL_ERROR, AXIS_MAIL_ERROR_NO_TLS);
		g_assert_false(sent_after(fx, "AUTH"));
		axis_test_smtp_free(fx->server);
		fx->server = other;
	}
}

/* Spec: A wrong certificate */
static void
test_wrong_certificate(
	Fixture       *fx,
	gconstpointer  data
){
	AxisMailSmtpConfig config;
	guint round;

	/* Another name, by STARTTLS and by TLS; another authority. */
	for (round = 0; round < 3; round++) {
		g_autoptr(GError) error = NULL;
		AxisTestSmtp *server = round < 2 ? axis_test_smtp_new(round == 0 ? AXIS_TEST_SMTP_STARTTLS : AXIS_TEST_SMTP_TLS,
			NULL, NULL) : axis_test_smtp_new(AXIS_TEST_SMTP_TLS, AXIS_TEST_SMTP_OTHER_CERTIFICATE,
			AXIS_TEST_SMTP_OTHER_KEY);
		AxisTestSmtp *kept = fx->server;
		g_autoptr(GPtrArray) commands = NULL;

		fx->server = server;
		config_for(fx, &config, round < 2 ? "mail.example.com" : "localhost");
		config.security = round == 0 ? AXIS_MAIL_SECURITY_STARTTLS : AXIS_MAIL_SECURITY_TLS;
		g_assert_cmpint(send_one(fx, &config, 0, NULL, NULL, &error), ==, -1);
		g_assert_error(error, AXIS_MAIL_ERROR, AXIS_MAIL_ERROR_CERTIFICATE);
		g_assert_true(axis_test_smtp_wait_sessions(server, 1, 5000));
		commands = axis_test_smtp_commands(server);
		/* Before TLS, the greeting and STARTTLS; after it, nothing. */
		g_assert_false(sent_after(fx, "TLS "));
		g_assert_false(sent_after(fx, "AUTH"));
		g_assert_cmpuint(commands->len, <=, 2);
		fx->server = kept;
		axis_test_smtp_free(server);
	}
}

/* Spec: A byte after the answer to STARTTLS ends the session */
static void
test_starttls_injection(
	Fixture       *fx,
	gconstpointer  data
){
	AxisTestSmtpScript script;
	AxisMailSmtpConfig config;
	g_autoptr(GError) error = NULL;

	memset(&script, 0, sizeof(script));
	script.after_starttls = "250-AUTH PLAIN\r\n";
	axis_test_smtp_set_script(fx->server, &script);
	config_for(fx, &config, NULL);
	g_assert_cmpint(send_one(fx, &config, 0, NULL, NULL, &error), ==, -1);
	g_assert_error(error, AXIS_MAIL_ERROR, AXIS_MAIL_ERROR_INJECTED);
	g_assert_true(axis_test_smtp_wait_sessions(fx->server, 1, 5000));
	g_assert_false(sent_after(fx, "AUTH"));
	g_assert_false(sent_after(fx, "TLS "));
}

/* Spec: After STARTTLS, EHLO is sent again, and AUTH offered only before
 * TLS is not used */
static void
test_capabilities_again(
	Fixture       *fx,
	gconstpointer  data
){
	AxisTestSmtpScript script;
	AxisMailSmtpConfig config;
	g_autoptr(GError) error = NULL;

	memset(&script, 0, sizeof(script));
	script.capabilities_before = "STARTTLS\r\nAUTH PLAIN LOGIN\r\n";
	script.capabilities = "SIZE 35000000\r\n";
	axis_test_smtp_set_script(fx->server, &script);
	config_for(fx, &config, NULL);
	g_assert_cmpint(send_one(fx, &config, 0, NULL, NULL, &error), ==, -1);
	/* EHLO twice, the second inside TLS; no AUTH at all. */
	g_assert_true(sent_after(fx, "CLEAR EHLO"));
	g_assert_true(sent_after(fx, "TLS EHLO"));
	g_assert_false(sent_after(fx, "AUTH"));
	g_assert_error(error, AXIS_MAIL_ERROR, AXIS_MAIL_ERROR_NO_MECHANISM);
}

/* Spec: Neither AUTH PLAIN nor AUTH LOGIN while a user is set */
static void
test_no_auth_mechanism(
	Fixture       *fx,
	gconstpointer  data
){
	AxisTestSmtpScript script;
	AxisMailSmtpConfig config;
	g_autoptr(GError) error = NULL;

	memset(&script, 0, sizeof(script));
	script.capabilities = "SIZE 35000000\r\nAUTH XOAUTH2 CRAM-MD5\r\n";
	axis_test_smtp_set_script(fx->server, &script);
	config_for(fx, &config, NULL);
	g_assert_cmpint(send_one(fx, &config, 0, NULL, NULL, &error), ==, -1);
	g_assert_error(error, AXIS_MAIL_ERROR, AXIS_MAIL_ERROR_NO_MECHANISM);
	g_assert_true(axis_mail_error_is_server(error->code));
	g_assert_false(sent_after(fx, "MAIL"));
	/* Without a user, a relay needs none, over TLS still. */
	{
		g_autoptr(GError) relay = NULL;

		axis_test_smtp_reset(fx->server);
		config.user = NULL;
		config.password = NULL;
		g_assert_cmpint(send_one(fx, &config, 0, NULL, NULL, &relay), ==, AXIS_MAIL_END_SENT);
		g_assert_no_error(relay);
		g_assert_false(sent_after(fx, "AUTH"));
		g_assert_false(sent_after(fx, "CLEAR MAIL"));
	}
	/* AUTH LOGIN when PLAIN is not offered. */
	{
		g_autoptr(GError) login = NULL;
		g_autofree gchar *user64 = g_base64_encode((const guchar *)USER, strlen(USER));
		g_autofree gchar *expect = g_strdup_printf("TLS %s", user64);

		memset(&script, 0, sizeof(script));
		script.capabilities = "AUTH LOGIN\r\n";
		axis_test_smtp_set_script(fx->server, &script);
		axis_test_smtp_reset(fx->server);
		config_for(fx, &config, NULL);
		g_assert_cmpint(send_one(fx, &config, 0, NULL, NULL, &login), ==, AXIS_MAIL_END_SENT);
		g_assert_no_error(login);
		g_assert_true(sent_after(fx, "TLS AUTH LOGIN"));
		g_assert_true(sent_after(fx, expect));
	}
}

/* Spec: A sign-in refused */
static void
test_auth_refused(
	Fixture       *fx,
	gconstpointer  data
){
	static const gchar *const answers[] = { "535 5.7.8 Username and Password not accepted " PASSWORD "\r\n",
		"534 5.7.9 Application-specific password required\r\n", "530 5.7.0 Authentication required\r\n" };
	guint i;

	for (i = 0; i < G_N_ELEMENTS(answers); i++) {
		AxisTestSmtpScript script;
		AxisMailSmtpConfig config;
		AxisMailAnswer answer;
		g_autoptr(GError) error = NULL;

		memset(&script, 0, sizeof(script));
		script.auth = answers[i];
		axis_test_smtp_set_script(fx->server, &script);
		axis_test_smtp_reset(fx->server);
		config_for(fx, &config, NULL);
		memset(&answer, 0, sizeof(answer));
		g_assert_cmpint(send_one(fx, &config, 0, NULL, &answer, &error), ==, -1);
		g_assert_error(error, AXIS_MAIL_ERROR, AXIS_MAIL_ERROR_AUTH_REFUSED);
		g_assert_false(axis_mail_error_may_pass(error->code));
		g_assert_true(axis_mail_error_is_server(error->code));
		g_assert_false(sent_after(fx, "MAIL"));
		/* The codes, never the text. */
		g_assert_null(answer.text);
		g_assert_null(strstr(error->message, PASSWORD));
		g_assert_null(strstr(error->message, "accepted"));
		if (i == 1) {
			g_assert_cmpuint(answer.code, ==, 534);
			g_assert_cmpstr(answer.status, ==, "5.7.9");
		}
		g_free(answer.text);
	}
	/* A 4xx to the sign-in may pass. */
	{
		AxisTestSmtpScript script;
		AxisMailSmtpConfig config;
		g_autoptr(GError) error = NULL;

		memset(&script, 0, sizeof(script));
		script.auth = "454 4.7.0 Temporary authentication failure\r\n";
		axis_test_smtp_set_script(fx->server, &script);
		config_for(fx, &config, NULL);
		g_assert_cmpint(send_one(fx, &config, 0, NULL, NULL, &error), ==, -1);
		g_assert_error(error, AXIS_MAIL_ERROR, AXIS_MAIL_ERROR_TEMPORARY);
		g_assert_true(axis_mail_error_may_pass(error->code));
	}
}

/* Spec: A message larger than the server's SIZE */
static void
test_size(
	Fixture       *fx,
	gconstpointer  data
){
	static const struct
	{
		const gchar *capabilities;
		guint64      limit;
		gboolean     sent;
		gboolean     size_param;
	} cases[] = {
		{ "SIZE 1000\r\nAUTH PLAIN\r\n", 25000000, FALSE, TRUE },	/* the server's limit */
		{ "SIZE 35000000\r\nAUTH PLAIN\r\n", 1000, TRUE, TRUE },	/* the server's, above the setting */
		{ "SIZE 0\r\nAUTH PLAIN\r\n", 1000, FALSE, TRUE },	/* none: the setting */
		{ "SIZE\r\nAUTH PLAIN\r\n", 1000, FALSE, TRUE },
		{ "AUTH PLAIN\r\n", 1000, FALSE, FALSE },
		{ "AUTH PLAIN\r\n", 25000000, TRUE, FALSE },
		{ "SIZE 0\r\nAUTH PLAIN\r\n", 25000000, TRUE, TRUE }
	};
	guint i;

	for (i = 0; i < G_N_ELEMENTS(cases); i++) {
		AxisTestSmtpScript script;
		AxisMailSmtpConfig config;
		g_autoptr(GError) error = NULL;
		gint end;

		memset(&script, 0, sizeof(script));
		script.capabilities = cases[i].capabilities;
		axis_test_smtp_set_script(fx->server, &script);
		axis_test_smtp_reset(fx->server);
		config_for(fx, &config, NULL);
		end = send_one(fx, &config, cases[i].limit, NULL, NULL, &error);
		if (cases[i].sent) {
			g_assert_no_error(error);
			g_assert_cmpint(end, ==, AXIS_MAIL_END_SENT);
			g_assert_true(sent_after(fx, cases[i].size_param ? "MAIL FROM:<" FROM "> SIZE=" : "MAIL FROM:<" FROM ">"));
		} else {
			g_assert_error(error, AXIS_MAIL_ERROR, AXIS_MAIL_ERROR_TOO_LARGE);
			g_assert_nonnull(strstr(error->message, "takes messages up to"));
			g_assert_false(sent_after(fx, "MAIL"));
		}
		if (!cases[i].size_param)
			g_assert_false(sent_after(fx, "SIZE="));
	}
	/* The size sent is the message's as RFC 1870 counts it. */
	{
		g_autoptr(AxisMailMessage) message = message_of("The Saltmere Ledger - Ann Example.epub", 3000,
			"application/epub+zip");
		g_autofree gchar *expect = g_strdup_printf("TLS MAIL FROM:<" FROM "> SIZE=%" G_GUINT64_FORMAT,
			axis_mail_message_size(message));
		g_autoptr(GBytes) received = NULL;

		g_assert_true(sent_after(fx, expect));
		received = axis_test_smtp_last_data(fx->server);
		/* (Nothing in it begins with a dot, so stuffing added nothing.) */
		g_assert_cmpuint(g_bytes_get_size(received), ==, axis_mail_message_size(message));
	}
}

/* Spec: The answer to the end of the message */
static void
test_final_answer(
	Fixture       *fx,
	gconstpointer  data
){
	static const struct
	{
		const gchar *final;
		gboolean     close;
		gboolean     silent;
		gint         end;
		guint        code;
	} cases[] = {
		{ "250 2.0.0 OK queued\r\n", FALSE, FALSE, AXIS_MAIL_END_SENT, 250 },
		{ "451 4.3.0 Try again later\r\n", FALSE, FALSE, AXIS_MAIL_END_FAILED, 451 },
		{ "554 5.6.0 Message refused\r\n", FALSE, FALSE, AXIS_MAIL_END_FAILED, 554 },
		{ "354 more\r\n", FALSE, FALSE, AXIS_MAIL_END_NOT_KNOWN, 354 },
		{ "150 odd\r\n", FALSE, FALSE, AXIS_MAIL_END_NOT_KNOWN, 0 },
		{ "099 odd\r\n", FALSE, FALSE, AXIS_MAIL_END_NOT_KNOWN, 0 },
		{ "600 odd\r\n", FALSE, FALSE, AXIS_MAIL_END_NOT_KNOWN, 0 },
		{ "999 odd\r\n", FALSE, FALSE, AXIS_MAIL_END_NOT_KNOWN, 0 },
		{ "260 odd\r\n", FALSE, FALSE, AXIS_MAIL_END_NOT_KNOWN, 0 },
		{ "590 odd\r\n", FALSE, FALSE, AXIS_MAIL_END_NOT_KNOWN, 0 },
		{ "250 no end", FALSE, FALSE, AXIS_MAIL_END_NOT_KNOWN, 0 },
		{ NULL, TRUE, FALSE, AXIS_MAIL_END_NOT_KNOWN, 0 },
		{ NULL, FALSE, TRUE, AXIS_MAIL_END_NOT_KNOWN, 0 }
	};
	guint i;

	for (i = 0; i < G_N_ELEMENTS(cases); i++) {
		AxisTestSmtpScript script;
		AxisMailSmtpConfig config;
		AxisMailAnswer answer;
		g_autoptr(GError) error = NULL;
		g_autofree gchar *why = NULL;
		gint end;

		memset(&script, 0, sizeof(script));
		script.final = cases[i].final;
		script.final_close = cases[i].close;
		script.final_silent = cases[i].silent || (cases[i].final != NULL && strstr(cases[i].final, "\r\n") == NULL);
		axis_test_smtp_set_script(fx->server, &script);
		axis_test_smtp_reset(fx->server);
		config_for(fx, &config, NULL);
		memset(&answer, 0, sizeof(answer));
		end = send_one(fx, &config, 0, &why, &answer, &error);
		g_assert_no_error(error);
		g_assert_cmpint(end, ==, cases[i].end);
		if (cases[i].end == AXIS_MAIL_END_NOT_KNOWN)
			g_assert_nonnull(why);
		if (cases[i].code != 0)
			g_assert_cmpuint(answer.code, ==, cases[i].code);
		/* Every code kept is one the column takes. */
		g_assert_true(answer.code == 0 || (answer.code >= 200 && answer.code <= 559 && answer.code % 100 < 60));
		/* One end of data, and no second session. */
		g_assert_true(axis_test_smtp_wait_sessions(fx->server, 1, 10000));
		g_assert_cmpuint(axis_test_smtp_ends(fx->server), ==, 1);
		g_assert_cmpuint(axis_test_smtp_sessions(fx->server), ==, 1);
		g_free(answer.text);
	}
}

/* Spec: Lost after the end of the message */
static void
test_lost_after_end(
	Fixture       *fx,
	gconstpointer  data
){
	AxisTestSmtpScript script;
	AxisMailSmtpConfig config;
	g_autoptr(GError) error = NULL;
	g_autofree gchar *why = NULL;

	memset(&script, 0, sizeof(script));
	script.final_close = TRUE;
	axis_test_smtp_set_script(fx->server, &script);
	config_for(fx, &config, NULL);
	g_assert_cmpint(send_one(fx, &config, 0, &why, NULL, &error), ==, AXIS_MAIL_END_NOT_KNOWN);
	g_assert_cmpstr(why, ==, "lost");
	g_assert_true(axis_test_smtp_wait_sessions(fx->server, 1, 5000));
	g_assert_cmpuint(axis_test_smtp_sessions(fx->server), ==, 1);
}

/* Spec: A 4xx before the end, an answer that does not come in time, and one
 * that cannot be read before the end may pass (the session's part; the
 * tries are the send's, test-books-kindle.c) */
static void
test_temporary(
	Fixture       *fx,
	gconstpointer  data
){
	AxisTestSmtpScript scripts[4];
	gint codes[4] = { AXIS_MAIL_ERROR_TEMPORARY, AXIS_MAIL_ERROR_TEMPORARY, AXIS_MAIL_ERROR_UNREADABLE,
		AXIS_MAIL_ERROR_TIMEOUT };
	guint i;

	memset(scripts, 0, sizeof(scripts));
	scripts[0].rcpt = "450 4.2.1 Mailbox busy\r\n";
	scripts[1].data = "421 4.3.2 Shutting down\r\n";
	scripts[2].mail = "250 ok\n";
	scripts[3].greet_silent = TRUE;
	for (i = 0; i < G_N_ELEMENTS(scripts); i++) {
		AxisMailSmtpConfig config;
		g_autoptr(GError) error = NULL;

		axis_test_smtp_set_script(fx->server, &scripts[i]);
		axis_test_smtp_reset(fx->server);
		config_for(fx, &config, NULL);
		g_assert_cmpint(send_one(fx, &config, 0, NULL, NULL, &error), ==, -1);
		g_assert_error(error, AXIS_MAIL_ERROR, codes[i]);
		g_assert_true(axis_mail_error_may_pass(error->code));
		g_assert_cmpuint(axis_test_smtp_ends(fx->server), ==, 0);
	}
	/* A 5xx to the recipient, or to the sender, does not pass. */
	{
		AxisTestSmtpScript script;
		AxisMailSmtpConfig config;
		g_autoptr(GError) rcpt = NULL;
		g_autoptr(GError) mail = NULL;

		memset(&script, 0, sizeof(script));
		script.rcpt = "550 5.1.1 No such user\r\n";
		axis_test_smtp_set_script(fx->server, &script);
		config_for(fx, &config, NULL);
		g_assert_cmpint(send_one(fx, &config, 0, NULL, NULL, &rcpt), ==, -1);
		g_assert_error(rcpt, AXIS_MAIL_ERROR, AXIS_MAIL_ERROR_RECIPIENT_REFUSED);
		g_assert_false(axis_mail_error_may_pass(rcpt->code));
		memset(&script, 0, sizeof(script));
		script.mail = "553 5.7.1 Sender not allowed\r\n";
		axis_test_smtp_set_script(fx->server, &script);
		g_assert_cmpint(send_one(fx, &config, 0, NULL, NULL, &mail), ==, -1);
		g_assert_error(mail, AXIS_MAIL_ERROR, AXIS_MAIL_ERROR_SENDER_REFUSED);
		g_assert_true(axis_mail_error_is_server(mail->code));
	}
}

/* Spec: Only CR LF pairs before the final line */
static void
test_line_endings(
	Fixture       *fx,
	gconstpointer  data
){
	AxisTestSmtpScript script;
	AxisMailSmtpConfig config;
	g_autoptr(GError) error = NULL;
	g_autoptr(GBytes) received = NULL;
	const guint8 *bytes;
	gsize n = 0;
	gsize i;

	memset(&script, 0, sizeof(script));
	script.bare_lf_ends = TRUE;
	axis_test_smtp_set_script(fx->server, &script);
	config_for(fx, &config, NULL);
	g_assert_cmpint(send_one(fx, &config, 0, NULL, NULL, &error), ==, AXIS_MAIL_END_SENT);
	g_assert_false(axis_test_smtp_lax_end_seen(fx->server));
	received = axis_test_smtp_last_data(fx->server);
	bytes = g_bytes_get_data(received, &n);
	for (i = 0; i < n; i++) {
		if (bytes[i] == '\r')
			g_assert_true(i + 1 < n && bytes[i + 1] == '\n');
		if (bytes[i] == '\n')
			g_assert_true(i > 0 && bytes[i - 1] == '\r');
		/* No line begins with a dot that is not stuffed. */
		if ((i == 0 || bytes[i - 1] == '\n') && bytes[i] == '.')
			g_assert_true(i + 1 < n && bytes[i + 1] == '.');
	}
	g_assert_true(n >= 2 && bytes[n - 2] == '\r' && bytes[n - 1] == '\n');
}

/* Spec: The password, nowhere but inside TLS's AUTH line */
static void
test_secrets_nowhere(
	Fixture       *fx,
	gconstpointer  data
){
	AxisTestSmtpScript script;
	AxisMailSmtpConfig config;
	AxisMailAnswer answer;
	g_autoptr(GError) error = NULL;
	g_autoptr(GPtrArray) commands = NULL;
	g_autofree gchar *plain = NULL;
	guint i;

	/* A server that says the password back in a later answer. */
	memset(&script, 0, sizeof(script));
	script.rcpt = "550 5.1.1 no such user " PASSWORD " " USER "\r\n";
	axis_test_smtp_set_script(fx->server, &script);
	config_for(fx, &config, NULL);
	memset(&answer, 0, sizeof(answer));
	g_assert_cmpint(send_one(fx, &config, 0, NULL, &answer, &error), ==, -1);
	g_assert_null(strstr(error->message, PASSWORD));
	g_assert_nonnull(answer.text);
	g_assert_null(strstr(answer.text, PASSWORD));
	g_assert_null(strstr(answer.text, USER));
	g_free(answer.text);
	/* Only inside TLS. */
	commands = axis_test_smtp_commands(fx->server);
	for (i = 0; i < commands->len; i++) {
		const gchar *line = g_ptr_array_index(commands, i);

		if (strstr(line, "AUTH") != NULL)
			g_assert_true(g_str_has_prefix(line, "TLS "));
	}
	/* Never as itself. */
	plain = axis_test_smtp_everything(fx->server);
	g_assert_null(strstr(plain, PASSWORD));
}

/* ── The review's findings ──────────────────────────────────────── */

/* Whether @text holds a part of @secret of %AXIS_MAIL_SECRET_PART bytes,
 * with letters in either case when @fold. */
static gboolean
holds_part(
	const gchar *text,
	const gchar *secret,
	gboolean     fold
){
	gsize n = strlen(secret);
	gsize i;

	for (i = 0; text != NULL && i + AXIS_MAIL_SECRET_PART <= n; i++) {
		const gchar *p;

		for (p = text; *p != '\0'; p++) {
			if (fold ? g_ascii_strncasecmp(p, secret + i, AXIS_MAIL_SECRET_PART) == 0 :
			    strncmp(p, secret + i, AXIS_MAIL_SECRET_PART) == 0)
				return TRUE;
		}
	}
	return FALSE;
}

/* Spec: The password blanked out before the cut (the kept text) */
static void
test_kept_before_the_cut(void)
{
	const AxisMailSecret secrets[] = { { PASSWORD, AXIS_MAIL_SECRET_PART }, { USER, 0 } };
	const AxisMailSecret spaced = { "abcd efgh ijkl mnop", AXIS_MAIL_SECRET_PART };
	const AxisMailSecret starry = { "abcde***fghij", AXIS_MAIL_SECRET_PART };
	const AxisMailSecret nbsp = { "abcd\xc2\xa0" "efgh ijkl", AXIS_MAIL_SECRET_PART };
	g_autofree gchar *letters = g_strnfill(189, 'a');
	g_autofree gchar *across = g_strconcat(letters, PASSWORD, " rejected", NULL);
	g_autofree gchar *kept = axis_mail_kept_text(across, secrets, G_N_ELEMENTS(secrets), FALSE,
		AXIS_MAIL_REPLY_MAX_TEXT);
	g_autofree gchar *more = g_strnfill(193, 'a');
	g_autofree gchar *at_the_cut = g_strconcat(more, PASSWORD, " rejected", NULL);
	g_autofree gchar *cut = axis_mail_kept_text(at_the_cut, secrets, G_N_ELEMENTS(secrets), FALSE,
		AXIS_MAIL_REPLY_MAX_TEXT);
	g_autofree gchar *uncut = axis_mail_kept_text(at_the_cut, secrets, G_N_ELEMENTS(secrets), FALSE, G_MAXUINT);
	g_autofree gchar *part = axis_mail_kept_text("not accepted for made-up-ap", secrets, G_N_ELEMENTS(secrets), FALSE,
		AXIS_MAIL_REPLY_MAX_TEXT);
	g_autofree gchar *short_part = axis_mail_kept_text("see made-up for help", secrets, G_N_ELEMENTS(secrets), FALSE,
		AXIS_MAIL_REPLY_MAX_TEXT);
	g_autofree gchar *user_part = axis_mail_kept_text("no user axis-sender here", secrets, G_N_ELEMENTS(secrets), FALSE,
		AXIS_MAIL_REPLY_MAX_TEXT);
	g_autofree gchar *tabbed = axis_mail_kept_text("bad abcd\tefgh\tijkl\tmnop here", &spaced, 1, FALSE,
		AXIS_MAIL_REPLY_MAX_TEXT);
	g_autofree gchar *capitals = axis_mail_kept_text("PLAIN LOGIN MADE-UP-APP-PASSWORD", secrets,
		G_N_ELEMENTS(secrets), TRUE, AXIS_MAIL_REPLY_MAX_TEXT);
	g_autofree gchar *again = axis_mail_kept_text("abcdeabcde***fghij", &starry, 1, FALSE, AXIS_MAIL_REPLY_MAX_TEXT);
	g_autofree gchar *spaced_kept = axis_mail_kept_text("x abcd\xc2\xa0" "efgh ijkl y", &nbsp, 1, FALSE,
		AXIS_MAIL_REPLY_MAX_TEXT);

	/* The password across the cut at 200 characters: gone, whatever of it the
	 * cut would have kept. */
	g_assert_nonnull(kept);
	g_assert_true(g_str_has_prefix(kept, letters));
	g_assert_false(holds_part(kept, PASSWORD, FALSE));
	g_assert_cmpuint(g_utf8_strlen(kept, -1), <=, AXIS_MAIL_REPLY_MAX_TEXT);
	g_assert_nonnull(strstr(kept, "***"));
	/* Where the cut would leave 7 bytes of it, fewer than a part: blanked
	 * before the cut, nothing of it is left, and the text kept is the start
	 * of the whole text kept. */
	g_assert_true(g_str_has_suffix(uncut, "*** rejected"));
	g_assert_true(g_str_has_prefix(uncut, cut));
	g_assert_null(strstr(cut, "made-up"));
	/* A part of it of 10 bytes, given back cut short; one of 7 is not one. */
	g_assert_cmpstr(part, ==, "not accepted for ***");
	g_assert_cmpstr(short_part, ==, "see made-up for help");
	/* The user name, no secret of its own, only whole. */
	g_assert_cmpstr(user_part, ==, "no user axis-sender here");
	/* Given back with tabs where it has spaces, which the cleaner makes
	 * spaces; and in capitals, where letters match in either case. */
	g_assert_cmpstr(tabbed, ==, "bad *** here");
	g_assert_cmpstr(capitals, ==, "PLAIN LOGIN ***");
	/* A secret with a character that the cleaner makes a space of (a no-break
	 * space) is looked for as the cleaner makes it too. */
	g_assert_cmpstr(spaced_kept, ==, "x *** y");
	/* A blank that makes a part with its neighbours is blanked again. */
	g_assert_cmpstr(again, ==, "***");
	g_assert_null(axis_mail_kept_text(NULL, secrets, G_N_ELEMENTS(secrets), FALSE, AXIS_MAIL_REPLY_MAX_TEXT));
}

/* Spec: The password blanked out before the cut (a session's answers, the
 * mechanisms of AUTH, the base64 of the sign-in) */
static void
test_secret_across_the_cut(
	Fixture       *fx,
	gconstpointer  data
){
	AxisTestSmtpScript script;
	AxisMailSmtpConfig config;
	g_autofree gchar *letters = g_strnfill(193, 'a');
	g_autofree gchar *mail = g_strdup_printf("550 5.1.0 %s%s rejected\r\n", letters, PASSWORD);
	g_autofree gchar *upper = g_ascii_strup(PASSWORD, -1);
	g_autofree gchar *caps = g_strdup_printf("SIZE 35000000\r\nAUTH PLAIN LOGIN %s\r\n", upper);
	g_autofree gchar *plain = NULL;
	g_autofree gchar *rcpt = NULL;
	guint round;

	{
		gsize nu = strlen(USER);
		gsize np = strlen(PASSWORD);
		g_autofree guint8 *bytes = g_malloc0(nu + np + 2);

		memcpy(bytes + 1, USER, nu);
		memcpy(bytes + nu + 2, PASSWORD, np);
		plain = g_base64_encode(bytes, nu + np + 2);
	}
	rcpt = g_strdup_printf("550 5.1.1 %s%s\r\n", letters, plain);
	for (round = 0; round < 3; round++) {
		AxisMailAnswer answer;
		g_autoptr(GError) error = NULL;
		gint refused;

		memset(&script, 0, sizeof(script));
		script.capabilities = caps;
		if (round == 0)
			script.mail = mail;
		else if (round == 1)
			script.rcpt = rcpt;
		else
			script.mail = "550 5.7.0 not accepted for made-up-ap\r\n";
		axis_test_smtp_set_script(fx->server, &script);
		config_for(fx, &config, NULL);
		memset(&answer, 0, sizeof(answer));
		refused = round == 1 ? AXIS_MAIL_ERROR_RECIPIENT_REFUSED : AXIS_MAIL_ERROR_SENDER_REFUSED;
		g_assert_cmpint(send_one(fx, &config, 0, NULL, &answer, &error), ==, -1);
		g_assert_error(error, AXIS_MAIL_ERROR, refused);
		g_assert_nonnull(answer.text);
		g_assert_false(holds_part(answer.text, PASSWORD, FALSE));
		g_assert_false(holds_part(answer.text, plain, FALSE));
		if (round < 2) {
			g_assert_true(g_str_has_prefix(answer.text, letters));
			/* (Of the 7 bytes that the cut leaves of either, none.) */
			g_assert_true(g_str_has_prefix(answer.text + strlen(letters), "***"));
		} else {
			/* A part of it of 10 bytes, which the server cut short. */
			g_assert_cmpstr(answer.text, ==, "not accepted for ***");
		}
		g_free(answer.text);
	}
	/* The mechanisms of AUTH, which Check the server shows: the password in
	 * capitals among them is blanked out too. */
	{
		g_autoptr(AxisMailSmtp) smtp = NULL;
		g_autoptr(GError) error = NULL;
		const AxisMailSmtpFacts *facts;

		axis_test_smtp_set_script(fx->server, &script);
		config_for(fx, &config, NULL);
		smtp = axis_mail_smtp_new(&config);
		g_assert_true(axis_mail_smtp_open(smtp, NULL, &error));
		g_assert_no_error(error);
		facts = axis_mail_smtp_get_facts(smtp);
		g_assert_cmpstr(facts->auth, ==, "PLAIN LOGIN ***");
		g_assert_false(holds_part(facts->auth, PASSWORD, TRUE));
		axis_mail_smtp_quit(smtp);
	}
}

/* A session opened, its envelope sent: for the tests of time below. */
static AxisMailSmtp *
opened(
	Fixture            *fx,
	AxisMailSmtpConfig *config,
	guint64             size
){
	AxisMailSmtp *smtp = axis_mail_smtp_new(config);
	g_autoptr(GError) error = NULL;

	g_assert_true(axis_mail_smtp_open(smtp, NULL, &error));
	g_assert_no_error(error);
	g_assert_true(axis_mail_smtp_envelope(smtp, FROM, TO, size, 0, NULL, &error));
	g_assert_no_error(error);
	return smtp;
}

static gint64
ms_since(gint64 start)
{
	return (g_get_monotonic_time() - start) / 1000;
}

/* Spec: An answer's time is the whole answer's (MAIL FROM's, a byte at a
 * time) */
static void
test_answer_in_all(
	Fixture       *fx,
	gconstpointer  data
){
	AxisTestSmtpScript script;
	AxisMailSmtpConfig config;
	g_autoptr(AxisMailSmtp) smtp = NULL;
	g_autoptr(GError) error = NULL;
	gint64 start;

	memset(&script, 0, sizeof(script));
	script.mail = "250 2.1.0 OK, the made-up sender is taken\r\n";
	script.dribble = AXIS_TEST_SMTP_STEP_MAIL;
	script.dribble_ms = 200;
	axis_test_smtp_set_script(fx->server, &script);
	config_for(fx, &config, NULL);
	config.answer_ms = 1000;
	smtp = axis_mail_smtp_new(&config);
	g_assert_true(axis_mail_smtp_open(smtp, NULL, &error));
	start = g_get_monotonic_time();
	/* Each byte in 200 ms, the answer's 43 in 8.6 seconds: ended at its 1. */
	g_assert_false(axis_mail_smtp_envelope(smtp, FROM, TO, 1000, 0, NULL, &error));
	g_assert_error(error, AXIS_MAIL_ERROR, AXIS_MAIL_ERROR_TIMEOUT);
	g_assert_cmpint(ms_since(start), >=, 900);
	g_assert_cmpint(ms_since(start), <, 2500);
}

/* Spec: The end's time is the whole answer's */
static void
test_end_in_all(
	Fixture       *fx,
	gconstpointer  data
){
	AxisTestSmtpScript script;
	AxisMailSmtpConfig config;
	g_autoptr(AxisMailSmtp) smtp = NULL;
	g_autoptr(AxisMailMessage) message = message_of("The Saltmere Ledger - Ann Example.epub", 3000,
		"application/epub+zip");
	g_autoptr(GError) error = NULL;
	g_autofree gchar *why = NULL;
	gint64 start;

	memset(&script, 0, sizeof(script));
	script.final = "250 2.0.0 OK, queued as made-up, thank you\r\n";
	script.dribble = AXIS_TEST_SMTP_STEP_FINAL;
	script.dribble_ms = 200;
	axis_test_smtp_set_script(fx->server, &script);
	config_for(fx, &config, NULL);
	config.end_ms = 1000;
	smtp = opened(fx, &config, axis_mail_message_size(message));
	g_assert_true(axis_mail_smtp_data(smtp, message, NULL, &error));
	g_assert_no_error(error);
	start = g_get_monotonic_time();
	g_assert_cmpint(axis_mail_smtp_end(smtp, &why), ==, AXIS_MAIL_END_NOT_KNOWN);
	g_assert_cmpstr(why, ==, "no_answer");
	g_assert_cmpint(ms_since(start), >=, 900);
	g_assert_cmpint(ms_since(start), <, 2500);
	g_assert_true(axis_test_smtp_wait_sessions(fx->server, 1, 15000));
	g_assert_cmpuint(axis_test_smtp_ends(fx->server), ==, 1);
}

/* Spec: QUIT's time is the whole answer's */
static void
test_quit_in_all(
	Fixture       *fx,
	gconstpointer  data
){
	AxisTestSmtpScript script;
	AxisMailSmtpConfig config;
	g_autoptr(AxisMailSmtp) smtp = NULL;
	g_autoptr(AxisMailMessage) message = message_of("The Saltmere Ledger - Ann Example.epub", 3000,
		"application/epub+zip");
	g_autoptr(GError) error = NULL;
	gint64 start;

	memset(&script, 0, sizeof(script));
	script.quit = "221 2.0.0 Bye, and thank you for the made-up mail\r\n";
	script.dribble = AXIS_TEST_SMTP_STEP_QUIT;
	script.dribble_ms = 200;
	axis_test_smtp_set_script(fx->server, &script);
	config_for(fx, &config, NULL);
	config.quit_ms = 1000;
	smtp = opened(fx, &config, axis_mail_message_size(message));
	g_assert_true(axis_mail_smtp_data(smtp, message, NULL, &error));
	g_assert_cmpint(axis_mail_smtp_end(smtp, NULL), ==, AXIS_MAIL_END_SENT);
	start = g_get_monotonic_time();
	axis_mail_smtp_quit(smtp);
	g_assert_cmpint(ms_since(start), <, 2500);
}

/* Spec: The session's one deadline, over every answer */
static void
test_session_in_all(
	Fixture       *fx,
	gconstpointer  data
){
	AxisTestSmtpScript script;
	AxisMailSmtpConfig config;
	g_autoptr(AxisMailSmtp) smtp = NULL;
	g_autoptr(GError) error = NULL;
	gint64 start;

	/* Each answer well within its own time, all of them past the session's. */
	memset(&script, 0, sizeof(script));
	script.dribble = AXIS_TEST_SMTP_STEP_GREETING | AXIS_TEST_SMTP_STEP_EHLO;
	script.dribble_ms = 60;
	axis_test_smtp_set_script(fx->server, &script);
	config_for(fx, &config, NULL);
	config.answer_ms = 5000;
	config.session_ms = 2500;
	smtp = axis_mail_smtp_new(&config);
	start = g_get_monotonic_time();
	g_assert_false(axis_mail_smtp_open(smtp, NULL, &error));
	g_assert_error(error, AXIS_MAIL_ERROR, AXIS_MAIL_ERROR_TIMEOUT);
	g_assert_cmpint(ms_since(start), <, 3500);
	g_assert_false(sent_after(fx, "AUTH"));
}

/* Spec: The STARTTLS handshake within an answer's time */
static void
test_handshake_in_time(
	Fixture       *fx,
	gconstpointer  data
){
	AxisTestSmtpScript script;
	AxisMailSmtpConfig config;
	g_autoptr(AxisMailSmtp) smtp = NULL;
	g_autoptr(GError) error = NULL;
	gint64 start;

	memset(&script, 0, sizeof(script));
	script.starttls_silent = TRUE;
	axis_test_smtp_set_script(fx->server, &script);
	config_for(fx, &config, NULL);
	config.answer_ms = 1000;
	smtp = axis_mail_smtp_new(&config);
	start = g_get_monotonic_time();
	g_assert_false(axis_mail_smtp_open(smtp, NULL, &error));
	g_assert_error(error, AXIS_MAIL_ERROR, AXIS_MAIL_ERROR_TIMEOUT);
	g_assert_cmpint(ms_since(start), <, 2500);
	g_assert_false(sent_after(fx, "AUTH"));
}

/* Spec: The message within the session's time, however slowly the server
 * takes it */
static void
test_message_in_session(
	Fixture       *fx,
	gconstpointer  data
){
	AxisTestSmtpScript script;
	AxisMailSmtpConfig config;
	g_autoptr(AxisMailSmtp) smtp = NULL;
	g_autoptr(AxisMailMessage) message = message_of("The Saltmere Ledger - Ann Example.epub", 20000000,
		"application/epub+zip");
	g_autoptr(GError) error = NULL;
	gint64 start;

	/* 4 KiB each 5 ms: each piece of the message in well under the session's
	 * time, all of its 27 MB in more than half a minute. */
	memset(&script, 0, sizeof(script));
	script.data_read_ms = 5;
	axis_test_smtp_set_script(fx->server, &script);
	config_for(fx, &config, NULL);
	config.session_ms = 3000;
	start = g_get_monotonic_time();
	smtp = opened(fx, &config, axis_mail_message_size(message));
	g_assert_false(axis_mail_smtp_data(smtp, message, NULL, &error));
	g_assert_error(error, AXIS_MAIL_ERROR, AXIS_MAIL_ERROR_TIMEOUT);
	g_assert_cmpint(ms_since(start), <, 4500);
	/* (The server reads what is in the sockets for minutes yet: no end is
	 * in it.) */
	g_assert_cmpuint(axis_test_smtp_ends(fx->server), ==, 0);
}

/* Spec: An answer before the end of the message is not the answer to the
 * end: in a write of its own after DATA's, and in DATA's own */
static void
test_early_answer(
	Fixture       *fx,
	gconstpointer  data
){
	guint round;

	for (round = 0; round < 2; round++) {
		AxisTestSmtpScript script;
		AxisMailSmtpConfig config;
		g_autoptr(AxisMailSmtp) smtp = NULL;
		g_autoptr(AxisMailMessage) message = message_of("The Saltmere Ledger - Ann Example.epub", 3000,
			"application/epub+zip");
		g_autoptr(GError) error = NULL;
		AxisTestSmtp *server = axis_test_smtp_new(AXIS_TEST_SMTP_STARTTLS, NULL, NULL);
		AxisTestSmtp *kept = fx->server;

		fx->server = server;
		memset(&script, 0, sizeof(script));
		if (round == 0)
			script.data_early = "250 2.0.0 early\r\n";
		else
			script.data = "354 Go ahead\r\n250 2.0.0 early\r\n";
		script.final = "554 5.0.0 refused\r\n";
		axis_test_smtp_set_script(server, &script);
		config_for(fx, &config, NULL);
		smtp = opened(fx, &config, axis_mail_message_size(message));
		g_assert_false(axis_mail_smtp_data(smtp, message, NULL, &error));
		g_assert_error(error, AXIS_MAIL_ERROR, AXIS_MAIL_ERROR_UNREADABLE);
		g_assert_true(axis_mail_error_may_pass(error->code));
		g_assert_true(axis_test_smtp_wait_sessions(server, 1, 15000));
		/* The final line was never written. */
		g_assert_cmpuint(axis_test_smtp_ends(server), ==, 0);
		fx->server = kept;
		axis_test_smtp_free(server);
	}
}

/* Spec: A drop in the middle of the message is tried again, never not
 * known */
static void
test_drop_in_message(
	Fixture       *fx,
	gconstpointer  data
){
	AxisTestSmtpScript script;
	AxisMailSmtpConfig config;
	g_autoptr(AxisMailSmtp) smtp = NULL;
	g_autoptr(AxisMailMessage) message = message_of("The Saltmere Ledger - Ann Example.epub", 3000,
		"application/epub+zip");
	g_autoptr(GError) error = NULL;

	memset(&script, 0, sizeof(script));
	script.data_close_after = 20;
	axis_test_smtp_set_script(fx->server, &script);
	config_for(fx, &config, NULL);
	smtp = opened(fx, &config, axis_mail_message_size(message));
	if (axis_mail_smtp_data(smtp, message, NULL, &error)) {
		g_autofree gchar *why = NULL;

		/* Written into the socket before the server closed: the close is seen
		 * before the final line (as the time of the record of `ending` lets
		 * it be), and nothing is ended. */
		g_assert_true(axis_test_smtp_wait_sessions(fx->server, 1, 15000));
		g_assert_cmpint(axis_mail_smtp_end(smtp, &why), ==, AXIS_MAIL_END_NOT_BEGUN);
		g_assert_cmpstr(why, ==, "lost");
	} else {
		g_assert_true(error->code == AXIS_MAIL_ERROR_LOST || error->code == AXIS_MAIL_ERROR_UNREADABLE);
		g_assert_true(axis_mail_error_may_pass(error->code));
	}
	g_assert_true(axis_test_smtp_wait_sessions(fx->server, 1, 15000));
	g_assert_cmpuint(axis_test_smtp_ends(fx->server), ==, 0);
}

/* Spec: A send starts no program (the mail client's part): no function of
 * the client makes a process, which its source shows */
static void
test_no_command_line(void)
{
	static const gchar *const files[] = { "src/mail/axis-mail-smtp.c", "src/mail/axis-mail-message.c",
		"src/mail/axis-mail-reply.c", "src/mail/axis-mail-address.c", NULL };
	static const gchar *const words[] = { "g_spawn", "GSubprocess", "g_subprocess", "fork(", "exec", "popen", "system(",
		"axis_probe_run", NULL };
	guint i;

	for (i = 0; files[i] != NULL; i++) {
		g_autofree gchar *text = NULL;
		g_autoptr(GError) error = NULL;
		guint k;

		g_assert_true(g_file_get_contents(files[i], &text, NULL, &error));
		for (k = 0; words[k] != NULL; k++) {
			if (strstr(text, words[k]) != NULL)
				g_error("%s holds %s", files[i], words[k]);
		}
	}
}

/* Spec: The mail traffic is of the kinds that "internet" binds */
static void
test_traffic_kind(void)
{
	g_assert_true(axis_outbound_traffic_is_internet(AXIS_OUTBOUND_TRAFFIC_MAIL));
}

int
main(int argc, char **argv)
{
	g_test_init(&argc, &argv, NULL);

	g_test_add_func("/books/devices/address-form/rule", test_address_form);
	g_test_add_func("/mail/smtp/host-name", test_host_name);
	g_test_add_func("/mail/smtp/reply-codes", test_reply_codes);
	g_test_add_func("/mail/smtp/capabilities", test_capabilities);
	g_test_add_func("/mail/message/shape", test_message_shape);
	g_test_add_func("/mail/message/header-injection", test_message_header_injection);
	g_test_add_func("/mail/secrets/no-command-line", test_no_command_line);
	g_test_add_func("/mail/secrets/kept-before-the-cut", test_kept_before_the_cut);
	g_test_add_func("/outbound/mail/kind", test_traffic_kind);
#define SESSION(path, func, mode) \
	g_test_add(path, Fixture, GUINT_TO_POINTER(mode), fixture_setup, func, fixture_teardown)
	SESSION("/mail/smtp/accepted/starttls", test_accepted, AXIS_TEST_SMTP_STARTTLS);
	SESSION("/mail/smtp/accepted/tls", test_accepted, AXIS_TEST_SMTP_TLS);
	SESSION("/mail/smtp/no-starttls", test_no_starttls, AXIS_TEST_SMTP_PLAIN);
	SESSION("/mail/smtp/wrong-certificate", test_wrong_certificate, AXIS_TEST_SMTP_STARTTLS);
	SESSION("/mail/smtp/starttls-injection", test_starttls_injection, AXIS_TEST_SMTP_STARTTLS);
	SESSION("/mail/smtp/capabilities-again", test_capabilities_again, AXIS_TEST_SMTP_STARTTLS);
	SESSION("/mail/smtp/no-auth-mechanism", test_no_auth_mechanism, AXIS_TEST_SMTP_STARTTLS);
	SESSION("/mail/smtp/auth-refused", test_auth_refused, AXIS_TEST_SMTP_STARTTLS);
	SESSION("/mail/smtp/size", test_size, AXIS_TEST_SMTP_STARTTLS);
	SESSION("/mail/smtp/final-answer", test_final_answer, AXIS_TEST_SMTP_STARTTLS);
	SESSION("/mail/smtp/lost-after-end", test_lost_after_end, AXIS_TEST_SMTP_STARTTLS);
	SESSION("/mail/smtp/temporary", test_temporary, AXIS_TEST_SMTP_STARTTLS);
	SESSION("/mail/message/line-endings", test_line_endings, AXIS_TEST_SMTP_STARTTLS);
	SESSION("/mail/secrets/nowhere/session", test_secrets_nowhere, AXIS_TEST_SMTP_STARTTLS);
	SESSION("/mail/secrets/nowhere/across-the-cut", test_secret_across_the_cut, AXIS_TEST_SMTP_STARTTLS);
	SESSION("/mail/smtp/time/answer-in-all", test_answer_in_all, AXIS_TEST_SMTP_STARTTLS);
	SESSION("/mail/smtp/time/end-in-all", test_end_in_all, AXIS_TEST_SMTP_STARTTLS);
	SESSION("/mail/smtp/time/quit-in-all", test_quit_in_all, AXIS_TEST_SMTP_STARTTLS);
	SESSION("/mail/smtp/time/session-in-all", test_session_in_all, AXIS_TEST_SMTP_STARTTLS);
	SESSION("/mail/smtp/time/handshake-in-time", test_handshake_in_time, AXIS_TEST_SMTP_STARTTLS);
	SESSION("/mail/smtp/time/message-in-session", test_message_in_session, AXIS_TEST_SMTP_STARTTLS);
	SESSION("/mail/smtp/early-answer", test_early_answer, AXIS_TEST_SMTP_STARTTLS);
	SESSION("/mail/smtp/drop-in-the-message", test_drop_in_message, AXIS_TEST_SMTP_STARTTLS);
#undef SESSION

	return g_test_run();
}
