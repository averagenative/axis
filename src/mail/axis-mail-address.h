/*
 * axis-mail-address.h - the one rule of a mail address that Axis sends to or
 * from, and of the mail server's name
 * SPDX-License-Identifier: AGPL-3.0-or-later
 *
 * add-books-module, design.md, section 6c, "Device addresses".  A device's
 * address and the address Axis sends from (books.mail_from) pass this rule
 * when they are typed, when a send's job begins and in the transaction that
 * writes `ending`, and a column's CHECK holds it too: so nothing in MAIL
 * FROM, RCPT TO, From or To can end a line, add a recipient or a command.
 *
 *  - ASCII only, at most 254 bytes in all, exactly one "@".
 *  - A local part of 1 to 64 characters, each a letter, a digit, ".", "_",
 *    "+" or "-", with no dot at either end and no two dots together.  No
 *    "%" (some relays send a%b@c on to b), no quote, comment, space, comma,
 *    "<", ">", CR or LF.
 *  - A domain of at least two labels joined by dots, each of 1 to 63
 *    letters, digits and hyphens with no hyphen at either end, at most 253
 *    bytes, with no dot at its end.  An "xn--" label is taken as written.
 *
 * Pure functions, any thread.
 */

#ifndef AXIS_MAIL_ADDRESS_H
#define AXIS_MAIL_ADDRESS_H

#include <glib.h>

G_BEGIN_DECLS

#define AXIS_MAIL_ADDRESS_MAX_BYTES 254
#define AXIS_MAIL_LOCAL_MAX_BYTES   64
#define AXIS_MAIL_DOMAIN_MAX_BYTES  253
#define AXIS_MAIL_LABEL_MAX_BYTES   63

/* The same rule as a regular expression of PostgreSQL's, for the CHECK of
 * the columns that hold an address (on the address written small). */
#define AXIS_MAIL_ADDRESS_SQL_PATTERN \
	"^[a-z0-9_+-]+(\\.[a-z0-9_+-]+)*@([a-z0-9]([a-z0-9-]*[a-z0-9])?\\.)+[a-z0-9]([a-z0-9-]*[a-z0-9])?$"

/**
 * axis_mail_address_check:
 * @text: (nullable): what was typed or stored
 * @reason: (out) (optional): on refusal, the rule it breaks, a sentence
 *   fragment that does not hold @text ("must have exactly one @")
 *
 * Returns: (transfer full) (nullable): the address in lower case, or %NULL
 */
gchar *
axis_mail_address_check(
	const gchar  *text,
	gchar       **reason
);

/* The domain of an address that passed the rule. */
const gchar *
axis_mail_address_domain(const gchar *address);

/**
 * axis_mail_domain_check:
 * @text: (nullable): a domain as books.device_domains holds one, without
 *   the "@"
 * @at_least: the fewest labels: 2 for a device's domain, 1 for the mail
 *   server's name, which may be a host of the local network
 *
 * Returns: (transfer full) (nullable): it in lower case, or %NULL: not of
 *   the labels' rule, or an address of IP (the certificate is checked
 *   against a name)
 */
gchar *
axis_mail_domain_check(
	const gchar  *text,
	guint         at_least,
	gchar       **reason
);

/* Whether the domain of @address, which passed the rule, is one of
 * @domains, matched whole and without regard to case. */
gboolean
axis_mail_address_domain_listed(
	const gchar        *address,
	const gchar *const *domains
);

G_END_DECLS

#endif /* AXIS_MAIL_ADDRESS_H */
