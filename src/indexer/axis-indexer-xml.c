/*
 * axis-indexer-xml.c - the bounded pull reader for indexers' XML answers
 * SPDX-License-Identifier: AGPL-3.0-or-later
 *
 * One pass over the bytes, with a cursor; no recursion (the open elements
 * are a stack bounded by the depth limit), no allocation that grows with
 * anything but the document (bounded by the size limit).  The whole
 * document is checked to be UTF-8 without the characters XML forbids before
 * the first event, so every name, value and text the reader hands out is
 * valid text.
 *
 * The reader's state is in axis-indexer-xml-private.h, which only the entry
 * of the mending mode (axis-indexer-xml-mend.c) includes besides this file:
 * the mode's code is here, behind @mend, and nothing here turns it on.
 */

#include "indexer/axis-indexer-xml.h"
#include "indexer/axis-indexer-xml-private.h"

#include <string.h>

typedef struct
{
	gchar *name;
	gchar *value;
	gsize  from;	/* the value as written, between its quotes */
	gsize  to;
} Attribute;

/* ── Errors ─────────────────────────────────────────────────────── */

static AxisXmlEvent
fail(
	AxisXmlReader *self,
	const gchar   *why
){
	self->finished = TRUE;
	self->error = why;
	self->last = AXIS_XML_ERROR;
	return AXIS_XML_ERROR;
}

/* A failure past one of the bounds of size, elements or mends. */
static AxisXmlEvent
fail_bound(
	AxisXmlReader *self,
	const gchar   *why
){
	self->past_bound = TRUE;
	return fail(self, why);
}

/* ── Characters ─────────────────────────────────────────────────── */

/* Whether the whole document is UTF-8 without a character XML forbids:
 * the C0 controls but tab, line feed and carriage return, U+FFFE and
 * U+FFFF (surrogates are not UTF-8, and g_utf8_validate() refuses them). */
static gboolean
bytes_ok(
	const gchar *data,
	gsize        length
){
	const guchar *p = (const guchar *)data;
	gsize i;

	if (!g_utf8_validate(data, (gssize)length, NULL))
		return FALSE;
	for (i = 0; i < length; i++) {
		if (p[i] < 0x20 && p[i] != '\t' && p[i] != '\n' && p[i] != '\r')
			return FALSE;
		if (p[i] == 0xef && i + 2 < length && p[i + 1] == 0xbf && (p[i + 2] == 0xbe || p[i + 2] == 0xbf))
			return FALSE;
	}
	return TRUE;
}

static gboolean
is_space(gchar c)
{
	return c == ' ' || c == '\t' || c == '\n' || c == '\r';
}

static gboolean
name_start(guchar c)
{
	return g_ascii_isalpha(c) || c == '_' || c == ':' || c >= 0x80;
}

static gboolean
name_char(guchar c)
{
	return name_start(c) || g_ascii_isdigit(c) || c == '-' || c == '.';
}

/* A character XML allows (as a numeric reference). */
static gboolean
char_allowed(gunichar c)
{
	return c == 0x9 || c == 0xa || c == 0xd || (c >= 0x20 && c <= 0xd7ff) || (c >= 0xe000 && c <= 0xfffd) ||
		(c >= 0x10000 && c <= 0x10ffff);
}

static gboolean
at(
	AxisXmlReader *self,
	const gchar   *text
){
	gsize n = strlen(text);

	return self->pos + n <= self->length && memcmp(self->data + self->pos, text, n) == 0;
}

/* The position of @text at or after @from, or -1. */
static gssize
find(
	AxisXmlReader *self,
	gsize          from,
	const gchar   *text
){
	gsize n = strlen(text);
	gsize i;

	for (i = from; i + n <= self->length; i++) {
		if (self->data[i] == text[0] && memcmp(self->data + i, text, n) == 0)
			return (gssize)i;
	}
	return -1;
}

static void
skip_space(AxisXmlReader *self)
{
	while (self->pos < self->length && is_space(self->data[self->pos]))
		self->pos++;
}

/* A name at the cursor, moved past it; %NULL (cursor not moved) when there
 * is none or it is too long.  In the mending mode, a name without a prefix
 * is lowered to ASCII lower case as it is read, since HTML's names do not
 * tell case apart; a prefixed name is left as it is. */
static gchar *
read_name(AxisXmlReader *self)
{
	gsize start = self->pos;
	gsize end = start;
	gchar *name;

	if (end >= self->length || !name_start((guchar)self->data[end]))
		return NULL;
	while (end < self->length && name_char((guchar)self->data[end]))
		end++;
	if (end - start > AXIS_XML_MAX_NAME_BYTES)
		return NULL;
	self->pos = end;
	name = g_strndup(self->data + start, end - start);
	if (self->mend && strchr(name, ':') == NULL) {
		gchar *p;

		for (p = name; *p != '\0'; p++)
			*p = g_ascii_tolower(*p);
	}
	return name;
}

/* The mending mode: an element with no prefix that HTML ends at once. */
static gboolean
void_element(const gchar *name)
{
	static const gchar *const names[] = { "area", "base", "br", "col", "embed", "hr", "img", "input", "link",
		"meta", "param", "source", "track", "wbr", NULL };
	guint i;

	for (i = 0; names[i] != NULL; i++) {
		if (strcmp(name, names[i]) == 0)
			return TRUE;
	}
	return FALSE;
}

