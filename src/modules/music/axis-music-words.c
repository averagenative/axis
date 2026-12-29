/*
 * axis-music-words.c - when two titles or two artists of music are one
 * SPDX-License-Identifier: AGPL-3.0-or-later
 *
 * The rules of design.md section 5, "Words, titles and artists".  Folding
 * is the release layer's (axis_release_title_words()), so that a name and
 * a title are folded alike.
 */

#include "modules/music/axis-music-words.h"

#include <string.h>

#include "release/axis-release.h"

/* Longer text is not compared. */
#define MAX_TEXT 4096

/* The most guests that a whole title's credit is read with: a longer one stays
 * part of the title, so that comparing two titles takes a bounded time. */
#define MAX_GUESTS 8

/* The most pieces that names_of() splits a credit at its commas into, when two
 * credits are compared. */
#define CREDIT_PIECES 32

/* The marks a censored title writes for a letter. */
#define CENSOR_MARKS "*%#@"

/* The signs that tell one whole title from another ("Study in C#"), beside
 * "&", which folding reads as "and". */
#define TITLE_SIGNS "#+?!*%@$="

typedef struct
{
	GRegex *other;		/* names another recording: kept */
	GRegex *noise;		/* a part in brackets that names none */
	GRegex *suffix;		/* a " - suffix" that names none */
	GRegex *featured;	/* a trailing "feat. ..." */
	GRegex *credit;		/* (a whole title) a featuring credit in no brackets, up to a bracket, a dash or the end */
	GRegex *credit_part;	/* a part in brackets that is one */
	GRegex *not_credit;	/* a word by which such a part says more than a guest */
	GRegex *harmless;	/* a note that makes no other recording */
	GRegex *censor;
	GRegex *edition;	/* a trailing part in brackets that names an edition */
	GRegex *tail;		/* an edition at the end, in no brackets */
	GRegex *kind;		/* a word that says what kind of release or recording it is */
	GRegex *kind_tail;	/* such a word of a release at the end, in no brackets */
} Patterns;

static gpointer
patterns_new(gpointer unused)
{
	Patterns *p = g_new0(Patterns, 1);
	GRegexCompileFlags flags = G_REGEX_CASELESS | G_REGEX_OPTIMIZE;

	p->other = g_regex_new("\\b(?:live|acoustic|remix|remixed|mix|instrumental|demo|unplugged|session|sessions|"
		"a\\s+cappella|acapella|karaoke|reprise|rehearsal)\\b", flags, 0, NULL);
	p->noise = g_regex_new("^\\s*(?:(?:feat\\.?|ft\\.?|featuring|with)\\s.*|.*\\bremaster(?:ed)?\\b.*|"
		"explicit(?:\\s+version)?|clean(?:\\s+version)?|radio\\s+(?:edit|version|mix)|(?:single|album)\\s+"
		"(?:version|edit)|mono(?:\\s+version)?|stereo(?:\\s+version)?|from\\s.*|.*\\bsoundtrack\\b.*|o\\.?s\\.?t\\.?|"
		"bonus(?:\\s+tracks?)?(?:\\s+version)?|(?:(?:\\d{1,3}(?:st|nd|rd|th)\\s+)?anniversary|super\\s+deluxe|deluxe|"
		"expanded|special|collector'?s|limited|legacy|definitive)(?:\\s+(?:edition|version))?(?:\\s+\\d{4})?|"
		"\\d{4}\\s+(?:edition|version|reissue)|reissue)\\s*$", flags, 0, NULL);
	p->suffix = g_regex_new("^\\s*(?:(?:\\d{4}\\s+)?(?:digital\\s+)?remaster(?:ed)?(?:\\s+version)?(?:\\s+\\d{4})?|"
		"mono|stereo|(?:mono|stereo)\\s+version|radio\\s+(?:edit|version)|(?:single|album)\\s+(?:version|edit)|"
		"explicit|clean|edit|from\\s.*|(?:deluxe|expanded|special|anniversary)(?:\\s+(?:edition|version))?|"
		"bonus\\s+tracks?)\\s*$", flags, 0, NULL);
	p->edition = g_regex_new("\\bre-?\\s?master(?:s|ed|ing)?\\b|\\bedition\\b|\\bre-?issued?\\b|\\bdigi-?pac?k\\b|"
		"\\bdeluxe\\b|\\bexpanded\\b|\\banniversary\\b|\\bbonus\\s+(?:tracks?|discs?|cds?)\\b|"
		"\\b(?:limited|special|collector'?s|japanese|import)\\s+version\\b|"
		"^\\s*(?:(?:\\d{1,2}\\s*x?\\s*)?(?:cds?|vinyl)|explicit|clean|import)\\s*$", flags, 0, NULL);
	p->tail = g_regex_new("^(.*?\\S)(?:\\s*[-:,]\\s*|\\s+)(?:(?:\\d{4}\\s+)?(?:digital(?:ly)?\\s+)?re-?master(?:s|ed)?"
		"(?:\\s+(?:edition|version))?(?:\\s+\\d{4})?|(?:super\\s+deluxe|deluxe|special|limited|expanded|collector'?s|"
		"(?:\\d{1,3}(?:st|nd|rd|th)\\s+)?anniversary|bonus\\s+tracks?)\\s+(?:edition|version)|cd)\\s*$", flags, 0, NULL);
	p->kind = g_regex_new("\\b(?:ep|e\\.p|lp|l\\.p|singles?|split|compilation|sampler|promo|bootleg|mixtape|soundtrack|ost|score|"
		"live|unplugged|acoustic|a\\s+cappella|acapella|karaoke|instrumentals?|demos?|rehearsal|sessions?|mix|mixes|"
		"remix|remixes|remixed|interview)\\b", flags, 0, NULL);
	p->kind_tail = g_regex_new("^(.*?\\S)(?:\\s*[-:,]\\s*|\\s+)(?:ep|e\\.p\\.?|lp|l\\.p\\.?|single|split|compilation)\\s*$",
		flags, 0, NULL);
	p->featured = g_regex_new("\\s+(?:feat\\.?|ft\\.|featuring)\\s+.*$", flags, 0, NULL);
	/* (design.md section 13, R10, has these three lists.) */
	p->credit = g_regex_new("\\s+(?:feat\\.?(?!\\s+of\\b)|ft\\.?|featuring)\\s+([^(\\[{<]+?)"
		"(?=\\s+[-\\x{2013}\\x{2014}]\\s|\\s*[(\\[{<]|\\s*$)", flags, 0, NULL);
	p->credit_part = g_regex_new("^\\s*(?:feat\\.?(?!\\s+of\\b)|ft\\.?|featuring)\\s+(\\S.*?)\\s*$", flags, 0, NULL);
	p->not_credit = g_regex_new("\\b(?:live|acoustic|remix(?:ed)?|mix|instrumental|demo|unplugged|sessions?|cappella|"
		"acapella|karaoke|reprise|rehearsal|edit|extended|version|dub|intro|outro|interlude|prelude|overture|coda|skit|"
		"medley|take|alternate|alternative|outtake|cut|orchestral|strings|piano|mono|stereo|re-?master(?:ed)?|explicit|"
		"clean|with|from|at|part|pt|vol|volume|ii|iii|iv|vi|vii|viii|ix|\\d+)\\b", flags, 0, NULL);
	p->harmless = g_regex_new("^\\s*(?:(?:\\d{4}\\s+)?(?:digital(?:ly)?\\s+)?re-?master(?:ed)?(?:\\s+version)?"
		"(?:\\s+(?:in\\s+)?\\d{4})?|explicit(?:\\s+version)?|album\\s+version|bonus\\s+tracks?)\\s*$", flags, 0, NULL);
	return p;
}

