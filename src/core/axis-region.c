/*
 * axis-region.c - Region and language (add-region-rule)
 * SPDX-License-Identifier: AGPL-3.0-or-later
 */

#include "core/axis-region.h"

#include <stdlib.h>
#include <string.h>

#include "disc/axis-disc.h"

/* ── The regions ────────────────────────────────────────────────── */

/*
 * ISO 3166-1 alpha-2, with a short English name in plain ASCII and, where
 * the country has them, the languages that are its own (ISO 639-1), for
 * TMDb's language: "en-US" is asked only of a country English is one of the
 * own languages of.  A country with none listed gets the language alone.
 */
typedef struct
{
	const gchar *code;
	const gchar *name;
	const gchar *languages;
} Region;

static const Region regions[] = {
	{ "AD", "Andorra", "ca" }, { "AE", "United Arab Emirates", "ar" }, { "AF", "Afghanistan", "ps,fa" },
	{ "AG", "Antigua and Barbuda", "en" }, { "AI", "Anguilla", "en" }, { "AL", "Albania", "sq" },
	{ "AM", "Armenia", "hy" }, { "AO", "Angola", "pt" }, { "AQ", "Antarctica", NULL },
	{ "AR", "Argentina", "es" }, { "AS", "American Samoa", "en,sm" }, { "AT", "Austria", "de" },
	{ "AU", "Australia", "en" }, { "AW", "Aruba", "nl" }, { "AX", "Aland Islands", "sv" },
	{ "AZ", "Azerbaijan", "az" }, { "BA", "Bosnia and Herzegovina", "bs,hr,sr" }, { "BB", "Barbados", "en" },
	{ "BD", "Bangladesh", "bn" }, { "BE", "Belgium", "nl,fr,de" }, { "BF", "Burkina Faso", "fr" },
	{ "BG", "Bulgaria", "bg" }, { "BH", "Bahrain", "ar" }, { "BI", "Burundi", "rn,fr" },
	{ "BJ", "Benin", "fr" }, { "BL", "Saint Barthelemy", "fr" }, { "BM", "Bermuda", "en" },
	{ "BN", "Brunei", "ms" }, { "BO", "Bolivia", "es" }, { "BQ", "Bonaire, Sint Eustatius and Saba", "nl" },
	{ "BR", "Brazil", "pt" }, { "BS", "Bahamas", "en" }, { "BT", "Bhutan", "dz" },
	{ "BV", "Bouvet Island", NULL }, { "BW", "Botswana", "en" }, { "BY", "Belarus", "be,ru" },
	{ "BZ", "Belize", "en" }, { "CA", "Canada", "en,fr" }, { "CC", "Cocos (Keeling) Islands", "en" },
	{ "CD", "Congo (Democratic Republic)", "fr" }, { "CF", "Central African Republic", "fr" },
	{ "CG", "Congo", "fr" }, { "CH", "Switzerland", "de,fr,it" }, { "CI", "Cote d'Ivoire", "fr" },
	{ "CK", "Cook Islands", "en" }, { "CL", "Chile", "es" }, { "CM", "Cameroon", "fr,en" },
	{ "CN", "China", "zh" }, { "CO", "Colombia", "es" }, { "CR", "Costa Rica", "es" },
	{ "CU", "Cuba", "es" }, { "CV", "Cabo Verde", "pt" }, { "CW", "Curacao", "nl" },
	{ "CX", "Christmas Island", "en" }, { "CY", "Cyprus", "el,tr" }, { "CZ", "Czechia", "cs" },
	{ "DE", "Germany", "de" }, { "DJ", "Djibouti", "fr,ar" }, { "DK", "Denmark", "da" },
	{ "DM", "Dominica", "en" }, { "DO", "Dominican Republic", "es" }, { "DZ", "Algeria", "ar" },
	{ "EC", "Ecuador", "es" }, { "EE", "Estonia", "et" }, { "EG", "Egypt", "ar" },
	{ "EH", "Western Sahara", "ar" }, { "ER", "Eritrea", "ti" }, { "ES", "Spain", "es,ca,eu,gl" },
	{ "ET", "Ethiopia", "am" }, { "FI", "Finland", "fi,sv" }, { "FJ", "Fiji", "en" },
	{ "FK", "Falkland Islands", "en" }, { "FM", "Micronesia", "en" }, { "FO", "Faroe Islands", "fo" },
	{ "FR", "France", "fr" }, { "GA", "Gabon", "fr" }, { "GB", "United Kingdom", "en" },
	{ "GD", "Grenada", "en" }, { "GE", "Georgia", "ka" }, { "GF", "French Guiana", "fr" },
	{ "GG", "Guernsey", "en" }, { "GH", "Ghana", "en" }, { "GI", "Gibraltar", "en" },
	{ "GL", "Greenland", "kl,da" }, { "GM", "Gambia", "en" }, { "GN", "Guinea", "fr" },
	{ "GP", "Guadeloupe", "fr" }, { "GQ", "Equatorial Guinea", "es,fr" }, { "GR", "Greece", "el" },
	{ "GS", "South Georgia and the South Sandwich Islands", "en" }, { "GT", "Guatemala", "es" },
	{ "GU", "Guam", "en" }, { "GW", "Guinea-Bissau", "pt" }, { "GY", "Guyana", "en" },
	{ "HK", "Hong Kong", "zh,en" }, { "HM", "Heard Island and McDonald Islands", NULL }, { "HN", "Honduras", "es" },
	{ "HR", "Croatia", "hr" }, { "HT", "Haiti", "fr,ht" }, { "HU", "Hungary", "hu" },
	{ "ID", "Indonesia", "id" }, { "IE", "Ireland", "en,ga" }, { "IL", "Israel", "he" },
	{ "IM", "Isle of Man", "en" }, { "IN", "India", "hi,en" }, { "IO", "British Indian Ocean Territory", "en" },
	{ "IQ", "Iraq", "ar" }, { "IR", "Iran", "fa" }, { "IS", "Iceland", "is" },
	{ "IT", "Italy", "it" }, { "JE", "Jersey", "en" }, { "JM", "Jamaica", "en" },
	{ "JO", "Jordan", "ar" }, { "JP", "Japan", "ja" }, { "KE", "Kenya", "en,sw" },
	{ "KG", "Kyrgyzstan", "ky,ru" }, { "KH", "Cambodia", "km" }, { "KI", "Kiribati", "en" },
	{ "KM", "Comoros", "ar,fr" }, { "KN", "Saint Kitts and Nevis", "en" }, { "KP", "North Korea", "ko" },
	{ "KR", "South Korea", "ko" }, { "KW", "Kuwait", "ar" }, { "KY", "Cayman Islands", "en" },
	{ "KZ", "Kazakhstan", "kk,ru" }, { "LA", "Laos", "lo" }, { "LB", "Lebanon", "ar" },
	{ "LC", "Saint Lucia", "en" }, { "LI", "Liechtenstein", "de" }, { "LK", "Sri Lanka", "si,ta" },
	{ "LR", "Liberia", "en" }, { "LS", "Lesotho", "en,st" }, { "LT", "Lithuania", "lt" },
	{ "LU", "Luxembourg", "lb,fr,de" }, { "LV", "Latvia", "lv" }, { "LY", "Libya", "ar" },
	{ "MA", "Morocco", "ar" }, { "MC", "Monaco", "fr" }, { "MD", "Moldova", "ro" },
	{ "ME", "Montenegro", "sr" }, { "MF", "Saint Martin (French part)", "fr" }, { "MG", "Madagascar", "mg,fr" },
	{ "MH", "Marshall Islands", "en,mh" }, { "MK", "North Macedonia", "mk" }, { "ML", "Mali", "fr" },
	{ "MM", "Myanmar", "my" }, { "MN", "Mongolia", "mn" }, { "MO", "Macao", "zh,pt" },
	{ "MP", "Northern Mariana Islands", "en" }, { "MQ", "Martinique", "fr" }, { "MR", "Mauritania", "ar" },
	{ "MS", "Montserrat", "en" }, { "MT", "Malta", "mt,en" }, { "MU", "Mauritius", "en,fr" },
	{ "MV", "Maldives", "dv" }, { "MW", "Malawi", "en,ny" }, { "MX", "Mexico", "es" },
	{ "MY", "Malaysia", "ms" }, { "MZ", "Mozambique", "pt" }, { "NA", "Namibia", "en" },
	{ "NC", "New Caledonia", "fr" }, { "NE", "Niger", "fr" }, { "NF", "Norfolk Island", "en" },
	{ "NG", "Nigeria", "en" }, { "NI", "Nicaragua", "es" }, { "NL", "Netherlands", "nl" },
	{ "NO", "Norway", "no,nb,nn" }, { "NP", "Nepal", "ne" }, { "NR", "Nauru", "en,na" },
	{ "NU", "Niue", "en" }, { "NZ", "New Zealand", "en,mi" }, { "OM", "Oman", "ar" },
	{ "PA", "Panama", "es" }, { "PE", "Peru", "es" }, { "PF", "French Polynesia", "fr" },
	{ "PG", "Papua New Guinea", "en" }, { "PH", "Philippines", "tl,en" }, { "PK", "Pakistan", "ur,en" },
	{ "PL", "Poland", "pl" }, { "PM", "Saint Pierre and Miquelon", "fr" }, { "PN", "Pitcairn", "en" },
	{ "PR", "Puerto Rico", "es,en" }, { "PS", "Palestine", "ar" }, { "PT", "Portugal", "pt" },
	{ "PW", "Palau", "en" }, { "PY", "Paraguay", "es,gn" }, { "QA", "Qatar", "ar" },
	{ "RE", "Reunion", "fr" }, { "RO", "Romania", "ro" }, { "RS", "Serbia", "sr" },
	{ "RU", "Russia", "ru" }, { "RW", "Rwanda", "rw,en,fr" }, { "SA", "Saudi Arabia", "ar" },
	{ "SB", "Solomon Islands", "en" }, { "SC", "Seychelles", "en,fr" }, { "SD", "Sudan", "ar,en" },
	{ "SE", "Sweden", "sv" }, { "SG", "Singapore", "en,zh,ms,ta" },
	{ "SH", "Saint Helena, Ascension and Tristan da Cunha", "en" }, { "SI", "Slovenia", "sl" },
	{ "SJ", "Svalbard and Jan Mayen", "no" }, { "SK", "Slovakia", "sk" }, { "SL", "Sierra Leone", "en" },
	{ "SM", "San Marino", "it" }, { "SN", "Senegal", "fr" }, { "SO", "Somalia", "so,ar" },
	{ "SR", "Suriname", "nl" }, { "SS", "South Sudan", "en" }, { "ST", "Sao Tome and Principe", "pt" },
	{ "SV", "El Salvador", "es" }, { "SX", "Sint Maarten (Dutch part)", "nl,en" }, { "SY", "Syria", "ar" },
	{ "SZ", "Eswatini", "en,ss" }, { "TC", "Turks and Caicos Islands", "en" }, { "TD", "Chad", "fr,ar" },
	{ "TF", "French Southern Territories", "fr" }, { "TG", "Togo", "fr" }, { "TH", "Thailand", "th" },
	{ "TJ", "Tajikistan", "tg" }, { "TK", "Tokelau", "en" }, { "TL", "Timor-Leste", "pt" },
	{ "TM", "Turkmenistan", "tk" }, { "TN", "Tunisia", "ar" }, { "TO", "Tonga", "to,en" },
	{ "TR", "Turkiye", "tr" }, { "TT", "Trinidad and Tobago", "en" }, { "TV", "Tuvalu", "en" },
	{ "TW", "Taiwan", "zh" }, { "TZ", "Tanzania", "sw,en" }, { "UA", "Ukraine", "uk" },
	{ "UG", "Uganda", "en,sw" }, { "UM", "United States Minor Outlying Islands", "en" },
	{ "US", "United States", "en" }, { "UY", "Uruguay", "es" }, { "UZ", "Uzbekistan", "uz" },
	{ "VA", "Holy See", "it,la" }, { "VC", "Saint Vincent and the Grenadines", "en" }, { "VE", "Venezuela", "es" },
	{ "VG", "Virgin Islands (British)", "en" }, { "VI", "Virgin Islands (U.S.)", "en" }, { "VN", "Vietnam", "vi" },
	{ "VU", "Vanuatu", "bi,en,fr" }, { "WF", "Wallis and Futuna", "fr" }, { "WS", "Samoa", "sm,en" },
	{ "YE", "Yemen", "ar" }, { "YT", "Mayotte", "fr" }, { "ZA", "South Africa", "en,af,zu,xh" },
	{ "ZM", "Zambia", "en" }, { "ZW", "Zimbabwe", "en" }
};