/* The mending mode: the character windows-1252 has at the byte @value (128
 * to 159), as HTML reads a reference to it; U+FFFD for the five bytes it
 * leaves undefined (129, 141, 143, 144, 157). */
gunichar
axis_xml_windows_1252(gunichar value)
{
	static const gunichar table[32] = {
		0x20ac, 0xfffd, 0x201a, 0x0192, 0x201e, 0x2026, 0x2020, 0x2021,
		0x02c6, 0x2030, 0x0160, 0x2039, 0x0152, 0xfffd, 0x017d, 0xfffd,
		0xfffd, 0x2018, 0x2019, 0x201c, 0x201d, 0x2022, 0x2013, 0x2014,
		0x02dc, 0x2122, 0x0161, 0x203a, 0x0153, 0xfffd, 0x017e, 0x0178
	};

	return value >= 0x80 && value <= 0x9f ? table[value - 0x80] : value;
}

/* ── The named references of XHTML 1.0 ─────────────────────────── */

/* Its Latin-1 set: U+00A0 to U+00FF, in order. */
static const gchar *const latin1[96] = {
	"nbsp", "iexcl", "cent", "pound", "curren", "yen", "brvbar", "sect", "uml", "copy", "ordf", "laquo", "not",
	"shy", "reg", "macr", "deg", "plusmn", "sup2", "sup3", "acute", "micro", "para", "middot", "cedil", "sup1",
	"ordm", "raquo", "frac14", "frac12", "frac34", "iquest", "Agrave", "Aacute", "Acirc", "Atilde", "Auml",
	"Aring", "AElig", "Ccedil", "Egrave", "Eacute", "Ecirc", "Euml", "Igrave", "Iacute", "Icirc", "Iuml", "ETH",
	"Ntilde", "Ograve", "Oacute", "Ocirc", "Otilde", "Ouml", "times", "Oslash", "Ugrave", "Uacute", "Ucirc",
	"Uuml", "Yacute", "THORN", "szlig", "agrave", "aacute", "acirc", "atilde", "auml", "aring", "aelig", "ccedil",
	"egrave", "eacute", "ecirc", "euml", "igrave", "iacute", "icirc", "iuml", "eth", "ntilde", "ograve", "oacute",
	"ocirc", "otilde", "ouml", "divide", "oslash", "ugrave", "uacute", "ucirc", "uuml", "yacute", "thorn", "yuml"
};

/* Its symbol set (124) and its special set (33, with &apos; and the four of
 * HTML 4 that XML also defines). */
static const struct
{
	const gchar *name;
	gunichar     value;
} named[] = {
	/* Symbols. */
	{ "fnof", 402 },
	{ "Alpha", 913 }, { "Beta", 914 }, { "Gamma", 915 }, { "Delta", 916 }, { "Epsilon", 917 }, { "Zeta", 918 },
	{ "Eta", 919 }, { "Theta", 920 }, { "Iota", 921 }, { "Kappa", 922 }, { "Lambda", 923 }, { "Mu", 924 },
	{ "Nu", 925 }, { "Xi", 926 }, { "Omicron", 927 }, { "Pi", 928 }, { "Rho", 929 }, { "Sigma", 931 },
	{ "Tau", 932 }, { "Upsilon", 933 }, { "Phi", 934 }, { "Chi", 935 }, { "Psi", 936 }, { "Omega", 937 },
	{ "alpha", 945 }, { "beta", 946 }, { "gamma", 947 }, { "delta", 948 }, { "epsilon", 949 }, { "zeta", 950 },
	{ "eta", 951 }, { "theta", 952 }, { "iota", 953 }, { "kappa", 954 }, { "lambda", 955 }, { "mu", 956 },
	{ "nu", 957 }, { "xi", 958 }, { "omicron", 959 }, { "pi", 960 }, { "rho", 961 }, { "sigmaf", 962 },
	{ "sigma", 963 }, { "tau", 964 }, { "upsilon", 965 }, { "phi", 966 }, { "chi", 967 }, { "psi", 968 },
	{ "omega", 969 }, { "thetasym", 977 }, { "upsih", 978 }, { "piv", 982 },
	{ "bull", 8226 }, { "hellip", 8230 }, { "prime", 8242 }, { "Prime", 8243 }, { "oline", 8254 },
	{ "frasl", 8260 },
	{ "weierp", 8472 }, { "image", 8465 }, { "real", 8476 }, { "trade", 8482 }, { "alefsym", 8501 },
	{ "larr", 8592 }, { "uarr", 8593 }, { "rarr", 8594 }, { "darr", 8595 }, { "harr", 8596 }, { "crarr", 8629 },
	{ "lArr", 8656 }, { "uArr", 8657 }, { "rArr", 8658 }, { "dArr", 8659 }, { "hArr", 8660 },
	{ "forall", 8704 }, { "part", 8706 }, { "exist", 8707 }, { "empty", 8709 }, { "nabla", 8711 },
	{ "isin", 8712 }, { "notin", 8713 }, { "ni", 8715 }, { "prod", 8719 }, { "sum", 8721 }, { "minus", 8722 },
	{ "lowast", 8727 }, { "radic", 8730 }, { "prop", 8733 }, { "infin", 8734 }, { "ang", 8736 }, { "and", 8743 },
	{ "or", 8744 }, { "cap", 8745 }, { "cup", 8746 }, { "int", 8747 }, { "there4", 8756 }, { "sim", 8764 },
	{ "cong", 8773 }, { "asymp", 8776 }, { "ne", 8800 }, { "equiv", 8801 }, { "le", 8804 }, { "ge", 8805 },
	{ "sub", 8834 }, { "sup", 8835 }, { "nsub", 8836 }, { "sube", 8838 }, { "supe", 8839 }, { "oplus", 8853 },
	{ "otimes", 8855 }, { "perp", 8869 }, { "sdot", 8901 },
	{ "lceil", 8968 }, { "rceil", 8969 }, { "lfloor", 8970 }, { "rfloor", 8971 }, { "lang", 9001 },
	{ "rang", 9002 }, { "loz", 9674 }, { "spades", 9824 }, { "clubs", 9827 }, { "hearts", 9829 },
	{ "diams", 9830 },
	/* Special. */
	{ "quot", 34 }, { "amp", 38 }, { "lt", 60 }, { "gt", 62 }, { "apos", 39 },
	{ "OElig", 338 }, { "oelig", 339 }, { "Scaron", 352 }, { "scaron", 353 }, { "Yuml", 376 }, { "circ", 710 },
	{ "tilde", 732 }, { "ensp", 8194 }, { "emsp", 8195 }, { "thinsp", 8201 }, { "zwnj", 8204 }, { "zwj", 8205 },
	{ "lrm", 8206 }, { "rlm", 8207 }, { "ndash", 8211 }, { "mdash", 8212 }, { "lsquo", 8216 },
	{ "rsquo", 8217 }, { "sbquo", 8218 }, { "ldquo", 8220 }, { "rdquo", 8221 }, { "bdquo", 8222 },
	{ "dagger", 8224 }, { "Dagger", 8225 }, { "permil", 8240 }, { "lsaquo", 8249 }, { "rsaquo", 8250 },
	{ "euro", 8364 }
};

