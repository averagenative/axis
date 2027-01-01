/*
 * axis-music-assign.c - which file of a download is which track of a
 * release, and how far the files are from the release
 * SPDX-License-Identifier: AGPL-3.0-or-later
 *
 * (add-music-module, stage 1c; design.md section 6.)  See
 * axis-music-assign.h for the rules.  The work for one candidate release is
 * bounded: each file's and each track's folded title and artist are made
 * once (with the forms that axis_music_titles_same() compares), a pair's
 * titles are compared by those forms and a bit-parallel edit distance of at
 * most 64 bytes, and two credits are compared once each.
 */

#include "modules/music/axis-music-assign.h"

#include <math.h>
#include <string.h>

#include "modules/music/axis-music-words.h"

/* The longest file name read for its facts, in bytes. */
#define NAME_MAX_BYTES 255

gint64
axis_music_grace_ms(AxisMusicSource source)
{
	switch (source) {
	case AXIS_MUSIC_SOURCE_VINYL:
	case AXIS_MUSIC_SOURCE_LP:
	case AXIS_MUSIC_SOURCE_VLS:
		return AXIS_MUSIC_GRACE_LONG_MS;
	default:
		return axis_music_source_live(source) ? AXIS_MUSIC_GRACE_LONG_MS : AXIS_MUSIC_GRACE_MS;
	}
}

guint
axis_music_outliers_allowed(guint n_files)
{
	if (n_files < AXIS_MUSIC_OUTLIERS_FROM)
		return 0;
	return MAX(1, n_files / AXIS_MUSIC_OUTLIERS_PER);
}

/* ── A distance ─────────────────────────────────────────────────── */

typedef struct
{
	gdouble raw;
	gdouble max;
} Distance;

static void
add(
	Distance *d,
	gdouble   weight,
	gdouble   penalty
){
	if (!(penalty >= 0.0))
		penalty = 1.0;
	d->raw += weight * MIN(penalty, 1.0);
	d->max += weight;
}

static gdouble
value_of(const Distance *d)
{
	return d->max > 0.0 ? d->raw / d->max : 0.0;
}

/* ── The edit distance ──────────────────────────────────────────── */

guint
axis_music_edit_distance(
	const gchar *a,
	gsize        a_length,
	const gchar *b,
	gsize        b_length
){
	guint64 peq[256];
	guint64 pv;
	guint64 mv = 0;
	guint64 last;
	guint score;
	gsize m = MIN(a_length, (gsize)64);
	gsize n = MIN(b_length, (gsize)64);
	gsize i;

	if (m == 0)
		return (guint)n;
	if (n == 0)
		return (guint)m;
	/* Myers' bit-vector algorithm, in Hyyro's form for the distance of the
	 * whole of @a to the whole of @b: one 64-bit word holds @a. */
	memset(peq, 0, sizeof(peq));
	for (i = 0; i < m; i++)
		peq[(guchar)a[i]] |= G_GUINT64_CONSTANT(1) << i;
	pv = m == 64 ? ~G_GUINT64_CONSTANT(0) : (G_GUINT64_CONSTANT(1) << m) - 1;
	last = G_GUINT64_CONSTANT(1) << (m - 1);
	score = (guint)m;
	for (i = 0; i < n; i++) {
		guint64 eq = peq[(guchar)b[i]];
		guint64 xv = eq | mv;
		guint64 xh = (((eq & pv) + pv) ^ pv) | eq;
		guint64 ph = mv | ~(xh | pv);
		guint64 mh = pv & xh;

		if (ph & last)
			score++;
		else if (mh & last)
			score--;
		ph = (ph << 1) | 1;
		mh = mh << 1;
		pv = mh | ~(xv | ph);
		mv = ph & xv;
	}
	return score;
}

/* Two folded keys' distance, 0 to 1, by their first 64 bytes. */
static gdouble
key_distance(
	const gchar *a,
	const gchar *b
){
	gsize la;
	gsize lb;
	gsize longest;

	if (a == NULL || b == NULL || a[0] == '\0' || b[0] == '\0')
		return 1.0;
	if (strcmp(a, b) == 0)
		return 0.0;
	la = MIN(strlen(a), (gsize)AXIS_MUSIC_TITLE_COMPARE_BYTES);
	lb = MIN(strlen(b), (gsize)AXIS_MUSIC_TITLE_COMPARE_BYTES);
	longest = MAX(la, lb);
	return MIN(1.0, (gdouble)axis_music_edit_distance(a, la, b, lb) / (gdouble)longest);
}

/* The distance of two titles from their forms: 0 when they are one title,
 * else their folded forms' edit distance over the longer's length (1 for a
 * title of signs alone, which has no folded form). */
static gdouble
titles_apart(
	const AxisMusicTitleForm *a,
	const AxisMusicTitleForm *b,
	gboolean                 *same
){
	*same = axis_music_title_forms_same(a, b);
	if (*same)
		return 0.0;
	if (a == NULL || b == NULL)
		return 1.0;
	return key_distance(axis_music_title_form_folded(a), axis_music_title_form_folded(b));
}

gdouble
axis_music_title_distance(
	const gchar *a,
	const gchar *b
){
	g_autoptr(AxisMusicTitleForm) fa = axis_music_title_form_new(a);
	g_autoptr(AxisMusicTitleForm) fb = axis_music_title_form_new(b);
	gboolean same = FALSE;

	return titles_apart(fa, fb, &same);
}

/* ── Two titles close to one another (rule 4) ──────────────────── */

/* The words that tell two songs apart however few letters they differ by:
 * numbers in words and in roman numerals (with the digits of a title, below),
 * and the words that name another recording or another part of the album
 * (axis-music-words.c keeps such a note when it cleans a title). */
static const gchar *const counted_words[] = {
	"zero", "one", "two", "three", "four", "five", "six", "seven", "eight", "nine", "ten", "eleven", "twelve",
	"thirteen", "fourteen", "fifteen", "sixteen", "seventeen", "eighteen", "nineteen", "twenty", "thirty", "forty",
	"fifty", "sixty", "seventy", "eighty", "ninety", "hundred", "thousand", "first", "second", "third", "fourth",
	"fifth", "sixth", "seventh", "eighth", "ninth", "tenth",
	"i", "ii", "iii", "iv", "v", "vi", "vii", "viii", "ix", "x", "xi", "xii", "xiii", "xiv", "xv", "xvi", "xvii",
	"xviii", "xix", "xx",
	"live", "acoustic", "remix", "remixed", "mix", "instrumental", "demo", "unplugged", "session", "sessions",
	"acapella", "cappella", "karaoke", "reprise", "rehearsal", "edit", "extended", "version", "dub", "intro", "outro",
	"interlude", "prelude", "overture", "coda", "skit", "medley",
};

/* What of folded title @folded counts whole (each run of digits, and each
 * word of counted_words, in order), one "\x1f" after each. */
static gchar *
counted_of(const gchar *folded)
{
	GString *out = g_string_new(NULL);
	g_auto(GStrv) words = g_strsplit(folded, " ", -1);
	guint i;
	guint k;

	for (i = 0; words[i] != NULL; i++) {
		const gchar *p = words[i];

		while (*p != '\0') {
			gsize run = 0;

			while (g_ascii_isdigit(p[run]))
				run++;
			if (run > 0) {
				g_string_append_len(out, p, (gssize)run);
				g_string_append_c(out, '\x1f');
				p += run;
			} else {
				p++;
			}
		}
		for (k = 0; k < G_N_ELEMENTS(counted_words); k++) {
			if (strcmp(words[i], counted_words[k]) == 0) {
				g_string_append(out, words[i]);
				g_string_append_c(out, '\x1f');
				break;
			}
		}
	}
	return g_string_free(out, FALSE);
}

