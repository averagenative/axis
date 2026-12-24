/*
 * axis-mail-message.c - the one message Axis mails (see axis-mail-message.h)
 * SPDX-License-Identifier: AGPL-3.0-or-later
 */

#include "mail/axis-mail-message.h"

#include <string.h>

#include "mail/axis-mail-address.h"

/* The attachment's bytes taken for one line of base64. */
#define LINE_BYTES   57	/* 76 / 4 * 3 */
#define WRITE_CHUNK  (64 * 1024)

struct _AxisMailMessage
{
	gchar   *head;	/* every line up to the attachment's first, CR LF ended */
	gchar   *tail;	/* the lines after its last */
	GBytes  *attachment;
	guint64  size;
};

void
axis_mail_message_free(AxisMailMessage *message)
{
	if (message == NULL)
		return;
	g_free(message->head);
	g_free(message->tail);
	if (message->attachment != NULL)
		g_bytes_unref(message->attachment);
	g_free(message);
}

/* The bytes of the attachment's base64 lines, each CR LF ended. */
static guint64
base64_lines_bytes(guint64 n)
{
	guint64 chars = (n + 2) / 3 * 4;
	guint64 lines = (chars + AXIS_MAIL_BASE64_LINE - 1) / AXIS_MAIL_BASE64_LINE;

	return chars + lines * 2;
}

guint64
axis_mail_message_size_for(guint64 attachment_bytes)
{
	return base64_lines_bytes(attachment_bytes) + AXIS_MAIL_HEAD_ALLOWANCE;
}

guint64
axis_mail_message_size(const AxisMailMessage *message)
{
	return message->size;
}

/* ── The file name ──────────────────────────────────────────────── */

static gboolean
ascii_kept(gunichar u)
{
	return (u < 0x80 && g_ascii_isalnum((gchar)u)) || u == ' ' || u == '.' || u == '-' || u == '_' || u == '(' ||
		u == ')';
}

void
axis_mail_file_names(
	const gchar  *name,
	gchar       **ascii,
	gchar       **encoded
){
	const gchar *text = name != NULL && name[0] != '\0' && g_utf8_validate(name, -1, NULL) ? name : "book";
	const gchar *dot = strrchr(text, '.');
	g_autofree gchar *base = NULL;
	g_autofree gchar *cut = NULL;
	GString *a = g_string_new(NULL);
	GString *e = g_string_new(NULL);
	const gchar *ext = "";
	const guchar *p;
	const gchar *c;
	glong room;
	guint n;

	/* The extension: a dot and 1 to 9 letters or digits at the end. */
	if (dot != NULL && dot != text && strlen(dot) >= 2 && strlen(dot) <= 10) {
		for (c = dot + 1; *c != '\0' && g_ascii_isalnum(*c); c++)
			;
		if (*c == '\0')
			ext = dot;
	}
	base = g_strndup(text, ext[0] != '\0' ? (gsize)(ext - text) : strlen(text));
	room = AXIS_MAIL_NAME_MAX_CHARS - (glong)strlen(ext);
	if (g_utf8_strlen(base, -1) > room) {
		gchar *shorter = g_utf8_substring(base, 0, room);

		g_free(base);
		base = shorter;
	}
	cut = g_strconcat(base, ext, NULL);
	for (c = base, n = 0; *c != '\0' && n < AXIS_MAIL_NAME_MAX_ASCII; c = g_utf8_next_char(c), n++) {
		gunichar u = g_utf8_get_char(c);

		g_string_append_c(a, ascii_kept(u) ? (gchar)u : '_');
	}
	g_string_append(a, ext);
	for (p = (const guchar *)cut; *p != '\0'; p++) {
		if (g_ascii_isalnum(*p) || *p == '.' || *p == '-' || *p == '_')
			g_string_append_c(e, (gchar)*p);
		else
			g_string_append_printf(e, "%%%02X", *p);
	}
	*ascii = g_string_free(a, FALSE);
	*encoded = g_string_free(e, FALSE);
}

/* ── The headers ────────────────────────────────────────────────── */

gchar *
axis_mail_date(GDateTime *date)
{
	static const gchar *const days[] = { "Mon", "Tue", "Wed", "Thu", "Fri", "Sat", "Sun" };
	static const gchar *const months[] = { "Jan", "Feb", "Mar", "Apr", "May", "Jun", "Jul", "Aug", "Sep", "Oct",
		"Nov", "Dec" };
	g_autoptr(GDateTime) now = date == NULL ? g_date_time_new_now_utc() : NULL;
	g_autoptr(GDateTime) utc = g_date_time_to_utc(date != NULL ? date : now);

	return g_strdup_printf("%s, %02d %s %04d %02d:%02d:%02d +0000", days[g_date_time_get_day_of_week(utc) - 1],
		g_date_time_get_day_of_month(utc), months[g_date_time_get_month(utc) - 1], g_date_time_get_year(utc),
		g_date_time_get_hour(utc), g_date_time_get_minute(utc), g_date_time_get_second(utc));
}