G_STATIC_ASSERT(G_N_ELEMENTS(latin1) + G_N_ELEMENTS(named) == AXIS_XML_XHTML_NAMED_REFERENCES);

/* The table as a hash of name to character, made once and kept. */
static GHashTable *
reference_table(void)
{
	static GHashTable *table;

	if (g_once_init_enter(&table)) {
		GHashTable *made = g_hash_table_new(g_str_hash, g_str_equal);
		guint i;

		for (i = 0; i < G_N_ELEMENTS(latin1); i++)
			g_hash_table_insert(made, (gpointer)latin1[i], GUINT_TO_POINTER(0xa0 + i));
		for (i = 0; i < G_N_ELEMENTS(named); i++)
			g_hash_table_insert(made, (gpointer)named[i].name, GUINT_TO_POINTER(named[i].value));
		g_once_init_leave(&table, made);
	}
	return table;
}

gunichar
axis_xml_xhtml_reference(
	const gchar *name,
	gsize        length
){
	gchar key[16];

	if (name == NULL || length == 0 || length >= sizeof(key))
		return 0;
	memcpy(key, name, length);
	key[length] = '\0';
	return GPOINTER_TO_UINT(g_hash_table_lookup(reference_table(), key));
}

/*
 * Appends @data[from, to) to @out with its references resolved.  Returns
 * %NULL, or why it is refused.  @attribute: a '<' is refused (in text the
 * caller stops at it).  In the XHTML mode, the named references of XHTML 1.0
 * are read too; in the mending mode, a numeric reference to 128 to 159
 * gives windows-1252's character.  Every numeric reference that gives a
 * C1 control is counted.
 */
static const gchar *
decode(
	AxisXmlReader *self,
	gsize          from,
	gsize          to,
	gboolean       attribute,
	GString       *out
){
	const gchar *data = self->data;
	gboolean xhtml = self->limits.xhtml;
	gsize i = from;

	while (i < to) {
		gchar c = data[i];
		gsize end;

		if (c == '<' && attribute)
			return "an attribute value holds a '<'";
		if (c != '&') {
			g_string_append_c(out, c);
			i++;
			continue;
		}
		for (end = i + 1; end < to && end < i + 12 && data[end] != ';'; end++)
			;
		if (end >= to || data[end] != ';')
			return "a '&' does not begin a reference this reader knows";
		if (data[i + 1] == '#') {
			gunichar value = 0;
			gsize p = i + 2;
			gboolean hex = p < end && data[p] == 'x';

			if (hex)
				p++;
			if (p >= end)
				return "a character reference has no number";
			for (; p < end; p++) {
				gint digit = hex ? g_ascii_xdigit_value(data[p]) : g_ascii_digit_value(data[p]);

				if (digit < 0)
					return "a character reference is not a number";
				value = value * (hex ? 16 : 10) + (gunichar)digit;
				if (value > 0x10ffff)
					return "a character reference is out of range";
			}
			if (!char_allowed(value))
				return "a character reference names a character XML does not allow";
			if (self->mend && !self->mend_no_windows_1252)
				value = axis_xml_windows_1252(value);
			if (value >= 0x80 && value <= 0x9f)
				self->c1_references++;
			g_string_append_unichar(out, value);
		} else {
			static const struct
			{
				const gchar *name;
				gchar        value;
			} predefined[] = { { "lt", '<' }, { "gt", '>' }, { "amp", '&' }, { "quot", '"' }, { "apos", '\'' } };
			gsize n = end - i - 1;
			guint k;
			gboolean known = FALSE;

			for (k = 0; k < G_N_ELEMENTS(predefined) && !known; k++) {
				if (strlen(predefined[k].name) == n && memcmp(data + i + 1, predefined[k].name, n) == 0) {
					g_string_append_c(out, predefined[k].value);
					known = TRUE;
				}
			}
			if (!known && xhtml) {
				gunichar value = axis_xml_xhtml_reference(data + i + 1, n);

				if (value == 0)
					return "a named reference is not one of the XHTML 1.0 names this reader knows (entities are "
						"not read)";
				g_string_append_unichar(out, value);
				known = TRUE;
			}
			if (!known)
				return "an entity reference is not one of the five XML defines (entities are not read)";
		}
		i = end + 1;
	}
	return NULL;
}