/* @folded without its spaces. */
static gchar *
spaceless(const gchar *folded)
{
	GString *out = g_string_new(NULL);
	const gchar *p;

	for (p = folded; *p != '\0'; p++) {
		if (*p != ' ')
			g_string_append_c(out, *p);
	}
	return g_string_free(out, FALSE);
}

/* Whether two titles that are not one are close (rule 4): both have a
 * folded form (a title of signs alone is the same or not), the same numbers,
 * roman numerals and words of another recording or part in the same order
 * (counted_of()), and their folded forms are the same once their spaces are
 * gone, or @apart, their edit distance over the longer's length, is at most
 * AXIS_MUSIC_TITLE_NEAR_MAX. */
static gboolean
titles_close(
	const AxisMusicTitleForm *a,
	const AxisMusicTitleForm *b,
	gdouble                   apart
){
	const gchar *fa = axis_music_title_form_folded(a);
	const gchar *fb = axis_music_title_form_folded(b);
	g_autofree gchar *ca = NULL;
	g_autofree gchar *cb = NULL;
	g_autofree gchar *sa = NULL;
	g_autofree gchar *sb = NULL;

	if (fa == NULL || fb == NULL || fa[0] == '\0' || fb[0] == '\0')
		return FALSE;
	ca = counted_of(fa);
	cb = counted_of(fb);
	if (strcmp(ca, cb) != 0)
		return FALSE;
	if (apart <= AXIS_MUSIC_TITLE_NEAR_MAX)
		return TRUE;
	sa = spaceless(fa);
	sb = spaceless(fb);
	return strcmp(sa, sb) == 0;
}

gboolean
axis_music_titles_near(
	const gchar *a,
	const gchar *b
){
	g_autoptr(AxisMusicTitleForm) fa = axis_music_title_form_new(a);
	g_autoptr(AxisMusicTitleForm) fb = axis_music_title_form_new(b);
	gboolean same = FALSE;
	gdouble apart = titles_apart(fa, fb, &same);

	return same || titles_close(fa, fb, apart);
}

/* Folded title @folded without the words that counted_of() counts whole. */
static gchar *
uncounted_of(const gchar *folded)
{
	GString *out = g_string_new(NULL);
	g_auto(GStrv) words = g_strsplit(folded, " ", -1);
	guint i;
	guint k;

	for (i = 0; words[i] != NULL; i++) {
		gboolean counted = words[i][0] == '\0' || strspn(words[i], "0123456789") == strlen(words[i]);

		for (k = 0; k < G_N_ELEMENTS(counted_words) && !counted; k++)
			counted = strcmp(words[i], counted_words[k]) == 0;
		if (!counted)
			g_string_append_printf(out, "%s%s", out->len > 0 ? " " : "", words[i]);
	}
	return g_string_free(out, FALSE);
}

/* Whether @longer is @start, or begins with it and another word. */
static gboolean
begins_with(
	const gchar *longer,
	const gchar *start
){
	const gsize n = strlen(start);

	return strcmp(longer, start) == 0 || (n > 0 && strncmp(longer, start, n) == 0 && longer[n] == ' ');
}

static gboolean
other_version(
	const AxisMusicTitleForm *a,
	const AxisMusicTitleForm *b
){
	const gchar *fa = axis_music_title_form_folded(a);
	const gchar *fb = axis_music_title_form_folded(b);
	g_autofree gchar *ca = NULL;
	g_autofree gchar *cb = NULL;
	g_autofree gchar *ra = NULL;
	g_autofree gchar *rb = NULL;

	if (fa == NULL || fb == NULL || axis_music_title_forms_same(a, b))
		return FALSE;
	if (axis_music_title_forms_other_note(a, b))
		return TRUE;
	ca = counted_of(fa);
	cb = counted_of(fb);
	if (strcmp(ca, cb) == 0)
		return FALSE;
	ra = uncounted_of(fa);
	rb = uncounted_of(fb);
	return begins_with(ra, rb) || begins_with(rb, ra);
}

gboolean
axis_music_titles_other_version(
	const gchar *a,
	const gchar *b
){
	g_autoptr(AxisMusicTitleForm) fa = axis_music_title_form_whole(a);
	g_autoptr(AxisMusicTitleForm) fb = axis_music_title_form_whole(b);

	return other_version(fa, fb);
}

/* ── An album's title written a little otherwise (rule 6's last try) ── */

/* Words that say little of which album a title is: no album is like another
 * by these alone. */
static const gchar *const small_words[] = {
	"the", "a", "an", "and", "of", "in", "on", "to", "for", "with", "from", "at", "by", "pt", "part", "vol", "volume",
	"album", NULL
};

/* Whether folded word @word says something of which album it is. */
static gboolean
telling(const gchar *word)
{
	return word[0] != '\0' && word[1] != '\0' && !g_strv_contains(small_words, word);
}

/* The title before a subtitle: "Tide Life" of "Tide Life: The Long Shore";
 * %NULL when it has none. */
static gchar *
before_colon(const gchar *title)
{
	const gchar *colon = strstr(title, ": ");
	g_autofree gchar *main_part = colon != NULL ? g_strstrip(g_strndup(title, (gsize)(colon - title))) : NULL;

	return main_part != NULL && main_part[0] != '\0' ? g_steal_pointer(&main_part) : NULL;
}

/* Whether two folded words are one, or one typed or numbered a little
 * otherwise ("light" and "lights"). */
static gboolean
words_like(
	const gchar *a,
	const gchar *b
){
	if (strcmp(a, b) == 0)
		return TRUE;
	return strlen(a) >= 4 && strlen(b) >= 4 && strpbrk(a, "0123456789") == NULL && strpbrk(b, "0123456789") == NULL &&
		key_distance(a, b) <= AXIS_MUSIC_TITLE_NEAR_MAX;
}

/* How alike two folded titles are by their words, from 0 to 1. */
static gdouble
words_likeness(
	const gchar *a,
	const gchar *b
){
	g_auto(GStrv) wa = g_strsplit(a, " ", -1);
	g_auto(GStrv) wb = g_strsplit(b, " ", -1);
	const guint na = g_strv_length(wa);
	const guint nb = g_strv_length(wb);
	g_autofree gboolean *taken = g_new0(gboolean, nb + 1);
	guint both = 0;
	guint both_tell = 0;
	guint tell = 0;
	guint i;
	guint k;

	if (a[0] == '\0' || b[0] == '\0')
		return 0.0;
	for (i = 0; i < na; i++) {
		tell += telling(wa[i]) ? 1 : 0;
		for (k = 0; k < nb && (taken[k] || !words_like(wa[i], wb[k])); k++)
			;
		if (k == nb)
			continue;
		taken[k] = TRUE;
		both++;
		both_tell += telling(wa[i]) ? 1 : 0;
	}
	for (k = 0; k < nb; k++)
		tell += telling(wb[k]) ? 1 : 0;
	/* (Half of the words that say something, on both sides.) */
	if (both_tell == 0 || 4 * both_tell < tell)
		return 0.0;
	return 2.0 * both / (na + nb);
}

