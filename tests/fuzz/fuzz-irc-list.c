/*
 * fuzz-irc-list.c - libFuzzer target for the list of an IRC search bot
 * (modules/books/axis-books-irc-list.h): its ZIP, its lines and the releases
 * they make
 * SPDX-License-Identifier: AGPL-3.0-or-later
 *
 * The input is the list as it was received.  Whatever it is, the code
 * returns without crashing, reading outside it, inflating past its bounds
 * or taking long, and:
 *
 *  - it is a list, or there is a reason, never both;
 *  - at most 20,000 lines are read, 2,000 are kept, in 512 KiB;
 *  - each line kept fits book_irc_request's checks (design.md, section 5b,
 *    "What is stored"): 5 to 350 bytes, "!" in front, UTF-8 without a control
 *    character, a format character or a line or paragraph separator, and a bot of 1 to 30 characters of a nickname; it is one
 *    message that the writer of a line takes for the longest channel; and
 *    its end is nothing, a size, or a size and a hash;
 *  - the lines kept, read again as a list, are kept again, all of them;
 *  - they make at most 500 releases, each with 1 to 8 lines of as many bots,
 *    of the release's own key and format; its name, title and authors fit
 *    their columns, its name ends in the format and the checksum, and its
 *    key is "id:" and 64 digits, no two alike.
 *
 * The longest input is 1 MiB (fuzz-irc-list.options): a ZIP of 10,000 names
 * and its directory fit in it, which the seeds alone (the largest is 26 KB,
 * and libFuzzer takes the largest seed as its longest input) would not.  It
 * cannot find a ZIP of 4 MiB, the largest that is read, and it does not time
 * the names that make a hash collide: the bound of 16 entries is compared
 * before the directory is read, and tests/test-irc.c holds that with a time
 * bound.
 *
 * Seeds (tests/fuzz/corpus/fuzz-irc-list, made by
 * tests/tools/make-irc-seeds.py): every form of line in one text, the
 * same in a ZIP, stored and deflated, ZIPs that break each bound, and the
 * lines that are dropped.
 */

#include <glib.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "irc/axis-irc-line.h"
#include "modules/books/axis-books-irc-list.h"

int
LLVMFuzzerTestOneInput(const uint8_t *data, size_t size);

#define BOUND_US (5 * G_USEC_PER_SEC)

#define FAIL(why) do { fprintf(stderr, "fuzz-irc-list: %s\n", why); abort(); } while (0)

/* The longest channel that the source's settings take. */
#define CHANNEL "#a2345678901234567890123456789012345678901234567890"

static void
check_text(
	const gchar *text,
	glong        max
){
	const gchar *p;

	if (text[0] == '\0' || !g_utf8_validate(text, -1, NULL) || g_utf8_strlen(text, -1) > max)
		FAIL("a text that does not fit its column");
	for (p = text; *p != '\0'; p = g_utf8_next_char(p)) {
		if (axis_irc_char_hidden(g_utf8_get_char(p)))
			FAIL("a text with a character that is not seen");
	}
}

#define FORMAT "(epub|kepub|azw3|azw|mobi|pdf)"
#define SIZE   "[0-9]{1,9}([.][0-9]{1,6})? ?([KMG]?B|[KMG])"

/* The end of a line, looked at another way than the reader does: after the
 * file's name there is no word of a stranger's, only a size and hexadecimal
 * digits. */
static void
check_end(const gchar *line)
{
	static GRegex *whole;
	static GRegex *end;
	const gchar *info = strstr(line, "::INFO::");

	if (whole == NULL) {
		whole = g_regex_new("^![^ ]+ .*([.](?i:" FORMAT ")|[(](?i:" FORMAT ")[)] *(" SIZE ")?) *"
			"(::INFO:: *" SIZE " *(::HASH:: *[0-9a-fA-F]{8,64})?)?$", G_REGEX_DOLLAR_ENDONLY, 0, NULL);
		end = g_regex_new("^ *" SIZE " *(::HASH:: *[0-9a-fA-F]{8,64})?$", G_REGEX_DOLLAR_ENDONLY, 0, NULL);
	}
	if (!g_regex_match(whole, line, 0, NULL) || (info != NULL && !g_regex_match(end, info + 8, 0, NULL)) ||
	    (info == NULL && strstr(line, "::HASH::") != NULL))
		FAIL("a line kept ends in something else than nothing, a size, or a size and a hash");
}