/* ── Lifetime ───────────────────────────────────────────────────── */

static void
clear_attributes(AxisXmlReader *self)
{
	guint i;

	for (i = 0; i < self->attributes->len; i++) {
		Attribute *a = &g_array_index(self->attributes, Attribute, i);

		g_free(a->name);
		g_free(a->value);
	}
	g_array_set_size(self->attributes, 0);
}

AxisXmlReader *
axis_xml_reader_new(
	const gchar         *data,
	gsize                length,
	const AxisXmlLimits *limits
){
	AxisXmlReader *self = g_new0(AxisXmlReader, 1);

	self->data = data != NULL ? data : "";
	self->length = data != NULL ? length : 0;
	if (limits != NULL)
		self->limits = *limits;
	if (self->limits.max_bytes == 0)
		self->limits.max_bytes = AXIS_XML_MAX_BYTES;
	if (self->limits.max_depth == 0)
		self->limits.max_depth = AXIS_XML_MAX_DEPTH;
	if (self->limits.max_attributes == 0)
		self->limits.max_attributes = AXIS_XML_MAX_ATTRIBUTES;
	if (self->limits.max_elements == 0)
		self->limits.max_elements = AXIS_XML_MAX_ELEMENTS;
	self->stack = g_ptr_array_new_with_free_func(g_free);
	self->attributes = g_array_new(FALSE, TRUE, sizeof(Attribute));
	self->text = g_string_new(NULL);
	self->content_from = g_array_new(FALSE, FALSE, sizeof(gsize));
	return self;
}

void
axis_xml_reader_free(AxisXmlReader *self)
{
	if (self == NULL)
		return;
	clear_attributes(self);
	g_array_unref(self->attributes);
	g_ptr_array_unref(self->stack);
	g_string_free(self->text, TRUE);
	g_array_unref(self->content_from);
	g_free(self->name);
	g_free(self->mend_cause);
	g_free(self);
}

/* ── The prolog ─────────────────────────────────────────────────── */

AxisXmlSingleByte
axis_xml_single_byte_name(const gchar *name)
{
	static const gchar *const latin1_names[] = { "iso-8859-1", "iso_8859-1", "latin1", "l1", NULL };
	static const gchar *const cp1252_names[] = { "windows-1252", "cp1252", NULL };
	guint i;

	if (name == NULL)
		return AXIS_XML_SINGLE_BYTE_NONE;
	for (i = 0; latin1_names[i] != NULL; i++) {
		if (g_ascii_strcasecmp(name, latin1_names[i]) == 0)
			return AXIS_XML_SINGLE_BYTE_LATIN1;
	}
	for (i = 0; cp1252_names[i] != NULL; i++) {
		if (g_ascii_strcasecmp(name, cp1252_names[i]) == 0)
			return AXIS_XML_SINGLE_BYTE_CP1252;
	}
	return AXIS_XML_SINGLE_BYTE_NONE;
}

/* Where the encoding named in the declaration that @head (at most 512
 * bytes, without its "?>") holds is: %TRUE with the offsets, %FALSE with
 * *@readable %FALSE when the declaration is not readable. */
static gboolean
declaration_value(
	const gchar *head,
	gsize        head_length,
	gboolean    *readable,
	gsize       *value_at,
	gsize       *value_length
){
	const gchar *encoding = NULL;
	const gchar *p;
	const gchar *close;
	const gchar *end = head + head_length;
	gchar quote;
	gsize i;

	*readable = TRUE;
	/* "encoding" is a pseudo-attribute: white space before it, after the
	 * "<?xml" and the version, never the tail of another name. */
	for (i = 5; i + 8 <= head_length; i++) {
		if (is_space(head[i - 1]) && memcmp(head + i, "encoding", 8) == 0) {
			encoding = head + i;
			break;
		}
	}
	if (encoding == NULL)
		return FALSE;
	p = encoding + 8;
	while (p < end && is_space(*p))
		p++;
	if (p >= end || *p++ != '=') {
		*readable = FALSE;
		return FALSE;
	}
	while (p < end && is_space(*p))
		p++;
	if (p >= end) {
		*readable = FALSE;
		return FALSE;
	}
	quote = *p++;
	close = quote == '"' || quote == '\'' ? memchr(p, quote, (gsize)(end - p)) : NULL;
	if (close == NULL) {
		*readable = FALSE;
		return FALSE;
	}
	*value_at = (gsize)(p - head);
	*value_length = (gsize)(close - p);
	return TRUE;
}