gdouble
axis_music_titles_likeness(
	const gchar *a,
	const gchar *b
){
	g_autofree gchar *fa = axis_music_fold(a);
	g_autofree gchar *fb = axis_music_fold(b);
	g_autofree gchar *sa = NULL;
	g_autofree gchar *sb = NULL;
	g_autofree gchar *ma = NULL;
	g_autofree gchar *mb = NULL;
	gdouble like;

	if (fa == NULL || fb == NULL)
		return 0.0;
	if (axis_music_titles_same(a, b))
		return 1.0;
	if (fa[0] == '\0' || fb[0] == '\0')
		return 0.0;
	sa = spaceless(fa);
	sb = spaceless(fb);
	if (strcmp(sa, sb) == 0)
		return 1.0;
	like = words_likeness(fa, fb);
	/* (A little less for a title that is another's without its subtitle.) */
	ma = before_colon(a);
	mb = before_colon(b);
	if (ma != NULL) {
		g_autofree gchar *folded = axis_music_fold(ma);

		like = MAX(like, 0.9 * words_likeness(folded, fb));
	}
	if (mb != NULL) {
		g_autofree gchar *folded = axis_music_fold(mb);

		like = MAX(like, 0.9 * words_likeness(fa, folded));
	}
	return like;
}

gdouble
axis_music_artist_distance(
	const gchar *a,
	const gchar *b
){
	g_autofree gchar *ka = NULL;
	g_autofree gchar *kb = NULL;

	if (a == NULL || b == NULL)
		return 1.0;
	if (axis_music_artists_same(a, b))
		return 0.0;
	ka = axis_music_artist_key(a);
	kb = axis_music_artist_key(b);
	return key_distance(ka, kb);
}

/* ── The Hungarian algorithm ────────────────────────────────────── */

/* @n rows to @m columns, n <= m, @a row by row (n x m). */
static void
hungarian_wide(
	const gdouble *a,
	guint          n,
	guint          m,
	gint          *row_to_col
){
	g_autofree gdouble *u = g_new0(gdouble, n + 1);
	g_autofree gdouble *v = g_new0(gdouble, m + 1);
	g_autofree gdouble *minv = g_new(gdouble, m + 1);
	g_autofree guint *p = g_new0(guint, m + 1);
	g_autofree guint *way = g_new0(guint, m + 1);
	g_autofree gboolean *used = g_new(gboolean, m + 1);
	guint i;
	guint j;

	/* The classic form with potentials, rows and columns counted from 1,
	 * column 0 the start of each augmenting path. */
	for (i = 1; i <= n; i++) {
		guint j0 = 0;

		p[0] = i;
		for (j = 0; j <= m; j++) {
			minv[j] = G_MAXDOUBLE;
			used[j] = FALSE;
		}
		do {
			guint i0 = p[j0];
			guint j1 = 0;
			gdouble delta = G_MAXDOUBLE;

			used[j0] = TRUE;
			for (j = 1; j <= m; j++) {
				gdouble cur;

				if (used[j])
					continue;
				cur = a[(gsize)(i0 - 1) * m + (j - 1)] - u[i0] - v[j];
				if (cur < minv[j]) {
					minv[j] = cur;
					way[j] = j0;
				}
				if (minv[j] < delta) {
					delta = minv[j];
					j1 = j;
				}
			}
			for (j = 0; j <= m; j++) {
				if (used[j]) {
					u[p[j]] += delta;
					v[j] -= delta;
				} else {
					minv[j] -= delta;
				}
			}
			j0 = j1;
		} while (p[j0] != 0);
		do {
			guint j1 = way[j0];

			p[j0] = p[j1];
			j0 = j1;
		} while (j0 != 0);
	}
	for (i = 0; i < n; i++)
		row_to_col[i] = -1;
	for (j = 1; j <= m; j++) {
		if (p[j] != 0)
			row_to_col[p[j] - 1] = (gint)(j - 1);
	}
}

void
axis_music_hungarian(
	const gdouble *cost,
	guint          rows,
	guint          cols,
	gint          *row_to_col
){
	g_autofree gdouble *t = NULL;
	g_autofree gint *col_to_row = NULL;
	guint i;
	guint j;

	if (rows == 0)
		return;
	if (cols == 0) {
		for (i = 0; i < rows; i++)
			row_to_col[i] = -1;
		return;
	}
	if (rows <= cols) {
		hungarian_wide(cost, rows, cols, row_to_col);
		return;
	}
	/* More rows than columns: each column gets a row. */
	t = g_new(gdouble, (gsize)rows * cols);
	for (i = 0; i < rows; i++) {
		for (j = 0; j < cols; j++)
			t[(gsize)j * rows + i] = cost[(gsize)i * cols + j];
	}
	col_to_row = g_new(gint, cols);
	hungarian_wide(t, cols, rows, col_to_row);
	for (i = 0; i < rows; i++)
		row_to_col[i] = -1;
	for (j = 0; j < cols; j++) {
		if (col_to_row[j] >= 0)
			row_to_col[col_to_row[j]] = (gint)j;
	}
}

/* ── A file and a track ─────────────────────────────────────────── */

/* What is made once of a file or a track for its pairs. */
typedef struct
{
	AxisMusicTitleForm *title;
	gchar              *artist_key;
} Keys;

static void
keys_clear(Keys *keys)
{
	g_clear_pointer(&keys->title, axis_music_title_form_free);
	g_free(keys->artist_key);
}

/* Two credits compared once, by their keys. */
typedef struct
{
	GHashTable *artists;	/* "a\x1fb" -> 1 same, 2 apart (as pointers) */
} Memo;

static gdouble
memo_artist_distance(
	Memo        *memo,
	const gchar *a,
	const gchar *a_key,
	const gchar *b,
	const gchar *b_key
){
	g_autofree gchar *key = NULL;
	gpointer seen;

	if (a_key == NULL || b_key == NULL)
		return 1.0;
	if (strcmp(a_key, b_key) == 0)
		return 0.0;
	if (memo == NULL)
		return axis_music_artists_same(a, b) ? 0.0 : key_distance(a_key, b_key);
	key = g_strconcat(a_key, "\x1f", b_key, NULL);
	seen = g_hash_table_lookup(memo->artists, key);
	if (seen == NULL) {
		seen = GINT_TO_POINTER(axis_music_artists_same(a, b) ? 1 : 2);
		g_hash_table_insert(memo->artists, g_steal_pointer(&key), seen);
	}
	return GPOINTER_TO_INT(seen) == 1 ? 0.0 : key_distance(a_key, b_key);
}

