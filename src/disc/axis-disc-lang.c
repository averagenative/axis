/*
 * axis-disc-lang.c - the languages a DVD names, as Matroska and pages name
 * them
 * SPDX-License-Identifier: AGPL-3.0-or-later
 *
 * A DVD gives a stream's language as an ISO 639-1 code ("en"); Matroska and
 * ffmpeg write ISO 639-2 ("eng"), the bibliographic form where the two forms
 * differ ("ger", as ffmpeg's DVD reader converts them).  The table is ISO
 * 639-1 whole, with the three codes it withdrew that old discs still carry.
 */

#include "disc/axis-disc.h"

#include <string.h>

typedef struct
{
	const gchar *two;
	const gchar *three;
	const gchar *name;
} Language;

static const Language languages[] = {
	{ "aa", "aar", "Afar" }, { "ab", "abk", "Abkhazian" }, { "ae", "ave", "Avestan" },
	{ "af", "afr", "Afrikaans" }, { "ak", "aka", "Akan" }, { "am", "amh", "Amharic" },
	{ "an", "arg", "Aragonese" }, { "ar", "ara", "Arabic" }, { "as", "asm", "Assamese" },
	{ "av", "ava", "Avaric" }, { "ay", "aym", "Aymara" }, { "az", "aze", "Azerbaijani" },
	{ "ba", "bak", "Bashkir" }, { "be", "bel", "Belarusian" }, { "bg", "bul", "Bulgarian" },
	{ "bh", "bih", "Bihari" }, { "bi", "bis", "Bislama" }, { "bm", "bam", "Bambara" },
	{ "bn", "ben", "Bengali" }, { "bo", "tib", "Tibetan" }, { "br", "bre", "Breton" },
	{ "bs", "bos", "Bosnian" }, { "ca", "cat", "Catalan" }, { "ce", "che", "Chechen" },
	{ "ch", "cha", "Chamorro" }, { "co", "cos", "Corsican" }, { "cr", "cre", "Cree" },
	{ "cs", "cze", "Czech" }, { "cu", "chu", "Church Slavic" }, { "cv", "chv", "Chuvash" },
	{ "cy", "wel", "Welsh" }, { "da", "dan", "Danish" }, { "de", "ger", "German" },
	{ "dv", "div", "Divehi" }, { "dz", "dzo", "Dzongkha" }, { "ee", "ewe", "Ewe" },
	{ "el", "gre", "Greek" }, { "en", "eng", "English" }, { "eo", "epo", "Esperanto" },
	{ "es", "spa", "Spanish" }, { "et", "est", "Estonian" }, { "eu", "baq", "Basque" },
	{ "fa", "per", "Persian" }, { "ff", "ful", "Fulah" }, { "fi", "fin", "Finnish" },
	{ "fj", "fij", "Fijian" }, { "fo", "fao", "Faroese" }, { "fr", "fre", "French" },
	{ "fy", "fry", "Western Frisian" }, { "ga", "gle", "Irish" }, { "gd", "gla", "Scottish Gaelic" },
	{ "gl", "glg", "Galician" }, { "gn", "grn", "Guarani" }, { "gu", "guj", "Gujarati" },
	{ "gv", "glv", "Manx" }, { "ha", "hau", "Hausa" }, { "he", "heb", "Hebrew" },
	{ "hi", "hin", "Hindi" }, { "ho", "hmo", "Hiri Motu" }, { "hr", "hrv", "Croatian" },
	{ "ht", "hat", "Haitian" }, { "hu", "hun", "Hungarian" }, { "hy", "arm", "Armenian" },
	{ "hz", "her", "Herero" }, { "ia", "ina", "Interlingua" }, { "id", "ind", "Indonesian" },
	{ "ie", "ile", "Interlingue" }, { "ig", "ibo", "Igbo" }, { "ii", "iii", "Sichuan Yi" },
	{ "ik", "ipk", "Inupiaq" }, { "io", "ido", "Ido" }, { "is", "ice", "Icelandic" },
	{ "it", "ita", "Italian" }, { "iu", "iku", "Inuktitut" }, { "ja", "jpn", "Japanese" },
	{ "jv", "jav", "Javanese" }, { "ka", "geo", "Georgian" }, { "kg", "kon", "Kongo" },
	{ "ki", "kik", "Kikuyu" }, { "kj", "kua", "Kuanyama" }, { "kk", "kaz", "Kazakh" },
	{ "kl", "kal", "Kalaallisut" }, { "km", "khm", "Khmer" }, { "kn", "kan", "Kannada" },
	{ "ko", "kor", "Korean" }, { "kr", "kau", "Kanuri" }, { "ks", "kas", "Kashmiri" },
	{ "ku", "kur", "Kurdish" }, { "kv", "kom", "Komi" }, { "kw", "cor", "Cornish" },
	{ "ky", "kir", "Kirghiz" }, { "la", "lat", "Latin" }, { "lb", "ltz", "Luxembourgish" },
	{ "lg", "lug", "Ganda" }, { "li", "lim", "Limburgish" }, { "ln", "lin", "Lingala" },
	{ "lo", "lao", "Lao" }, { "lt", "lit", "Lithuanian" }, { "lu", "lub", "Luba-Katanga" },
	{ "lv", "lav", "Latvian" }, { "mg", "mlg", "Malagasy" }, { "mh", "mah", "Marshallese" },
	{ "mi", "mao", "Maori" }, { "mk", "mac", "Macedonian" }, { "ml", "mal", "Malayalam" },
	{ "mn", "mon", "Mongolian" }, { "mr", "mar", "Marathi" }, { "ms", "may", "Malay" },
	{ "mt", "mlt", "Maltese" }, { "my", "bur", "Burmese" }, { "na", "nau", "Nauru" },
	{ "nb", "nob", "Norwegian Bokmal" }, { "nd", "nde", "North Ndebele" }, { "ne", "nep", "Nepali" },
	{ "ng", "ndo", "Ndonga" }, { "nl", "dut", "Dutch" }, { "nn", "nno", "Norwegian Nynorsk" },
	{ "no", "nor", "Norwegian" }, { "nr", "nbl", "South Ndebele" }, { "nv", "nav", "Navajo" },
	{ "ny", "nya", "Chichewa" }, { "oc", "oci", "Occitan" }, { "oj", "oji", "Ojibwa" },
	{ "om", "orm", "Oromo" }, { "or", "ori", "Oriya" }, { "os", "oss", "Ossetian" },
	{ "pa", "pan", "Punjabi" }, { "pi", "pli", "Pali" }, { "pl", "pol", "Polish" },
	{ "ps", "pus", "Pashto" }, { "pt", "por", "Portuguese" }, { "qu", "que", "Quechua" },
	{ "rm", "roh", "Romansh" }, { "rn", "run", "Rundi" }, { "ro", "rum", "Romanian" },
	{ "ru", "rus", "Russian" }, { "rw", "kin", "Kinyarwanda" }, { "sa", "san", "Sanskrit" },
	{ "sc", "srd", "Sardinian" }, { "sd", "snd", "Sindhi" }, { "se", "sme", "Northern Sami" },
	{ "sg", "sag", "Sango" }, { "si", "sin", "Sinhala" }, { "sk", "slo", "Slovak" },
	{ "sl", "slv", "Slovenian" }, { "sm", "smo", "Samoan" }, { "sn", "sna", "Shona" },
	{ "so", "som", "Somali" }, { "sq", "alb", "Albanian" }, { "sr", "srp", "Serbian" },
	{ "ss", "ssw", "Swati" }, { "st", "sot", "Southern Sotho" }, { "su", "sun", "Sundanese" },
	{ "sv", "swe", "Swedish" }, { "sw", "swa", "Swahili" }, { "ta", "tam", "Tamil" },
	{ "te", "tel", "Telugu" }, { "tg", "tgk", "Tajik" }, { "th", "tha", "Thai" },
	{ "ti", "tir", "Tigrinya" }, { "tk", "tuk", "Turkmen" }, { "tl", "tgl", "Tagalog" },
	{ "tn", "tsn", "Tswana" }, { "to", "ton", "Tonga" }, { "tr", "tur", "Turkish" },
	{ "ts", "tso", "Tsonga" }, { "tt", "tat", "Tatar" }, { "tw", "twi", "Twi" },
	{ "ty", "tah", "Tahitian" }, { "ug", "uig", "Uighur" }, { "uk", "ukr", "Ukrainian" },
	{ "ur", "urd", "Urdu" }, { "uz", "uzb", "Uzbek" }, { "ve", "ven", "Venda" },
	{ "vi", "vie", "Vietnamese" }, { "vo", "vol", "Volapuk" }, { "wa", "wln", "Walloon" },
	{ "wo", "wol", "Wolof" }, { "xh", "xho", "Xhosa" }, { "yi", "yid", "Yiddish" },
	{ "yo", "yor", "Yoruba" }, { "za", "zha", "Zhuang" }, { "zh", "chi", "Chinese" },
	{ "zu", "zul", "Zulu" },
	/* Withdrawn from ISO 639-1, still on discs. */
	{ "iw", "heb", "Hebrew" }, { "ji", "yid", "Yiddish" }, { "in", "ind", "Indonesian" }
};