gboolean
axis_xml_declared_encoding(
	const gchar *data,
	gsize        length,
	gsize       *value_at,
	gsize       *value_length
){
	gsize pos = 0;
	gsize end;
	gboolean readable;

	if (length >= 3 && memcmp(data, "\xef\xbb\xbf", 3) == 0)
		pos = 3;
	while (pos < length && is_space(data[pos]))
		pos++;
	if (pos + 6 > length || memcmp(data + pos, "<?xml", 5) != 0 || !is_space(data[pos + 5]))
		return FALSE;
	for (end = pos; end + 2 <= length; end++) {
		if (data[end] == '?' && data[end + 1] == '>')
			break;
	}
	if (end + 2 > length || end - pos > 512)
		return FALSE;
	if (!declaration_value(data + pos, end - pos, &readable, value_at, value_length))
		return FALSE;
	*value_at += pos;
	return TRUE;
}

/* The XML declaration at the very start: its encoding, when it names one,
 * must be UTF-8 (or US-ASCII, a part of it), or, when the caller has dealt
 * with it, ISO-8859-1 or windows-1252. */
static const gchar *
read_declaration(AxisXmlReader *self)
{
	gssize end = find(self, self->pos, "?>");
	g_autofree gchar *head = NULL;
	gboolean readable;
	gsize at;
	gsize n;

	if (end < 0 || (gsize)end - self->pos > 512)
		return "the XML declaration does not end";
	head = g_strndup(self->data + self->pos, (gsize)end - self->pos);
	self->pos = (gsize)end + 2;
	if (declaration_value(head, strlen(head), &readable, &at, &n)) {
		g_autofree gchar *value = g_strndup(head + at, n);

		if (g_ascii_strcasecmp(value, "utf-8") != 0 && g_ascii_strcasecmp(value, "utf8") != 0 &&
		    g_ascii_strcasecmp(value, "us-ascii") != 0 && g_ascii_strcasecmp(value, "ascii") != 0 &&
		    !(self->limits.encoding_handled && axis_xml_single_byte_name(value) != AXIS_XML_SINGLE_BYTE_NONE))
			return self->limits.xhtml ? "the document is written in an encoding that Axis does not read" :
				"the document is in an encoding other than UTF-8";
	} else if (!readable) {
		return "the XML declaration is not readable";
	}
	return NULL;
}

/* A quoted literal of a document type declaration, at the cursor after
 * white space; moved past it.  FALSE when there is none. */
static gboolean
read_literal(AxisXmlReader *self)
{
	gchar quote;
	gsize i;

	if (self->pos >= self->length || (self->data[self->pos] != '"' && self->data[self->pos] != '\''))
		return FALSE;
	quote = self->data[self->pos];
	for (i = self->pos + 1; i < self->length && i - self->pos <= 1024; i++) {
		if (self->data[i] == quote) {
			self->pos = i + 1;
			return TRUE;
		}
	}
	return FALSE;
}

/* XHTML mode: the one document type declaration, at "<!DOCTYPE", before the
 * root: <!DOCTYPE name>, <!DOCTYPE name PUBLIC "id" "address"> or
 * <!DOCTYPE name SYSTEM "address">, skipped.  Returns %NULL, or why not. */
static const gchar *
read_doctype(AxisXmlReader *self)
{
	g_autofree gchar *name = NULL;
	gsize before;

	if (self->root_seen)
		return "a document type declaration comes after the root element";
	if (self->doctype_seen)
		return "the document has a second document type declaration";
	self->doctype_seen = TRUE;
	self->pos += strlen("<!DOCTYPE");
	before = self->pos;
	skip_space(self);
	if (self->pos == before || (name = read_name(self)) == NULL)
		return "the document type declaration is not readable";
	before = self->pos;
	skip_space(self);
	if (self->pos > before && at(self, "PUBLIC")) {
		self->pos += strlen("PUBLIC");
		before = self->pos;
		skip_space(self);
		if (self->pos == before || !read_literal(self))
			return "the document type declaration is not readable";
		before = self->pos;
		skip_space(self);
		if (self->pos == before || !read_literal(self))
			return "the document type declaration is not readable";
		skip_space(self);
	} else if (self->pos > before && at(self, "SYSTEM")) {
		self->pos += strlen("SYSTEM");
		before = self->pos;
		skip_space(self);
		if (self->pos == before || !read_literal(self))
			return "the document type declaration is not readable";
		skip_space(self);
	}
	if (self->pos < self->length && self->data[self->pos] == '[')
		return "the document type declaration has an internal subset (entities and external references are not "
			"read)";
	if (self->pos >= self->length || self->data[self->pos] != '>')
		return "the document type declaration is not readable";
	self->pos++;
	return NULL;
}

/* ── Tags ───────────────────────────────────────────────────────── */

