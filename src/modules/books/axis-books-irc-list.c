/*
 * axis-books-irc-list.c - the list that an IRC search bot answers with, and
 * whether an offer is the one that was asked for (see axis-books-irc-list.h)
 * SPDX-License-Identifier: AGPL-3.0-or-later
 */

#include "modules/books/axis-books-irc-list.h"

#include <string.h>

#include "import/axis-book-file.h"
#include "import/axis-book-zip.h"
#include "indexer/axis-indexer-model.h"

#define INFO_MARK    "::INFO::"
#define HASH_MARK    "::HASH::"
#define RESULTS_MARK "_results_for"

/* An identifier of the kind that forms 3 and 4 have, and of form 5's. */
#define HEX_ID_MIN 8
#define HEX_ID_MAX 40
#define LONG_ID    22

/* A part of a text: nothing of it is copied. */
typedef struct
{
	const gchar *at;
	gsize        length;
} Part;

gchar *
axis_books_irc_key(
	const gchar *text,
	gssize       length
){
	gsize n = text == NULL ? 0 : length >= 0 ? (gsize)length : strlen(text);
	GString *key = g_string_new(NULL);
	gsize i;

	for (i = 0; i < n; i++) {
		if (g_ascii_isalnum(text[i]))
			g_string_append_c(key, g_ascii_tolower(text[i]));
	}
	return g_string_free(key, FALSE);
}

/* ── A line ─────────────────────────────────────────────────────── */

static Part
trim(Part part)
{
	while (part.length > 0 && part.at[0] == ' ') {
		part.at++;
		part.length--;
	}
	while (part.length > 0 && part.at[part.length - 1] == ' ')
		part.length--;
	return part;
}

/* What follows the first @n bytes of @part. */
static Part
after(
	Part  part,
	gsize n
){
	part.at += n;
	part.length -= n;
	return part;
}

/* How many hexadecimal digits @part begins with. */
static gsize
hex_run(Part part)
{
	gsize n = 0;

	while (n < part.length && g_ascii_isxdigit(part.at[n]))
		n++;
	return n;
}

static gsize
digit_run(Part part)
{
	gsize n = 0;

	while (n < part.length && g_ascii_isdigit(part.at[n]))
		n++;
	return n;
}

/* "1.3MB", "302.09 KB", "4M": how many bytes, or 0 when @part is anything
 * else than a number and a unit, or is less than a byte. */
static gint64
read_size(Part part)
{
	static const struct
	{
		const gchar *name;
		gint64       bytes;
	} units[] = {
		{ "B", 1 }, { "KB", 1024 }, { "MB", 1024 * 1024 }, { "GB", 1024 * 1024 * 1024 },
		{ "K", 1024 }, { "M", 1024 * 1024 }, { "G", 1024 * 1024 * 1024 }
	};
	gint64 whole = 0;
	gint64 fraction = 0;
	gint64 scale = 1;
	gsize n;
	gsize i;

	part = trim(part);
	n = digit_run(part);
	if (n == 0 || n > 9)
		return 0;
	for (i = 0; i < n; i++)
		whole = whole * 10 + (part.at[i] - '0');
	part = after(part, n);
	if (part.length > 0 && part.at[0] == '.') {
		part = after(part, 1);
		n = digit_run(part);
		if (n == 0 || n > 6)
			return 0;
		for (i = 0; i < n; i++) {
			fraction = fraction * 10 + (part.at[i] - '0');
			scale *= 10;
		}
		part = after(part, n);
	}
	if (part.length > 0 && part.at[0] == ' ')
		part = after(part, 1);
	for (i = 0; i < G_N_ELEMENTS(units); i++) {
		if (part.length == strlen(units[i].name) && memcmp(part.at, units[i].name, part.length) == 0)
			return whole * units[i].bytes + fraction * units[i].bytes / scale;
	}
	return 0;
}

/* The line's end: takes "::INFO:: size" and "::HASH:: digits" off @part.
 * %FALSE when the end is anything else, since it would be sent. */
static gboolean
read_end(
	Part   *part,
	gint64 *size
){
	const gchar *info = g_strstr_len(part->at, (gssize)part->length, INFO_MARK);
	const gchar *hash;
	Part end;

	*size = 0;
	if (info == NULL)
		return g_strstr_len(part->at, (gssize)part->length, HASH_MARK) == NULL;
	end = after(*part, (gsize)(info - part->at) + strlen(INFO_MARK));
	part->length = (gsize)(info - part->at);
	if (g_strstr_len(part->at, (gssize)part->length, HASH_MARK) != NULL)
		return FALSE;
	hash = g_strstr_len(end.at, (gssize)end.length, HASH_MARK);
	if (hash != NULL) {
		Part digits = trim(after(end, (gsize)(hash - end.at) + strlen(HASH_MARK)));

		if (digits.length < 8 || digits.length > 64 || hex_run(digits) != digits.length)
			return FALSE;
		end.length = (gsize)(hash - end.at);
	}
	*size = read_size(end);
	*part = trim(*part);
	return *size > 0;
}

