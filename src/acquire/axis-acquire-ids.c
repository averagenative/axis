/*
 * axis-acquire-ids.c - the identifiers an indexer states on a release
 * (IMDb, TMDb, TheTVDB), read against the titles a search compares its
 * name with (see axis_acquire_stated() in axis-acquire.h)
 * SPDX-License-Identifier: AGPL-3.0-or-later
 *
 * Pure: the release and the titles in, what they say out.  The search
 * applies it (read_releases() in axis-acquire-search.c): an identifier of
 * the title asked for settles a name that more than one title fits, one of
 * another title rules the release out, and nothing else changes.
 */

#include "acquire/axis-acquire-private.h"

#include <string.h>

/* No identifier of these kinds is larger (an IMDb identifier has at most 10
 * digits, the store keeps a TMDb or TheTVDB one of at most 12). */
#define ID_MAX G_GUINT64_CONSTANT(999999999999)

/* Longer text, leading zeros and all, is not read as an identifier. */
#define ID_MAX_DIGITS 16

/* The kinds, in the order a reason names them. */
static const struct
{
	const gchar *scheme;	/* the title's (meta_external_id) */
	const gchar *label;
	gboolean     imdb;
} kinds[] = {
	{ "imdb", "IMDb", TRUE },
	{ "tmdb", "TMDb", FALSE },
	{ "tvdb", "TheTVDB", FALSE }
};

#define N_KINDS G_N_ELEMENTS(kinds)

/* @text as an identifier's number: digits (after "tt", in any case, for an
 * IMDb one), leading zeros allowed; 0 for anything else, for 0, and beyond
 * ID_MAX. */
static guint64
id_number(
	const gchar *text,
	gboolean     imdb
){
	guint64 value = 0;
	guint n = 0;

	if (text == NULL)
		return 0;
	if (imdb && g_ascii_strncasecmp(text, "tt", 2) == 0)
		text += 2;
	if (*text == '\0')
		return 0;
	for (; *text != '\0'; text++) {
		if (!g_ascii_isdigit(*text) || ++n > ID_MAX_DIGITS)
			return 0;
		value = value * 10 + (guint64)(*text - '0');
	}
	return value <= ID_MAX ? value : 0;
}

/* What @release states of kind @k, as a number (0: nothing). */
static guint64
stated_number(
	const AxisIndexerRelease *release,
	guint                     k
){
	gint64 value;

	if (kinds[k].imdb)
		return id_number(release->imdb_id, TRUE);
	value = strcmp(kinds[k].scheme, "tmdb") == 0 ? release->tmdb_id : release->tvdb_id;
	return value > 0 && (guint64)value <= ID_MAX ? (guint64)value : 0;
}

/* @title's identifier of kind @k, as a number (0: none). */
static guint64
title_number(
	const AxisMetaTitle *title,
	guint                k
){
	if (title == NULL)
		return 0;
	return id_number(axis_meta_title_get_id(title, kinds[k].scheme), kinds[k].imdb);
}

/* "IMDb tt0900001", "TMDb 900001" */
static void
append_id(
	GString *out,
	guint    k,
	guint64  value
){
	if (kinds[k].imdb)
		g_string_append_printf(out, "%s tt%07" G_GUINT64_FORMAT, kinds[k].label, value);
	else
		g_string_append_printf(out, "%s %" G_GUINT64_FORMAT, kinds[k].label, value);
}

/* A title in a reason, "'Lantern Row' (2026)": valid UTF-8 with no control
 * or invisible formatting character, whatever the title held. */
static void
append_title(
	GString             *out,
	const AxisMetaTitle *title
){
	const gchar *name = title->title != NULL ? title->title : title->original_title != NULL ?
		title->original_title : "(untitled)";
	g_autofree gchar *valid = g_utf8_make_valid(name, -1);
	const gchar *p;

	g_string_append_c(out, '\'');
	for (p = valid; *p != '\0'; p = g_utf8_next_char(p)) {
		gunichar c = g_utf8_get_char(p);

		if (g_unichar_iscntrl(c) || g_unichar_type(c) == G_UNICODE_FORMAT)
			g_string_append_c(out, ' ');
		else
			g_string_append_unichar(out, c);
	}
	g_string_append_c(out, '\'');
	if (title->year > 0)
		g_string_append_printf(out, " (%d)", title->year);
	else
		g_string_append(out, " (no year known)");
}

AxisAcquireStated
axis_acquire_stated(
	const AxisIndexerRelease   *release,
	const AxisMetaTitle *const *titles,
	guint                       n,
	const gchar                *noun,
	gchar                     **reason
){
	guint64 stated[N_KINDS];
	gint same = -1;		/* the first kind that is the title's */
	gint differs = -1;	/* the first kind that is not */
	gint whose = -1;	/* the compared title that has the one that differs */
	gboolean elsewhere = FALSE;	/* one stated is another compared title's */
	GString *why;
	guint k;
	guint i;

	if (reason != NULL)
		*reason = NULL;
	if (release == NULL || titles == NULL || n == 0 || titles[0] == NULL)
		return AXIS_ACQUIRE_STATED_NOTHING;
	if (noun == NULL)
		noun = "title";
	for (k = 0; k < N_KINDS; k++) {
		guint64 own;

		stated[k] = stated_number(release, k);
		if (stated[k] == 0)
			continue;
		own = title_number(titles[0], k);
		if (own != 0 && own == stated[k] && same < 0)
			same = (gint)k;
		/* A series' releases may state an episode's IMDb identifier, not the
		 * series' own: another one rules nothing out for a series. */
		else if (own != 0 && own != stated[k] && differs < 0 &&
		         !(kinds[k].imdb && titles[0]->kind == AXIS_META_KIND_SERIES))
			differs = (gint)k;
		for (i = 1; i < n; i++) {
			if (titles[i] == NULL || title_number(titles[i], k) != stated[k])
				continue;
			elsewhere = TRUE;
			if (differs == (gint)k && whose < 0)
				whose = (gint)i;
		}
	}

	if (differs >= 0) {
		if (reason != NULL) {
			why = g_string_new("its indexer says it is ");
			append_id(why, (guint)differs, stated[differs]);
			if (whose > 0) {
				g_string_append(why, ", which is ");
				append_title(why, titles[whose]);
			}
			g_string_append_printf(why, ", another %s than this one (", noun);
			append_id(why, (guint)differs, title_number(titles[0], (guint)differs));
			g_string_append_c(why, ')');
			*reason = g_string_free(why, FALSE);
		}
		return AXIS_ACQUIRE_STATED_OTHER;
	}
	if (same < 0 || elsewhere)
		return AXIS_ACQUIRE_STATED_NOTHING;
	if (reason != NULL) {
		why = g_string_new(NULL);
		g_string_append_printf(why, "its indexer says it is this %s (", noun);
		append_id(why, (guint)same, stated[same]);
		g_string_append_c(why, ')');
		*reason = g_string_free(why, FALSE);
	}
	return AXIS_ACQUIRE_STATED_THIS;
}
