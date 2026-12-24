/*
 * fuzz-mail-smtp-reply.c - libFuzzer target for what an SMTP server
 * answers (mail/axis-mail-reply.h), and the address rule of the mail
 * client (mail/axis-mail-address.h) on the same bytes
 * SPDX-License-Identifier: AGPL-3.0-or-later
 *
 * The input is what a server sends, as bytes.  Whatever it is, the code
 * returns without crashing or reading outside it, and:
 *
 *  - it gives the same answers, and stops at the same byte when one cannot
 *    be read, whether the bytes come at once or a few at a time;
 *  - an answer that is read has a code from 200 to 559 with a second digit
 *    from 0 to 5 (what the CHECK of book_send.server_code takes), at most
 *    64 lines, each of at most 998 bytes of printable ASCII; an enhanced
 *    status code empty or of the form [245].N.N whose first digit is the
 *    code's (the CHECK of server_status); a whole text that is valid UTF-8,
 *    of at most 1,000 characters, without a control character;
 *  - the text that the client keeps of it (axis_mail_kept_text(), the
 *    session's own) is valid UTF-8, of at most 200 characters, without a
 *    control character, holds no part of 8 bytes of the run's secret, nor
 *    of the secret as the cleaner makes it, wherever the secret is in the
 *    answer and wherever the cut falls, and is the start of the whole text
 *    kept without a cut (design.md, section 6c: the password blanked out
 *    before the cut, so that the cut leaves nothing of it either).  The secret is a piece of the
 *    input itself: the last three bytes give its length (8 to 39 bytes, the
 *    bits 0x1f of the first of them), whether letters match in either case
 *    (0x20, the secret then in small letters), and its place (the other two,
 *    modulo the input's size); a NUL in it is an "x";
 *  - what the capabilities say is read from it without a fault, and the
 *    mechanisms of AUTH are one line of at most 200 characters, which the
 *    secret in capitals is not in either once kept;
 *  - a text that the address rule takes is of the rule: ASCII, one @, at
 *    most 254 bytes, no CR, LF, quote, "<", ">", ",", "%" or space, in
 *    lower case, and taken again as itself.
 *
 * Seeds (tests/fuzz/corpus/fuzz-mail-smtp-reply): a greeting, an EHLO of a
 * submission server, the answers to AUTH that design.md, section 6c, names
 * (535 5.7.8, 534 5.7.9), one of each code that the parser refuses (150,
 * 099, 600, 999, 260, 590), a line too long, a bare LF, 65 lines, two
 * codes in one answer, and two answers at once; and the review's: a
 * password across the cut of the text, 11 bytes of it before the cut
 * (secret-across-the-cut) and 7 (secret-at-the-cut), a part of one, cut
 * short by the server (secret-part), and one in capitals among the
 * mechanisms of AUTH (secret-in-auth).
 */

#include <glib.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "mail/axis-mail-address.h"
#include "mail/axis-mail-reply.h"

int
LLVMFuzzerTestOneInput(const uint8_t *data, size_t size);

#define FAIL(why) do { fprintf(stderr, "fuzz-mail-smtp-reply: %s\n", why); abort(); } while (0)

/* The run's secret (nullable), and whether letters match in either case. */
static const gchar *secret;
static gboolean     any_case;

/* Whether @text holds a part of @what of %AXIS_MAIL_SECRET_PART bytes. */
static gboolean
holds_part(
	const gchar *text,
	const gchar *what,
	gboolean     fold
){
	gsize n = what != NULL ? strlen(what) : 0;
	gsize i;

	if (text == NULL || n < AXIS_MAIL_SECRET_PART)
		return FALSE;
	for (i = 0; i + AXIS_MAIL_SECRET_PART <= n; i++) {
		const gchar *p;

		for (p = text; *p != '\0'; p++) {
			if (fold ? g_ascii_strncasecmp(p, what + i, AXIS_MAIL_SECRET_PART) == 0 :
			    strncmp(p, what + i, AXIS_MAIL_SECRET_PART) == 0)
				return TRUE;
		}
	}
	return FALSE;
}