#define N_REGIONS G_N_ELEMENTS(regions)

/* The choice's values and labels, by name: filled once, before the table is
 * handed out (the store keeps pointers into them). */
static const gchar *country_choices[N_REGIONS + 1];
static const gchar *country_labels[N_REGIONS + 1];

static gint
by_name(
	gconstpointer a,
	gconstpointer b
){
	const Region *x = *(const Region *const *)a;
	const Region *y = *(const Region *const *)b;

	return g_ascii_strcasecmp(x->name, y->name);
}

static gpointer
fill_choices(gpointer data)
{
	const Region *sorted[N_REGIONS];
	guint i;

	for (i = 0; i < N_REGIONS; i++)
		sorted[i] = &regions[i];
	qsort(sorted, N_REGIONS, sizeof(sorted[0]), by_name);
	for (i = 0; i < N_REGIONS; i++) {
		country_choices[i] = sorted[i]->code;
		country_labels[i] = sorted[i]->name;
	}
	country_choices[N_REGIONS] = NULL;
	country_labels[N_REGIONS] = NULL;
	return NULL;
}

static const Region *
region_of(const gchar *code)
{
	guint i;

	for (i = 0; code != NULL && i < N_REGIONS; i++) {
		if (strcmp(regions[i].code, code) == 0)
			return &regions[i];
	}
	return NULL;
}

