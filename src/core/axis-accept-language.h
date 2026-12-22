/*
 * axis-accept-language.h - the languages a browser asks for, read from its
 * Accept-Language header
 * SPDX-License-Identifier: AGPL-3.0-or-later
 *
 * (discover-language.)  The header comes from a stranger, so it is read by
 * this one function, within fixed limits, and only its primary language
 * parts are kept: "en-US,en;q=0.9,zh-Hant-TW;q=0.5" is "en" and "zh".  What
 * is kept is a short list of codes of two or three lower-case letters, which
 * is all that Discover's lists and the request portal's wire to the daemon
 * ever hold of the header.  Nothing of the header is kept, logged or stored.
 *
 * GLib only, no I/O: read by the fuzz target (tests/fuzz/fuzz-portal-form.c).
 */

#ifndef AXIS_ACCEPT_LANGUAGE_H
#define AXIS_ACCEPT_LANGUAGE_H

#include <glib.h>

G_BEGIN_DECLS

/* The most languages that are kept. */
#define AXIS_ACCEPT_LANGUAGE_MAX        5

/* A header longer than this is not read at all. */
#define AXIS_ACCEPT_LANGUAGE_MAX_BYTES  512

/* The most entries of the header that are looked at. */
#define AXIS_ACCEPT_LANGUAGE_MAX_ENTRIES 32

/**
 * axis_accept_language_parse:
 * @header: (nullable): the value of an Accept-Language header
 *
 * The primary language parts, lower-case, each once, best first (by the
 * header's q-values, then by its order), at most %AXIS_ACCEPT_LANGUAGE_MAX.
 * An entry that is "*", whose weight is 0 or is not a weight, or whose
 * primary part is not of two or three letters, is passed over; a header
 * longer than %AXIS_ACCEPT_LANGUAGE_MAX_BYTES, or with a control character
 * or a byte that is not ASCII in it, gives nothing.  "nb" and "nn" are read
 * as "no", the code the details provider uses for Norwegian.
 *
 * Returns: (transfer full) (nullable): a %NULL-ended vector, or %NULL when
 *   the header asks for no language that can be used
 */
gchar **
axis_accept_language_parse(const gchar *header);

/* Whether @code is a language code as Axis keeps them: two or three
 * lower-case letters. */
gboolean
axis_accept_language_code_valid(const gchar *code);

/* Whether @codes is %NULL-ended, has one to %AXIS_ACCEPT_LANGUAGE_MAX codes,
 * each valid and none twice. */
gboolean
axis_accept_language_codes_valid(const gchar *const *codes);

G_END_DECLS

#endif /* AXIS_ACCEPT_LANGUAGE_H */