static gboolean
hex_digits(
	const gchar *text,
	gsize        n
){
	gsize i;

	if (text == NULL || strlen(text) != n)
		return FALSE;
	for (i = 0; i < n; i++) {
		if (!g_ascii_isxdigit(text[i]) || g_ascii_isupper(text[i]))
			return FALSE;
	}
	return TRUE;
}

/* Every CR is followed by a LF and every LF follows a CR, and no line is
 * longer than the bound: Axis's own guard on what it built. */
static gboolean
lines_sound(const gchar *text)
{
	gsize line = 0;
	const gchar *p;

	for (p = text; *p != '\0'; p++) {
		if (*p == '\r') {
			if (p[1] != '\n')
				return FALSE;
			continue;
		}
		if (*p == '\n') {
			if (p == text || p[-1] != '\r')
				return FALSE;
			line = 0;
			continue;
		}
		if (++line > AXIS_MAIL_MAX_LINE)
			return FALSE;
	}
	return TRUE;
}

AxisMailMessage *
axis_mail_message_new(
	const AxisMailMessageSpec  *spec,
	GError                    **error
){
	g_autofree gchar *from = axis_mail_address_check(spec->from, NULL);
	g_autofree gchar *to = axis_mail_address_check(spec->to, NULL);
	g_autofree gchar *date = NULL;
	g_autofree gchar *ascii = NULL;
	g_autofree gchar *encoded = NULL;
	g_autofree gchar *boundary = NULL;
	GString *head;
	AxisMailMessage *message;
	gsize i;
	gsize part;

	if (from == NULL || to == NULL || g_strcmp0(from, spec->from) != 0 || g_strcmp0(to, spec->to) != 0) {
		g_set_error_literal(error, G_IO_ERROR, G_IO_ERROR_INVALID_ARGUMENT, "an address of the message is not one");
		return NULL;
	}
	if (!hex_digits(spec->token, AXIS_MAIL_TOKEN_DIGITS) ||
	    (g_strcmp0(spec->content_type, "application/epub+zip") != 0 &&
	     g_strcmp0(spec->content_type, "application/pdf") != 0) || spec->attachment == NULL ||
	    (spec->boundary != NULL && !hex_digits(spec->boundary, 32))) {
		g_set_error_literal(error, G_IO_ERROR, G_IO_ERROR_INVALID_ARGUMENT, "the message cannot be made of this");
		return NULL;
	}
	if (spec->boundary != NULL) {
		boundary = g_strdup(spec->boundary);
	} else {
		GString *drawn = g_string_new(NULL);

		for (i = 0; i < 4; i++)
			g_string_append_printf(drawn, "%08x", g_random_int());
		boundary = g_string_free(drawn, FALSE);
	}
	date = axis_mail_date(spec->date);
	axis_mail_file_names(spec->file_name, &ascii, &encoded);

	head = g_string_new(NULL);
	g_string_append_printf(head, "Date: %s\r\n", date);
	g_string_append_printf(head, "From: %s\r\n", from);
	g_string_append_printf(head, "To: %s\r\n", to);
	g_string_append(head, "Subject: " AXIS_MAIL_SUBJECT "\r\n");
	g_string_append_printf(head, "Message-ID: <%s@%s>\r\n", spec->token, axis_mail_address_domain(from));
	g_string_append(head, "MIME-Version: 1.0\r\n");
	g_string_append_printf(head, "Content-Type: multipart/mixed; boundary=\"axis-%s\"\r\n", boundary);
	g_string_append(head, "\r\n");
	g_string_append_printf(head, "--axis-%s\r\n", boundary);
	g_string_append(head, "Content-Type: text/plain; charset=us-ascii\r\n");
	g_string_append(head, "Content-Transfer-Encoding: 7bit\r\n");
	g_string_append(head, "\r\n");
	g_string_append(head, AXIS_MAIL_TEXT "\r\n");
	g_string_append_printf(head, "--axis-%s\r\n", boundary);
	g_string_append_printf(head, "Content-Type: %s\r\n", spec->content_type);
	g_string_append(head, "Content-Transfer-Encoding: base64\r\n");
	g_string_append_printf(head, "Content-Disposition: attachment; filename=\"%s\";", ascii);
	/* RFC 2231's continuations of at most 60 bytes, never inside a
	 * percent's three. */
	for (i = 0, part = 0; encoded[i] != '\0'; part++) {
		gsize take = MIN(strlen(encoded + i), AXIS_MAIL_NAME_PART_BYTES);

		if (take < strlen(encoded + i)) {
			if (take >= 1 && encoded[i + take - 1] == '%')
				take -= 1;
			else if (take >= 2 && encoded[i + take - 2] == '%')
				take -= 2;
		}
		g_string_append_printf(head, "%s\r\n filename*%" G_GSIZE_FORMAT "*=%s%.*s", part > 0 ? ";" : "", part,
			part == 0 ? "UTF-8''" : "", (gint)take, encoded + i);
		i += take;
	}
	g_string_append(head, "\r\n\r\n");

	message = g_new0(AxisMailMessage, 1);
	message->head = g_string_free(head, FALSE);
	message->tail = g_strdup_printf("--axis-%s--\r\n", boundary);
	message->attachment = g_bytes_ref(spec->attachment);
	if (!lines_sound(message->head) || !lines_sound(message->tail)) {
		axis_mail_message_free(message);
		g_set_error_literal(error, G_IO_ERROR, G_IO_ERROR_INVALID_ARGUMENT,
			"the message's headers would hold a line break of their own (Axis's fault)");
		return NULL;
	}
	message->size = strlen(message->head) + base64_lines_bytes(g_bytes_get_size(spec->attachment)) +
		strlen(message->tail);
	return message;
}