const gchar *
axis_region_country_name(const gchar *code)
{
	const Region *region = region_of(code);

	return region != NULL ? region->name : NULL;
}

/* ── Languages ──────────────────────────────────────────────────── */

gboolean
axis_region_language_none(const gchar *code)
{
	return code == NULL || code[0] == '\0' || g_ascii_strcasecmp(code, "und") == 0 ||
		g_ascii_strcasecmp(code, "mul") == 0 || g_ascii_strcasecmp(code, "mis") == 0 ||
		g_ascii_strcasecmp(code, "zxx") == 0;
}

const gchar *
axis_region_language_two(const gchar *code)
{
	gsize length;

	if (axis_region_language_none(code))
		return NULL;
	length = strlen(code);
	if (length != 2 && length != 3)
		return NULL;
	return axis_disc_language_two(code);
}

const gchar *
axis_region_language_name(const gchar *code)
{
	const gchar *two = axis_region_language_two(code);

	return two != NULL ? axis_disc_language_name(two) : NULL;
}

static gint
by_language_name(
	gconstpointer a,
	gconstpointer b
){
	const gchar *x = axis_disc_language_name(*(const gchar *const *)a);
	const gchar *y = axis_disc_language_name(*(const gchar *const *)b);

	return g_ascii_strcasecmp(x, y);
}

