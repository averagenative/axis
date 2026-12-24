/*
 * axis-mail-reply.c - an SMTP server's answer, read within bounds (see
 * axis-mail-reply.h)
 * SPDX-License-Identifier: AGPL-3.0-or-later
 */

#include "mail/axis-mail-reply.h"

#include <string.h>

#include "core/axis-http-blank.h"

/* The passes of the blanking: one finds the secrets, a second finds none
 * (another one only when a blank's "***" made a part with its neighbours). */
#define BLANK_PASSES 4

static void
wipe_free(gchar *text)
{
	if (text != NULL) {
		memset(text, 0, strlen(text));
		g_free(text);
	}
}

void
axis_mail_reply_free(AxisMailReply *reply)
{
	if (reply == NULL)
		return;
	wipe_free(reply->whole_text);
	if (reply->lines != NULL)
		g_ptr_array_unref(reply->lines);
	g_free(reply);
}

void
axis_mail_reply_reader_clear(AxisMailReplyReader *reader)
{
	g_clear_pointer(&reader->building, axis_mail_reply_free);
	memset(reader, 0, sizeof(*reader));
}

gchar *
axis_mail_clean_text(
	const gchar *text,
	gsize        length,
	guint        max
){
	g_autofree gchar *valid = NULL;
	GString *out;
	const gchar *p;
	guint n = 0;

	if (text == NULL || length == 0)
		return NULL;
	valid = g_utf8_make_valid(text, (gssize)length);
	out = g_string_new(NULL);
	for (p = valid; *p != '\0' && n < max; p = g_utf8_next_char(p)) {
		gunichar c = g_utf8_get_char(p);

		if (g_unichar_iscntrl(c) || g_unichar_type(c) == G_UNICODE_FORMAT || g_unichar_isspace(c) ||
		    g_unichar_type(c) == G_UNICODE_LINE_SEPARATOR || g_unichar_type(c) == G_UNICODE_PARAGRAPH_SEPARATOR)
			c = ' ';
		g_string_append_unichar(out, c);
		n++;
	}
	g_strstrip(out->str);
	out->len = strlen(out->str);
	memset(valid, 0, strlen(valid));
	return g_string_free(out, out->len == 0);
}

/* @text with @secret (and its parts of @min_part bytes) blanked out, and the
 * secret as the cleaner makes it: a server that gave it back with a tab
 * where it has a space, or a no-break space, wrote what the cleaner made a
 * space of. */
static gchar *
blank_one(
	gchar                *text,
	const AxisMailSecret *secret,
	gboolean              any_case
){
	g_autofree gchar *cleaned = NULL;

	if (text == NULL || secret->text == NULL)
		return text;
	/* (As the cleaner makes it first: the text is a cleaned one, and a part
	 * blanked first would leave the rest of it shorter than a part.) */
	cleaned = axis_mail_clean_text(secret->text, strlen(secret->text), G_MAXUINT);
	if (cleaned != NULL && strcmp(cleaned, secret->text) != 0)
		text = axis_http_blank_secret(text, cleaned, secret->min_part, any_case);
	if (cleaned != NULL)
		memset(cleaned, 0, strlen(cleaned));
	return axis_http_blank_secret(text, secret->text, secret->min_part, any_case);
}

gchar *
axis_mail_kept_text(
	const gchar          *text,
	const AxisMailSecret *secrets,
	guint                 n_secrets,
	gboolean              any_case,
	guint                 max
){
	gchar *blanked;
	gchar *kept;
	guint pass;
	gboolean settled = FALSE;

	if (text == NULL)
		return NULL;
	/* Cleaned whole first, then blanked, then cut: never cut first. */
	blanked = axis_mail_clean_text(text, strlen(text), G_MAXUINT);
	for (pass = 0; blanked != NULL && pass < BLANK_PASSES && !settled; pass++) {
		gchar *before = g_strdup(blanked);
		guint i;

		for (i = 0; blanked != NULL && i < n_secrets; i++)
			blanked = blank_one(blanked, &secrets[i], any_case);
		settled = blanked == NULL || strcmp(before, blanked) == 0;
		wipe_free(before);
	}
	/* (A text that makes new parts at each pass is kept as nothing.) */
	if (!settled) {
		wipe_free(blanked);
		return NULL;
	}
	if (blanked == NULL)
		return NULL;
	kept = axis_mail_clean_text(blanked, strlen(blanked), max);
	wipe_free(blanked);
	return kept;
}

