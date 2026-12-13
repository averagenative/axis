/*
 * axis-download-words.c - why a download failed, in words a person reads
 * SPDX-License-Identifier: AGPL-3.0-or-later
 *
 * The texts known are SABnzbd's reasons for a job that failed (its history's
 * fail_message, in English), and Axis's own words for a torrent that
 * qBittorrent reports as missing its files.  A text is matched by how it
 * begins or by words it has, without regard to case, after its addresses are
 * taken out: SABnzbd writes some with a link to its help after " - ".
 */

#include "download/axis-download-words.h"

#include <string.h>

#define NO_REASON "The client says it failed, without saying why."

/* Whether @c ends an address: a space, or what closes or quotes one. */
static gboolean
ends_address(gunichar c)
{
	return g_unichar_isspace(c) || c == ')' || c == ']' || c == '>' || c == '"' || c == '\'';
}

/* Whether an address begins at @p, which follows @before (0 at the start):
 * "http://" and "https://" wherever they are, even inside a word, so that
 * no link is left in the words; "www." at the start of a word only. */
static gsize
address_at(
	const gchar *p,
	gunichar     before
){
	if (g_ascii_strncasecmp(p, "https://", 8) == 0)
		return 8;
	if (g_ascii_strncasecmp(p, "http://", 7) == 0)
		return 7;
	if ((before == 0 || !g_unichar_isalnum(before)) && g_ascii_strncasecmp(p, "www.", 4) == 0 &&
	    g_ascii_isalnum(p[4]))
		return 4;
	return 0;
}

/* @out without what an address it lost leaves at its end: " -", ":", ","
 * and the spaces before them.  An opening bracket stays, so that the pair
 * that held only the address goes as a whole below. */
static void
tidy_end(GString *out)
{
	gboolean more = TRUE;

	while (more && out->len > 0) {
		gchar last = out->str[out->len - 1];

		more = last == ' ' || last == '-' || last == ':' || last == ',' || last == ';';
		if (more)
			g_string_truncate(out, out->len - 1);
	}
}

gchar *
axis_download_text_without_addresses(const gchar *text)
{
	g_autoptr(GString) out = NULL;
	g_autoptr(GString) tidy = NULL;
	const gchar *p;
	gunichar before = 0;
	gboolean space = FALSE;

	if (text == NULL)
		return NULL;
	out = g_string_new(NULL);
	p = g_utf8_validate(text, -1, NULL) ? text : NULL;
	if (p == NULL) {
		g_autofree gchar *valid = g_utf8_make_valid(text, -1);

		return axis_download_text_without_addresses(valid);
	}
	while (*p != '\0') {
		gunichar c = g_utf8_get_char(p);
		gsize scheme = address_at(p, before);

		if (scheme > 0) {
			const gchar *end;

			/* The address, to its end but for the stop or comma after it;
			 * and the separator before it. */
			p += scheme;
			for (end = p; *end != '\0' && !ends_address(g_utf8_get_char(end)); end = g_utf8_next_char(end))
				;
			while (end > p && strchr(".,;:!?", end[-1]) != NULL)
				end--;
			p = end;
			tidy_end(out);
			before = ' ';
			continue;
		}
		g_string_append_unichar(out, c);
		before = c;
		p = g_utf8_next_char(p);
	}
	/* One space between words, none at either end, and no brackets that
	 * held only an address. */
	tidy = g_string_new(NULL);
	for (p = out->str; *p != '\0'; p = g_utf8_next_char(p)) {
		gunichar c = g_utf8_get_char(p);

		if (g_unichar_isspace(c)) {
			space = tidy->len > 0;
			continue;
		}
		/* A pair that holds nothing, such as "( )": both go, and the space
		 * before the pair stays one. */
		if (tidy->len > 0 && ((c == ')' && tidy->str[tidy->len - 1] == '(') ||
		    (c == ']' && tidy->str[tidy->len - 1] == '[') || (c == '>' && tidy->str[tidy->len - 1] == '<'))) {
			g_string_truncate(tidy, tidy->len - 1);
			while (tidy->len > 0 && tidy->str[tidy->len - 1] == ' ')
				g_string_truncate(tidy, tidy->len - 1);
			space = tidy->len > 0;
			continue;
		}
		if (space && !(c == ')' || c == ']' || c == '>' || c == '.' || c == ',' || c == ';' || c == ':' || c == '?' ||
		    c == '!'))
			g_string_append_c(tidy, ' ');
		space = FALSE;
		g_string_append_unichar(tidy, c);
	}
	while (tidy->len > 0 && (tidy->str[tidy->len - 1] == '-' || tidy->str[tidy->len - 1] == ' ' ||
	       tidy->str[tidy->len - 1] == ',' || tidy->str[tidy->len - 1] == ':' || tidy->str[tidy->len - 1] == ';'))
		g_string_truncate(tidy, tidy->len - 1);
	return g_string_free(g_steal_pointer(&tidy), FALSE);
}