static gdouble
pair_distance(
	const AxisMusicFileFacts  *file,
	const Keys                *fk,
	const AxisMusicTrackFacts *track,
	const Keys                *tk,
	gint64                     grace_ms,
	Memo                      *memo,
	AxisMusicPair             *pair
){
	Distance d = { 0.0, 0.0 };
	gboolean title_fits = FALSE;
	gboolean title_fits_anchored;
	gboolean length_fits = TRUE;
	gboolean length_near = TRUE;
	gboolean number_fits = FALSE;
	gboolean length_known = FALSE;
	gboolean length_fits_anchored;
	gboolean recording_differs = FALSE;
	gint64 longer_ms = 0;
	gdouble title_apart = titles_apart(fk->title, tk->title, &title_fits);

	add(&d, AXIS_MUSIC_WEIGHT_TRACK_TITLE, title_apart);
	if (file->length_ms >= 0 && track->length_ms >= 0) {
		gint64 diff = ABS(file->length_ms - track->length_ms);
		gdouble penalty = 0.0;

		/* (The soft penalty from the grace on, whatever the number says.) */
		if (diff > grace_ms)
			penalty = (gdouble)(diff - grace_ms) / (gdouble)MAX(AXIS_MUSIC_LENGTH_FULL_MS - grace_ms, 1);
		add(&d, AXIS_MUSIC_WEIGHT_TRACK_LENGTH, penalty);
		length_fits = diff <= grace_ms;
		length_near = diff <= 2 * grace_ms;
		length_known = TRUE;
		longer_ms = file->length_ms - track->length_ms;
	}
	if (file->number > 0) {
		number_fits = (file->number == track->position && (file->disc <= 0 || file->disc == track->medium)) ||
			(file->disc <= 0 && file->number == track->index);
		add(&d, AXIS_MUSIC_WEIGHT_TRACK_INDEX, number_fits ? 0.0 : 1.0);
	}
	/* (Stage 4, rule 1.)  Its title and its number name the track: a length
	 * up to the long grace is that track's, as rounded or entered by hand.
	 * The title must be the track's exactly: a close title (rule 4) leans on
	 * the plain grace, and the one may not lean on the other. */
	length_fits_anchored = length_fits || (title_fits && number_fits && length_known &&
		ABS(longer_ms) <= AXIS_MUSIC_GRACE_LONG_MS);
	/* (Stage 4, rule 4.)  Its number (on its disc, when it states one) and
	 * its length, known on both sides and within the plain grace, name the
	 * track: a title close to the track's is a tag typed a little otherwise
	 * ("Saltmere 214", "Saltglass"), not another song.  Its soft distance stays
	 * in the pair's. */
	title_fits_anchored = title_fits || (number_fits && length_known && length_fits &&
		titles_close(fk->title, tk->title, title_apart));
	if (file->artist != NULL && track->artist != NULL)
		add(&d, AXIS_MUSIC_WEIGHT_TRACK_ARTIST, memo_artist_distance(memo, file->artist, fk->artist_key,
			track->artist, tk->artist_key));
	/* (Stage 4, rule 3.)  The same recording id is strong evidence.  Another
	 * one is left out, as if the file had none, when the title (the track's,
	 * or close to it by rule 4), the number (on the file's disc, when it
	 * states one) and the length (within the anchored grace, or not known)
	 * say the file is this track: an id alone that disagrees with them is
	 * more often a stale tag (MusicBrainz merges recordings and points tracks
	 * at others) than another song, and a file with no recording id, nearly
	 * every MP3, is taken on exactly that evidence.  Otherwise it weighs as
	 * before. */
	if (file->recording_id != NULL && track->recording_id != NULL) {
		recording_differs = g_ascii_strcasecmp(file->recording_id, track->recording_id) != 0;
		if (!recording_differs)
			add(&d, AXIS_MUSIC_WEIGHT_RECORDING, 0.0);
		else if (!(title_fits_anchored && number_fits && length_fits_anchored))
			add(&d, AXIS_MUSIC_WEIGHT_RECORDING, 1.0);
	}
	if (pair != NULL) {
		pair->title_fits = title_fits;
		pair->title_fits_anchored = title_fits_anchored;
		pair->length_fits = length_fits;
		pair->length_near = length_near;
		pair->number_fits = number_fits;
		pair->length_known = length_known;
		pair->longer_ms = longer_ms;
		pair->length_fits_anchored = length_fits_anchored;
		pair->recording_differs = recording_differs;
		pair->distance = value_of(&d);
	}
	return value_of(&d);
}

static void
keys_of(
	Keys        *keys,
	const gchar *title,
	const gchar *artist
){
	keys->title = axis_music_title_form_new(title);
	keys->artist_key = artist != NULL ? axis_music_artist_key(artist) : NULL;
}

gdouble
axis_music_track_distance(
	const AxisMusicFileFacts  *file,
	const AxisMusicTrackFacts *track,
	gint64                     grace_ms,
	AxisMusicPair             *pair
){
	Keys fk = { NULL, NULL };
	Keys tk = { NULL, NULL };
	gdouble d;

	keys_of(&fk, file->title, file->artist);
	keys_of(&tk, track->title, track->artist);
	d = pair_distance(file, &fk, track, &tk, grace_ms, NULL, pair);
	keys_clear(&fk);
	keys_clear(&tk);
	return d;
}

/* ── The album ──────────────────────────────────────────────────── */

void
axis_music_assignment_clear(AxisMusicAssignment *assignment)
{
	g_free(assignment->pairs);
	g_free(assignment->file_of);
	memset(assignment, 0, sizeof(*assignment));
	assignment->worst_file = -1;
}

gboolean
axis_music_assign(
	const AxisMusicFolderFacts  *folder,
	const AxisMusicFileFacts    *files,
	guint                        n_files,
	const AxisMusicReleaseFacts *release,
	gint64                       grace_ms,
	AxisMusicAssignment         *out
){
	g_autoptr(GHashTable) artists = NULL;
	g_autofree Keys *fkeys = NULL;
	g_autofree Keys *tkeys = NULL;
	g_autofree gdouble *cost = NULL;
	g_autofree gint *row_to_col = NULL;
	Distance d = { 0.0, 0.0 };
	Memo memo;
	guint n_tracks = release->n_tracks;
	guint i;
	guint j;

	memset(out, 0, sizeof(*out));
	out->worst_file = -1;
	out->total_fits = -1;
	if (n_files == 0 || n_tracks == 0 || n_files > AXIS_MUSIC_ASSIGN_MAX_FILES ||
	    n_tracks > AXIS_MUSIC_ASSIGN_MAX_TRACKS)
		return FALSE;
	artists = g_hash_table_new_full(g_str_hash, g_str_equal, g_free, NULL);
	memo.artists = artists;
	fkeys = g_new0(Keys, n_files);
	tkeys = g_new0(Keys, n_tracks);
	for (i = 0; i < n_files; i++)
		keys_of(&fkeys[i], files[i].title, files[i].artist);
	for (j = 0; j < n_tracks; j++)
		keys_of(&tkeys[j], release->tracks[j].title, release->tracks[j].artist);

	cost = g_new(gdouble, (gsize)n_files * n_tracks);
	for (i = 0; i < n_files; i++) {
		for (j = 0; j < n_tracks; j++)
			cost[(gsize)i * n_tracks + j] = pair_distance(&files[i], &fkeys[i], &release->tracks[j], &tkeys[j],
				grace_ms, &memo, NULL);
	}
	row_to_col = g_new(gint, n_files);
	axis_music_hungarian(cost, n_files, n_tracks, row_to_col);

	out->n_files = n_files;
	out->n_tracks = n_tracks;
	out->pairs = g_new0(AxisMusicPair, n_files);
	out->file_of = g_new(gint, n_tracks);
	for (j = 0; j < n_tracks; j++)
		out->file_of[j] = -1;
	for (i = 0; i < n_files; i++) {
		AxisMusicPair *pair = &out->pairs[i];

		pair->track = row_to_col[i];
		if (pair->track < 0) {
			out->unmatched++;
			continue;
		}
		(void)pair_distance(&files[i], &fkeys[i], &release->tracks[pair->track], &tkeys[pair->track], grace_ms,
			&memo, pair);
		out->file_of[pair->track] = (gint)i;
		out->matched++;
		if (out->worst_file < 0 || pair->distance > out->worst) {
			out->worst = pair->distance;
			out->worst_file = (gint)i;
		}
	}
	out->missing = n_tracks - out->matched;

	/* The album's evidence, where the folder gives it. */
	if (folder != NULL && (folder->artist != NULL || folder->various)) {
		gdouble penalty;

		if (release->various)
			penalty = folder->various || axis_music_is_various(folder->artist) ? 0.0 : 1.0;
		else if (folder->artist == NULL)
			penalty = 1.0;
		else
			penalty = axis_music_artist_distance(folder->artist, release->artist);
		add(&d, AXIS_MUSIC_WEIGHT_ARTIST, penalty);
	}
	if (folder != NULL && folder->album != NULL)
		add(&d, AXIS_MUSIC_WEIGHT_ALBUM, MIN(axis_music_title_distance(folder->album, release->title),
			axis_music_title_distance(folder->album, release->group_title)));
	if (folder != NULL && folder->release_id != NULL && release->release_id != NULL)
		add(&d, AXIS_MUSIC_WEIGHT_RELEASE, g_ascii_strcasecmp(folder->release_id, release->release_id) == 0 ? 0.0 :
			1.0);
	if (folder != NULL && folder->year > 0 && (release->year > 0 || release->first_year > 0))
		add(&d, AXIS_MUSIC_WEIGHT_YEAR, folder->year == release->year || folder->year == release->first_year ? 0.0 :
			1.0);
	if (folder != NULL && folder->media > 0 && release->media > 0)
		add(&d, AXIS_MUSIC_WEIGHT_MEDIA, folder->media == release->media ? 0.0 : 1.0);
	/* (Stage 4.)  "3 of 12": the release's count, or the count of a medium
	 * a matched file is on. */
	if (folder != NULL && folder->track_total > 0) {
		gboolean fits = (guint)folder->track_total == n_tracks;

		for (i = 0; !fits && i < n_files; i++) {
			gint medium;
			guint on = 0;

			if (out->pairs[i].track < 0)
				continue;
			medium = release->tracks[out->pairs[i].track].medium;
			for (j = 0; j < n_tracks; j++)
				on += release->tracks[j].medium == medium ? 1 : 0;
			fits = (guint)folder->track_total == on;
		}
		out->total_fits = fits ? 1 : 0;
		add(&d, AXIS_MUSIC_WEIGHT_TRACK_TOTAL, fits ? 0.0 : 1.0);
	}
	for (i = 0; i < n_files; i++) {
		if (out->pairs[i].track >= 0)
			add(&d, AXIS_MUSIC_WEIGHT_TRACKS, out->pairs[i].distance);
		else
			add(&d, AXIS_MUSIC_WEIGHT_UNMATCHED, 1.0);
	}
	for (j = 0; (folder == NULL || !folder->present_only) && j < out->missing; j++)
		add(&d, AXIS_MUSIC_WEIGHT_MISSING, 1.0);
	out->distance = value_of(&d);

	for (i = 0; i < n_files; i++)
		keys_clear(&fkeys[i]);
	for (j = 0; j < n_tracks; j++)
		keys_clear(&tkeys[j]);
	return TRUE;
}