/* What the client keeps of @text: in its bounds, and without the secret. */
static void
check_kept(
	const gchar *text,
	gboolean     fold
){
	AxisMailSecret given;
	g_autofree gchar *kept = NULL;
	g_autofree gchar *cleaned = NULL;
	const gchar *p;

	given.text = secret;
	given.min_part = AXIS_MAIL_SECRET_PART;
	kept = axis_mail_kept_text(text, secret != NULL ? &given : NULL, secret != NULL ? 1 : 0, fold,
		AXIS_MAIL_REPLY_MAX_TEXT);
	/* Blanked before the cut: the text kept is the start of the whole text
	 * kept, so the cut never leaves what the whole has blanked. */
	{
		g_autofree gchar *uncut = axis_mail_kept_text(text, secret != NULL ? &given : NULL, secret != NULL ? 1 : 0,
			fold, G_MAXUINT);

		if ((kept == NULL) != (uncut == NULL) || (kept != NULL && !g_str_has_prefix(uncut, kept)))
			FAIL("the cut changed what is blanked");
	}
	if (kept == NULL)
		return;
	if (!g_utf8_validate(kept, -1, NULL) || g_utf8_strlen(kept, -1) > AXIS_MAIL_REPLY_MAX_TEXT || kept[0] == '\0')
		FAIL("a kept text out of its bounds");
	for (p = kept; *p != '\0'; p = g_utf8_next_char(p)) {
		gunichar c = g_utf8_get_char(p);

		if (g_unichar_iscntrl(c) || g_unichar_type(c) == G_UNICODE_FORMAT)
			FAIL("a kept text with a control character");
	}
	if (secret == NULL)
		return;
	cleaned = axis_mail_clean_text(secret, strlen(secret), G_MAXUINT);
	if (holds_part(kept, secret, fold) || holds_part(kept, cleaned, fold))
		FAIL("a kept text with a part of the secret");
}

static void
check_reply(const AxisMailReply *reply)
{
	AxisMailCapabilities caps;
	g_autofree gchar *auth = NULL;
	guint i;

	if (reply->code < 200 || reply->code > 559 || reply->code % 100 >= 60)
		FAIL("a code outside what the column takes");
	if (reply->lines == NULL || reply->lines->len == 0 || reply->lines->len > AXIS_MAIL_REPLY_MAX_LINES)
		FAIL("an answer of no line, or of too many");
	for (i = 0; i < reply->lines->len; i++) {
		const gchar *line = g_ptr_array_index(reply->lines, i);
		const gchar *p;

		if (strlen(line) > AXIS_MAIL_REPLY_MAX_LINE - 6)
			FAIL("a line too long");
		for (p = line; *p != '\0'; p++) {
			if (*p < 0x20 || *p >= 0x7f)
				FAIL("a line with a byte outside printable ASCII");
		}
	}
	if (reply->status[0] != '\0') {
		g_auto(GStrv) parts = g_strsplit(reply->status, ".", -1);

		if (g_strv_length(parts) != 3 || (gchar)('0' + reply->code / 100) != reply->status[0] ||
		    strlen(parts[0]) != 1 || strlen(parts[1]) < 1 || strlen(parts[1]) > 3 || strlen(parts[2]) < 1 ||
		    strlen(parts[2]) > 3)
			FAIL("an enhanced status code out of its form");
		for (i = 0; reply->status[i] != '\0'; i++) {
			if (!g_ascii_isdigit(reply->status[i]) && reply->status[i] != '.')
				FAIL("an enhanced status code out of its form");
		}
	}
	if (reply->whole_text != NULL) {
		const gchar *p;

		/* (In characters: a byte that is not UTF-8 is one U+FFFD, of three.) */
		if (!g_utf8_validate(reply->whole_text, -1, NULL) ||
		    g_utf8_strlen(reply->whole_text, -1) > AXIS_MAIL_REPLY_MAX_LINE || reply->whole_text[0] == '\0')
			FAIL("a text out of its bounds");
		for (p = reply->whole_text; *p != '\0'; p = g_utf8_next_char(p)) {
			gunichar c = g_utf8_get_char(p);

			if (g_unichar_iscntrl(c) || g_unichar_type(c) == G_UNICODE_FORMAT)
				FAIL("a text with a control character");
		}
	}
	check_kept(reply->whole_text, any_case);
	axis_mail_capabilities_read(reply, &caps);
	auth = axis_mail_capabilities_auth_words(reply);
	if (auth != NULL && (strlen(auth) > AXIS_MAIL_REPLY_MAX_TEXT || strpbrk(auth, "\r\n") != NULL))
		FAIL("mechanisms out of their bounds");
	/* (In capitals: the client keeps them so.) */
	check_kept(auth, TRUE);
}