static AxisXmlEvent
read_start(AxisXmlReader *self)
{
	g_autofree gchar *name = NULL;
	const gchar *why;
	gsize tag_from = self->pos;

	self->pos++;	/* '<' */
	name = read_name(self);
	if (name == NULL)
		return fail(self, "an element has no name, or one that is too long");
	if (self->root_closed)
		return fail(self, "there is more than one root element");
	if (self->stack->len >= self->limits.max_depth)
		return fail(self, "the elements are nested too deeply");
	if (++self->n_elements > self->limits.max_elements)
		return fail_bound(self, "the document has too many elements");
	clear_attributes(self);
	while (TRUE) {
		gsize before = self->pos;
		Attribute attribute;
		gchar quote;
		gssize close;
		guint i;

		skip_space(self);
		if (self->pos >= self->length)
			return fail(self, "the document ends inside a tag");
		if (at(self, "/>") || self->data[self->pos] == '>')
			break;
		if (self->pos == before)
			return fail(self, "an attribute is not separated from what is before it");
		memset(&attribute, 0, sizeof(attribute));
		attribute.name = read_name(self);
		if (attribute.name == NULL)
			return fail(self, "an attribute has no name, or one that is too long");
		for (i = 0; i < self->attributes->len; i++) {
			if (strcmp(g_array_index(self->attributes, Attribute, i).name, attribute.name) == 0) {
				g_free(attribute.name);
				return fail(self, "an element has the same attribute twice");
			}
		}
		if (self->attributes->len >= self->limits.max_attributes) {
			g_free(attribute.name);
			return fail(self, "an element has too many attributes");
		}
		g_array_append_val(self->attributes, attribute);
		skip_space(self);
		if (self->pos >= self->length || self->data[self->pos] != '=')
			return fail(self, "an attribute has no value");
		self->pos++;
		skip_space(self);
		if (self->pos >= self->length || (self->data[self->pos] != '"' && self->data[self->pos] != '\''))
			return fail(self, "an attribute's value is not in quotes");
		quote = self->data[self->pos++];
		close = find(self, self->pos, quote == '"' ? "\"" : "'");
		if (close < 0)
			return fail(self, "the document ends inside an attribute value");
		{
			GString *value = g_string_new(NULL);
			Attribute *last = &g_array_index(self->attributes, Attribute, self->attributes->len - 1);

			why = decode(self, self->pos, (gsize)close, TRUE, value);
			last->value = g_string_free(value, FALSE);
			last->from = self->pos;
			last->to = (gsize)close;
			if (why != NULL)
				return fail(self, why);
		}
		self->pos = (gsize)close + 1;
	}
	if (at(self, "/>")) {
		self->pos += 2;
		self->pending_end = TRUE;
	} else {
		self->pos++;
		/* The mending mode: a void element of HTML ends at once, as <br/>
		 * does; neither is a mend. */
		if (self->mend && void_element(name))
			self->pending_end = TRUE;
	}
	self->tag_from = tag_from;
	self->tag_to = self->pos;
	g_array_append_val(self->content_from, self->pos);
	g_free(self->name);
	self->name = g_steal_pointer(&name);
	g_ptr_array_add(self->stack, g_strdup(self->name));
	self->depth = self->stack->len;
	self->root_seen = TRUE;
	self->last = AXIS_XML_START;
	return AXIS_XML_START;
}

/* The end of the open element on top: its end tag is [@tag_from,
 * @tag_to), its content ends at @tag_from. */
static AxisXmlEvent
end_of_top(
	AxisXmlReader *self,
	gsize          tag_from,
	gsize          tag_to
){
	self->content_start = g_array_index(self->content_from, gsize, self->content_from->len - 1);
	self->content_end = tag_from;
	g_array_set_size(self->content_from, self->content_from->len - 1);
	self->tag_from = tag_from;
	self->tag_to = tag_to;
	g_free(self->name);
	self->name = g_ptr_array_steal_index(self->stack, self->stack->len - 1);
	self->depth = self->stack->len + 1;
	if (self->stack->len == 0)
		self->root_closed = TRUE;
	clear_attributes(self);
	self->last = AXIS_XML_END;
	return AXIS_XML_END;
}

/* The mending mode: one mend more, within the bound. */
static gboolean
count_mend(AxisXmlReader *self)
{
	return ++self->mends <= AXIS_XML_MEND_MAX_MENDS;
}

/* The mending mode, mend 3: the next end of the elements above the one an
 * end tag names (each marked as made by the mend), then that element's own
 * end, at its end tag. */
static AxisXmlEvent
mend_next_end(AxisXmlReader *self)
{
	AxisXmlEvent event;

	if (self->mend_ends > 0) {
		self->mend_ends--;
		event = end_of_top(self, self->mend_tag_from, self->mend_tag_from);
		self->end_mended = TRUE;
		return event;
	}
	self->mend_final = FALSE;
	return end_of_top(self, self->mend_tag_from, self->mend_tag_to);
}

/* The end tag at the cursor.  Returns the event, or %AXIS_XML_DONE when
 * the mending mode skipped it (the caller reads on). */