/* ── The songs of a release a person chose (R10) ────────────────── */

/* Two files whose lengths differ by at most so much, and that say the same of
 * their song, are two files of one song. */
#define COPY_APART_MS 500

static gboolean
same_id(
	const gchar *a,
	const gchar *b
){
	return a != NULL && b != NULL && g_ascii_strcasecmp(a, b) == 0;
}

/* Whether the release has recording @id, which the file of @pairs names, and
 * the song may go by it: not when title, number and length name another
 * recording's track. */
static gboolean
recording_holds(
	const AxisMusicReleaseFacts *release,
	const AxisMusicPair         *pairs,
	const gchar                 *id
){
	gboolean has = FALSE;
	gboolean titled = FALSE;
	gboolean other = FALSE;
	guint j;

	for (j = 0; j < release->n_tracks; j++) {
		if (same_id(id, release->tracks[j].recording_id)) {
			has = TRUE;
			titled = titled || pairs[j].title_fits;
		} else {
			other = other || (pairs[j].title_fits && pairs[j].number_fits && pairs[j].length_known &&
				pairs[j].length_fits);
		}
	}
	return has && (titled || !other);
}

/* What the disc and the number of @file say of @track, whose pair is @pair: 1
 * that it is the one, 0 nothing, since the file has neither, -1 that it is
 * another. */
static gint
place_said(
	const AxisMusicFileFacts  *file,
	const AxisMusicTrackFacts *track,
	const AxisMusicPair       *pair
){
	if (file->number > 0)
		return pair->number_fits ? 1 : -1;
	if (file->disc > 0)
		return file->disc == track->medium ? 1 : -1;
	return 0;
}

/* Whether an earlier match has @song as track @j. */
static gboolean
is_earlier(
	const AxisMusicPlaceSong    *song,
	const AxisMusicReleaseFacts *release,
	guint                        j
){
	return song->on == (gint)j || same_id(song->known, release->tracks[j].recording_id);
}

/* Which of the tracks @may the song is, -1 for none, with no look at its
 * length: the only one; else the only one of them that is @exact; else, of
 * those that are, the only one that the file's disc and number name, or, where
 * it has no number, the only one that an earlier match has it as. */
static gint
decide(
	const AxisMusicPlaceSong    *song,
	const AxisMusicPair         *own,
	const AxisMusicReleaseFacts *release,
	const gboolean              *may,
	const gboolean              *exact
){
	gint only[4] = { -1, -1, -1, -1 };
	guint n[4] = { 0, 0, 0, 0 };
	guint j;
	guint k;

	for (j = 0; j < release->n_tracks; j++) {
		const gint said = place_said(&song->file, &release->tracks[j], &own[j]);
		const gboolean is[4] = { may[j], may[j] && exact[j], may[j] && exact[j] && said > 0,
			may[j] && exact[j] && said >= 0 && song->file.number <= 0 && is_earlier(song, release, j) };

		for (k = 0; k < G_N_ELEMENTS(is); k++) {
			if (is[k]) {
				only[k] = (gint)j;
				n[k]++;
			}
		}
	}
	for (k = 0; k < G_N_ELEMENTS(n); k++) {
		if (n[k] == 1)
			return only[k];
	}
	return -1;
}

/* Whether what else is known of @song is against track @at, which its title
 * names, and names another one, *@other (else -1): the file's disc and number do,
 * and are not those of @at; or an earlier match does, unless the number is that of
 * @at and not of the other.  A title often lacks the note that tells two versions
 * apart, or has a harmless one instead, so that it does not count against a track
 * of the exact title, or of all of the title and more, notes and credits left out
 * of the file's.  And a title that is only the file's name never counts against
 * either. */
static gboolean
contradicted(
	const AxisMusicPlaceSong    *song,
	const AxisMusicTitleForm    *title,
	const Keys                  *tkeys,
	const AxisMusicReleaseFacts *release,
	const AxisMusicPair         *own,
	gint                         at,
	gint                        *other
){
	const gint said = place_said(&song->file, &release->tracks[at], &own[at]);
	/* (The song's title and that of @at, which may be written otherwise, without
	 * notes and credits.  Recognition's cleaning leaves them out, and only counts
	 * where it left out nothing else.) */
	g_autofree gchar *clean = axis_music_clean_title(song->file.title);
	g_autofree gchar *clean_at = axis_music_clean_title(release->tracks[at].title);
	g_autoptr(AxisMusicTitleForm) own_less = axis_music_title_form_whole(clean);
	g_autoptr(AxisMusicTitleForm) at_less = axis_music_title_form_whole(clean_at);
	const AxisMusicTitleForm *loose[2] = { axis_music_title_forms_alike(own_less, title) ? own_less : title,
		axis_music_title_forms_alike(at_less, tkeys[at].title) ? at_less : tkeys[at].title };
	guint j;
	guint k;

	*other = -1;
	if (title == NULL)
		return FALSE;
	for (j = 0; j < release->n_tracks && *other < 0; j++) {
		const AxisMusicTitleForm *theirs = tkeys[j].title;
		const gint here = place_said(&song->file, &release->tracks[j], &own[j]);
		gboolean names;

		if (!(said < 0 && here > 0) && (!is_earlier(song, release, j) || is_earlier(song, release, (guint)at) ||
		    (said > 0 && here < 0)))
			continue;
		names = song->untagged || axis_music_title_forms_exact(title, theirs);
		for (k = 0; k < G_N_ELEMENTS(loose) && !names; k++)
			names = axis_music_title_forms_more(loose[k], theirs) && (axis_music_title_forms_same(loose[k], theirs) ||
				other_version(loose[k], theirs));
		names = names || axis_music_title_forms_more_bare(title, theirs) || axis_music_title_forms_more_bare(tkeys[at].title, theirs);
		if (names)
			*other = (gint)j;
	}
	return *other >= 0 || (song->untagged && said < 0);
}

