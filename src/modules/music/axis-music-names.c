/*
 * axis-music-names.c - the names Axis gives an album's folder and its
 * files, by the naming choice; and what a person's folder says
 * SPDX-License-Identifier: AGPL-3.0-or-later
 *
 * (add-music-module, stage 1c; design.md section 7.)  See
 * axis-music-names.h.
 */

#include "modules/music/axis-music-names.h"

#include <string.h>

#include "modules/music/axis-music-words.h"

/* The longest text read for a part, in bytes: more is cut first, at a
 * character's boundary (a part keeps 180 at most). */
#define TEXT_MAX_BYTES 4096

/* A file's extension: one to five letters and digits, in lower case; %NULL
 * else. */
static gchar *
extension_of(const gchar *extension)
{
	gsize n;
	gsize i;

	if (extension == NULL)
		return NULL;
	n = strlen(extension);
	if (n == 0 || n > 5)
		return NULL;
	for (i = 0; i < n; i++) {
		if (!g_ascii_isalnum(extension[i]))
			return NULL;
	}
	return g_ascii_strdown(extension, -1);
}

/* @text cut to at most @bytes, at a character's boundary. */
static void
cut_to(
	GString *text,
	gsize    bytes
){
	const gchar *end;

	if (text->len <= bytes)
		return;
	end = g_utf8_find_prev_char(text->str, text->str + bytes + 1);
	while (end != NULL && (gsize)(end - text->str) > bytes)
		end = g_utf8_find_prev_char(text->str, end);
	g_string_truncate(text, end != NULL ? (gsize)(end - text->str) : 0);
}

/* Trailing dots and spaces trimmed. */
static void
trim_end(GString *text)
{
	while (text->len > 0 && (text->str[text->len - 1] == ' ' || text->str[text->len - 1] == '.'))
		g_string_truncate(text, text->len - 1);
}

/* Leading dots and spaces trimmed: a name that starts with a dot is hidden
 * from a media server's walk and from most players. */
static void
trim_start(GString *text)
{
	gsize n = 0;

	while (n < text->len && (text->str[n] == ' ' || text->str[n] == '.'))
		n++;
	g_string_erase(text, 0, (gssize)n);
}

/* A name Windows keeps for a device (CON, PRN, AUX, NUL, COM0 to COM9, LPT0
 * to LPT9), in any case, as the part before the first dot: a library shared
 * over SMB cannot hold a file or folder of that name.  "_" goes after it. */
static void
avoid_device(GString *text)
{
	static const gchar *const devices[] = { "CON", "PRN", "AUX", "NUL" };
	const gchar *dot = strchr(text->str, '.');
	gsize base = dot != NULL ? (gsize)(dot - text->str) : text->len;
	gboolean device = FALSE;
	guint i;

	for (i = 0; i < G_N_ELEMENTS(devices) && !device; i++)
		device = base == 3 && g_ascii_strncasecmp(text->str, devices[i], 3) == 0;
	if (!device && base == 4 && (g_ascii_strncasecmp(text->str, "COM", 3) == 0 ||
	    g_ascii_strncasecmp(text->str, "LPT", 3) == 0) && g_ascii_isdigit(text->str[3]))
		device = TRUE;
	if (device)
		g_string_insert_c(text, (gssize)base, '_');
}