static const Patterns *
patterns(void)
{
	static GOnce once = G_ONCE_INIT;

	return g_once(&once, patterns_new, NULL);
}

static gboolean
readable(const gchar *text)
{
	return text != NULL && strlen(text) <= MAX_TEXT && g_utf8_validate(text, -1, NULL);
}

/* @text with runs of spaces made one and none at either end; "" for none. */
static gchar *
squeeze(const gchar *text)
{
	GString *out = g_string_new(NULL);
	gboolean space = FALSE;
	const gchar *p;

	for (p = text; *p != '\0'; p++) {
		if (*p == ' ' || *p == '\t') {
			space = out->len > 0;
			continue;
		}
		if (space)
			g_string_append_c(out, ' ');
		space = FALSE;
		g_string_append_c(out, *p);
	}
	return g_string_free(out, FALSE);
}

gchar *
axis_music_fold(const gchar *text)
{
	if (!readable(text))
		return NULL;
	return axis_release_title_words(text, NULL);
}

/* @text without the parts in brackets that @keep says to drop (all of them
 * when @all). */
static gchar *
drop_brackets(
	const gchar *text,
	gboolean     all
){
	const Patterns *p = patterns();
	GString *out = g_string_new(NULL);
	const gchar *at = text;

	while (*at != '\0') {
		gchar close = *at == '(' ? ')' : *at == '[' ? ']' : '\0';
		const gchar *end = close != '\0' ? strchr(at + 1, close) : NULL;

		if (end == NULL) {
			g_string_append_c(out, *at);
			at++;
			continue;
		}
		{
			g_autofree gchar *inside = g_strndup(at + 1, (gsize)(end - at - 1));

			if (all || (!g_regex_match(p->other, inside, 0, NULL) && g_regex_match(p->noise, inside, 0, NULL)))
				g_string_append_c(out, ' ');
			else
				g_string_append_len(out, at, (gssize)(end - at + 1));
		}
		at = end + 1;
	}
	{
		gchar *squeezed = squeeze(out->str);

		g_string_free(out, TRUE);
		return squeezed;
	}
}

/* Where the last " - " (or a dash with spaces about it) is in @text, and
 * how long it is; %NULL for none. */
static const gchar *
last_dash(
	const gchar *text,
	gsize       *length
){
	const gchar *found = NULL;
	const gchar *at;

	for (at = text; *at != '\0'; at++) {
		if (at[0] == ' ' && at[1] == '-' && at[2] == ' ') {
			found = at;
			*length = 3;
		} else if (at[0] == ' ' && (guchar)at[1] == 0xe2 && (guchar)at[2] == 0x80 &&
		           ((guchar)at[3] == 0x93 || (guchar)at[3] == 0x94) && at[4] == ' ') {
			found = at;
			*length = 5;
		}
	}
	return found;
}

gchar *
axis_music_clean_title(const gchar *text)
{
	const Patterns *p = patterns();
	g_autofree gchar *kept = NULL;
	const gchar *dash;
	gsize dash_length = 0;
	gchar *out;

	if (!readable(text))
		return NULL;
	kept = drop_brackets(text, FALSE);
	/* A " - suffix" of noise, unless it names another recording. */
	dash = last_dash(kept, &dash_length);
	if (dash != NULL && dash != kept) {
		const gchar *suffix = dash + dash_length;

		if (!g_regex_match(p->other, suffix, 0, NULL) && g_regex_match(p->suffix, suffix, 0, NULL))
			kept[dash - kept] = '\0';
	}
	/* A trailing "feat. ...". */
	{
		g_autoptr(GMatchInfo) match = NULL;
		gint start = 0;
		gint end = 0;

		if (g_regex_match(p->featured, kept, 0, &match) && g_match_info_fetch_pos(match, 0, &start, &end) &&
		    start > 0)
			kept[start] = '\0';
	}
	out = squeeze(kept);
	return out;
}

