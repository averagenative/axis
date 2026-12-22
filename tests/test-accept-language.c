/*
 * test-accept-language.c - the languages a browser asks for, read from its
 * Accept-Language header
 * SPDX-License-Identifier: AGPL-3.0-or-later
 *
 * Spec scenarios (discover-language, discover): The language of the viewer;
 * A header that cannot be used.  Needs no database.
 */

#include <glib.h>
#include <string.h>

#include "core/axis-accept-language.h"

/* The codes of @header as one text, "-" for none. */
static gchar *
parsed(const gchar *header)
{
	g_auto(GStrv) codes = axis_accept_language_parse(header);

	if (codes == NULL)
		return g_strdup("-");
	g_assert_true(axis_accept_language_codes_valid((const gchar *const *)codes));
	return g_strjoinv(" ", codes);
}

#define IS(header, want) \
	G_STMT_START { \
		g_autofree gchar *got_ = parsed(header); \
		g_assert_cmpstr(got_, ==, want); \
	} G_STMT_END

static void
test_usual_headers(void)
{
	/* The region goes, the order stays. */
	IS("en-US,en;q=0.9", "en");
	IS("fr-CH, fr;q=0.9, en;q=0.8, de;q=0.7, *;q=0.5", "fr en de");
	IS("de", "de");
	/* A heavier weight comes first, whatever the order. */
	IS("en;q=0.3,fr;q=0.9,de", "de fr en");
	/* Odd case. */
	IS("EN-us,Fr;Q=0.5", "en fr");
	IS("  en ,\tfr ; q=0.5", "en fr");
	/* A script and a region after the language. */
	IS("zh-Hant-TW,zh;q=0.9", "zh");
	IS("zh-Hant-TW;q=0.9,ja;q=0.5", "zh ja");
	/* Three letters. */
	IS("fil,haw;q=0.1", "fil haw");
	/* Norwegian, as the provider names it. */
	IS("nb-NO,nn;q=0.8,sv;q=0.5", "no sv");
}

static void
test_hostile_headers(void)
{
	g_autoptr(GString) many = g_string_new(NULL);
	g_autoptr(GString) long_one = g_string_new(NULL);
	g_autoptr(GString) wide = g_string_new(NULL);
	guint i;

	IS(NULL, "-");
	IS("", "-");
	IS("*", "-");
	IS("*;q=0.5", "-");
	IS("*,en;q=0.2", "en");
	/* Not acceptable, and not a weight. */
	IS("en;q=0", "-");
	IS("en;q=0.000,fr", "fr");
	IS("en;q=1.5,fr", "fr");
	IS("en;q=abc,fr", "fr");
	IS("en;q=0.1234,fr", "fr");
	IS("en;q=-1,fr", "fr");
	IS("en;level=1,fr", "fr");
	IS("en;q=", "-");
	/* Junk. */
	IS(",,,", "-");
	IS("e", "-");
	IS("english", "-");
	IS("e1", "-");
	IS("12", "-");
	IS("en-", "-");
	IS("-en", "-");
	IS("en--US", "-");
	IS("en-US-aaaaaaaaaaaa", "-");
	IS("i-klingon", "-");
	IS("x-private", "-");
	IS("en_US", "-");
	IS("en US", "-");
	IS("en\"; drop table", "-");
	IS("junk;;;q=1", "-");
	/* A control character, a NUL's neighbour, a byte that is not ASCII. */
	IS("en\nfr", "-");
	IS("en\rfr", "-");
	IS("en\x01,fr", "-");
	IS("en\x7f", "-");
	IS("\xc3\xa9n,fr", "-");
	IS("en,fr\xff", "-");
	/* Many: only five are kept, in order. */
	IS("a1,en,fr,de,es,it,pt,ru,ja,ko,zh", "en fr de es it");
	for (i = 0; i < 2000; i++)
		g_string_append(many, "en,");
	IS(many->str, "-");	/* longer than may be read at all */
	g_string_truncate(many, 0);
	for (i = 0; i < 100; i++)
		g_string_append_printf(many, "x%u,", i);
	g_string_append(many, "en");
	IS(many->str, "-");	/* the hundred and first entry is not looked at */
	g_string_truncate(many, 0);
	for (i = 0; i < 31; i++)
		g_string_append(many, "a1,");
	g_string_append(many, "en");
	IS(many->str, "en");	/* the thirty-second is */
	/* Long. */
	for (i = 0; i < 600; i++)
		g_string_append_c(long_one, 'a');
	IS(long_one->str, "-");
	g_string_assign(long_one, "en,");
	for (i = 0; i < 510; i++)
		g_string_append_c(long_one, ' ');
	IS(long_one->str, "-");	/* 513 bytes */
	/* One long tag among good ones is passed over. */
	g_string_assign(wide, "aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa,fr");
	IS(wide->str, "fr");
	/* Twice. */
	IS("en,EN-gb,en;q=0.1,fr", "en fr");
}

static void
test_codes_valid(void)
{
	const gchar *good[] = { "en", "fil", NULL };
	const gchar *twice[] = { "en", "fr", "en", NULL };
	const gchar *upper[] = { "EN", NULL };
	const gchar *long_code[] = { "engl", NULL };
	const gchar *digit[] = { "e1", NULL };
	const gchar *six[] = { "aa", "bb", "cc", "dd", "ee", "ff", NULL };
	const gchar *five[] = { "aa", "bb", "cc", "dd", "ee", NULL };
	const gchar *none[] = { NULL };

	g_assert_true(axis_accept_language_codes_valid(good));
	g_assert_true(axis_accept_language_codes_valid(five));
	g_assert_false(axis_accept_language_codes_valid(twice));
	g_assert_false(axis_accept_language_codes_valid(upper));
	g_assert_false(axis_accept_language_codes_valid(long_code));
	g_assert_false(axis_accept_language_codes_valid(digit));
	g_assert_false(axis_accept_language_codes_valid(six));
	g_assert_false(axis_accept_language_codes_valid(none));
	g_assert_false(axis_accept_language_codes_valid(NULL));
	g_assert_false(axis_accept_language_code_valid(NULL));
	g_assert_false(axis_accept_language_code_valid("e"));
	g_assert_true(axis_accept_language_code_valid("zh"));
}

int
main(
	int    argc,
	char **argv
){
	g_test_init(&argc, &argv, NULL);
	g_test_add_func("/accept-language/usual", test_usual_headers);
	g_test_add_func("/accept-language/hostile", test_hostile_headers);
	g_test_add_func("/accept-language/codes-valid", test_codes_valid);
	return g_test_run();
}