/* The bibliographic and terminological forms where they differ. */
static const gchar *const twins[][2] = {
	{ "alb", "sqi" }, { "arm", "hye" }, { "baq", "eus" }, { "bur", "mya" }, { "chi", "zho" },
	{ "cze", "ces" }, { "dut", "nld" }, { "fre", "fra" }, { "geo", "kat" }, { "ger", "deu" },
	{ "gre", "ell" }, { "ice", "isl" }, { "mac", "mkd" }, { "mao", "mri" }, { "may", "msa" },
	{ "per", "fas" }, { "rum", "ron" }, { "slo", "slk" }, { "tib", "bod" }, { "wel", "cym" }
};

const gchar *
axis_disc_language_code(const gchar *two)
{
	guint i;

	if (two == NULL || strlen(two) != 2)
		return NULL;
	for (i = 0; i < G_N_ELEMENTS(languages); i++) {
		if (g_ascii_strcasecmp(languages[i].two, two) == 0)
			return languages[i].three;
	}
	return NULL;
}

/* The bibliographic form of a three-letter code. */
static const gchar *
bibliographic(const gchar *code)
{
	guint i;

	for (i = 0; i < G_N_ELEMENTS(twins); i++) {
		if (g_ascii_strcasecmp(twins[i][1], code) == 0)
			return twins[i][0];
	}
	return code;
}