gchar *
axis_music_core_title(const gchar *text)
{
	g_autofree gchar *clean = axis_music_clean_title(text);

	if (clean == NULL)
		return NULL;
	return drop_brackets(clean, TRUE);
}

static GPtrArray *
names_of(
	const gchar *text,
	gint         most
);

/* Whether two words are one: equal, or a censoring mark for a letter, or
 * "goin" for "going". */
static gboolean
words_same(
	const gchar *a,
	const gchar *b
){
	gsize la = strlen(a);
	gsize lb = strlen(b);
	gsize i;

	if (strcmp(a, b) == 0)
		return TRUE;
	if (la == lb) {
		gboolean censored = FALSE;

		for (i = 0; i < la; i++) {
			gboolean mark = strchr(CENSOR_MARKS, a[i]) != NULL || strchr(CENSOR_MARKS, b[i]) != NULL;

			if (a[i] != b[i] && !mark)
				break;
			censored = censored || mark;
		}
		if (i == la && censored)
			return TRUE;
	}
	if (la + 1 == lb && la >= 4 && g_str_has_suffix(a, "in") && strncmp(a, b, la) == 0 && b[la] == 'g')
		return TRUE;
	if (lb + 1 == la && lb >= 4 && g_str_has_suffix(b, "in") && strncmp(a, b, lb) == 0 && a[lb] == 'g')
		return TRUE;
	return FALSE;
}

struct _AxisMusicTitleForm
{
	gchar    *folded;	/* the folded, cleaned title; a title of signs alone: its text, trimmed */
	gchar   **words;	/* its words, censoring marks kept (%NULL for signs alone) */
	gboolean  signs;	/* nothing is left of it folded: compared whole, as written */
	gboolean  placeholder;	/* MusicBrainz's word for a title not known */
	/* Of a whole title's form alone (axis_music_title_form_whole()): */
	gchar    *exact;	/* the folded title with nothing left out (exact_of()) */
	AxisMusicTitleForm *bare;	/* (nullable) the title without its notes and any credit; %NULL when it has none */
	gchar    *credit;	/* (nullable) who its featuring credit names; left out of @folded and @words, but not
				 * when it is in no brackets */
	gchar    *credit_key;	/* (nullable) that, folded */
	GPtrArray *guests;	/* (nullable) its names, a space at either end of each */
	AxisMusicTitleForm *less;	/* (nullable) the title without its credit, when that is in no brackets */
	GPtrArray *by;		/* (nullable) a track's: the names of its artists, as @guests */
	gchar    *core;		/* (nullable) its folded words before any part in brackets and any " - " */
};

/* The multiplication sign (U+00D7), which MusicBrainz writes where a file's
 * tag has the letter x ("tallow x amber"). */
#define TIMES_SIGN "\xc3\x97"

/* The words of a song's title (axis_release_title_words() with @keep), the
 * multiplication sign read as the letter x.  Only the music title form reads
 * it so: what other modules fold is left as it is. */
static gchar *
title_words(
	const gchar *text,
	const gchar *keep
){
	g_autoptr(GString) times = NULL;
	const gchar *at;

	if (text == NULL || strstr(text, TIMES_SIGN) == NULL)
		return axis_release_title_words(text, keep);
	times = g_string_new(NULL);
	for (at = text; *at != '\0'; ) {
		if (strncmp(at, TIMES_SIGN, 2) == 0) {
			g_string_append_c(times, 'x');
			at += 2;
		} else {
			g_string_append_c(times, *at);
			at++;
		}
	}
	return axis_release_title_words(times->str, keep);
}

/* Whether @text, trimmed, is one of MusicBrainz's titles for a track whose
 * title is not known ("[untitled]", "[unknown]", "[no title]"), or a bare
 * "untitled", in any case. */
static gboolean
placeholder_of(const gchar *text)
{
	static const gchar *const placeholders[] = { "[untitled]", "[unknown]", "[no title]", "untitled" };
	g_autofree gchar *trimmed = g_strstrip(g_strdup(text));
	guint i;

	for (i = 0; i < G_N_ELEMENTS(placeholders); i++) {
		if (g_ascii_strcasecmp(trimmed, placeholders[i]) == 0)
			return TRUE;
	}
	return FALSE;
}

/* The form of @text, of which @clean is what counts. */
static AxisMusicTitleForm *
form_of(
	const gchar *text,
	const gchar *clean
){
	g_autofree gchar *folded = clean != NULL ? title_words(clean, NULL) : NULL;
	g_autofree gchar *marked = NULL;
	AxisMusicTitleForm *form;

	if (folded == NULL)
		return NULL;
	if (folded[0] == '\0') {
		/* (A title of signs alone, "\\\\\\\\\\" or "++++": its text, trimmed,
		 * compared whole.) */
		g_autofree gchar *trimmed = g_strstrip(g_strdup(text));

		if (trimmed[0] == '\0')
			return NULL;
		form = g_new0(AxisMusicTitleForm, 1);
		form->folded = g_steal_pointer(&trimmed);
		form->signs = TRUE;
		return form;
	}
	form = g_new0(AxisMusicTitleForm, 1);
	marked = title_words(clean, CENSOR_MARKS);
	form->folded = g_steal_pointer(&folded);
	form->words = marked != NULL ? g_strsplit(marked, " ", -1) : NULL;
	form->placeholder = placeholder_of(text);
	return form;
}

AxisMusicTitleForm *
axis_music_title_form_new(const gchar *text)
{
	g_autofree gchar *clean = axis_music_clean_title(text);

	return form_of(text, clean);
}

/* @kept without the " - suffixes" at its end that make no other recording. */
static void
drop_harmless(gchar *kept)
{
	const Patterns *p = patterns();
	const gchar *dash;
	gsize dash_length = 0;

	while ((dash = last_dash(kept, &dash_length)) != NULL && dash != kept &&
	       g_regex_match(p->harmless, dash + dash_length, 0, NULL))
		kept[dash - kept] = '\0';
}