gchar *
axis_music_name_safe(
	const gchar *text,
	const gchar *extension
){
	g_autofree gchar *ext = extension_of(extension);
	g_autofree gchar *bounded = NULL;
	g_autofree gchar *composed = NULL;
	GString *out;
	const gchar *p;
	gboolean space = FALSE;
	gboolean dots_only = TRUE;
	gsize room;

	if (text != NULL && g_utf8_validate(text, -1, NULL)) {
		gsize n = strlen(text);

		if (n > TEXT_MAX_BYTES) {
			const gchar *end = g_utf8_find_prev_char(text, text + TEXT_MAX_BYTES + 1);

			n = end != NULL ? (gsize)(end - text) : 0;
		}
		bounded = g_strndup(text, n);
		composed = g_utf8_normalize(bounded, -1, G_NORMALIZE_NFC);
	}
	out = g_string_new(NULL);
	for (p = composed; p != NULL && *p != '\0'; p = g_utf8_next_char(p)) {
		gunichar c = g_utf8_get_char(p);
		GUnicodeType type = g_unichar_type(c);

		/* Bidirectional controls and other format characters (zero width
		 * joiners, marks) are removed. */
		if (type == G_UNICODE_FORMAT || c == 0x2028 || c == 0x2029)
			continue;
		if (c == ':') {
			/* "Act I: The Start" is "Act I - The Start". */
			if (out->len > 0 && !space)
				g_string_append_c(out, ' ');
			g_string_append_c(out, '-');
			space = TRUE;
			continue;
		}
		if (c == '<' || c == '>' || c == '"' || c == '/' || c == '\\' || c == '|' || c == '?' || c == '*' ||
		    type == G_UNICODE_CONTROL || g_unichar_isspace(c)) {
			space = TRUE;
			continue;
		}
		if (space && out->len > 0)
			g_string_append_c(out, ' ');
		space = FALSE;
		g_string_append_unichar(out, c);
	}
	trim_end(out);
	for (p = out->str; *p != '\0' && dots_only; p++)
		dots_only = *p == '.';
	trim_start(out);
	if (out->len == 0 || dots_only)
		g_string_assign(out, AXIS_MUSIC_NAME_UNTITLED);
	avoid_device(out);
	/* The part with its extension fits; the extension is kept whole. */
	room = AXIS_MUSIC_NAME_PART_BYTES - (ext != NULL ? strlen(ext) + 1 : 0);
	if (out->len > room) {
		cut_to(out, room);
		trim_end(out);
		if (out->len == 0)
			g_string_assign(out, AXIS_MUSIC_NAME_UNTITLED);
	}
	if (ext != NULL)
		g_string_append_printf(out, ".%s", ext);
	return g_string_free(out, FALSE);
}

gchar *
axis_music_name_artist(
	const gchar *credit,
	gboolean     various
){
	return axis_music_name_safe(various || credit == NULL ? AXIS_MUSIC_VARIOUS_ARTISTS : credit, NULL);
}

gchar *
axis_music_name_album(
	AxisMusicNaming  naming,
	const gchar     *artist,
	gint             year,
	const gchar     *album
){
	g_autofree gchar *a = axis_music_name_safe(artist, NULL);
	g_autofree gchar *t = axis_music_name_safe(album, NULL);
	g_autofree gchar *joined = NULL;
	gboolean dated = year >= 1 && year <= 9999;

	/* Each part safe first, so that one left with nothing is "Untitled"
	 * and no mark of the choice is trimmed with it. */
	switch (naming) {
	case AXIS_MUSIC_NAMING_ARTIST_YEAR_ALBUM:
		joined = dated ? g_strdup_printf("%s -%04d- %s", a, year, t) : g_strdup_printf("%s - %s", a, t);
		break;
	case AXIS_MUSIC_NAMING_YEAR_ALBUM:
		joined = dated ? g_strdup_printf("%04d - %s", year, t) : g_strdup(t);
		break;
	case AXIS_MUSIC_NAMING_ALBUM:
		joined = g_strdup(t);
		break;
	case AXIS_MUSIC_NAMING_ALBUM_YEAR:
	default:
		joined = dated ? g_strdup_printf("%s (%04d)", t, year) : g_strdup(t);
		break;
	}
	return axis_music_name_safe(joined, NULL);
}

gchar *
axis_music_name_track(
	guint        n_media,
	gint         medium,
	gint         position,
	gint         medium_tracks,
	const gchar *title,
	const gchar *extension
){
	g_autofree gchar *t = axis_music_name_safe(title, NULL);
	g_autofree gchar *name = NULL;
	g_autofree gchar *file = NULL;
	gint number = CLAMP(position, 0, 999);

	name = medium_tracks >= 100 ? g_strdup_printf("%03d - %s", number, t) : g_strdup_printf("%02d - %s", number, t);
	file = axis_music_name_safe(name, extension);
	if (n_media > 1)
		return g_strdup_printf("Disc %d/%s", CLAMP(medium, 1, 999), file);
	return g_steal_pointer(&file);
}