/* Whether @part begins with the 22 characters of form 5's identifier and
 * " - ". */
static gboolean
has_long_id(Part part)
{
	gsize i;

	if (part.length < LONG_ID + 3 || memcmp(part.at + LONG_ID, " - ", 3) != 0)
		return FALSE;
	for (i = 0; i < LONG_ID; i++) {
		if (!g_ascii_isalnum(part.at[i]) && strchr("+/_-", part.at[i]) == NULL)
			return FALSE;
	}
	return TRUE;
}

/* Takes an identifier off @part's front; whether it was form 5's. */
static gboolean
cut_id(Part *part)
{
	gsize n = hex_run(*part);

	if (n >= HEX_ID_MIN && n <= HEX_ID_MAX && part->length >= n + 3 && memcmp(part->at + n, " | ", 3) == 0) {
		*part = trim(after(*part, n + 3));
		return FALSE;
	}
	if (part->length > 0 && part->at[0] == '%') {
		n = hex_run(after(*part, 1));
		if (n >= HEX_ID_MIN && n <= HEX_ID_MAX && part->length >= n + 3 && memcmp(part->at + 1 + n, "% ", 2) == 0) {
			*part = trim(after(*part, n + 3));
			return FALSE;
		}
	}
	if (has_long_id(*part)) {
		*part = trim(after(*part, LONG_ID + 3));
		return TRUE;
	}
	return FALSE;
}

/* The format of a file's name by its ending, which is taken off it. */
static AxisBookFormat
cut_ending(Part *name)
{
	AxisBookFormat format = axis_book_file_format_of_name(name->at, name->length);

	if (format == AXIS_BOOK_FORMAT_NONE)
		return format;
	/* (".kepub.epub" is one ending.) */
	if (format == AXIS_BOOK_FORMAT_KEPUB && g_ascii_strncasecmp(name->at + name->length - 5, ".epub", 5) == 0)
		name->length -= 5;
	name->length -= strlen(axis_book_format_name(format)) + 1;
	*name = trim(*name);
	return format;
}

/* The format in the last round brackets, followed by a size or by nothing:
 * both are taken off @name, and a size there is the line's. */
static AxisBookFormat
cut_brackets(
	Part   *name,
	gint64 *size
){
	const gchar *open = g_strrstr_len(name->at, (gssize)name->length, "(");
	AxisBookFormat format = AXIS_BOOK_FORMAT_NONE;
	const gchar *shut;
	g_autofree gchar *word = NULL;
	Part rest;

	if (open == NULL)
		return AXIS_BOOK_FORMAT_NONE;
	rest = after(*name, (gsize)(open - name->at) + 1);
	shut = memchr(rest.at, ')', rest.length);
	if (shut == NULL)
		return AXIS_BOOK_FORMAT_NONE;
	word = g_strndup(rest.at, (gsize)(shut - rest.at));
	rest = trim(after(rest, (gsize)(shut - rest.at) + 1));
	if (!axis_book_format_from_name(word, &format))
		return AXIS_BOOK_FORMAT_NONE;
	if (rest.length > 0) {
		*size = read_size(rest);
		if (*size == 0)
			return AXIS_BOOK_FORMAT_NONE;
	}
	name->length = (gsize)(open - name->at);
	*name = trim(*name);
	return format;
}

/* A file's name cannot hold a colon: "Ledger- A Novel" and "Ledger_ A
 * Novel" are "Ledger: A Novel". */
static gchar *
read_colons(Part name)
{
	gchar *text = g_strndup(name.at, name.length);
	gsize i;

	for (i = 1; i + 1 < name.length; i++) {
		if ((text[i] == '-' || text[i] == '_') && text[i + 1] == ' ' && strchr(" -_:", text[i - 1]) == NULL)
			text[i] = ':';
	}
	return text;
}