/* The names in @credit, or in a track's artists (@most as of names_of()),
 * each with a space at either end, to be looked for in one another. */
static GPtrArray *
spaced_names(
	const gchar *credit,
	gint         most
){
	GPtrArray *names = names_of(credit, most);
	guint i;

	for (i = 0; i < names->len; i++) {
		gchar *name = g_ptr_array_index(names, i);

		g_ptr_array_index(names, i) = g_strdup_printf(" %s ", name);
		g_free(name);
	}
	return names;
}

/* Whether @who, which a featuring credit names, can be left out of a title: a
 * "/" joins two songs as well as two guests, and more than MAX_GUESTS are not
 * read. */
static gboolean
credit_read(const gchar *who)
{
	g_autoptr(GPtrArray) names = NULL;

	if (strchr(who, '/') != NULL)
		return FALSE;
	names = names_of(who, CREDIT_PIECES);
	return names->len <= MAX_GUESTS;
}

/* The featuring credit in no brackets of @kept: where it is, and whom it names,
 * or %NULL for none. */
static gchar *
open_credit(
	const gchar *kept,
	gint        *start,
	gint        *end
){
	g_autoptr(GMatchInfo) match = NULL;

	if (!g_regex_match(patterns()->credit, kept, 0, &match) || !g_match_info_fetch_pos(match, 0, start, end) ||
	    *start <= 0)
		return NULL;
	return g_match_info_fetch(match, 1);
}

/* @text without the notes that make no other recording, and without its
 * featuring credit when that is in brackets, which goes into *@credit
 * (axis_music_title_form_whole()).  Of a credit in no brackets, that is in
 * *@credit and *@less is the title without it.  One that credit_read() refuses
 * stays, unless @all, which leaves every credit out: that text only says which
 * titles may be one. */
static gchar *
whole_title(
	const gchar  *text,
	gboolean      all,
	gchar       **credit,
	gchar       **less
){
	const Patterns *p = patterns();
	g_autoptr(GString) out = g_string_new(NULL);
	g_autofree gchar *kept = NULL;
	const gchar *at = text;

	while (*at != '\0') {
		const gchar close = *at == '(' ? ')' : *at == '[' ? ']' : '\0';
		const gchar *end = close != '\0' ? strchr(at + 1, close) : NULL;
		g_autofree gchar *inside = end != NULL ? g_strndup(at + 1, (gsize)(end - at - 1)) : NULL;
		g_autofree gchar *who = NULL;
		g_autoptr(GMatchInfo) match = NULL;

		if (inside == NULL) {
			g_string_append_c(out, *at);
			at++;
			continue;
		}
		if (g_regex_match(p->credit_part, inside, 0, &match) && !g_regex_match(p->not_credit, inside, 0, NULL))
			who = g_match_info_fetch(match, 1);
		if (who != NULL && (all || (*credit == NULL && credit_read(who)))) {
			if (!all)
				*credit = g_steal_pointer(&who);
			g_string_append_c(out, ' ');
		} else if (g_regex_match(p->harmless, inside, 0, NULL)) {
			g_string_append_c(out, ' ');
		} else {
			g_string_append_len(out, at, (gssize)(end - at + 1));
		}
		at = end + 1;
	}
	kept = squeeze(out->str);
	drop_harmless(kept);
	if (all || *credit == NULL) {
		gint start = 0;
		gint end = 0;
		g_autofree gchar *who = open_credit(kept, &start, &end);

		if (who != NULL && (all || credit_read(who))) {
			g_autofree gchar *rest = g_strdup_printf("%.*s%s", start, kept, kept + end);

			drop_harmless(rest);
			if (all)
				return squeeze(rest);
			*credit = g_steal_pointer(&who);
			*less = squeeze(rest);
		}
	}
	return squeeze(kept);
}

/* The folded words of @text with each of TITLE_SIGNS as a word of its own; the
 * sharp of a note, "C#" or with the sign of music, is "sharp", and the flat sign
 * "flat". */
static gchar *
signed_words(const gchar *text)
{
	g_autoptr(GString) written = g_string_new(text);
	g_autofree gchar *folded = NULL;
	GString *out;
	const gchar *p;

	g_string_replace(written, "\xe2\x99\xaf", "#", 0);
	g_string_replace(written, "\xe2\x99\xad", " flat ", 0);
	folded = title_words(written->str, TITLE_SIGNS);
	if (folded == NULL)
		return NULL;
	out = g_string_new(NULL);
	for (p = folded; *p != '\0'; p++) {
		const gboolean sign = strchr(TITLE_SIGNS, *p) != NULL;
		const gboolean note = *p == '#' && p > folded && p[-1] >= 'a' && p[-1] <= 'g' && (p - 1 == folded || p[-2] == ' ') &&
			(p[1] == ' ' || p[1] == '\0');

		if (sign && out->len > 0 && out->str[out->len - 1] != ' ')
			g_string_append_c(out, ' ');
		if (note)
			g_string_append(out, "sharp");
		else
			g_string_append_c(out, *p);
		if (sign && p[1] != ' ' && p[1] != '\0')
			g_string_append_c(out, ' ');
	}
	return g_string_free(out, FALSE);
}

/* What of @text two titles have in common only when nothing at all tells them
 * apart: its words and signs (signed_words()), each note and credit among them,
 * "ft." and "featuring" read as "feat."; of @form's kind when that is a title of
 * other signs alone or one not known. */