static void
check_file(const AxisBooksIrcFile *file)
{
	const gchar *params[2] = { CHANNEL, NULL };
	g_autofree gchar *message = NULL;
	g_autofree gchar *key = NULL;
	gsize length = strlen(file->line);
	gsize bot = strlen(file->bot);

	check_text(file->line, AXIS_BOOKS_IRC_LINE_MAX_BYTES);
	if (length < 5 || length > AXIS_BOOKS_IRC_LINE_MAX_BYTES || file->line[0] != '!' || file->line[length - 1] == ' ')
		FAIL("a line kept that the request's table would refuse");
	if (!axis_irc_nick_valid(file->bot, bot) || strncmp(file->line + 1, file->bot, bot) != 0 || file->line[bot + 1] != ' ')
		FAIL("a bot that is not the line's");
	message = axis_irc_line_new("PRIVMSG", params, file->line);
	if (message == NULL)
		FAIL("a line kept that cannot be sent");
	check_end(file->line);
	if (file->format == AXIS_BOOK_FORMAT_NONE || file->size < 0 || file->name[0] == '\0' ||
	    !g_utf8_validate(file->name, -1, NULL))
		FAIL("a file without a format or a name");
	key = axis_books_irc_key(file->name, -1);
	if (strcmp(key, file->key) != 0 || strlen(key) < AXIS_BOOKS_IRC_KEY_MIN)
		FAIL("a key that is not the name's");
	g_free(key);
	key = axis_books_irc_key(file->listed, -1);
	if (strcmp(key, file->key) != 0 || !g_utf8_validate(file->listed, -1, NULL) || strstr(file->line, file->listed) == NULL)
		FAIL("a name as listed that is not the line's, or has another key");
}

static void
check_release(const AxisBooksIrcRelease *release)
{
	const AxisBooksIrcFile *first;
	g_autofree gchar *tail = NULL;
	guint i;
	guint j;

	if (release->files->len < 1 || release->files->len > AXIS_BOOKS_IRC_MAX_BOTS)
		FAIL("a release of no bot, or of too many");
	first = g_ptr_array_index(release->files, 0);
	for (i = 0; i < release->files->len; i++) {
		const AxisBooksIrcFile *file = g_ptr_array_index(release->files, i);

		check_file(file);
		if (file->format != release->format || strcmp(file->key, first->key) != 0)
			FAIL("two files are one release");
		for (j = 0; j < i; j++) {
			if (g_ascii_strcasecmp(((const AxisBooksIrcFile *)g_ptr_array_index(release->files, j))->bot, file->bot) == 0)
				FAIL("a bot is in a release twice");
		}
	}
	check_text(release->name, AXIS_BOOKS_IRC_NAME_MAX_CHARS);
	check_text(release->title, AXIS_BOOKS_IRC_NAME_MAX_CHARS);
	if (release->authors != NULL)
		check_text(release->authors, AXIS_BOOKS_IRC_NAME_MAX_CHARS);
	if (!g_str_has_prefix(release->file_key, "id:") || strlen(release->file_key) != 67 ||
	    strspn(release->file_key + 3, "0123456789abcdef") != 64)
		FAIL("a key that the release's table would refuse");
	tail = g_strdup_printf(" (%s) [irc %.8s]", axis_book_format_name(release->format), release->file_key + 3);
	if (!g_str_has_suffix(release->name, tail))
		FAIL("a name without its tail");
}

int
LLVMFuzzerTestOneInput(const uint8_t *data, size_t size)
{
	gint64 start = g_get_monotonic_time();
	g_auto(AxisBooksIrcList) list = { NULL, 0, FALSE, 0 };
	g_auto(AxisBooksIrcList) again = { NULL, 0, FALSE, 0 };
	g_autoptr(GHashTable) keys = g_hash_table_new(g_str_hash, g_str_equal);
	g_autoptr(GPtrArray) releases = NULL;
	const gchar *problem = NULL;
	gboolean ok = axis_books_irc_list_read(data, size, &list, &problem);
	guint n_files = 0;
	guint i;

	if (ok != (problem == NULL))
		FAIL("a list with a reason why it is none, or no list without one");
	if ((list.lines == NULL) != (list.n_kept == 0) || (!ok && (list.lines != NULL || list.n_lines != 0)))
		FAIL("lines that are not counted, or of no list");
	if (list.n_kept > list.n_lines || list.n_lines > AXIS_BOOKS_IRC_LIST_MAX_LINES ||
	    list.n_kept > AXIS_BOOKS_IRC_LIST_MAX_KEPT || (list.more && list.n_lines != AXIS_BOOKS_IRC_LIST_MAX_LINES))
		FAIL("too many lines");
	releases = axis_books_irc_releases_new(list.lines);
	if (releases->len > AXIS_BOOKS_IRC_MAX_RELEASES || (releases->len == 0) != (list.n_kept == 0))
		FAIL("too many releases, or none of the lines kept");
	for (i = 0; i < releases->len; i++) {
		const AxisBooksIrcRelease *release = g_ptr_array_index(releases, i);

		check_release(release);
		n_files += release->files->len;
		if (!g_hash_table_add(keys, release->file_key))
			FAIL("two releases have one key");
	}
	if (n_files > list.n_kept)
		FAIL("more files than lines");
	if (list.lines != NULL) {
		gsize length = strlen(list.lines);

		if (length > AXIS_BOOKS_IRC_LIST_MAX_STORED || list.lines[length - 1] != '\n')
			FAIL("more is kept than there is room for, or half a line");
		if (!axis_books_irc_list_read((const guint8 *)list.lines, length, &again, NULL) ||
		    again.n_lines != list.n_kept || g_strcmp0(again.lines, list.lines) != 0)
			FAIL("the lines kept are not kept again");
	}
	if (g_get_monotonic_time() - start > BOUND_US)
		FAIL("a list that took too long");
	return 0;
}