const gchar *const *
axis_region_language_choices(void)
{
	static gsize once = 0;
	static const gchar **sorted = NULL;

	if (g_once_init_enter(&once)) {
		const gchar *const *codes = axis_disc_language_codes();
		guint n = g_strv_length((gchar **)codes);
		const gchar **list = g_new0(const gchar *, n + 1);

		memcpy(list, codes, n * sizeof(codes[0]));
		qsort(list, n, sizeof(list[0]), by_language_name);
		sorted = list;
		g_once_init_leave(&once, 1);
	}
	return sorted;
}

gchar *
axis_region_languages_words(
	const gchar *const *codes,
	const gchar        *conjunction
){
	GString *text = g_string_new(NULL);
	guint n = codes != NULL ? g_strv_length((gchar **)codes) : 0;
	guint i;

	for (i = 0; i < n; i++) {
		const gchar *name = axis_region_language_name(codes[i]);

		if (i > 0)
			g_string_append(text, i + 1 == n ? (n > 2 ? ", " : " ") : ", ");
		if (i > 0 && i + 1 == n)
			g_string_append_printf(text, "%s ", conjunction);
		g_string_append(text, name != NULL ? name : codes[i]);
	}
	return g_string_free(text, FALSE);
}

/* ── The settings ───────────────────────────────────────────────── */