/* Whether @line may be kept, and sent as it is. */
static gboolean
plain_line(Part line)
{
	const gchar *p;

	if (line.length == 0 || line.length > AXIS_BOOKS_IRC_LINE_MAX_BYTES || line.at[0] != '!' ||
	    !g_utf8_validate(line.at, (gssize)line.length, NULL))
		return FALSE;
	for (p = line.at; p < line.at + line.length; p = g_utf8_next_char(p)) {
		if (axis_irc_char_hidden(g_utf8_get_char(p)))
			return FALSE;
	}
	return TRUE;
}

AxisBooksIrcFile *
axis_books_irc_file_new(
	const gchar *line,
	gsize        length
){
	g_autoptr(AxisBooksIrcFile) file = NULL;
	const gchar *space;
	Part whole;
	Part bot;
	Part name;

	if (line == NULL)
		return NULL;
	whole.at = line;
	whole.length = length;
	while (whole.length > 0 && g_ascii_isspace(whole.at[whole.length - 1]))
		whole.length--;
	if (!plain_line(whole))
		return NULL;
	space = memchr(whole.at, ' ', whole.length);
	if (space == NULL)
		return NULL;
	bot = after(whole, 1);
	bot.length = (gsize)(space - bot.at);
	if (!axis_irc_nick_valid(bot.at, bot.length))
		return NULL;
	file = g_new0(AxisBooksIrcFile, 1);
	name = trim(after(whole, bot.length + 1));
	if (!read_end(&name, &file->size))
		return NULL;
	file->format = cut_id(&name) ? cut_brackets(&name, &file->size) : cut_ending(&name);
	if (file->format == AXIS_BOOK_FORMAT_NONE)
		return NULL;
	file->key = axis_books_irc_key(name.at, (gssize)name.length);
	if (strlen(file->key) < AXIS_BOOKS_IRC_KEY_MIN)
		return NULL;
	file->name = read_colons(name);
	file->listed = g_strndup(name.at, name.length);
	file->bot = g_strndup(bot.at, bot.length);
	file->line = g_strndup(whole.at, whole.length);
	return g_steal_pointer(&file);
}

void
axis_books_irc_file_free(AxisBooksIrcFile *file)
{
	if (file == NULL)
		return;
	g_free(file->bot);
	g_free(file->line);
	g_free(file->name);
	g_free(file->listed);
	g_free(file->key);
	g_free(file);
}

/* ── A list ─────────────────────────────────────────────────────── */

void
axis_books_irc_list_clear(AxisBooksIrcList *list)
{
	g_clear_pointer(&list->lines, g_free);
	memset(list, 0, sizeof(*list));
}

/* The next line of @text, without its line feed, and @text moved past it. */
static gboolean
next_line(
	Part *text,
	Part *line
){
	const gchar *end;

	if (text->length == 0)
		return FALSE;
	end = memchr(text->at, '\n', text->length);
	*line = *text;
	if (end != NULL)
		line->length = (gsize)(end - text->at);
	*text = after(*text, line->length + (end != NULL ? 1 : 0));
	return TRUE;
}

static void
keep_lines(
	AxisBooksIrcList *list,
	Part              text
){
	GString *kept = g_string_new(NULL);
	gboolean full = FALSE;
	Part line;

	while (list->n_lines < AXIS_BOOKS_IRC_LIST_MAX_LINES && next_line(&text, &line)) {
		g_autoptr(AxisBooksIrcFile) file = NULL;

		list->n_lines++;
		if (full)
			continue;
		file = axis_books_irc_file_new(line.at, line.length);
		if (file == NULL)
			continue;
		if (list->n_kept == AXIS_BOOKS_IRC_LIST_MAX_KEPT ||
		    kept->len + strlen(file->line) + 1 > AXIS_BOOKS_IRC_LIST_MAX_STORED) {
			full = TRUE;	/* The first are kept; the rest is counted. */
			continue;
		}
		g_string_append_printf(kept, "%s\n", file->line);
		list->n_kept++;
	}
	list->more = text.length > 0;
	list->lines = g_string_free(kept, list->n_kept == 0);
}