/* "5.7.9" at the start of @text, of the class @first: its length, or 0. */
static gsize
status_at(
	const gchar *text,
	gsize        length,
	gchar        first
){
	gsize i = 0;
	guint part;

	if (length < 5 || text[0] != first || (first != '2' && first != '4' && first != '5') || text[1] != '.')
		return 0;
	i = 2;
	for (part = 0; part < 2; part++) {
		gsize digits = 0;

		while (i < length && g_ascii_isdigit(text[i]) && digits < 4) {
			i++;
			digits++;
		}
		if (digits < 1 || digits > 3)
			return 0;
		if (part == 0) {
			if (i >= length || text[i] != '.')
				return 0;
			i++;
		}
	}
	/* Its end: the end of the text or a space. */
	if (i < length && text[i] != ' ')
		return 0;
	return i;
}

/* One whole line, without its CR LF, into the answer being built.  Whether
 * it is one of an answer; *@last: it ends the answer. */
static gboolean
take_line(
	AxisMailReplyReader *reader,
	gboolean            *last
){
	const gchar *line = reader->line;
	gsize length = reader->length;
	AxisMailReply *reply = reader->building;
	const gchar *text;
	gsize text_length;
	guint code;
	gchar *shown;
	gsize i;

	if (length < 3 || !g_ascii_isdigit(line[0]) || !g_ascii_isdigit(line[1]) || !g_ascii_isdigit(line[2]))
		return FALSE;
	if (line[0] < '2' || line[0] > '5' || line[1] > '5')
		return FALSE;
	code = (guint)(line[0] - '0') * 100 + (guint)(line[1] - '0') * 10 + (guint)(line[2] - '0');
	if (length == 3) {
		*last = TRUE;
	} else if (line[3] == ' ') {
		*last = TRUE;
	} else if (line[3] == '-') {
		*last = FALSE;
	} else {
		return FALSE;
	}
	text = length > 4 ? line + 4 : "";
	text_length = length > 4 ? length - 4 : 0;
	if (reply == NULL) {
		gsize status;

		reply = g_new0(AxisMailReply, 1);
		reply->code = code;
		reply->lines = g_ptr_array_new_with_free_func((GDestroyNotify)wipe_free);
		reader->building = reply;
		status = status_at(text, text_length, line[0]);
		if (status > 0) {
			memcpy(reply->status, text, status);
			reply->status[status] = '\0';
			text += status;
			text_length -= status;
		}
		/* Uncut: its secrets are blanked out before any cut. */
		reply->whole_text = axis_mail_clean_text(text, text_length, G_MAXUINT);
		text = length > 4 ? line + 4 : "";
		text_length = length > 4 ? length - 4 : 0;
	} else if (reply->code != code) {
		return FALSE;
	}
	if (reply->lines->len >= AXIS_MAIL_REPLY_MAX_LINES)
		return FALSE;
	shown = g_malloc(text_length + 1);
	for (i = 0; i < text_length; i++)
		shown[i] = text[i] >= 0x20 && text[i] < 0x7f ? text[i] : '?';
	shown[text_length] = '\0';
	g_ptr_array_add(reply->lines, shown);
	return TRUE;
}