static gchar *
exact_of(
	const gchar              *text,
	const AxisMusicTitleForm *form
){
	g_autofree gchar *folded = NULL;
	g_auto(GStrv) words = NULL;
	guint i;

	if (form->placeholder)
		return g_strdup("\x1e");
	folded = signed_words(text);
	if (folded == NULL || folded[0] == '\0')
		return g_strconcat("\x1f", form->folded, NULL);
	words = g_strsplit(folded, " ", -1);
	for (i = 0; words[i] != NULL; i++) {
		if (strcmp(words[i], "ft") == 0 || strcmp(words[i], "featuring") == 0) {
			g_free(words[i]);
			words[i] = g_strdup("feat");
		}
	}
	return g_strjoinv(" ", words);
}

AxisMusicTitleForm *
axis_music_title_form_whole(const gchar *text)
{
	g_autofree gchar *credit = NULL;
	g_autofree gchar *less = NULL;
	g_autofree gchar *whole = NULL;
	g_autofree gchar *bare = NULL;
	g_autofree gchar *core = NULL;
	const gchar *at;
	AxisMusicTitleForm *form;

	if (!readable(text))
		return NULL;
	whole = whole_title(text, FALSE, &credit, &less);
	form = form_of(text, whole);
	if (form == NULL)
		return NULL;
	form->exact = exact_of(text, form);
	if (form->signs)
		return form;
	bare = whole_title(text, TRUE, NULL, NULL);
	if (strcmp(bare, whole) != 0)
		form->bare = form_of(bare, bare);
	core = drop_brackets(bare, TRUE);
	for (at = core; *at != '\0'; at++) {
		if (at != core && (g_str_has_prefix(at, " - ") || g_str_has_prefix(at, " \xe2\x80\x93 ") ||
		    g_str_has_prefix(at, " \xe2\x80\x94 "))) {
			core[at - core] = '\0';
			break;
		}
	}
	form->core = title_words(core, NULL);
	if (less != NULL)
		form->less = form_of(less, less);
	if (credit != NULL && (less == NULL || form->less != NULL)) {
		form->credit_key = axis_music_fold(credit);
		if (form->credit_key == NULL || form->credit_key[0] == '\0') {
			g_free(form->credit_key);
			form->credit_key = g_strdup(credit);
		}
		form->guests = spaced_names(credit, CREDIT_PIECES);
		form->credit = g_steal_pointer(&credit);
	}
	return form;
}

AxisMusicTitleForm *
axis_music_title_form_track(
	const gchar *text,
	const gchar *artist
){
	AxisMusicTitleForm *form = axis_music_title_form_whole(text);

	if (form != NULL && readable(artist))
		form->by = spaced_names(artist, 0);
	return form;
}

void
axis_music_title_form_free(AxisMusicTitleForm *form)
{
	if (form == NULL)
		return;
	g_free(form->folded);
	g_strfreev(form->words);
	g_free(form->exact);
	axis_music_title_form_free(form->bare);
	g_free(form->credit);
	g_free(form->credit_key);
	g_clear_pointer(&form->guests, g_ptr_array_unref);
	axis_music_title_form_free(form->less);
	g_clear_pointer(&form->by, g_ptr_array_unref);
	g_free(form->core);
	g_free(form);
}

const gchar *
axis_music_title_form_folded(const AxisMusicTitleForm *form)
{
	return form != NULL && !form->signs ? form->folded : NULL;
}

/* Whether the texts of two forms are one title, whatever they credit. */
static gboolean
texts_same(
	const AxisMusicTitleForm *a,
	const AxisMusicTitleForm *b
){
	guint i;

	if (a->signs || b->signs)
		return a->signs && b->signs && strcmp(a->folded, b->folded) == 0;
	if (strcmp(a->folded, b->folded) == 0 || (a->placeholder && b->placeholder))
		return TRUE;
	if (a->words == NULL || b->words == NULL || g_strv_length(a->words) != g_strv_length(b->words))
		return FALSE;
	for (i = 0; a->words[i] != NULL; i++) {
		if (!words_same(a->words[i], b->words[i]))
			return FALSE;
	}
	return TRUE;
}

/* Whether each guest of @credited is found inside the name of one of the
 * artists of track @track, all its words together: never across two names, so
 * that nothing but guests is in the credit. */
static gboolean
credit_held(
	const AxisMusicTitleForm *credited,
	const AxisMusicTitleForm *track
){
	guint i;
	guint k;

	if (track->by == NULL || credited->guests->len == 0)
		return FALSE;
	for (i = 0; i < credited->guests->len; i++) {
		for (k = 0; k < track->by->len; k++) {
			if (strstr(g_ptr_array_index(track->by, k), g_ptr_array_index(credited->guests, i)) != NULL)
				break;
		}
		if (k == track->by->len)
			return FALSE;
	}
	return TRUE;
}

gboolean
axis_music_title_forms_exact(
	const AxisMusicTitleForm *a,
	const AxisMusicTitleForm *b
){
	return a != NULL && b != NULL && a->exact != NULL && b->exact != NULL && strcmp(a->exact, b->exact) == 0;
}

gboolean
axis_music_title_forms_alike(
	const AxisMusicTitleForm *a,
	const AxisMusicTitleForm *b
){
	if (a == NULL || b == NULL)
		return FALSE;
	return axis_music_title_forms_exact(a, b) || texts_same(a->bare != NULL ? a->bare : a, b->bare != NULL ? b->bare : b);
}

gboolean
axis_music_title_forms_more_bare(
	const AxisMusicTitleForm *a,
	const AxisMusicTitleForm *b
){
	const AxisMusicTitleForm *bare = a != NULL && a->bare != NULL ? a->bare : a;
	const gsize n = bare != NULL && !bare->signs && !bare->placeholder ? strlen(bare->folded) : 0;

	return n > 0 && b != NULL && b->exact != NULL && strncmp(b->exact, bare->folded, n) == 0 && b->exact[n] == ' ' &&
		a->core != NULL && b->core != NULL && strcmp(a->core, b->core) == 0;
}

