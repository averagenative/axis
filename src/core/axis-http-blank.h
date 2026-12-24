/*
 * axis-http-blank.h - a secret blanked out of a text, whole or in part
 * SPDX-License-Identifier: AGPL-3.0-or-later
 *
 * What a server said, or an address that it gave, may hold a secret that
 * Axis sent it: a token, a key.  The texts that Axis keeps, shows or logs
 * have it blanked out as "***", before they are cut (after the cut, a secret
 * cut short is no longer found whole).
 *
 * GLib only, no I/O: linked into the fuzz targets with the parsers that use
 * it (meta/axis-meta-json.c, indexer/def/axis-def-source.c).
 */

#ifndef AXIS_HTTP_BLANK_H
#define AXIS_HTTP_BLANK_H

#include <glib.h>

G_BEGIN_DECLS

/* Strings shorter than this are not blanked out of messages. */
#define AXIS_HTTP_MIN_SECRET_BYTES 4

/*
 * axis_http_blank_secret:
 * @text: (transfer full) (nullable): the text, wiped and freed when it
 *   changes
 * @secret: (nullable): what must not be in it; one shorter than
 *   %AXIS_HTTP_MIN_SECRET_BYTES is not looked for
 * @min_part: 0: @secret whole only; else also every part of it of this many
 *   bytes or more (a token that a provider gave back cut short)
 * @any_case: ASCII letters match in either case (a host name is written
 *   small)
 *
 * Returns: (transfer full) (nullable): @text with each place of @secret, or
 *   of a part of it, as "***"
 */
gchar *
axis_http_blank_secret(
	gchar       *text,
	const gchar *secret,
	gsize        min_part,
	gboolean     any_case
);

/*
 * axis_http_blank_spaced:
 * @text: (transfer full) (nullable): a text that a cleaner has made safe to
 *   show: its control characters are spaces
 * @secret: (nullable): what must not be in it
 *
 * As axis_http_blank_secret() of @secret whole, with white space and control
 * characters on both sides passed by: a server that gave the secret back
 * with a control character inside it, which the cleaner made a space of, or
 * with a space, has it blanked out all the same.  A secret with fewer than
 * %AXIS_HTTP_MIN_SECRET_BYTES other bytes is not looked for.  The text is
 * cleaned first, then blanked: what the cleaner changes inside a secret is
 * what this passes by.
 *
 * Returns: (transfer full) (nullable): @text with each place of @secret as
 *   "***"
 */
gchar *
axis_http_blank_spaced(
	gchar       *text,
	const gchar *secret
);

/* Whether @text holds @secret whole (one shorter than
 * %AXIS_HTTP_MIN_SECRET_BYTES never), with ASCII letters in either case when
 * @any_case. */
gboolean
axis_http_holds_secret(
	const gchar *text,
	const gchar *secret,
	gboolean     any_case
);

G_END_DECLS

#endif /* AXIS_HTTP_BLANK_H */