AxisMailReplyResult
axis_mail_reply_take(
	AxisMailReplyReader  *reader,
	const guint8         *bytes,
	gsize                 length,
	gsize                *used,
	AxisMailReply       **reply
){
	gsize i;

	*used = 0;
	*reply = NULL;
	for (i = 0; i < length; i++) {
		guchar c = bytes[i];

		if (c == '\n') {
			gboolean last = FALSE;

			/* Only after a CR, which is not part of the line. */
			if (reader->length == 0 || reader->line[reader->length - 1] != '\r') {
				*used = i;
				return AXIS_MAIL_REPLY_BAD;
			}
			reader->length--;
			reader->line[reader->length] = '\0';
			if (!take_line(reader, &last)) {
				*used = i;
				return AXIS_MAIL_REPLY_BAD;
			}
			reader->length = 0;
			if (last) {
				*reply = g_steal_pointer(&reader->building);
				*used = i + 1;
				return AXIS_MAIL_REPLY_DONE;
			}
			continue;
		}
		/* A CR is only ever the end's; a NUL is in no line. */
		if (c == '\0' || (reader->length > 0 && reader->line[reader->length - 1] == '\r') ||
		    /* Room for the line and its CR LF. */
		    reader->length + 2 >= AXIS_MAIL_REPLY_MAX_LINE + (c == '\r' ? 1 : 0)) {
			*used = i;
			return AXIS_MAIL_REPLY_BAD;
		}
		reader->line[reader->length++] = (gchar)c;
	}
	*used = length;
	return AXIS_MAIL_REPLY_MORE;
}

/* The word of a capability line, in capitals, and where its parameters
 * begin. */
static gboolean
keyword_is(
	const gchar  *line,
	const gchar  *word,
	const gchar **rest
){
	gsize n = strlen(word);

	if (g_ascii_strncasecmp(line, word, n) != 0 || (line[n] != '\0' && line[n] != ' ' && line[n] != '='))
		return FALSE;
	*rest = line + n;
	return TRUE;
}

static gboolean
has_word(
	const gchar *list,
	const gchar *word
){
	g_auto(GStrv) words = g_strsplit_set(list, " =", -1);
	guint i;

	for (i = 0; words[i] != NULL; i++) {
		if (g_ascii_strcasecmp(words[i], word) == 0)
			return TRUE;
	}
	return FALSE;
}

void
axis_mail_capabilities_read(
	const AxisMailReply  *reply,
	AxisMailCapabilities *caps
){
	guint i;

	memset(caps, 0, sizeof(*caps));
	if (reply == NULL || reply->code != 250)
		return;
	for (i = 1; i < reply->lines->len; i++) {
		const gchar *line = g_ptr_array_index(reply->lines, i);
		const gchar *rest = NULL;

		if (keyword_is(line, "STARTTLS", &rest)) {
			caps->starttls = TRUE;
		} else if (keyword_is(line, "AUTH", &rest)) {
			caps->auth_plain = caps->auth_plain || has_word(rest, "PLAIN");
			caps->auth_login = caps->auth_login || has_word(rest, "LOGIN");
		} else if (keyword_is(line, "SIZE", &rest)) {
			const gchar *p = rest;
			guint64 n = 0;
			gboolean digits = FALSE;
			gboolean past = FALSE;

			caps->size_listed = TRUE;
			while (*p == ' ')
				p++;
			while (g_ascii_isdigit(*p)) {
				guint d = (guint)(*p - '0');

				digits = TRUE;
				if (n > (G_MAXUINT64 - d) / 10)
					past = TRUE;
				else
					n = n * 10 + d;
				p++;
			}
			while (*p == ' ')
				p++;
			/* (One that is not a number announces nothing.) */
			caps->size = !digits || *p != '\0' ? 0 : past ? G_MAXUINT64 : n;
		}
	}
}

gchar *
axis_mail_capabilities_auth_words(const AxisMailReply *reply)
{
	GString *out = g_string_new(NULL);
	guint i;

	if (reply == NULL || reply->code != 250)
		return g_string_free(out, TRUE);
	for (i = 1; i < reply->lines->len; i++) {
		const gchar *line = g_ptr_array_index(reply->lines, i);
		const gchar *rest = NULL;
		g_auto(GStrv) words = NULL;
		guint k;

		if (!keyword_is(line, "AUTH", &rest))
			continue;
		words = g_strsplit_set(rest, " =", -1);
		for (k = 0; words[k] != NULL; k++) {
			g_autofree gchar *upper = NULL;

			if (words[k][0] == '\0')
				continue;
			upper = g_ascii_strup(words[k], -1);
			if (has_word(out->str, upper))
				continue;
			if (out->len + strlen(upper) + 1 > AXIS_MAIL_REPLY_MAX_TEXT)
				break;
			if (out->len > 0)
				g_string_append_c(out, ' ');
			g_string_append(out, upper);
		}
	}
	return g_string_free(out, out->len == 0);
}