/* ── What a person's folder says ────────────────────────────────── */

/* A year of four digits from 1000 to 2999 standing alone at @p, or 0. */
static gint
year_at(const gchar *p)
{
	if (!g_ascii_isdigit(p[0]) || !g_ascii_isdigit(p[1]) || !g_ascii_isdigit(p[2]) || !g_ascii_isdigit(p[3]) ||
	    g_ascii_isdigit(p[4]) || (p[0] != '1' && p[0] != '2'))
		return 0;
	return (gint)g_ascii_strtoll(p, NULL, 10);
}

static gboolean
trim_char(gchar c)
{
	return c == ' ' || c == '-' || c == '_' || c == '.' || c == ',';
}

static gpointer
bitrate_new(gpointer unused)
{
	return g_regex_new("[(\\[]\\s*\\d{2,4}\\s*kbps\\s*[)\\]]", G_REGEX_CASELESS | G_REGEX_OPTIMIZE, 0, NULL);
}

/* @name without a bitrate in brackets, "(320kbps)"; @name as it is when it
 * has none, or nothing else. */
static gchar *
without_bitrate(const gchar *name)
{
	static GOnce once = G_ONCE_INIT;
	const GRegex *bitrate = g_once(&once, bitrate_new, NULL);
	gchar *out;

	if (!g_regex_match(bitrate, name, 0, NULL))
		return g_strdup(name);
	out = g_regex_replace_literal(bitrate, name, -1, 0, " ", 0, NULL);
	if (out != NULL && g_strstrip(out)[0] != '\0')
		return out;
	g_free(out);
	return g_strdup(name);
}

gchar *
axis_music_name_read_album(
	const gchar *name,
	const gchar *artist,
	gint        *year
){
	gchar *work = without_bitrate(name);
	const gsize n = artist != NULL ? strlen(artist) : 0;
	/* ("(1986) ..." and "[1986] ...": the year in brackets first.) */
	const gboolean bracketed = (work[0] == '(' || work[0] == '[') && year_at(work + 1) > 0 &&
		work[5] == (work[0] == '(' ? ')' : ']');
	gchar *start = work;
	gchar *end;
	gchar *p;

	*year = 0;
	/* The artist's name before it. */
	if (n > 0 && g_ascii_strncasecmp(start, artist, n) == 0 &&
	    (start[n] == ' ' || start[n] == '-' || start[n] == '_')) {
		start += n;
		while (trim_char(*start))
			start++;
	}
	/* A year, at its start or in brackets or dashes anywhere. */
	for (p = start; *p != '\0' && *year == 0; p++) {
		gint y;

		if (p != start && g_ascii_isdigit(p[-1]))
			continue;
		y = year_at(p);
		if (y == 0)
			continue;
		if (p == start || p[-1] == '(' || p[-1] == '[' || p[-1] == '-' || p[-1] == ' ') {
			gchar *after = p + 4;
			gchar *before = p;

			if (p != start && (p[-1] == '(' || p[-1] == '[' || p[-1] == '-'))
				before = p - 1;
			if (*after == ')' || *after == ']' || *after == '-')
				after++;
			/* Only a year that stands apart: at the start, in brackets
			 * or dashes, or at the end. */
			if (before == start || before != p || *after == '\0' || p[4] == '\0') {
				*year = y;
				memmove(before, after, strlen(after) + 1);
			}
		}
	}
	while (trim_char(*start))
		start++;
	/* The artist's name after a year in brackets that is first ("(1986) Bo
	 * Sample - Copperfen Nights"), only with " - " after it: a title may
	 * begin with it ("1986 - Bo Sample-Tide"). */
	if (bracketed && n > 0 && g_ascii_strncasecmp(start, artist, n) == 0 && g_str_has_prefix(start + n, " - ")) {
		gchar *title = start + n;

		while (trim_char(*title))
			title++;
		if (*title != '\0')
			start = title;
	}
	end = start + strlen(start);
	while (end > start && trim_char(end[-1]))
		end--;
	*end = '\0';
	memmove(work, start, strlen(start) + 1);
	return work;
}