/* The text file of a ZIP, or why there is none. */
static const gchar *
read_zip(
	const guint8  *bytes,
	gsize          length,
	gchar        **text,
	gsize         *text_length
){
	g_auto(AxisBookZip) zip = { NULL, NULL };
	AxisBookMemorySource src;
	const gchar *why = NULL;	/* (its words are of an EPUB) */
	guint i;

	axis_book_source_init_memory(&src, bytes, length);
	/* The bound goes in: a directory of 10,000 names is not worked through to be refused. */
	if (axis_book_zip_open(&src.source, AXIS_BOOKS_IRC_LIST_MAX_ENTRIES, &zip, &why) != AXIS_BOOK_FILE_OK)
		return g_strcmp0(why, AXIS_BOOK_ZIP_TOO_MANY) == 0 ? "it is a ZIP archive of more than 16 files" :
			"it is a ZIP archive that cannot be read";
	for (i = 0; i < zip.entries->len; i++) {
		const AxisBookZipEntry *entry = g_ptr_array_index(zip.entries, i);
		gsize n = strlen(entry->name);

		if (n < 4 || g_ascii_strcasecmp(entry->name + n - 4, ".txt") != 0)
			continue;
		if (entry->size > AXIS_BOOKS_IRC_LIST_MAX_TEXT)
			return "its text is larger than 16 MiB";
		if (axis_book_zip_read(&src.source, entry, AXIS_BOOKS_IRC_LIST_MAX_TEXT, text, text_length, &why) !=
		    AXIS_BOOK_FILE_OK)
			return "the text in its ZIP archive cannot be read";
		/* (A text that is empty is no answer, in a ZIP as outside one.) */
		if (*text_length == 0)
			return "its text is empty";
		return NULL;
	}
	return "it is a ZIP archive without a text file";
}

gboolean
axis_books_irc_list_read(
	const guint8      *bytes,
	gsize              length,
	AxisBooksIrcList  *list,
	const gchar      **problem
){
	g_autofree gchar *inflated = NULL;
	const gchar *why = NULL;
	Part text;

	memset(list, 0, sizeof(*list));
	text.at = (const gchar *)bytes;
	text.length = length;
	if (bytes == NULL || length == 0)
		why = "it is empty";
	else if (length > AXIS_BOOKS_IRC_LIST_MAX_BYTES)
		why = "it is larger than 4 MiB";
	else if (length > 2 && bytes[0] == 'P' && bytes[1] == 'K' && bytes[2] < 0x20) {
		text.length = 0;
		why = read_zip(bytes, length, &inflated, &text.length);
		text.at = inflated;
	}
	if (problem != NULL)
		*problem = why;
	if (why != NULL)
		return FALSE;
	keep_lines(list, text);
	return TRUE;
}

/* ── Releases ───────────────────────────────────────────────────── */

static void
release_free(AxisBooksIrcRelease *release)
{
	g_free(release->name);
	g_free(release->title);
	g_free(release->authors);
	g_free(release->file_key);
	g_ptr_array_unref(release->files);
	g_free(release);
}

/* The release that @file is the first of. */
static AxisBooksIrcRelease *
release_new(
	const AxisBooksIrcFile *file,
	const gchar            *sum
){
	AxisBooksIrcRelease *release = g_new0(AxisBooksIrcRelease, 1);
	const gchar *format = axis_book_format_name(file->format);
	g_autofree gchar *tail = g_strdup_printf(" (%s) [irc %.8s]", format, sum);
	g_autofree gchar *name = axis_indexer_text_clean(file->name, AXIS_BOOKS_IRC_NAME_MAX_CHARS - (guint)strlen(tail));
	g_autofree gchar *said = NULL;
	g_autoptr(AxisReleaseBook) book = NULL;

	if (name == NULL)
		name = g_strdup(file->key);	/* (never: a key is of letters) */
	said = g_strdup_printf("%s (%s)", name, format);
	book = axis_release_book_parse(said);
	release->name = g_strconcat(name, tail, NULL);
	release->title = axis_indexer_text_clean(book->title, AXIS_BOOKS_IRC_NAME_MAX_CHARS);
	if (release->title == NULL)
		release->title = g_steal_pointer(&name);
	release->authors = axis_indexer_text_clean(book->author, AXIS_BOOKS_IRC_NAME_MAX_CHARS);
	release->file_key = g_strconcat("id:", sum, NULL);
	release->format = file->format;
	release->files = g_ptr_array_new_with_free_func((GDestroyNotify)axis_books_irc_file_free);
	return release;
}

/* Another line of @release: the first of each bot. */
static void
add_file(
	AxisBooksIrcRelease *release,
	AxisBooksIrcFile    *file
){
	guint i;

	for (i = 0; i < release->files->len; i++) {
		const AxisBooksIrcFile *have = g_ptr_array_index(release->files, i);

		if (g_ascii_strcasecmp(have->bot, file->bot) == 0)
			break;
	}
	if (i < release->files->len || i == AXIS_BOOKS_IRC_MAX_BOTS) {
		axis_books_irc_file_free(file);
		return;
	}
	if (release->size == 0)
		release->size = file->size;
	g_ptr_array_add(release->files, file);
}