static AxisXmlEvent
read_end(AxisXmlReader *self)
{
	g_autofree gchar *name = NULL;
	gsize tag_from = self->pos;
	guint k;

	self->pos += 2;	/* "</" */
	name = read_name(self);
	if (name == NULL)
		return fail(self, "an end tag has no name");
	skip_space(self);
	if (self->pos >= self->length || self->data[self->pos] != '>')
		return fail(self, "an end tag does not end");
	self->pos++;
	if (self->stack->len > 0 && strcmp(g_ptr_array_index(self->stack, self->stack->len - 1), name) == 0)
		return end_of_top(self, tag_from, self->pos);
	if (!self->mend)
		return fail(self, "an end tag does not match the element it would end");
	/* A void element's own end tag: it ended at its start; skipped, and not
	 * a mend. */
	if (void_element(name))
		return AXIS_XML_DONE;
	for (k = self->stack->len; k > 1; k--) {
		if (strcmp(g_ptr_array_index(self->stack, k - 2), name) == 0)
			break;
	}
	if (k <= 1) {
		/* Mend 2: an end tag that matches no open element is skipped. */
		if (!count_mend(self))
			return fail_bound(self, "the document has more mends than the limit");
		return AXIS_XML_DONE;
	}
	/* Mend 3: the element at k - 2 is open, below the current one: every
	 * element above it ends, in order, then it. */
	self->mend_ends = self->stack->len - (k - 1);
	if (self->mends + self->mend_ends > AXIS_XML_MEND_MAX_MENDS)
		return fail_bound(self, "the document has more mends than the limit");
	self->mends += self->mend_ends;
	self->mend_final = TRUE;
	self->mend_tag_from = tag_from;
	self->mend_tag_to = self->pos;
	g_free(self->mend_cause);
	self->mend_cause = g_steal_pointer(&name);
	return mend_next_end(self);
}

/* ── Events ─────────────────────────────────────────────────────── */

AxisXmlEvent
axis_xml_reader_next(AxisXmlReader *self)
{
	g_return_val_if_fail(self != NULL, AXIS_XML_ERROR);

	if (self->finished)
		return self->last;
	self->end_mended = FALSE;
	if (!self->checked) {
		self->checked = TRUE;
		if (self->length > self->limits.max_bytes)
			return fail_bound(self, "the document is larger than the limit");
		if (self->limits.xhtml && self->length >= 2 &&
		    (memcmp(self->data, "\xfe\xff", 2) == 0 || memcmp(self->data, "\xff\xfe", 2) == 0))
			return fail(self, "the document is written in an encoding that Axis does not read (UTF-16)");
		if (!bytes_ok(self->data, self->length))
			return fail(self, "the document is not UTF-8 text, or holds a character XML does not allow");
		if (self->length >= 3 && memcmp(self->data, "\xef\xbb\xbf", 3) == 0)
			self->pos = 3;
		/* Strictly the declaration comes first; a script that printed a line
		 * break before it is forgiven, but not in the XHTML mode, whose
		 * documents the repair of a copy may edit. */
		if (!self->limits.xhtml)
			skip_space(self);
		if (at(self, "<?xml") && self->pos + 5 < self->length && is_space(self->data[self->pos + 5])) {
			const gchar *why = read_declaration(self);

			if (why != NULL)
				return fail(self, why);
		}
	}
	if (self->pending_end) {
		self->pending_end = FALSE;
		return end_of_top(self, self->tag_to, self->tag_to);
	}
	if (self->mend_final)
		return mend_next_end(self);
	while (TRUE) {
		gsize start;

		if (self->pos >= self->length) {
			if (self->stack->len > 0)
				return fail(self, "the document ends before its root element does");
			if (!self->root_seen)
				return fail(self, "the document has no root element");
			self->finished = TRUE;
			self->last = AXIS_XML_DONE;
			return AXIS_XML_DONE;
		}
		if (self->data[self->pos] != '<') {
			gssize next = find(self, self->pos, "<");
			gsize to = next >= 0 ? (gsize)next : self->length;
			const gchar *why;
			gsize i;

			start = self->pos;
			self->pos = to;
			if (self->stack->len == 0) {
				for (i = start; i < to; i++) {
					if (!is_space(self->data[i]))
						return fail(self, "there is text outside the root element");
				}
				continue;
			}
			for (i = start; i + 3 <= to; i++) {
				if (self->data[i] == ']' && memcmp(self->data + i, "]]>", 3) == 0)
					return fail(self, "text holds \"]]>\" outside a CDATA section");
			}
			g_string_truncate(self->text, 0);
			why = decode(self, start, to, FALSE, self->text);
			if (why != NULL)
				return fail(self, why);
			self->depth = self->stack->len;
			self->last = AXIS_XML_TEXT;
			return AXIS_XML_TEXT;
		}
		if (at(self, "<?")) {
			/* A processing instruction: skipped, never acted on; the
			 * declaration is only at the very start. */
			gssize end = find(self, self->pos + 2, "?>");

			if (end < 0)
				return fail(self, "a processing instruction does not end");
			if (self->pos + 5 <= self->length && g_ascii_strncasecmp(self->data + self->pos + 2, "xml", 3) == 0 &&
			    (self->pos + 5 == (gsize)end || is_space(self->data[self->pos + 5]))) {
				if (!self->mend)
					return fail(self, "an XML declaration is not at the start");
				/* Mend 1: an XML declaration after the start is skipped. */
				if (!count_mend(self))
					return fail_bound(self, "the document has more mends than the limit");
			}
			self->pos = (gsize)end + 2;
			continue;
		}
		if (at(self, "<!--")) {
			gssize end = find(self, self->pos + 4, "-->");

			if (end < 0)
				return fail(self, "a comment does not end");
			self->pos = (gsize)end + 3;
			continue;
		}
		if (at(self, "<![CDATA[")) {
			gssize end = find(self, self->pos + 9, "]]>");

			if (self->stack->len == 0)
				return fail(self, "there is text outside the root element");
			if (end < 0)
				return fail(self, "a CDATA section does not end");
			g_string_truncate(self->text, 0);
			g_string_append_len(self->text, self->data + self->pos + 9, (gssize)((gsize)end - self->pos - 9));
			self->pos = (gsize)end + 3;
			self->depth = self->stack->len;
			self->last = AXIS_XML_TEXT;
			return AXIS_XML_TEXT;
		}
		if (self->limits.xhtml && at(self, "<!DOCTYPE")) {
			const gchar *why = read_doctype(self);

			if (why != NULL)
				return fail(self, why);
			continue;
		}
		if (at(self, "<!DOCTYPE") || at(self, "<!doctype"))
			return fail(self, "the document has a document type declaration (entities and external references are "
				"not read)");
		if (at(self, "<!"))
			return fail(self, "the document has a declaration this reader does not read");
		if (at(self, "</")) {
			AxisXmlEvent event = read_end(self);

			/* Skipped by the mending mode. */
			if (event == AXIS_XML_DONE)
				continue;
			return event;
		}
		return read_start(self);
	}
}