/* The track that a song is by what is known of it alone, and how sure: 0 by
 * its file's recording id, 1 by the exact title, 2 by a title that a note or a
 * credit tells from the track's, 3 by an earlier match.  Of one on none since
 * its title names @titled and what else is known @against: both. */
#define RANKS 4

typedef struct
{
	gint              track;
	guint             rank;
	AxisMusicPlacedBy by;
	gint              titled;
	gint              against;
} Aim;

/* The song's @aim, from its pairs with each track (@own).  Where a track has
 * its exact title, a title that is only alike is not that track's
 * (AxisMusicPair.title_fits). */
static void
aim_of(
	const AxisMusicPlaceSong    *song,
	const AxisMusicTitleForm    *title,
	const Keys                  *tkeys,
	const AxisMusicReleaseFacts *release,
	AxisMusicPair               *own,
	Aim                         *aim
){
	const guint n_tracks = release->n_tracks;
	g_autofree gboolean *may = g_new0(gboolean, n_tracks);
	g_autofree gboolean *exact = g_new0(gboolean, n_tracks);
	const AxisMusicPair *pair;
	gboolean any = FALSE;
	gint at;
	gint other;
	guint n = 0;
	guint j;

	aim->titled = aim->against = -1;
	aim->track = -1;
	aim->rank = RANKS;
	aim->by = AXIS_MUSIC_PLACED_NOT;
	for (j = 0; j < n_tracks; j++) {
		exact[j] = axis_music_title_forms_exact(title, tkeys[j].title);
		any = any || exact[j];
	}
	for (j = 0; any && j < n_tracks; j++) {
		if (!exact[j]) {
			own[j].title_fits = own[j].title_fits_anchored = FALSE;
			own[j].length_fits_anchored = own[j].length_fits;
		}
	}

	/* The recording that the file names. */
	if (recording_holds(release, own, song->file.recording_id)) {
		for (j = 0; j < n_tracks; j++) {
			may[j] = same_id(song->file.recording_id, release->tracks[j].recording_id);
			n += may[j] ? 1 : 0;
		}
		at = decide(song, own, release, may, title != NULL ? exact : may);
		if (at >= 0 && n > 1 && contradicted(song, title, tkeys, release, own, at, &other)) {
			aim->titled = other >= 0 ? at : -1;
			aim->against = other;
			return;
		}
		if (at >= 0 && (n == 1 || (own[at].length_known && own[at].length_fits_anchored))) {
			aim->track = at;
			aim->rank = 0;
			aim->by = AXIS_MUSIC_PLACED_RECORDING;
		}
		return;
	}

	/* Its title: each track that may be the song by it.  Where none has the
	 * exact title, so may one that has all of it and more, of another version:
	 * the file may lack the note that tells them apart. */
	for (j = 0; title != NULL && j < n_tracks; j++) {
		may[j] = exact[j] || axis_music_title_forms_alike(title, tkeys[j].title) || (!any &&
			axis_music_title_forms_more(title, tkeys[j].title) && other_version(title, tkeys[j].title));
		n += may[j] ? 1 : 0;
	}
	if (n > 0) {
		at = decide(song, own, release, may, exact);
		if (at < 0 || !own[at].title_fits)
			return;
		if (contradicted(song, title, tkeys, release, own, at, &other)) {
			aim->titled = other >= 0 ? at : -1;
			aim->against = other;
			return;
		}
		if (own[at].length_known && own[at].length_fits_anchored) {
			aim->track = at;
			aim->rank = exact[at] ? 1 : 2;
			aim->by = AXIS_MUSIC_PLACED_TITLE;
		} else if (!own[at].length_known && is_earlier(song, release, (guint)at) &&
		           place_said(&song->file, &release->tracks[at], &own[at]) >= 0) {
			aim->track = at;
			aim->rank = 3;
			aim->by = same_id(song->known, release->tracks[at].recording_id) ? AXIS_MUSIC_PLACED_EARLIER :
				AXIS_MUSIC_PLACED_STAYS;
		}
		return;
	}

	/* No title in its tags, and a name that is no track's: an earlier match,
	 * where nothing that the file says is against it. */
	if (title != NULL && !song->untagged)
		return;
	for (j = 0; j < n_tracks; j++)
		may[j] = is_earlier(song, release, j);
	at = decide(song, own, release, may, may);
	if (at < 0)
		return;
	pair = &own[at];
	if (place_said(&song->file, &release->tracks[at], pair) < 0 || (pair->length_known && !pair->length_fits) ||
	    other_version(title, tkeys[at].title))
		return;
	aim->by = same_id(song->known, release->tracks[at].recording_id) ? AXIS_MUSIC_PLACED_EARLIER : AXIS_MUSIC_PLACED_STAYS;
	/* (By nothing but where it is, only with a name close to the track's.) */
	if (aim->by == AXIS_MUSIC_PLACED_STAYS && title != NULL && !pair->title_fits_anchored)
		return;
	aim->track = at;
	aim->rank = 3;
}

/* Whether two songs that are of one track by the same evidence are two files of
 * one song: they say the same title, about the same length, and nothing else
 * that tells them apart. */
static gboolean
one_song(
	const AxisMusicPlaceSong *a,
	const AxisMusicTitleForm *title_a,
	const AxisMusicPlaceSong *b,
	const AxisMusicTitleForm *title_b
){
	const AxisMusicFileFacts *x = &a->file;
	const AxisMusicFileFacts *y = &b->file;

	return axis_music_title_forms_exact(title_a, title_b) && x->length_ms >= 0 && y->length_ms >= 0 &&
		ABS(x->length_ms - y->length_ms) <= COPY_APART_MS &&
		(x->recording_id == NULL || y->recording_id == NULL || same_id(x->recording_id, y->recording_id)) &&
		(x->number <= 0 || y->number <= 0 || x->number == y->number) &&
		(x->disc <= 0 || y->disc <= 0 || x->disc == y->disc);
}

/* Which song has track @j, of those whose aim it is by @rank: the only one, or
 * the only one that has its number too, or one of the files of one song; -1 for
 * none, *@tie when that is because nothing tells several songs apart. */