GPtrArray *
axis_books_irc_releases_new(const gchar *lines)
{
	GPtrArray *releases = g_ptr_array_new_with_free_func((GDestroyNotify)release_free);
	g_autoptr(GHashTable) by_sum = g_hash_table_new_full(g_str_hash, g_str_equal, g_free, NULL);	/* (borrowed) */
	guint n = 0;
	Part text;
	Part line;

	text.at = lines;
	text.length = lines != NULL ? strnlen(lines, AXIS_BOOKS_IRC_LIST_MAX_STORED) : 0;
	while (n++ < AXIS_BOOKS_IRC_LIST_MAX_KEPT && next_line(&text, &line)) {
		AxisBooksIrcFile *file = axis_books_irc_file_new(line.at, line.length);
		AxisBooksIrcRelease *release;
		g_autofree gchar *what = NULL;
		g_autofree gchar *sum = NULL;

		if (file == NULL)
			continue;
		/* (A key has no space: a name and a format are never another's.) */
		what = g_strdup_printf("%s %s", file->key, axis_book_format_name(file->format));
		sum = g_compute_checksum_for_string(G_CHECKSUM_SHA256, what, -1);
		release = g_hash_table_lookup(by_sum, sum);
		if (release == NULL && releases->len == AXIS_BOOKS_IRC_MAX_RELEASES) {
			axis_books_irc_file_free(file);
			continue;
		}
		if (release == NULL) {
			release = release_new(file, sum);
			g_ptr_array_add(releases, release);
			g_hash_table_insert(by_sum, g_steal_pointer(&sum), release);
		}
		add_file(release, file);
	}
	return releases;
}

/* ── Offers ─────────────────────────────────────────────────────── */

AxisBooksIrcOfferVerdict
axis_books_irc_offer_of_file(
	const AxisIrcOffer     *offer,
	const AxisBooksIrcFile *file,
	gint64                  max_bytes
){
	g_autofree gchar *key = NULL;
	Part name;

	name.at = offer->name;
	name.length = strlen(offer->name);
	if (cut_ending(&name) != file->format)
		return AXIS_BOOKS_IRC_OFFER_OTHER;
	key = axis_books_irc_key(name.at, (gssize)name.length);
	if (strcmp(key, file->key) != 0)
		return AXIS_BOOKS_IRC_OFFER_OTHER;
	if (offer->state != AXIS_IRC_OFFER_GOOD)
		return AXIS_BOOKS_IRC_OFFER_BAD_OFFER;
	if (offer->size > max_bytes)
		return AXIS_BOOKS_IRC_OFFER_BAD_SIZE;
	/* (Twice a size of 63 bits is one of 64.) */
	if (file->size > 0 && ((guint64)offer->size * 2 < (guint64)file->size ||
	                       (guint64)offer->size > (guint64)file->size * 2))
		return AXIS_BOOKS_IRC_OFFER_BAD_SIZE;
	return AXIS_BOOKS_IRC_OFFER_TAKE;
}

/* Takes @ending off @name, in any case. */
static void
cut_suffix(
	Part        *name,
	const gchar *ending
){
	gsize n = strlen(ending);

	if (name->length >= n && g_ascii_strncasecmp(name->at + name->length - n, ending, n) == 0)
		name->length -= n;
}

AxisBooksIrcOfferVerdict
axis_books_irc_offer_of_list(
	const AxisIrcOffer *offer,
	const gchar        *question_key
){
	const gchar *mark = strstr(offer->name, RESULTS_MARK);
	g_autofree gchar *key = NULL;
	Part rest;

	if (mark == NULL || strlen(question_key) < AXIS_BOOKS_IRC_KEY_MIN)
		return AXIS_BOOKS_IRC_OFFER_OTHER;
	rest.at = mark + strlen(RESULTS_MARK);
	rest.length = strlen(rest.at);
	cut_suffix(&rest, ".zip");
	cut_suffix(&rest, ".txt");
	key = axis_books_irc_key(rest.at, (gssize)rest.length);
	if (strcmp(key, question_key) != 0)
		return AXIS_BOOKS_IRC_OFFER_OTHER;
	if (offer->state != AXIS_IRC_OFFER_GOOD)
		return AXIS_BOOKS_IRC_OFFER_BAD_OFFER;
	return offer->size <= AXIS_BOOKS_IRC_LIST_MAX_BYTES ? AXIS_BOOKS_IRC_OFFER_TAKE : AXIS_BOOKS_IRC_OFFER_BAD_SIZE;
}