/* ── What an event holds ────────────────────────────────────────── */

const gchar *
axis_xml_reader_name(AxisXmlReader *self)
{
	return self->last == AXIS_XML_START || self->last == AXIS_XML_END ? self->name : NULL;
}

guint
axis_xml_reader_depth(AxisXmlReader *self)
{
	return self->depth;
}

guint
axis_xml_reader_n_attributes(AxisXmlReader *self)
{
	return self->last == AXIS_XML_START ? self->attributes->len : 0;
}

const gchar *
axis_xml_reader_attribute_name(
	AxisXmlReader *self,
	guint          index
){
	if (self->last != AXIS_XML_START || index >= self->attributes->len)
		return NULL;
	return g_array_index(self->attributes, Attribute, index).name;
}

const gchar *
axis_xml_reader_attribute_value(
	AxisXmlReader *self,
	guint          index
){
	if (self->last != AXIS_XML_START || index >= self->attributes->len)
		return NULL;
	return g_array_index(self->attributes, Attribute, index).value;
}

const gchar *
axis_xml_reader_attribute(
	AxisXmlReader *self,
	const gchar   *local_name
){
	guint i;

	if (self->last != AXIS_XML_START || local_name == NULL)
		return NULL;
	for (i = 0; i < self->attributes->len; i++) {
		const Attribute *a = &g_array_index(self->attributes, Attribute, i);

		if (strcmp(axis_xml_local_name(a->name), local_name) == 0)
			return a->value;
	}
	return NULL;
}

const gchar *
axis_xml_reader_text(
	AxisXmlReader *self,
	gsize         *length
){
	if (self->last != AXIS_XML_TEXT) {
		if (length != NULL)
			*length = 0;
		return NULL;
	}
	if (length != NULL)
		*length = self->text->len;
	return self->text->str;
}

const gchar *
axis_xml_reader_error(AxisXmlReader *self)
{
	return self->error;
}

gboolean
axis_xml_reader_tag_span(
	AxisXmlReader *self,
	gsize         *from,
	gsize         *to
){
	if (self->last != AXIS_XML_START && self->last != AXIS_XML_END)
		return FALSE;
	*from = self->tag_from;
	*to = self->tag_to;
	return TRUE;
}

gboolean
axis_xml_reader_attribute_span(
	AxisXmlReader *self,
	guint          index,
	gsize         *from,
	gsize         *to
){
	if (self->last != AXIS_XML_START || index >= self->attributes->len)
		return FALSE;
	*from = g_array_index(self->attributes, Attribute, index).from;
	*to = g_array_index(self->attributes, Attribute, index).to;
	return TRUE;
}

gboolean
axis_xml_reader_content_span(
	AxisXmlReader *self,
	gsize         *from,
	gsize         *to
){
	if (self->last != AXIS_XML_END)
		return FALSE;
	*from = self->content_start;
	*to = self->content_end;
	return TRUE;
}

const gchar *
axis_xml_local_name(const gchar *name)
{
	const gchar *colon;

	if (name == NULL)
		return "";
	colon = strrchr(name, ':');
	return colon != NULL ? colon + 1 : name;
}

gboolean
axis_xml_check(
	const gchar         *data,
	gsize                length,
	const AxisXmlLimits *limits,
	const gchar        **problem
){
	g_autoptr(AxisXmlReader) reader = axis_xml_reader_new(data, length, limits);
	AxisXmlEvent event;

	do
		event = axis_xml_reader_next(reader);
	while (event != AXIS_XML_DONE && event != AXIS_XML_ERROR);
	if (problem != NULL)
		*problem = event == AXIS_XML_ERROR ? axis_xml_reader_error(reader) : NULL;
	return event == AXIS_XML_DONE;
}