static gint
holder_of(
	const AxisMusicPlaceSong *songs,
	const Keys               *skeys,
	const AxisMusicPair      *pairs,
	guint                     n_songs,
	guint                     n_tracks,
	const Aim                *aims,
	guint                     j,
	guint                     rank,
	gboolean                 *tie
){
	gboolean numbered = FALSE;
	gint best = -1;
	guint i;

#define OF_TRACK(i) (aims[i].track == (gint)j && aims[i].rank == rank)
#define PAIR(i) (&pairs[(gsize)(i) * n_tracks + j])
	for (i = 0; i < n_songs; i++)
		numbered = numbered || (OF_TRACK(i) && PAIR(i)->number_fits);
	/* (Of the files of one song: the one that has its title, then the one that
	 * is there already, then the nearest in length.) */
	for (i = 0; i < n_songs; i++) {
		const AxisMusicPair *x = PAIR(i);
		const AxisMusicPair *y = best >= 0 ? PAIR(best) : NULL;
		const gboolean there = songs[i].on == (gint)j;

		if (!OF_TRACK(i) || x->number_fits != numbered)
			continue;
		if (y == NULL || (x->title_fits != y->title_fits ? x->title_fits : there != (songs[best].on == (gint)j) ? there :
		    ABS(x->longer_ms) < ABS(y->longer_ms)))
			best = (gint)i;
	}
	*tie = FALSE;
	for (i = 0; best >= 0 && rank > 0 && i < n_songs; i++) {
		if (OF_TRACK(i) && PAIR(i)->number_fits == numbered && i != (guint)best &&
		    !one_song(&songs[i], skeys[i].title, &songs[best], skeys[best].title))
			*tie = TRUE;
	}
#undef OF_TRACK
#undef PAIR
	return *tie ? -1 : best;
}

/* axis_music_place_songs(), or with @alone axis_music_place_each(). */
static gboolean
place(
	const AxisMusicPlaceSong    *songs,
	guint                        n_songs,
	const AxisMusicReleaseFacts *release,
	gboolean                     alone,
	AxisMusicPlace              *places
){
	const guint n_tracks = release->n_tracks;
	g_autofree Keys *skeys = NULL;
	g_autofree Keys *tkeys = NULL;
	g_autofree AxisMusicPair *pairs = NULL;
	g_autofree Aim *aims = NULL;
	guint rank;
	guint i;
	guint j;

	if (n_songs == 0 || n_tracks == 0 || n_songs > AXIS_MUSIC_ASSIGN_MAX_FILES || n_tracks > AXIS_MUSIC_ASSIGN_MAX_TRACKS)
		return FALSE;
	skeys = g_new0(Keys, n_songs);
	tkeys = g_new0(Keys, n_tracks);
	pairs = g_new0(AxisMusicPair, (gsize)n_songs * n_tracks);
	aims = g_new0(Aim, n_songs);
	/* (The whole titles: recognition's cleaning drops what tells a take from
	 * another.) */
	for (j = 0; j < n_tracks; j++)
		tkeys[j].title = axis_music_title_form_track(release->tracks[j].title, release->tracks[j].artist);
	for (i = 0; i < n_songs; i++) {
		AxisMusicPair *own = &pairs[(gsize)i * n_tracks];

		skeys[i].title = axis_music_title_form_whole(songs[i].file.title);
		for (j = 0; j < n_tracks; j++)
			(void)pair_distance(&songs[i].file, &skeys[i], &release->tracks[j], &tkeys[j], AXIS_MUSIC_GRACE_MS, NULL,
				&own[j]);
		aim_of(&songs[i], skeys[i].title, tkeys, release, own, &aims[i]);
		memset(&places[i], 0, sizeof(places[i]));
		places[i].track = alone ? aims[i].track : -1;
		places[i].rival = -1;
		places[i].titled = aims[i].titled;
		places[i].against = aims[i].against;
	}

	/* Each track to the song with the best evidence; one that several have
	 * alike to none of them, and to none with less. */
	for (j = 0; !alone && j < n_tracks; j++) {
		gboolean tie = FALSE;
		gint holder = -1;

		for (rank = 0; rank < RANKS && holder < 0 && !tie; rank++)
			holder = holder_of(songs, skeys, pairs, n_songs, n_tracks, aims, j, rank, &tie);
		for (i = 0; holder >= 0 && i < n_songs; i++) {
			if (aims[i].track != (gint)j)
				continue;
			if (i == (guint)holder)
				places[i].track = (gint)j;
			else
				places[i].rival = holder;
		}
	}
	for (i = 0; i < n_songs; i++) {
		const AxisMusicPair *own = &pairs[(gsize)i * n_tracks];

		if (places[i].track >= 0) {
			places[i].by = aims[i].by;
			places[i].pair = own[places[i].track];
			places[i].pair.track = places[i].track;
			continue;
		}
		/* (One that its title keeps off the track of its earlier match.) */
		for (j = 0; places[i].against < 0 && skeys[i].title != NULL && j < n_tracks; j++) {
			if ((songs[i].on >= 0 ? songs[i].on == (gint)j : same_id(songs[i].known, release->tracks[j].recording_id)) &&
			    !own[j].title_fits)
				places[i].against = (gint)j;
		}
	}
	for (i = 0; i < n_songs; i++)
		keys_clear(&skeys[i]);
	for (j = 0; j < n_tracks; j++)
		keys_clear(&tkeys[j]);
	return TRUE;
}

gboolean
axis_music_place_songs(
	const AxisMusicPlaceSong    *songs,
	guint                        n_songs,
	const AxisMusicReleaseFacts *release,
	AxisMusicPlace              *places
){
	return place(songs, n_songs, release, FALSE, places);
}

gboolean
axis_music_place_each(
	const AxisMusicPlaceSong    *songs,
	guint                        n_songs,
	const AxisMusicReleaseFacts *release,
	AxisMusicPlace              *places
){
	return place(songs, n_songs, release, TRUE, places);
}

/* ── Files that are copies of one song (R10) ────────────────────── */

/* The most pairs of files that axis_music_pair_copies() weighs. */
#define COPY_PAIRS 100000

/* What two files have in common when they may be one song: the recording id
 * that both have, else, where neither has one, exact title and artist; %NULL when a
 * file has too little of it. */
static gchar *
copy_key(const AxisMusicFileFacts *file)
{
	g_autoptr(AxisMusicTitleForm) form = NULL;
	g_autofree gchar *artist = NULL;
	const gchar *title;

	if (file->recording_id != NULL) {
		g_autofree gchar *id = g_ascii_strdown(file->recording_id, -1);

		return g_strconcat("id\x1f", id, NULL);
	}
	if (file->title == NULL || file->artist == NULL || file->length_ms <= 0)
		return NULL;
	form = axis_music_title_form_whole(file->title);
	title = axis_music_title_form_key(form);
	artist = axis_music_artist_key(file->artist);
	return title != NULL && artist != NULL && artist[0] != '\0' ? g_strconcat("title\x1f", title, "\x1f", artist, NULL) :
		NULL;
}

/* How far apart the lengths of two files of one key are, or -1 when they are
 * no copies by them. */
static gint64
copy_apart(
	const AxisMusicFileFacts *a,
	const AxisMusicFileFacts *b
){
	const gint64 apart = a->length_ms > 0 && b->length_ms > 0 ? ABS(a->length_ms - b->length_ms) : 0;

	return a->recording_id != NULL || apart <= AXIS_MUSIC_COPY_LENGTH_MS ? apart : -1;
}

gboolean
axis_music_files_one_song(
	const AxisMusicFileFacts *a,
	const AxisMusicFileFacts *b
){
	g_autofree gchar *key_a = copy_key(a);
	g_autofree gchar *key_b = copy_key(b);

	return key_a != NULL && key_b != NULL && strcmp(key_a, key_b) == 0 && copy_apart(a, b) >= 0;
}

typedef struct
{
	gint64 apart;
	guint  song;
	guint  file;
} CopyPair;