const gchar *
axis_disc_language_name(const gchar *code)
{
	gsize length = code != NULL ? strlen(code) : 0;
	guint i;

	if (length == 2) {
		for (i = 0; i < G_N_ELEMENTS(languages); i++) {
			if (g_ascii_strcasecmp(languages[i].two, code) == 0)
				return languages[i].name;
		}
	} else if (length == 3) {
		const gchar *b = bibliographic(code);

		for (i = 0; i < G_N_ELEMENTS(languages); i++) {
			if (g_ascii_strcasecmp(languages[i].three, b) == 0)
				return languages[i].name;
		}
	}
	return NULL;
}

static gboolean
none(const gchar *code)
{
	return code == NULL || code[0] == '\0' || g_ascii_strcasecmp(code, "und") == 0;
}

gboolean
axis_disc_language_same(
	const gchar *a,
	const gchar *b
){
	if (none(a) || none(b))
		return none(a) && none(b);
	return g_ascii_strcasecmp(bibliographic(a), bibliographic(b)) == 0;
}

const gchar *
axis_disc_language_two(const gchar *code)
{
	gsize length = code != NULL ? strlen(code) : 0;
	guint i;

	if (length == 2) {
		for (i = 0; i < G_N_ELEMENTS(languages); i++) {
			if (g_ascii_strcasecmp(languages[i].two, code) == 0)
				return languages[i].two;
		}
	} else if (length == 3) {
		const gchar *b = bibliographic(code);

		for (i = 0; i < G_N_ELEMENTS(languages); i++) {
			if (g_ascii_strcasecmp(languages[i].three, b) == 0)
				return languages[i].two;
		}
	}
	return NULL;
}

const gchar *
axis_disc_language_terminological(const gchar *two)
{
	const gchar *three = axis_disc_language_code(two);
	guint i;

	if (three == NULL)
		return NULL;
	for (i = 0; i < G_N_ELEMENTS(twins); i++) {
		if (strcmp(twins[i][0], three) == 0)
			return twins[i][1];
	}
	return three;
}

const gchar *const *
axis_disc_language_codes(void)
{
	static gsize once = 0;
	static const gchar *codes[G_N_ELEMENTS(languages) + 1];

	if (g_once_init_enter(&once)) {
		guint n = 0;
		guint i;
		guint j;

		for (i = 0; i < G_N_ELEMENTS(languages); i++) {
			gboolean again = FALSE;

			/* A withdrawn code shares its three-letter form with the
			 * code that replaced it, which comes first. */
			for (j = 0; j < i && !again; j++)
				again = strcmp(languages[j].three, languages[i].three) == 0;
			if (!again)
				codes[n++] = languages[i].two;
		}
		codes[n] = NULL;
		g_once_init_leave(&once, 1);
	}
	return codes;
}