static gboolean
language_validate(
	const gchar  *text,
	gchar       **reason
){
	g_autofree gchar *lower = g_ascii_strdown(text, -1);
	const gchar *two = strlen(lower) == 2 ? axis_region_language_two(lower) : NULL;

	if (two != NULL && strcmp(two, lower) == 0)
		return TRUE;
	*reason = g_strdup("must be a two-letter language code on each line, such as en, de or fr");
	return FALSE;
}

static const AxisSettingInfo setting_table[] = {
	{ AXIS_REGION_SETTING_COUNTRY, AXIS_SETTING_CHOICE, "Region",
	  "The country Axis works for: the release dates of a movie and Discover's lists are that country's, and "
	  "titles and summaries are asked for in its spelling of the first language below. The settings that follow "
	  "this say so on their own cards.", 0, "US", 0, 0, 0, 0, country_choices },
	{ AXIS_REGION_SETTING_LANGUAGES, AXIS_SETTING_STRING_LIST, "Languages you want",
	  "Choose them by name, the one you want most first. The languages wanted in movie, TV and book releases, "
	  "Discover's first languages, the language of titles and summaries and the check below follow these, unless "
	  "each is set on its own. None in the first row: Axis checks no language, as before this setting existed.",
	  AXIS_SETTING_LANGUAGES, "en", 0, AXIS_REGION_MAX_LANGUAGES, 0, 0, NULL },
	{ AXIS_REGION_SETTING_AUDIO, AXIS_SETTING_BOOLEAN, "Hold an import whose audio is in none of these languages",
	  "At the import of a movie or an episode, Axis reads the languages of the file's audio. A file with no audio in "
	  "a language above, and none in the title's original language, waits for you on its import's page, where you "
	  "import it anyway or block the release; nothing is deleted or replaced. Audio that does not say its language "
	  "is let through. A quality profile can switch this off or name its own languages.", 0, "true", 0, 0, 0, 0,
	  NULL },
	{ NULL, 0, NULL, NULL, 0, NULL, 0, 0, 0, 0, NULL }
};

const AxisSettingInfo *
axis_region_setting_table(void)
{
	static GOnce once = G_ONCE_INIT;

	g_once(&once, fill_choices, NULL);
	axis_setting_set_choice_labels(AXIS_REGION_SETTING_COUNTRY, country_labels);
	axis_setting_set_validator(AXIS_REGION_SETTING_LANGUAGES, language_validate);
	return setting_table;
}

static const AxisModuleInfo module = {
	AXIS_REGION_MODULE_ID,
	"Region and language",
	NULL,
	NULL,
	NULL,
	NULL,
	NULL,
	NULL,
	"The country and the languages Axis works for: which releases it takes, the language of titles and summaries, "
	"Discover's first lists, and the check of a file's audio at import. Each setting that follows this says so, and "
	"can be set on its own.",
	setting_table,
	AXIS_MODULE_REQUIRED,
	NULL,
	NULL,
	NULL
};

const AxisModuleInfo *
axis_region_get_module(void)
{
	(void)axis_region_setting_table();
	return &module;
}

