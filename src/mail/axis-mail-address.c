/*
 * axis-mail-address.c - the one rule of a mail address (see
 * axis-mail-address.h)
 * SPDX-License-Identifier: AGPL-3.0-or-later
 */

#include "mail/axis-mail-address.h"

#include <string.h>

static void
say(
	gchar       **reason,
	const gchar  *what
){
	if (reason != NULL)
		*reason = g_strdup(what);
}

static gboolean
local_char(gchar c)
{
	return g_ascii_isalnum(c) || c == '.' || c == '_' || c == '+' || c == '-';
}

/* The labels' rule on @text of @length bytes; @at_least labels. */
static gboolean
labels_ok(
	const gchar  *text,
	gsize         length,
	guint         at_least,
	gchar       **reason
){
	gsize start = 0;
	gsize i;
	guint labels = 0;

	if (length == 0) {
		say(reason, "must have a domain after the @");
		return FALSE;
	}
	if (length > AXIS_MAIL_DOMAIN_MAX_BYTES) {
		say(reason, "must have a domain of at most 253 characters");
		return FALSE;
	}
	for (i = 0; i <= length; i++) {
		if (i < length && text[i] != '.') {
			if (!g_ascii_isalnum(text[i]) && text[i] != '-') {
				say(reason, "must have a domain of letters, digits, hyphens and dots only");
				return FALSE;
			}
			continue;
		}
		/* The end of a label. */
		if (i == start) {
			say(reason, i == length ? "must not end with a dot" : "must not have an empty part in its domain");
			return FALSE;
		}
		if (i - start > AXIS_MAIL_LABEL_MAX_BYTES) {
			say(reason, "must have parts of at most 63 characters in its domain");
			return FALSE;
		}
		if (text[start] == '-' || text[i - 1] == '-') {
			say(reason, "must not have a part of its domain that begins or ends with a hyphen");
			return FALSE;
		}
		labels++;
		start = i + 1;
	}
	if (labels < at_least) {
		say(reason, "must have a domain of at least two parts, such as example.com");
		return FALSE;
	}
	return TRUE;
}

gchar *
axis_mail_address_check(
	const gchar  *text,
	gchar       **reason
){
	const gchar *at;
	gsize length;
	gsize local;
	gsize i;

	if (reason != NULL)
		*reason = NULL;
	if (text == NULL || text[0] == '\0') {
		say(reason, "must not be empty");
		return NULL;
	}
	length = strnlen(text, AXIS_MAIL_ADDRESS_MAX_BYTES + 1);
	if (length > AXIS_MAIL_ADDRESS_MAX_BYTES) {
		say(reason, "must be at most 254 characters");
		return NULL;
	}
	for (i = 0; i < length; i++) {
		if ((guchar)text[i] >= 0x80) {
			say(reason, "must be of ASCII characters only");
			return NULL;
		}
	}
	at = strchr(text, '@');
	if (at == NULL || strchr(at + 1, '@') != NULL) {
		say(reason, "must have exactly one @");
		return NULL;
	}
	local = (gsize)(at - text);
	if (local == 0 || local > AXIS_MAIL_LOCAL_MAX_BYTES) {
		say(reason, "must have 1 to 64 characters before the @");
		return NULL;
	}
	for (i = 0; i < local; i++) {
		if (!local_char(text[i])) {
			say(reason, "must have only letters, digits, dots, underscores, plus signs and hyphens before the @");
			return NULL;
		}
		if (text[i] == '.' && (i == 0 || i == local - 1 || text[i + 1] == '.')) {
			say(reason, "must not have a dot at either end of the part before the @, or two dots together");
			return NULL;
		}
	}
	if (!labels_ok(at + 1, length - local - 1, 2, reason))
		return NULL;
	return g_ascii_strdown(text, (gssize)length);
}

const gchar *
axis_mail_address_domain(const gchar *address)
{
	const gchar *at = address != NULL ? strchr(address, '@') : NULL;

	return at != NULL ? at + 1 : "";
}

gchar *
axis_mail_domain_check(
	const gchar  *text,
	guint         at_least,
	gchar       **reason
){
	gsize length;
	gsize i;
	gboolean letter = FALSE;

	if (reason != NULL)
		*reason = NULL;
	if (text == NULL || text[0] == '\0') {
		say(reason, "must not be empty");
		return NULL;
	}
	length = strnlen(text, AXIS_MAIL_DOMAIN_MAX_BYTES + 1);
	if (length > AXIS_MAIL_DOMAIN_MAX_BYTES) {
		say(reason, "must be at most 253 characters");
		return NULL;
	}
	if (g_hostname_is_ip_address(text)) {
		say(reason, "must be a name, not an IP address: the server's certificate is checked against its name");
		return NULL;
	}
	if (!labels_ok(text, length, at_least, reason))
		return NULL;
	/* Four numbers are an address of IPv4 written with a dot at the end
	 * taken away, which the check above takes as one: refused too. */
	for (i = 0; i < length; i++)
		letter = letter || g_ascii_isalpha(text[i]) || text[i] == '-';
	if (!letter) {
		say(reason, "must be a name, not an IP address: the server's certificate is checked against its name");
		return NULL;
	}
	return g_ascii_strdown(text, (gssize)length);
}

gboolean
axis_mail_address_domain_listed(
	const gchar        *address,
	const gchar *const *domains
){
	const gchar *domain = axis_mail_address_domain(address);
	guint i;

	for (i = 0; domains != NULL && domains[i] != NULL; i++) {
		if (g_ascii_strcasecmp(domains[i], domain) == 0)
			return TRUE;
	}
	return FALSE;
}