gboolean
axis_music_title_forms_more(
	const AxisMusicTitleForm *a,
	const AxisMusicTitleForm *b
){
	const gchar *at;
	const gchar *p;

	if (a == NULL || b == NULL || a->exact == NULL || b->exact == NULL || axis_music_title_forms_exact(a, b))
		return FALSE;
	/* (Word by word: @at is what of @a is still to be found in @b.) */
	at = a->exact;
	for (p = b->exact; *p != '\0' && *at != '\0'; ) {
		const gsize n = strcspn(p, " ");

		if (strcspn(at, " ") == n && strncmp(at, p, n) == 0)
			at += n + (at[n] == ' ' ? 1 : 0);
		p += n + (p[n] == ' ' ? 1 : 0);
	}
	return *at == '\0';
}

gboolean
axis_music_title_forms_same(
	const AxisMusicTitleForm *a,
	const AxisMusicTitleForm *b
){
	if (a == NULL || b == NULL)
		return FALSE;
	/* (As they are written, a credit in no brackets with them.) */
	if (axis_music_title_forms_exact(a, b) || ((a->credit == NULL || a->less != NULL) && (b->credit == NULL ||
	    b->less != NULL) && texts_same(a, b)))
		return TRUE;
	if ((a->credit == NULL && b->credit == NULL) || !texts_same(a->less != NULL ? a->less : a, b->less != NULL ?
	    b->less : b))
		return FALSE;
	if (a->credit != NULL && b->credit != NULL) {
		if (strcmp(a->credit_key, b->credit_key) == 0)
			return TRUE;
		/* (Two titles that credit other guests.) */
		if (!axis_music_artists_same(a->credit, b->credit))
			return FALSE;
	}
	/* Nothing bounds a credit in no brackets: it may have words of the song's
	 * own, unless the track's artists have all of it. */
	return (a->less == NULL || credit_held(a, b)) && (b->less == NULL || credit_held(b, a));
}

const gchar *
axis_music_title_form_key(const AxisMusicTitleForm *form)
{
	return form != NULL && !form->placeholder ? form->exact : NULL;
}

gboolean
axis_music_title_forms_other_note(
	const AxisMusicTitleForm *a,
	const AxisMusicTitleForm *b
){
	return a != NULL && b != NULL && a->core != NULL && b->core != NULL && a->core[0] != '\0' &&
		strcmp(a->core, b->core) == 0 && !axis_music_title_forms_same(a, b);
}

gboolean
axis_music_titles_same_whole(
	const gchar *a,
	const gchar *b
){
	g_autoptr(AxisMusicTitleForm) form_a = axis_music_title_form_whole(a);
	g_autoptr(AxisMusicTitleForm) form_b = form_a != NULL ? axis_music_title_form_whole(b) : NULL;

	return axis_music_title_forms_same(form_a, form_b);
}

gboolean
axis_music_titles_same(
	const gchar *a,
	const gchar *b
){
	g_autoptr(AxisMusicTitleForm) form_a = axis_music_title_form_new(a);
	g_autoptr(AxisMusicTitleForm) form_b = form_a != NULL ? axis_music_title_form_new(b) : NULL;

	return axis_music_title_forms_same(form_a, form_b);
}

gboolean
axis_music_is_various(const gchar *text)
{
	g_autofree gchar *folded = NULL;

	if (!readable(text))
		return FALSE;
	folded = axis_release_title_words(text, NULL);
	return folded != NULL && (strcmp(folded, "various artists") == 0 || strcmp(folded, "va") == 0 ||
		strcmp(folded, "v a") == 0 || strcmp(folded, "various") == 0);
}

/* The folded @text without a leading "the" (and a trailing one, when
 * @trailing). */
static gchar *
without_the(
	gchar    *folded,
	gboolean  trailing
){
	gsize length;

	if (g_str_has_prefix(folded, "the ") && folded[4] != '\0')
		memmove(folded, folded + 4, strlen(folded + 4) + 1);
	length = strlen(folded);
	if (trailing && length > 4 && g_str_has_suffix(folded, " the"))
		folded[length - 4] = '\0';
	return folded;
}

gchar *
axis_music_artist_key(const gchar *text)
{
	g_autoptr(GRegex) comma_the = NULL;
	gchar *folded;
	gboolean trailing;

	if (!readable(text))
		return NULL;
	if (axis_music_is_various(text))
		return g_strdup("various artists");
	folded = axis_release_title_words(text, NULL);
	if (folded == NULL)
		return NULL;
	comma_the = g_regex_new(",\\s*the\\s*$", G_REGEX_CASELESS, 0, NULL);
	trailing = g_regex_match(comma_the, text, 0, NULL);
	return without_the(folded, trailing);
}

/* The names of a credit: split at commas, then at the words that join two
 * names.  At most @most pieces between commas, the last with the rest; 0 for
 * all. */
static GPtrArray *
names_of(
	const gchar *text,
	gint         most
){
	static const gchar *const joins[] = { "and", "x", "with", "vs", "feat", "ft", "featuring" };
	GPtrArray *names = g_ptr_array_new_with_free_func(g_free);
	g_auto(GStrv) pieces = g_strsplit(text, ",", most);
	guint i;

	for (i = 0; pieces[i] != NULL; i++) {
		g_autofree gchar *folded = axis_release_title_words(pieces[i], NULL);
		g_auto(GStrv) words = NULL;
		GString *name = g_string_new(NULL);
		guint k;

		if (folded == NULL) {
			g_string_free(name, TRUE);
			continue;
		}
		words = g_strsplit(folded, " ", -1);
		for (k = 0; ; k++) {
			gboolean join = FALSE;
			guint j;

			for (j = 0; words[k] != NULL && j < G_N_ELEMENTS(joins); j++)
				join = join || strcmp(words[k], joins[j]) == 0;
			if (words[k] == NULL || join) {
				if (name->len > 0)
					g_ptr_array_add(names, without_the(g_strdup(name->str), FALSE));
				g_string_truncate(name, 0);
				if (words[k] == NULL)
					break;
				continue;
			}
			g_string_append_printf(name, "%s%s", name->len > 0 ? " " : "", words[k]);
		}
		g_string_free(name, TRUE);
	}
	return names;
}