/* ── Reading the choice ─────────────────────────────────────────── */

static gboolean
declared(
	AxisSettings *settings,
	const gchar  *key
){
	return settings != NULL && axis_settings_lookup(settings, key, NULL) != NULL;
}

gchar **
axis_region_languages(AxisSettings *settings)
{
	g_auto(GStrv) items = declared(settings, AXIS_REGION_SETTING_LANGUAGES) ?
		axis_settings_get_string_list(settings, AXIS_REGION_SETTING_LANGUAGES) : NULL;
	GPtrArray *codes = g_ptr_array_new();
	guint i;

	for (i = 0; items != NULL && items[i] != NULL && codes->len < AXIS_REGION_MAX_LANGUAGES; i++) {
		g_autofree gchar *lower = g_ascii_strdown(g_strstrip(items[i]), -1);
		const gchar *two = strlen(lower) == 2 ? axis_region_language_two(lower) : NULL;
		guint j;

		if (two == NULL)
			continue;
		for (j = 0; j < codes->len && strcmp(g_ptr_array_index(codes, j), two) != 0; j++)
			;
		if (j == codes->len)
			g_ptr_array_add(codes, g_strdup(two));
	}
	g_ptr_array_add(codes, NULL);
	return (gchar **)g_ptr_array_free(codes, FALSE);
}

gchar *
axis_region_country(AxisSettings *settings)
{
	g_autofree gchar *value = declared(settings, AXIS_REGION_SETTING_COUNTRY) ?
		axis_settings_get_string(settings, AXIS_REGION_SETTING_COUNTRY) : NULL;

	return g_strdup(region_of(value) != NULL ? value : "US");
}

gboolean
axis_region_audio_check(AxisSettings *settings)
{
	return declared(settings, AXIS_REGION_SETTING_AUDIO) && axis_settings_get_boolean(settings,
		AXIS_REGION_SETTING_AUDIO);
}

/* ── What the followers follow ──────────────────────────────────── */

gchar *
axis_region_tmdb_language(
	const gchar *const *languages,
	const gchar        *country
){
	const Region *region = region_of(country);
	const gchar *first = languages != NULL ? languages[0] : NULL;

	if (first == NULL)
		return NULL;
	if (region != NULL && region->languages != NULL) {
		g_auto(GStrv) own = g_strsplit(region->languages, ",", -1);

		if (g_strv_contains((const gchar *const *)own, first))
			return g_strdup_printf("%s-%s", first, region->code);
	}
	return g_strdup(first);
}

const gchar *
axis_region_tvdb_language(const gchar *const *languages)
{
	return languages != NULL && languages[0] != NULL ? axis_disc_language_terminological(languages[0]) : NULL;
}

gchar *
axis_region_follow_languages(AxisSettings *settings)
{
	g_auto(GStrv) languages = NULL;

	if (!declared(settings, AXIS_REGION_SETTING_LANGUAGES))
		return NULL;
	languages = axis_region_languages(settings);
	return g_strjoinv("\n", languages);
}

gchar *
axis_region_follow_tmdb_language(AxisSettings *settings)
{
	g_auto(GStrv) languages = NULL;
	g_autofree gchar *country = NULL;

	if (!declared(settings, AXIS_REGION_SETTING_LANGUAGES))
		return NULL;
	languages = axis_region_languages(settings);
	country = axis_region_country(settings);
	return axis_region_tmdb_language((const gchar *const *)languages, country);
}

gchar *
axis_region_follow_tmdb_region(AxisSettings *settings)
{
	if (!declared(settings, AXIS_REGION_SETTING_COUNTRY))
		return NULL;
	return axis_region_country(settings);
}

gchar *
axis_region_follow_tvdb_language(AxisSettings *settings)
{
	g_auto(GStrv) languages = NULL;

	if (!declared(settings, AXIS_REGION_SETTING_LANGUAGES))
		return NULL;
	languages = axis_region_languages(settings);
	return g_strdup(axis_region_tvdb_language((const gchar *const *)languages));
}