/* ── Writing ────────────────────────────────────────────────────── */

typedef struct
{
	AxisMailWriteFunc write;	/* (nullable) none: only the buffer */
	gpointer       data;
	GCancellable  *cancellable;
	GString       *buffer;
	gboolean       line_start;
	gboolean       stuff;	/* dot-stuffing */
} Writer;

static gboolean
writer_flush(
	Writer  *w,
	GError **error
){
	gboolean ok = TRUE;

	if (w->write != NULL && w->buffer->len > 0)
		ok = w->write((const guint8 *)w->buffer->str, w->buffer->len, w->data, error);
	if (w->write != NULL)
		g_string_truncate(w->buffer, 0);
	return ok;
}

/* @text, whose lines are CR LF ended: stuffed when asked. */
static gboolean
writer_put(
	Writer       *w,
	const gchar  *text,
	gsize         length,
	GError      **error
){
	gsize i;

	for (i = 0; i < length; i++) {
		if (w->line_start && w->stuff && text[i] == '.')
			g_string_append_c(w->buffer, '.');
		g_string_append_c(w->buffer, text[i]);
		w->line_start = text[i] == '\n';
	}
	if (w->buffer->len >= WRITE_CHUNK)
		return writer_flush(w, error);
	return TRUE;
}

static gboolean
write_all(
	const AxisMailMessage  *message,
	Writer                 *w,
	GError                **error
){
	gsize size = 0;
	const guint8 *data = g_bytes_get_data(message->attachment, &size);
	/* (g_base64_encode_step() asks for (len / 3 + 1) * 4 + 4 bytes.) */
	gchar line[(LINE_BYTES / 3 + 1) * 4 + 4 + 2];
	gsize at;

	if (!writer_put(w, message->head, strlen(message->head), error))
		return FALSE;
	for (at = 0; at < size; at += LINE_BYTES) {
		gsize take = MIN(LINE_BYTES, size - at);
		gint state = 0;
		gint save = 0;
		gsize n;

		n = g_base64_encode_step(data + at, take, FALSE, line, &state, &save);
		n += g_base64_encode_close(FALSE, line + n, &state, &save);
		line[n++] = '\r';
		line[n++] = '\n';
		if (!writer_put(w, line, n, error))
			return FALSE;
		if (w->cancellable != NULL && g_cancellable_set_error_if_cancelled(w->cancellable, error))
			return FALSE;
	}
	return writer_put(w, message->tail, strlen(message->tail), error);
}

gboolean
axis_mail_message_write(
	const AxisMailMessage  *message,
	AxisMailWriteFunc       write,
	gpointer                data,
	GCancellable           *cancellable,
	GError                **error
){
	Writer w;
	gboolean ok;

	g_return_val_if_fail(write != NULL, FALSE);
	memset(&w, 0, sizeof(w));
	w.write = write;
	w.data = data;
	w.cancellable = cancellable;
	w.buffer = g_string_sized_new(WRITE_CHUNK + 256);
	w.line_start = TRUE;
	w.stuff = TRUE;
	ok = write_all(message, &w, error) && writer_flush(&w, error);
	g_string_free(w.buffer, TRUE);
	return ok;
}

GBytes *
axis_mail_message_bytes(const AxisMailMessage *message)
{
	Writer w;
	gsize length;

	memset(&w, 0, sizeof(w));
	w.buffer = g_string_new(NULL);
	w.line_start = TRUE;
	(void)write_all(message, &w, NULL);
	length = w.buffer->len;
	return g_bytes_new_take(g_string_free(w.buffer, FALSE), length);
}