/* The key of what comes before the first comma of @text. */
static gchar *
first_credited(const gchar *text)
{
	const gchar *comma = strchr(text, ',');
	g_autofree gchar *first = comma != NULL ? g_strndup(text, (gsize)(comma - text)) : g_strdup(text);
	gchar *folded = axis_release_title_words(first, NULL);

	return folded != NULL ? without_the(folded, FALSE) : NULL;
}

gboolean
axis_music_artists_same(
	const gchar *a,
	const gchar *b
){
	g_autofree gchar *key_a = NULL;
	g_autofree gchar *key_b = NULL;
	g_autofree gchar *first_a = NULL;
	g_autofree gchar *first_b = NULL;
	g_autoptr(GPtrArray) names_a = NULL;
	g_autoptr(GPtrArray) names_b = NULL;
	guint i;
	guint k;

	if (!readable(a) || !readable(b))
		return FALSE;
	if (axis_music_is_various(a) || axis_music_is_various(b))
		return axis_music_is_various(a) && axis_music_is_various(b);
	key_a = axis_music_artist_key(a);
	key_b = axis_music_artist_key(b);
	first_a = first_credited(a);
	first_b = first_credited(b);
	if (key_a == NULL || key_b == NULL || first_a == NULL || first_b == NULL || key_a[0] == '\0' ||
	    key_b[0] == '\0')
		return FALSE;
	/* (Whole names only: "Sample" is not "Bo Sample", stage 4's review.) */
	if (strcmp(key_a, key_b) == 0 || strcmp(first_a, key_b) == 0 || strcmp(first_b, key_a) == 0)
		return TRUE;
	names_a = names_of(a, CREDIT_PIECES);
	names_b = names_of(b, CREDIT_PIECES);
	for (i = 0; i < names_a->len; i++) {
		for (k = 0; k < names_b->len; k++) {
			if (strcmp(g_ptr_array_index(names_a, i), g_ptr_array_index(names_b, k)) == 0)
				return TRUE;
		}
	}
	return FALSE;
}

/* ── The words a second search is made of (rule 6) ──────────────── */

gboolean
axis_music_kind_lost(
	const gchar *text,
	const gchar *title
){
	const Patterns *p = patterns();
	g_autoptr(GMatchInfo) match = NULL;
	g_autoptr(GHashTable) has = NULL;

	if (!readable(text) || !readable(title))
		return FALSE;
	has = g_hash_table_new_full(g_str_hash, g_str_equal, g_free, NULL);
	g_regex_match(p->kind, title, 0, &match);
	while (g_match_info_matches(match)) {
		g_autofree gchar *word = g_match_info_fetch(match, 0);

		g_hash_table_add(has, axis_music_fold(word));
		g_match_info_next(match, NULL);
	}
	g_clear_pointer(&match, g_match_info_free);
	g_regex_match(p->kind, text, 0, &match);
	while (g_match_info_matches(match)) {
		g_autofree gchar *word = g_match_info_fetch(match, 0);
		g_autofree gchar *folded = axis_music_fold(word);

		if (!g_hash_table_contains(has, folded))
			return TRUE;
		g_match_info_next(match, NULL);
	}
	return FALSE;
}

/* Whether nothing but an article is left of a title ("The EP" and "A CD"
 * are titles). */
static gboolean
no_title(const gchar *text)
{
	g_autofree gchar *folded = axis_release_title_words(text, NULL);

	return folded == NULL || folded[0] == '\0' || strcmp(folded, "the") == 0 || strcmp(folded, "a") == 0;
}

gchar *
axis_music_less_edition(const gchar *text)
{
	const Patterns *p = patterns();
	gchar *at = axis_music_clean_title(text);
	guint round;

	if (at == NULL)
		return NULL;
	/* (All of it was in brackets of noise, or what was in them says the
	 * kind of release, "(Remastered EP)": as written.) */
	if (at[0] == '\0' || axis_music_kind_lost(text, at)) {
		g_free(at);
		at = squeeze(text);
		if (at[0] == '\0')
			return at;
	}
	for (round = 0; round < 4; round++) {
		g_autoptr(GMatchInfo) match = NULL;
		gsize length = strlen(at);
		g_autofree gchar *cut = NULL;

		if (at[length - 1] == ')' || at[length - 1] == ']') {
			gchar *open = strrchr(at, at[length - 1] == ')' ? '(' : '[');

			if (open != NULL && open != at) {
				g_autofree gchar *inside = g_strndup(open + 1, (gsize)(at + length - 1 - open - 1));

				if (!g_regex_match(p->other, inside, 0, NULL) && g_regex_match(p->edition, inside, 0, NULL))
					cut = g_strndup(at, (gsize)(open - at));
			}
		} else if (g_regex_match(p->tail, at, 0, &match)) {
			cut = g_match_info_fetch(match, 1);
		}
		if (cut == NULL || no_title(cut) || axis_music_kind_lost(at, cut))
			break;
		g_free(at);
		at = squeeze(cut);
	}
	return at;
}

gchar *
axis_music_less_kind(const gchar *text)
{
	const Patterns *p = patterns();
	gchar *at;
	guint round;

	if (!readable(text))
		return NULL;
	at = squeeze(text);
	for (round = 0; round < 3; round++) {
		g_autoptr(GMatchInfo) match = NULL;
		g_autofree gchar *cut = NULL;

		if (g_regex_match(p->kind_tail, at, 0, &match))
			cut = g_match_info_fetch(match, 1);
		if (cut == NULL || no_title(cut))
			break;
		g_free(at);
		at = squeeze(cut);
	}
	return at;
}