/* The answers of @bytes taken @step at a time, as one summary. */
static gchar *
read_all(
	const guint8 *bytes,
	gsize         size,
	gsize         step,
	gboolean      check
){
	GString *summary = g_string_new(NULL);
	AxisMailReplyReader reader;
	gsize at = 0;

	memset(&reader, 0, sizeof(reader));
	while (at < size) {
		gsize left = MIN(step, size - at);
		const guint8 *p = bytes + at;
		gsize done = 0;
		gboolean bad = FALSE;

		while (done < left) {
			AxisMailReply *reply = NULL;
			gsize used = 0;
			AxisMailReplyResult result = axis_mail_reply_take(&reader, p + done, left - done, &used, &reply);

			if (used > left - done)
				FAIL("took more than it was given");
			if (result == AXIS_MAIL_REPLY_BAD) {
				g_string_append_printf(summary, "bad at %" G_GSIZE_FORMAT ";", at + done + used);
				bad = TRUE;
				break;
			}
			if (result == AXIS_MAIL_REPLY_MORE) {
				if (used != left - done)
					FAIL("asked for more without taking everything");
				done = left;
				break;
			}
			if (reply == NULL)
				FAIL("a whole answer without an answer");
			if (check)
				check_reply(reply);
			g_string_append_printf(summary, "%u %s %u %s;", reply->code, reply->status, reply->lines->len,
				reply->whole_text != NULL ? reply->whole_text : "");
			axis_mail_reply_free(reply);
			done += used;
		}
		if (bad)
			break;
		at += left;
	}
	axis_mail_reply_reader_clear(&reader);
	return g_string_free(summary, FALSE);
}

static void
check_address(
	const guint8 *data,
	gsize         size
){
	g_autofree gchar *text = g_strndup((const gchar *)data, MIN(size, 300));
	g_autofree gchar *checked = axis_mail_address_check(text, NULL);
	g_autofree gchar *again = NULL;
	const gchar *p;
	guint ats = 0;

	if (checked == NULL)
		return;
	if (strlen(checked) > AXIS_MAIL_ADDRESS_MAX_BYTES || strpbrk(checked, "\r\n\"<>,% ;()\\") != NULL)
		FAIL("an address taken that breaks the rule");
	for (p = checked; *p != '\0'; p++) {
		if ((guchar)*p >= 0x80 || g_ascii_isupper(*p))
			FAIL("an address taken that is not ASCII in lower case");
		ats += *p == '@';
	}
	if (ats != 1)
		FAIL("an address taken without exactly one @");
	again = axis_mail_address_check(checked, NULL);
	if (g_strcmp0(again, checked) != 0)
		FAIL("an address taken is not taken again as itself");
}

/* The run's secret: a piece of the input (see the top). */
static gchar *
secret_of(
	const guint8 *data,
	gsize         size,
	gboolean     *fold
){
	gsize length;
	gsize at;
	gsize i;
	gchar *piece;

	*fold = FALSE;
	if (size < 3)
		return NULL;
	length = AXIS_MAIL_SECRET_PART + (data[size - 3] & 0x1f);
	*fold = (data[size - 3] & 0x20) != 0;
	at = (((gsize)data[size - 2] << 8) | data[size - 1]) % size;
	length = MIN(length, size - at);
	if (length < AXIS_MAIL_SECRET_PART)
		return NULL;
	piece = g_malloc(length + 1);
	for (i = 0; i < length; i++) {
		gchar c = data[at + i] != '\0' ? (gchar)data[at + i] : 'x';

		piece[i] = *fold ? g_ascii_tolower(c) : c;
	}
	piece[length] = '\0';
	return piece;
}

int
LLVMFuzzerTestOneInput(const uint8_t *data, size_t size)
{
	g_autofree gchar *whole = NULL;
	g_autofree gchar *pieces = NULL;
	g_autofree gchar *own = NULL;

	if (size == 0)
		return 0;
	own = secret_of(data, size, &any_case);
	secret = own;
	whole = read_all(data, size, size, TRUE);
	pieces = read_all(data, size, 1 + data[0] % 37, FALSE);
	if (strcmp(whole, pieces) != 0)
		FAIL("the same bytes in pieces give other answers");
	check_address(data, size);
	secret = NULL;
	return 0;
}