/* The number in "(187 short)", or -1. */
static gint64
blocks_short(const gchar *lower)
{
	const gchar *open = strchr(lower, '(');
	guint64 value = 0;
	gchar *end = NULL;

	if (open == NULL)
		return -1;
	value = g_ascii_strtoull(open + 1, &end, 10);
	if (end == open + 1 || value > G_GINT64_CONSTANT(1000000000) || !g_str_has_prefix(end, " short"))
		return -1;
	return (gint64)value;
}

static gboolean
has(
	const gchar *lower,
	const gchar *words
){
	return strstr(lower, words) != NULL;
}

gchar *
axis_download_failure_words(
	const gchar  *text,
	const gchar **kind
){
	g_autofree gchar *plain = axis_download_text_without_addresses(text);
	g_autofree gchar *lower = NULL;
	const gchar *k = "other";
	gchar *words = NULL;

	if (plain == NULL || *plain == '\0') {
		if (kind != NULL)
			*kind = k;
		return g_strdup(NO_REASON);
	}
	lower = g_ascii_strdown(plain, -1);
	if (g_str_has_prefix(lower, "aborted, cannot be completed") || g_str_has_prefix(lower, "download might fail")) {
		k = "incomplete";
		words = g_strdup("The posting is incomplete on the Usenet servers: too many of its parts are missing, so it "
			"cannot be completed.");
	} else if (has(lower, "not on your server")) {
		k = "incomplete";
		words = g_strdup("Its parts are not on your Usenet servers.");
	} else if (has(lower, "retention")) {
		k = "retention";
		words = g_strdup("It is older than your Usenet servers keep posts.");
	} else if (g_str_has_prefix(lower, "repair failed, not enough repair blocks")) {
		gint64 n = blocks_short(lower);

		k = "repair";
		words = n == 1 ? g_strdup("It could not be repaired: it is 1 repair block short.") : n > 1 ?
			g_strdup_printf("It could not be repaired: it is %" G_GINT64_FORMAT " repair blocks short.", n) :
			g_strdup("It could not be repaired: it does not have enough repair blocks.");
	} else if (g_str_has_prefix(lower, "repair failed")) {
		k = "repair";
		words = g_strdup("It could not be repaired.");
	} else if (has(lower, "invalid par2")) {
		k = "repair";
		words = g_strdup("It could not be repaired: its repair files are not valid.");
	} else if (has(lower, "requires a password")) {
		k = "password";
		words = g_strdup("It could not be unpacked: its archive asks for a password.");
	} else if (g_str_has_prefix(lower, "aborted, encryption detected")) {
		k = "password";
		words = g_strdup("The download client stopped it: its archive is encrypted.");
	} else if (has(lower, "disk is full") || has(lower, "disk full") || has(lower, "write error")) {
		k = "space";
		words = g_strdup("It could not be unpacked: the download client could not write its files, and its disk may "
			"be full.");
	} else if (has(lower, "too large for filesystem") || has(lower, "too large for the filesystem")) {
		k = "space";
		words = g_strdup("It could not be unpacked: a file is too large for the download client's file system.");
	} else if (g_str_has_prefix(lower, "unpacking failed, crc error")) {
		k = "unpack";
		words = g_strdup("It could not be unpacked: an archive in it is damaged.");
	} else if (g_str_has_prefix(lower, "unpacking failed, path is too long")) {
		k = "unpack";
		words = g_strdup("It could not be unpacked: a path in it is too long.");
	} else if (g_str_has_prefix(lower, "unpacking failed") || g_str_has_prefix(lower, "unpack nesting too deep")) {
		k = "unpack";
		words = has(lower, "see log") || has(lower, "see the log") ?
			g_strdup("It could not be unpacked. The download client's log says why.") :
			g_strdup("It could not be unpacked.");
	} else if (has(lower, "unwanted extension")) {
		k = "refused";
		words = g_strdup("The download client refused it: it holds a kind of file that the client is set to refuse.");
	} else if (g_str_has_prefix(lower, "duplicate")) {
		k = "refused";
		words = g_strdup("The download client refused it as a duplicate of a download it had.");
	} else if (g_str_has_prefix(lower, "postprocessing was aborted") ||
	           g_str_has_prefix(lower, "post-processing was aborted")) {
		k = "aborted";
		words = g_strdup("The download client stopped working on it after the download.");
	} else if (has(lower, "url fetching failed") || has(lower, "failed to fetch") || has(lower, "fetching failed")) {
		k = "fetch";
		words = g_strdup("The download client could not fetch the release file from the indexer.");
	} else if (has(lower, "files of this torrent are missing")) {
		k = "files";
	}
	if (kind != NULL)
		*kind = k;
	return words != NULL ? words : g_steal_pointer(&plain);
}