gboolean
axis_music_is_self_titled(const gchar *text)
{
	g_autofree gchar *folded = axis_music_fold(text);

	return folded != NULL && (strcmp(folded, "s t") == 0 || strcmp(folded, "self titled") == 0 ||
		strcmp(folded, "selftitled") == 0 || strcmp(folded, "self titled album") == 0);
}

gboolean
axis_music_tag_cut_off(const gchar *text)
{
	glong chars;

	if (!readable(text))
		return FALSE;
	chars = g_utf8_strlen(text, -1);
	return chars == AXIS_MUSIC_ID3V1_CHARS || chars == AXIS_MUSIC_ID3V1_CHARS - 1;
}

gchar *
axis_music_less_cut_word(const gchar *text)
{
	const gchar *open;
	const gchar *space;
	const gchar *end;

	if (!axis_music_tag_cut_off(text))
		return g_strdup(text);
	/* A part in brackets that was cut off before its end, else the last
	 * word, which may be a part of one. */
	open = strrchr(text, '(');
	if (open == NULL || strchr(open, ')') != NULL)
		open = strrchr(text, '[');
	if (open != NULL && strchr(open, *open == '(' ? ')' : ']') != NULL)
		open = NULL;
	space = strrchr(text, ' ');
	end = open != NULL && open != text ? open : space;
	if (end == NULL || end == text)
		return g_strdup(text);
	return g_strchomp(g_strndup(text, (gsize)(end - text)));
}

/* A word that titles and names write in more than one way, or leave out. */
static gboolean
loose_word(const gchar *word)
{
	static const gchar *const loose[] = { "the", "a", "an", "and", "pt", "part", "vol", "volume", "feat", "ft",
		"featuring", "vs", "versus", NULL };

	return g_strv_contains(loose, word) || (word[0] != '\0' && word[1] == '\0');
}

/* An abbreviation at @p, the start of a word: two single letters or more
 * with a full stop after each ("l.a.", "n.e.r.d"; the last may lack its
 * stop), which MusicBrainz's search does not split; %NULL for none.  *@end
 * is what follows it. */
static gchar *
abbreviation_at(
	const gchar  *p,
	const gchar **end
){
	const gchar *at = p;
	guint letters = 0;

	while (g_unichar_isalpha(g_utf8_get_char(at))) {
		const gchar *next = g_utf8_next_char(at);

		if (*next == '.') {
			letters++;
			at = next + 1;
			continue;
		}
		/* (The last letter, unless a word begins with it: "l.a.harbour".) */
		if (letters > 0 && !g_unichar_isalnum(g_utf8_get_char(next)) && !g_unichar_ismark(g_utf8_get_char(next))) {
			letters++;
			at = next;
		}
		break;
	}
	if (letters < 2)
		return NULL;
	*end = at;
	return g_strndup(p, (gsize)(at - p));
}

gchar *
axis_music_search_words(const gchar *text)
{
	g_autofree gchar *composed = NULL;
	g_autofree gchar *lower = NULL;
	g_autoptr(GString) sure = g_string_new(NULL);
	g_autoptr(GString) all = g_string_new(NULL);
	g_autoptr(GString) stops = g_string_new(NULL);
	g_autoptr(GString) word = g_string_new(NULL);
	const gchar *p;
	gboolean marked = FALSE;

	if (!readable(text))
		return NULL;
	composed = g_utf8_normalize(text, -1, G_NORMALIZE_NFC);
	lower = composed != NULL ? g_utf8_strdown(composed, -1) : NULL;
	if (lower == NULL)
		return NULL;
	for (p = lower; ; p = g_utf8_next_char(p)) {
		gunichar c = g_utf8_get_char(p);

		if (word->len == 0 && !marked) {
			const gchar *end = NULL;
			g_autofree gchar *letters = abbreviation_at(p, &end);

			if (letters != NULL) {
				g_string_append_printf(stops, "%s%s", stops->len > 0 ? " " : "", letters);
				p = end;
				c = g_utf8_get_char(p);
			}
		}
		if (c != 0 && (g_unichar_isalnum(c) || g_unichar_ismark(c))) {
			g_string_append_unichar(word, c);
			continue;
		}
		/* (An apostrophe is in a word: "wadin'", "clerk's".) */
		if (c == '\'' || c == '`' || c == 0x2018 || c == 0x2019 || c == 0x02bc) {
			marked = TRUE;
			continue;
		}
		if (word->len > 0) {
			g_string_append_printf(all, "%s%s", all->len > 0 ? " " : "", word->str);
			if (!marked && !loose_word(word->str))
				g_string_append_printf(sure, "%s%s", sure->len > 0 ? " " : "", word->str);
		}
		g_string_truncate(word, 0);
		marked = FALSE;
		if (c == 0)
			break;
	}
	if (sure->len > 0)
		return g_strdup(sure->str);
	if (stops->len > 0)
		return g_strdup(stops->str);
	return all->len > 0 ? g_strdup(all->str) : NULL;
}

gboolean
axis_music_holds_words(
	const gchar *text,
	const gchar *words,
	guint       *more
){
	g_autofree gchar *folded_text = axis_music_fold(text);
	g_autofree gchar *folded_words = axis_music_fold(words);
	g_auto(GStrv) there = NULL;
	g_auto(GStrv) wanted = NULL;
	guint n;
	guint i;

	if (folded_text == NULL || folded_words == NULL || folded_words[0] == '\0')
		return FALSE;
	there = g_strsplit(folded_text, " ", -1);
	wanted = g_strsplit(folded_words, " ", -1);
	for (i = 0; wanted[i] != NULL; i++) {
		if (!g_strv_contains((const gchar *const *)there, wanted[i]))
			return FALSE;
	}
	n = g_strv_length(there);
	if (more != NULL)
		*more = n > i ? n - i : 0;
	return TRUE;
}