static gint
copy_pair_cmp(
	gconstpointer a,
	gconstpointer b
){
	const CopyPair *x = a;
	const CopyPair *y = b;

	if (x->apart != y->apart)
		return x->apart < y->apart ? -1 : 1;
	if (x->song != y->song)
		return x->song < y->song ? -1 : 1;
	return x->file < y->file ? -1 : x->file > y->file;
}

void
axis_music_pair_copies(
	const AxisMusicFileFacts *songs,
	guint                     n_songs,
	const AxisMusicFileFacts *files,
	guint                     n_files,
	gint                     *song_of
){
	g_autoptr(GHashTable) by_key = g_hash_table_new_full(g_str_hash, g_str_equal, g_free, (GDestroyNotify)g_array_unref);
	g_autoptr(GArray) pairs = g_array_new(FALSE, FALSE, sizeof(CopyPair));
	g_autofree gboolean *used = g_new0(gboolean, MAX(n_songs, 1));
	guint i;
	guint k;

	for (k = 0; k < n_songs; k++) {
		gchar *key = copy_key(&songs[k]);
		GArray *group = key != NULL ? g_hash_table_lookup(by_key, key) : NULL;

		if (key == NULL)
			continue;
		if (group == NULL) {
			group = g_array_new(FALSE, FALSE, sizeof(guint));
			g_hash_table_insert(by_key, key, group);
		} else {
			g_free(key);
		}
		g_array_append_val(group, k);
	}
	for (i = 0; i < n_files; i++) {
		g_autofree gchar *key = copy_key(&files[i]);
		const GArray *group = key != NULL ? g_hash_table_lookup(by_key, key) : NULL;

		song_of[i] = -1;
		for (k = 0; group != NULL && k < group->len && pairs->len < COPY_PAIRS; k++) {
			CopyPair pair = { 0, g_array_index(group, guint, k), i };

			pair.apart = copy_apart(&songs[pair.song], &files[i]);
			if (pair.apart >= 0)
				g_array_append_val(pairs, pair);
		}
	}
	g_array_sort(pairs, copy_pair_cmp);
	for (i = 0; i < pairs->len; i++) {
		const CopyPair *pair = &g_array_index(pairs, CopyPair, i);

		if (used[pair->song] || song_of[pair->file] >= 0)
			continue;
		used[pair->song] = TRUE;
		song_of[pair->file] = (gint)pair->song;
	}
}

/* ── What a file's name says ────────────────────────────────────── */

/* Skips the separators between a number and a title: spaces, ".", "-",
 * "_" and ")". */
static const gchar *
skip_separators(const gchar *p)
{
	while (*p == ' ' || *p == '.' || *p == '-' || *p == '_' || *p == ')')
		p++;
	return p;
}

/* How many digits @p begins with, when they are one to three (a track's
 * number) and no more; else 0. */
static guint
track_digits(const gchar *p)
{
	guint n = 0;

	while (n < 4 && g_ascii_isdigit(p[n]))
		n++;
	return n >= 1 && n <= 3 ? n : 0;
}

/* @p without "<artist> - " at its start when that is @artist. */
static const gchar *
skip_artist(
	const gchar *p,
	const gchar *artist
){
	const gchar *dash;
	g_autofree gchar *head = NULL;

	if (artist == NULL || (dash = strstr(p, " - ")) == NULL || dash == p)
		return p;
	head = g_strndup(p, dash - p);
	return axis_music_artists_same(head, artist) ? dash + 3 : p;
}

/* A disc's number in a folder's name ("CD2", "Disc 2", "disk 02"), or 0. */
gint
axis_music_disc_of_dir(const gchar *dir)
{
	const gchar *last = dir != NULL ? strrchr(dir, '/') : NULL;
	g_autofree gchar *lower = NULL;
	const gchar *p;

	last = last != NULL ? last + 1 : dir;
	if (last == NULL || last[0] == '\0')
		return 0;
	lower = g_ascii_strdown(last, -1);
	p = lower;
	if (g_str_has_prefix(p, "cd"))
		p += 2;
	else if (g_str_has_prefix(p, "disc") || g_str_has_prefix(p, "disk"))
		p += 4;
	else
		return 0;
	while (*p == ' ' || *p == '-' || *p == '_' || *p == '.')
		p++;
	if (!g_ascii_isdigit(*p))
		return 0;
	{
		gint64 n = g_ascii_strtoll(p, NULL, 10);

		return n >= 1 && n <= 99 ? (gint)n : 0;
	}
}

void
axis_music_name_facts(
	const gchar  *name,
	const gchar  *artist,
	gint         *number,
	gint         *disc,
	gchar       **title
){
	g_autofree gchar *base = NULL;
	const gchar *p;
	const gchar *dot;
	gint first = 0;
	guint digits = 0;

	*number = -1;
	*disc = -1;
	*title = NULL;
	if (name == NULL || strlen(name) > NAME_MAX_BYTES || !g_utf8_validate(name, -1, NULL))
		return;
	/* Without its extension (at most five letters or digits). */
	dot = strrchr(name, '.');
	if (dot != NULL && dot != name && strlen(dot + 1) >= 1 && strlen(dot + 1) <= 5) {
		const gchar *e;
		gboolean plain = TRUE;

		for (e = dot + 1; *e != '\0'; e++)
			plain = plain && g_ascii_isalnum(*e);
		if (plain)
			base = g_strndup(name, dot - name);
	}
	if (base == NULL)
		base = g_strdup(name);
	g_strdelimit(base, "_", ' ');
	g_strstrip(base);
	p = skip_artist(base, artist);

	/* "1-03", "1.03": a disc and a number; "03": a number; "A1": a side's,
	 * which is no position, left out. */
	while (g_ascii_isdigit(p[digits]) && digits < 4)
		digits++;
	if (digits > 0 && digits <= 2 && (p[digits] == '-' || p[digits] == '.') && g_ascii_isdigit(p[digits + 1]) &&
	    g_ascii_isdigit(p[digits + 2]) && !g_ascii_isdigit(p[digits + 3])) {
		gint d = (gint)g_ascii_strtoll(p, NULL, 10);
		gint n = (gint)((p[digits + 1] - '0') * 10 + (p[digits + 2] - '0'));

		if (d >= 1 && n >= 1) {
			*disc = d;
			*number = n;
		}
		p += digits + 3;
	} else if (digits > 0 && digits <= 3) {
		first = (gint)g_ascii_strtoll(p, NULL, 10);
		if (first >= 1)
			*number = first;
		p += digits;
	} else if (digits == 0 && p[0] >= 'A' && p[0] <= 'H' && g_ascii_isdigit(p[1]) &&
	           (p[2] == ' ' || p[2] == '.' || p[2] == '-' || (g_ascii_isdigit(p[2]) && (p[3] == ' ' || p[3] == '.')))) {
		p += g_ascii_isdigit(p[2]) ? 3 : 2;
	} else if (g_ascii_strncasecmp(p, "track", 5) == 0 && track_digits(skip_separators(p + 5)) > 0) {
		/* "Track 03", "track03", "Track-3 Example Light": a number, and a
		 * title only when one follows. */
		const gchar *q = skip_separators(p + 5);

		first = (gint)g_ascii_strtoll(q, NULL, 10);
		if (first >= 1)
			*number = first;
		p = q + track_digits(q);
	} else {
		/* No number: the name is the title, an artist before it left out. */
		*title = p[0] != '\0' ? g_strdup(p) : NULL;
		return;
	}
	p = skip_separators(p);
	p = skip_artist(p, artist);
	if (p[0] != '\0') {
		gchar *rest = g_strdup(p);

		g_strstrip(rest);
		if (rest[0] == '\0')
			g_free(rest);
		else
			*title = rest;
	}
}
