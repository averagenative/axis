/*
 * test-book-normalise.c - the normaliser of the MOBI converter, the mending
 * mode of the XML reader, the converter's rules of the rebuild and the check
 * that a copy is shown whole
 * SPDX-License-Identifier: AGPL-3.0-or-later
 *
 * add-books-module, design.md section 6e; tasks 13.6 and 13.7.  No database.
 * The raw EPUBs are made here, in the form libmobi's tool writes them
 * (OEBPS/content.opf, OEBPS/part00000.html and on), with made-up text only;
 * the seeds of the fuzz target (tests/tools/make-raw-epub-seeds.py) are read
 * by /book-normalise/text-kept.  The helper itself is run from
 * $(OUTDIR)/helpers (AXIS_BOOK_HELPERS_DIR) for its exit codes.
 */

#ifndef _GNU_SOURCE
#define _GNU_SOURCE
#endif

#include <errno.h>
#include <fcntl.h>
#include <glib.h>
#include <glib/gstdio.h>
#include <signal.h>
#include <string.h>
#include <sys/resource.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <unistd.h>

#include "axis-test-epub.h"
#include "axis-test-storage.h"
#include "import/axis-book-chapter.h"
#include "import/axis-book-epub.h"
#include "import/axis-book-helpers.h"
#include "import/axis-book-normalise.h"
#include "import/axis-book-shown-whole.h"
#include "import/axis-book-zip-write.h"
#include "indexer/axis-indexer-xml-mend.h"

#define HELPER AXIS_BOOK_HELPERS_DIR "/" AXIS_BOOK_NORMALISE_PROGRAM
#define SEEDS  AXIS_SOURCE_DIR "/tests/fuzz/corpus/fuzz-book-normalise"
#define MIB    (1024 * 1024)

#define CONTAINER \
	"<?xml version=\"1.0\"?><container version=\"1.0\" xmlns=\"urn:oasis:names:tc:opendocument:xmlns:container\">" \
	"<rootfiles><rootfile full-path=\"OEBPS/content.opf\" media-type=\"application/oebps-package+xml\"/>" \
	"</rootfiles></container>"

/* ── Made-up raw EPUBs ──────────────────────────────────────────── */

typedef struct
{
	const gchar *name;	/* under OEBPS/ */
	const gchar *media_type;
	const gchar *properties;
	gboolean     spine;
	const gchar *data;	/* NULL: an item with no entry */
	gsize        length;	/* 0: strlen() */
} Item;

static GByteArray *
gif_of(guint16 width, guint16 height)
{
	GByteArray *b = g_byte_array_new();
	guint8 screen[7] = { (guint8)width, (guint8)(width >> 8), (guint8)height, (guint8)(height >> 8), 0, 0, 0 };
	guint8 descriptor[10] = { 0x2c, 0, 0, 0, 0, (guint8)width, (guint8)(width >> 8), (guint8)height,
		(guint8)(height >> 8), 0 };
	static const guint8 data[] = { 2, 2, 0x4c, 0x01, 0 };

	g_byte_array_append(b, (const guint8 *)"GIF89a", 6);
	g_byte_array_append(b, screen, 7);
	g_byte_array_append(b, descriptor, 10);
	g_byte_array_append(b, data, sizeof(data));
	g_byte_array_append(b, (const guint8 *)";", 1);
	return b;
}

static GByteArray *
jpeg_of(guint16 width, guint16 height)
{
	GByteArray *b = g_byte_array_new();
	guint8 sof[11] = { 0xff, 0xc0, 0, 11, 8, (guint8)(height >> 8), (guint8)height, (guint8)(width >> 8),
		(guint8)width, 1, 0 };

	g_byte_array_append(b, (const guint8 *)"\xff\xd8", 2);
	g_byte_array_append(b, sof, sizeof(sof));
	g_byte_array_append(b, (const guint8 *)"\xff\xd9", 2);
	return b;
}

/* A raw EPUB as libmobi's tool writes one: "mimetype", the container, the
 * items under OEBPS/ (ids item1 and on), then OEBPS/content.opf, of OPF
 * 2.0, "The Copper Lanterns" by Ann Example in English, with @metadata
 * after its own. */
static GByteArray *
raw_book(
	const Item  *items,
	guint        n,
	const gchar *metadata
){
	g_autoptr(AxisBookZipWriter) zip = axis_book_zip_writer_new_memory();
	g_autoptr(GString) opf = g_string_new("<?xml version=\"1.0\"?>\n<package version=\"2.0\" "
	                                      "xmlns=\"http://www.idpf.org/2007/opf\" unique-identifier=\"uid\">"
	                                      "<metadata xmlns:dc=\"http://purl.org/dc/elements/1.1/\">"
	                                      "<dc:title>The Copper Lanterns</dc:title><dc:creator>Ann Example</dc:creator>"
	                                      "<dc:language>en</dc:language><dc:identifier id=\"uid\">0001</dc:identifier>");
	const gchar *toc = NULL;
	guint i;

	g_assert_true(axis_book_zip_writer_add(zip, "mimetype", (const guint8 *)"application/epub+zip", 20, FALSE));
	g_assert_true(axis_book_zip_writer_add(zip, "META-INF/container.xml", (const guint8 *)CONTAINER,
	                                       strlen(CONTAINER), TRUE));
	if (metadata != NULL)
		g_string_append(opf, metadata);
	g_string_append(opf, "</metadata><manifest>");
	for (i = 0; i < n; i++) {
		g_string_append_printf(opf, "<item id=\"item%u\" href=\"%s\" media-type=\"%s\"", i + 1, items[i].name,
		                       items[i].media_type);
		if (items[i].properties != NULL)
			g_string_append_printf(opf, " properties=\"%s\"", items[i].properties);
		g_string_append(opf, "/>");
		if (strcmp(items[i].media_type, "application/x-dtbncx+xml") == 0)
			toc = "x";
		if (items[i].data != NULL) {
			g_autofree gchar *name = g_strdup_printf("OEBPS/%s", items[i].name);

			g_assert_true(axis_book_zip_writer_add(zip, name, (const guint8 *)items[i].data,
			                                       items[i].length > 0 ? items[i].length : strlen(items[i].data),
			                                       TRUE));
		}
	}
	g_string_append(opf, "</manifest><spine");
	for (i = 0; toc != NULL && i < n; i++) {
		if (strcmp(items[i].media_type, "application/x-dtbncx+xml") == 0)
			g_string_append_printf(opf, " toc=\"item%u\"", i + 1);
	}
	g_string_append(opf, ">");
	for (i = 0; i < n; i++) {
		if (items[i].spine)
			g_string_append_printf(opf, "<itemref idref=\"item%u\"/>", i + 1);
	}
	g_string_append(opf, "</spine></package>\n");
	g_assert_true(axis_book_zip_writer_add(zip, "OEBPS/content.opf", (const guint8 *)opf->str, opf->len, TRUE));
	g_assert_true(axis_book_zip_writer_finish(zip));
	return axis_book_zip_writer_steal(zip);
}

/* Old Mobipocket HTML around @body, as libmobi writes it. */
static gchar *
html(const gchar *body)
{
	return g_strdup_printf("<html><head><guide><reference type=\"toc\" title=\"Contents\" href=\"#top\" /></guide>"
	                       "</head><body>%s</body></html>", body);
}

/* A book of @n raw parts, each an old Mobipocket body, and pic.gif and
 * pic.jpg (items n + 1 and n + 2). */
static GByteArray *
raw_parts(
	const gchar *const *bodies,
	guint               n
){
	g_autoptr(GByteArray) gif = gif_of(2, 2);
	g_autoptr(GByteArray) jpeg = jpeg_of(4, 3);
	g_autoptr(GPtrArray) texts = g_ptr_array_new_with_free_func(g_free);
	g_autofree Item *items = g_new0(Item, n + 2);
	guint i;

	for (i = 0; i < n; i++) {
		g_ptr_array_add(texts, html(bodies[i]));
		g_ptr_array_add(texts, g_strdup_printf("part%05u.html", i));
		items[i].name = g_ptr_array_index(texts, texts->len - 1);
		items[i].media_type = "application/xhtml+xml";
		items[i].spine = TRUE;
		items[i].data = g_ptr_array_index(texts, texts->len - 2);
	}
	items[n].name = "pic.gif";
	items[n].media_type = "image/gif";
	items[n].data = (const gchar *)gif->data;
	items[n].length = gif->len;
	items[n + 1].name = "pic.jpg";
	items[n + 1].media_type = "image/jpeg";
	items[n + 1].data = (const gchar *)jpeg->data;
	items[n + 1].length = jpeg->len;
	return raw_book(items, n + 2, NULL);
}

static GByteArray *
raw_one(const gchar *body)
{
	const gchar *bodies[1];

	bodies[0] = body;
	return raw_parts(bodies, 1);
}

static GByteArray *
raw_two(
	const gchar *first,
	const gchar *second
){
	const gchar *bodies[2];

	bodies[0] = first;
	bodies[1] = second;
	return raw_parts(bodies, 2);
}

/* A raw part whose bytes are given whole (not wrapped), with pic.gif. */
static GByteArray *
raw_whole(const gchar *part)
{
	g_autoptr(GByteArray) gif = gif_of(2, 2);
	Item items[2];

	memset(items, 0, sizeof(items));
	items[0].name = "part00000.html";
	items[0].media_type = "application/xhtml+xml";
	items[0].spine = TRUE;
	items[0].data = part;
	items[1].name = "pic.gif";
	items[1].media_type = "image/gif";
	items[1].data = (const gchar *)gif->data;
	items[1].length = gif->len;
	return raw_book(items, 2, NULL);
}

/* ── Running it, and reading what it wrote ──────────────────────── */

static gint
norm(
	GByteArray               *raw,
	const gchar              *words,
	guint                     test,
	GByteArray              **out,
	AxisBookNormaliseReport  *report
){
	AxisBookNormaliseOptions options;
	AxisBookNormaliseReport own;
	GByteArray *bytes = NULL;
	gint code;

	memset(&options, 0, sizeof(options));
	options.test = test;
	code = axis_book_normalise_bytes(raw->data, raw->len, words, words != NULL ? strlen(words) : 0, &options, &bytes,
	                                 report != NULL ? report : &own);
	if (out != NULL)
		*out = bytes;
	else if (bytes != NULL)
		g_byte_array_unref(bytes);
	return code;
}

/* The normaliser's output for @raw, which must be accepted. */
static GByteArray *
norm_ok(
	GByteArray              *raw,
	AxisBookNormaliseReport *report
){
	AxisBookNormaliseReport own;
	GByteArray *out = NULL;
	gint code = norm(raw, NULL, 0, &out, report != NULL ? report : &own);

	if (code != 0)
		g_error("the normaliser refused the book: exit %d, %s", code,
		        (report != NULL ? report : &own)->problem != NULL ? (report != NULL ? report : &own)->problem : "");
	return out;
}

/* An entry of an EPUB that Axis wrote, by its name. */
static gchar *
entry_of(
	GByteArray  *epub,
	const gchar *name,
	gsize       *length
){
	AxisBookMemorySource src;
	g_autoptr(AxisBookEpub) e = NULL;
	const gchar *problem = NULL;
	gchar *bytes = NULL;
	gsize n = 0;
	gint item;

	axis_book_source_init_memory(&src, epub->data, epub->len);
	g_assert_cmpint(axis_book_epub_open(&src.source, &e, &problem), ==, AXIS_BOOK_FILE_OK);
	g_assert_cmpint(axis_book_epub_read_structure(e, &problem), ==, AXIS_BOOK_FILE_OK);
	if (strcmp(name, "OEBPS/package.opf") == 0) {
		const gchar *package = axis_book_epub_get_package(e, &n);

		if (length != NULL)
			*length = n;
		return g_strndup(package, n);
	}
	item = axis_book_epub_find_item(e, name);
	if (item < 0)
		return NULL;
	g_assert_cmpint(axis_book_epub_read_item(e, &src.source, (guint)item, 64 * MIB, &bytes, &n, &problem), ==,
	                AXIS_BOOK_FILE_OK);
	if (length != NULL)
		*length = n;
	return bytes;
}

static gchar *
part_of(
	GByteArray *epub,
	guint       k
){
	g_autofree gchar *name = g_strdup_printf("OEBPS/text/part%04u.xhtml", k);

	return entry_of(epub, name, NULL);
}

static guint
parts_in(GByteArray *epub)
{
	AxisBookMemorySource src;
	g_autoptr(AxisBookEpub) e = NULL;
	const gchar *problem = NULL;

	axis_book_source_init_memory(&src, epub->data, epub->len);
	g_assert_cmpint(axis_book_epub_open(&src.source, &e, &problem), ==, AXIS_BOOK_FILE_OK);
	g_assert_cmpint(axis_book_epub_read_structure(e, &problem), ==, AXIS_BOOK_FILE_OK);
	return axis_book_epub_get_n_spine(e);
}

/* A part's text outside head, as written: with Axis's notes or without. */
static void
text_into(
	const gchar *xhtml,
	gboolean     notes,
	GString     *out
){
	AxisXmlLimits limits;
	g_autoptr(AxisXmlReader) reader = NULL;
	AxisXmlEvent event;
	guint skip = 0;

	memset(&limits, 0, sizeof(limits));
	limits.xhtml = TRUE;
	limits.max_bytes = 64 * MIB;
	limits.max_elements = 2000000;
	reader = axis_xml_reader_new(xhtml, strlen(xhtml), &limits);
	while ((event = axis_xml_reader_next(reader)) != AXIS_XML_DONE) {
		g_assert_cmpint(event, !=, AXIS_XML_ERROR);
		if (event == AXIS_XML_START) {
			const gchar *class_name = axis_xml_reader_attribute(reader, "class");

			if (skip == 0 && (strcmp(axis_xml_reader_name(reader), "head") == 0 ||
			    (!notes && (g_strcmp0(class_name, AXIS_BOOK_NOTE_CLASS) == 0 ||
			                g_strcmp0(class_name, AXIS_BOOK_ADDRESS_CLASS) == 0))))
				skip = axis_xml_reader_depth(reader);
		} else if (event == AXIS_XML_END) {
			if (skip > 0 && axis_xml_reader_depth(reader) == skip)
				skip = 0;
		} else if (skip == 0) {
			gsize n = 0;
			const gchar *t = axis_xml_reader_text(reader, &n);

			g_string_append_len(out, t, (gssize)n);
		}
	}
}

static gchar *
text_of(
	GByteArray *epub,
	gboolean    notes
){
	GString *out = g_string_new(NULL);
	guint n = parts_in(epub);
	guint k;

	for (k = 1; k <= n; k++) {
		g_autofree gchar *xhtml = part_of(epub, k);

		text_into(xhtml, notes, out);
	}
	return g_string_free(out, FALSE);
}

/* Whether @needles are in @haystack in this order. */
static gboolean
in_order(
	const gchar        *haystack,
	const gchar *const *needles
){
	const gchar *at = haystack;
	guint i;

	for (i = 0; needles[i] != NULL; i++) {
		at = strstr(at, needles[i]);
		if (at == NULL)
			return FALSE;
		at += strlen(needles[i]);
	}
	return TRUE;
}

static guint
count_of(
	const gchar *haystack,
	const gchar *needle
){
	guint n = 0;
	const gchar *at = haystack;

	while ((at = strstr(at, needle)) != NULL) {
		n++;
		at += strlen(needle);
	}
	return n;
}

/* The events of the mending mode over @doc, written one a line: "<name",
 * ">name" (">name*" for an end a mend made, with its cause), "'text". */
static gchar *
mend_events(
	const gchar *doc,
	guint       *mends,
	gboolean    *refused
){
	g_autoptr(AxisXmlReader) reader = axis_xml_mend_reader_new(doc, strlen(doc), NULL, 0);
	GString *out = g_string_new(NULL);
	AxisXmlEvent event;

	*refused = FALSE;
	while ((event = axis_xml_reader_next(reader)) != AXIS_XML_DONE) {
		if (event == AXIS_XML_ERROR) {
			*refused = TRUE;
			break;
		}
		if (event == AXIS_XML_START) {
			g_string_append_printf(out, "<%s\n", axis_xml_reader_name(reader));
		} else if (event == AXIS_XML_END) {
			if (axis_xml_mend_reader_end_mended(reader))
				g_string_append_printf(out, ">%s*%s\n", axis_xml_reader_name(reader),
				                       axis_xml_mend_reader_mend_cause(reader));
			else
				g_string_append_printf(out, ">%s\n", axis_xml_reader_name(reader));
		} else {
			gsize n = 0;
			const gchar *t = axis_xml_reader_text(reader, &n);

			g_string_append_c(out, '\'');
			g_string_append_len(out, t, (gssize)n);
			g_string_append_c(out, '\n');
		}
	}
	*mends = axis_xml_mend_reader_get_mends(reader);
	return g_string_free(out, FALSE);
}

/* Whether the XHTML mode refuses @doc. */
static gboolean
xhtml_refuses(const gchar *doc)
{
	AxisXmlLimits limits;
	g_autoptr(AxisXmlReader) reader = NULL;
	AxisXmlEvent event;

	memset(&limits, 0, sizeof(limits));
	limits.xhtml = TRUE;
	reader = axis_xml_reader_new(doc, strlen(doc), &limits);
	while ((event = axis_xml_reader_next(reader)) != AXIS_XML_DONE) {
		if (event == AXIS_XML_ERROR)
			return TRUE;
	}
	return FALSE;
}

/* ── The mending mode ───────────────────────────────────────────── */

static void
test_mend(void)
{
	g_autoptr(GByteArray) raw = NULL;
	g_autoptr(GByteArray) out = NULL;
	g_autofree gchar *text = NULL;
	g_autofree gchar *events = NULL;
	g_autoptr(GString) many = g_string_new(NULL);
	AxisBookNormaliseReport report;
	gboolean refused = FALSE;
	guint mends = 0;
	guint i;
	static const gchar *const order[] = { "T", "Stray", "end", "After", NULL };

	/* Mend 3 marks the ends it makes, and names their cause. */
	events = mend_events("<a><b><c>x</a>", &mends, &refused);
	g_assert_false(refused);
	g_assert_cmpstr(events, ==, "<a\n<b\n<c\n'x\n>c*a\n>b*a\n>a\n");
	g_assert_cmpuint(mends, ==, 2);
	g_clear_pointer(&events, g_free);
	/* Mend 2, mend 1; a processing instruction is not counted. */
	events = mend_events("<a>x</b><?xml version=\"1.0\"?><?pi y?>z</a>", &mends, &refused);
	g_assert_false(refused);
	g_assert_cmpstr(events, ==, "<a\n'x\n'z\n>a\n");
	g_assert_cmpuint(mends, ==, 2);
	g_clear_pointer(&events, g_free);

	raw = raw_one("<font><div>T</font></div><p>Stray</b> end</p><?xml version=\"1.0\"?><p>After<?pi x?></p>");
	out = norm_ok(raw, &report);
	g_assert_cmpuint(report.mends, ==, 4);
	text = text_of(out, TRUE);
	g_assert_true(in_order(text, order));
	g_clear_pointer(&raw, g_byte_array_unref);

	/* 10,001 mends in a part: past_bound; 10,000: mended. */
	for (i = 0; i < 10000; i++)
		g_string_append(many, "</x>");
	{
		g_autofree gchar *body = g_strdup_printf("<p>Words%s</p>", many->str);
		g_autofree gchar *more = g_strdup_printf("<p>Words%s</x></p>", many->str);

		raw = raw_one(body);
		g_assert_cmpint(norm(raw, NULL, 0, NULL, &report), ==, AXIS_BOOK_EXIT_DONE);
		g_assert_cmpuint(report.mends, ==, 10000);
		g_clear_pointer(&raw, g_byte_array_unref);
		raw = raw_one(more);
		g_assert_cmpint(norm(raw, NULL, 0, NULL, NULL), ==, AXIS_BOOK_EXIT_PAST_BOUND);
		g_clear_pointer(&raw, g_byte_array_unref);
	}

	/* A document cut short and a bare & are refused. */
	raw = raw_whole("<html><body><p>Cut short");
	g_assert_cmpint(norm(raw, NULL, 0, NULL, NULL), ==, AXIS_BOOK_EXIT_PART_REFUSED);
	g_clear_pointer(&raw, g_byte_array_unref);
	raw = raw_one("<p>Salt & pepper</p>");
	g_assert_cmpint(norm(raw, NULL, 0, NULL, NULL), ==, AXIS_BOOK_EXIT_PART_REFUSED);
}

/* With the mending mode off, the XML reader refuses each as before; and no
 * function of the reader's own file turns it on. */
static void
test_mending_mode_only_here(void)
{
	static const gchar *const docs[] = {
		"<a><b>x</a></b>",
		"<a>x</b></a>",
		"<a><?xml version=\"1.0\"?></a>",
		"<P>x</p>",
		"<p>x<br>y</p>",
		"<p ID=\"a\">x</p><p/>",
		NULL
	};
	guint i;

	for (i = 0; docs[i] != NULL; i++) {
		guint mends = 0;
		gboolean refused = TRUE;
		g_autofree gchar *events = NULL;

		if (i < 5)
			g_assert_true(xhtml_refuses(docs[i]));
		events = mend_events(docs[i], &mends, &refused);
		if (i < 5)
			g_assert_false(refused);
	}
	/* <p ID> is no error of XML's form (two roots are). */
	g_assert_true(xhtml_refuses("<p ID=\"a\">x</p><p/>"));

	/* The mode is set only in its own file, whose every symbol begins
	 * axis_xml_mend_ (make check-book-convert looks for them in axisd,
	 * axis-worker and axis-portal with nm). */
	{
		g_autofree gchar *reader = NULL;
		g_autofree gchar *mend = NULL;

		g_assert_true(g_file_get_contents(AXIS_SOURCE_DIR "/src/indexer/axis-indexer-xml.c", &reader, NULL, NULL));
		g_assert_true(g_file_get_contents(AXIS_SOURCE_DIR "/src/indexer/axis-indexer-xml-mend.c", &mend, NULL,
		                                  NULL));
		g_assert_null(strstr(reader, "->mend = "));
		g_assert_nonnull(strstr(mend, "->mend = TRUE"));
	}
}

static void
test_names_case(void)
{
	g_autoptr(GByteArray) raw = NULL;
	g_autoptr(GByteArray) out = NULL;
	g_autofree gchar *part = NULL;
	g_autofree gchar *text = NULL;
	g_autofree gchar *events = NULL;
	g_autoptr(GString) seventy = g_string_new(NULL);
	gboolean refused = FALSE;
	guint mends = 0;
	guint i;

	raw = raw_one("<SCRIPT>var x = 1;</SCRIPT><P>First</P><P>Second</P><IMG SRC=\"pic.gif\" ALT=\"A gull\">"
	              "<A ID=\"t\"></A><P><A HREF=\"#t\">Back</A></P>");
	out = norm_ok(raw, NULL);
	part = part_of(out, 1);
	text = text_of(out, TRUE);
	g_assert_null(strstr(text, "var x"));
	g_assert_nonnull(strstr(part, "<p>First</p><p>Second</p>"));
	g_assert_nonnull(strstr(part, "<img alt=\"A gull\" src=\"../images/image0001.gif\"/>"));
	g_assert_nonnull(strstr(part, "<a href=\"part0001.xhtml#bk-1\">Back</a>"));
	g_clear_pointer(&raw, g_byte_array_unref);
	g_clear_pointer(&out, g_byte_array_unref);
	g_clear_pointer(&part, g_free);

	/* <P>para</p> seventy times: seventy paragraphs, no refusal. */
	for (i = 0; i < 70; i++)
		g_string_append(seventy, "<P>para</p>");
	raw = raw_one(seventy->str);
	out = norm_ok(raw, NULL);
	part = part_of(out, 1);
	g_assert_cmpuint(count_of(part, "<p>para</p>"), ==, 70);
	g_clear_pointer(&raw, g_byte_array_unref);

	/* Two attributes the same once lowered: refused. */
	raw = raw_one("<p ID=\"a\" id=\"b\">x</p>");
	g_assert_cmpint(norm(raw, NULL, 0, NULL, NULL), ==, AXIS_BOOK_EXIT_PART_REFUSED);

	/* A prefixed name keeps its case; the XHTML mode reads none so. */
	events = mend_events("<Root><Ns:Mixed>x</Ns:Mixed><BR></Root>", &mends, &refused);
	g_assert_false(refused);
	g_assert_cmpstr(events, ==, "<root\n<Ns:Mixed\n'x\n>Ns:Mixed\n<br\n>br\n>root\n");
	g_assert_true(xhtml_refuses("<Root><BR></Root>"));
}

static void
test_void_elements(void)
{
	g_autoptr(GByteArray) raw = NULL;
	g_autoptr(GByteArray) out = NULL;
	g_autofree gchar *part = NULL;
	g_autoptr(GString) many = g_string_new("<p>Lines");
	AxisBookNormaliseReport report;
	guint i;

	raw = raw_one("<p>Line one<br>Line two</p><p><img src=\"pic.gif\" alt=\"A gull\">After the image<hr>After the rule"
	              "</p><p>Closed<br></br>and<img src=\"pic.gif\"></img>closed</p>");
	out = norm_ok(raw, &report);
	g_assert_cmpuint(report.mends, ==, 0);
	part = part_of(out, 1);
	g_assert_nonnull(strstr(part, "<p>Line one<br/>Line two</p>"));
	g_assert_nonnull(strstr(part, "After the image"));
	g_assert_nonnull(strstr(part, "<hr/>"));
	g_assert_nonnull(strstr(part, "After the rule"));
	g_assert_nonnull(strstr(part, "Closed<br/>and<img"));
	g_clear_pointer(&raw, g_byte_array_unref);

	/* 10,001 <br> are no mends. */
	for (i = 0; i < 10001; i++)
		g_string_append(many, "<br>");
	g_string_append(many, "</p>");
	raw = raw_one(many->str);
	g_assert_cmpint(norm(raw, NULL, 0, NULL, &report), ==, AXIS_BOOK_EXIT_DONE);
	g_assert_cmpuint(report.mends, ==, 0);
}

static void
test_c1_references(void)
{
	g_autoptr(GByteArray) raw = NULL;
	g_autoptr(GByteArray) out = NULL;
	g_autofree gchar *part = NULL;
	AxisXmlLimits limits;
	g_autoptr(AxisXmlReader) reader = NULL;
	gsize n = 0;

	raw = raw_one("<p>It&#146;s &#x93;quoted&#x94; and &#129;</p><p><img src=\"missing.gif\" alt=\"&#146;alt\"></p>");
	out = norm_ok(raw, NULL);
	part = part_of(out, 1);
	g_assert_nonnull(strstr(part, "It\xe2\x80\x99s \xe2\x80\x9cquoted\xe2\x80\x9d and \xef\xbf\xbd"));
	g_assert_nonnull(strstr(part, "\xe2\x80\x99" "alt"));
	g_assert_null(strstr(part, "\xc2\x92"));

	/* The XHTML mode gives U+0092 for &#146;. */
	memset(&limits, 0, sizeof(limits));
	limits.xhtml = TRUE;
	reader = axis_xml_reader_new("<p>&#146;</p>", 13, &limits);
	g_assert_cmpint(axis_xml_reader_next(reader), ==, AXIS_XML_START);
	g_assert_cmpint(axis_xml_reader_next(reader), ==, AXIS_XML_TEXT);
	g_assert_cmpstr(axis_xml_reader_text(reader, &n), ==, "\xc2\x92");

	/* With the rule off, the check fails. */
	g_assert_cmpint(norm(raw, NULL, AXIS_BOOK_NORMALISE_TEST_NO_WINDOWS_1252, NULL, NULL), ==,
	                AXIS_BOOK_EXIT_TEXT_CHANGED);
}

/* ── The converter's rules ──────────────────────────────────────── */

static void
test_no_namespace(void)
{
	g_autoptr(GByteArray) raw = NULL;
	g_autoptr(GByteArray) out = NULL;
	g_autofree gchar *part = NULL;
	g_autofree gchar *text = NULL;
	static const gchar *const order[] = { "The Copper Lanterns", "First lantern.", "Second lantern.", "One", "two",
		"small words", NULL };

	raw = raw_two("<a id=\"top\"></a><h1 align=\"center\">The Copper Lanterns</h1><p>First lantern.<mbp:pagebreak/>"
	              "Second lantern.</p><p>One<br></br>two<img src=\"pic.gif\" alt=\"A lantern\"></img></p>"
	              "<font size=\"2\">small words</font>", "<p bgcolor=\"#ffffff\">The end.</p>");
	out = norm_ok(raw, NULL);
	part = part_of(out, 1);
	g_assert_true(g_str_has_prefix(part, "<?xml version=\"1.0\" encoding=\"utf-8\"?>\n<!DOCTYPE html>\n"
	                               "<html xmlns=\"http://www.w3.org/1999/xhtml\" lang=\"en\" xml:lang=\"en\">"));
	g_assert_null(strstr(part, "mbp:"));
	g_assert_null(strstr(part, "align"));
	g_assert_null(strstr(part, "guide"));
	text = text_of(out, TRUE);
	g_assert_true(in_order(text, order));
}

static void
test_other_namespaces(void)
{
	g_autoptr(GByteArray) raw = NULL;
	g_autoptr(GByteArray) out = NULL;
	g_autofree gchar *text = NULL;
	g_autofree gchar *all = NULL;
	static const gchar *const order[] = { "Entry words", "Section words", "Other words", "Last", NULL };

	raw = raw_two("<p><idx:entry>Entry words</idx:entry> <mbp:section>Section words</mbp:section> "
	              "<o:p xmlns:o=\"urn:made-up:office\">Other words</o:p></p><svg:svg><svg:rect/></svg:svg>"
	              "<math:math><math:mi/></math:math><p>Last</p>", "<p>The end.</p>");
	out = norm_ok(raw, NULL);
	text = text_of(out, FALSE);
	g_assert_true(in_order(text, order));
	all = text_of(out, TRUE);
	g_assert_nonnull(strstr(all, "[A drawing that Axis does not show]"));
	g_assert_nonnull(strstr(all, "[A formula that Axis does not show]"));
}

static void
test_unwrap_space(void)
{
	g_autoptr(GByteArray) raw = NULL;
	g_autoptr(GByteArray) out = NULL;
	g_autofree gchar *text = NULL;

	raw = raw_two("<p>one<made>two</made>three</p><p>four<x:y>five</x:y>six</p><p>wo<span>r</span>d<font>s</font></p>",
	              "<p>The end.</p>");
	out = norm_ok(raw, NULL);
	text = text_of(out, TRUE);
	g_assert_nonnull(strstr(text, "one two three"));
	g_assert_nonnull(strstr(text, "four five six"));
	g_assert_nonnull(strstr(text, "words"));
}

static void
test_table_cells_in_place(void)
{
	g_autoptr(GByteArray) raw = NULL;
	g_autoptr(GByteArray) out = NULL;
	g_autofree gchar *part = NULL;
	g_autofree gchar *text = NULL;
	g_autofree gchar *chapter = NULL;
	g_autofree gchar *page = NULL;
	g_autoptr(AxisBookChapter) read = NULL;
	AxisBookChapterContext ctx;
	AxisBookPageContext pctx;
	const gchar *problem = NULL;
	static const gchar *const order[] = { "A", "Loose text", "Quoted", "B", NULL };
	static const gchar body[] = "<table><tr><td>A</td></tr>Loose text<blockquote>Quoted</blockquote><tr><td>B</td>"
		"</tr></table>";

	raw = raw_two(body, "<p>The end.</p>");
	out = norm_ok(raw, NULL);
	part = part_of(out, 1);
	text = text_of(out, TRUE);
	g_assert_true(in_order(text, order));
	g_assert_nonnull(strstr(part, "<td>Loose text<blockquote>Quoted</blockquote></td>"));

	/* The reader's content model, without the flag, moves them after it. */
	chapter = axis_test_epub_chapter(body);
	memset(&ctx, 0, sizeof(ctx));
	ctx.name = "OEBPS/c.xhtml";
	read = axis_book_chapter_read(chapter, strlen(chapter), &ctx, &problem);
	g_assert_nonnull(read);
	memset(&pctx, 0, sizeof(pctx));
	pctx.page = 1;
	page = axis_book_chapter_page_html(read, &pctx);
	g_assert_true(strstr(page, "</table>") < strstr(page, "Loose text"));
}

static void
test_ids_and_links(void)
{
	g_autoptr(GByteArray) raw = NULL;
	g_autoptr(GByteArray) out = NULL;
	g_autofree gchar *part = NULL;
	g_autofree gchar *second = NULL;
	g_autofree gchar *nav = NULL;
	g_autoptr(GString) body = g_string_new(NULL);
	g_autoptr(GString) links = g_string_new(NULL);
	guint i;

	raw = raw_two("<p id=\"a\">A</p><p id=\"b\">B</p><p id=\"c\">C</p><p>Before <span id=\"s\">spanned</span> after</p>"
	              "<p><a href=\"#nowhere\">Nowhere</a></p>",
	              "<p><a href=\"part00000.html#b\">To B</a> <a href=\"part00000.html#s\">To S</a> "
	              "<a href=\"part00000.html\">To the start</a></p>");
	out = norm_ok(raw, NULL);
	part = part_of(out, 1);
	second = part_of(out, 2);
	/* Only targets keep an id, bk-1 on in each part. */
	g_assert_cmpuint(count_of(part, " id="), ==, 2);
	g_assert_nonnull(strstr(part, "<p id=\"bk-1\">B</p>"));
	g_assert_nonnull(strstr(part, "Before <a id=\"bk-2\"></a>spanned after"));
	g_assert_nonnull(strstr(part, "<a>Nowhere</a>"));
	g_assert_nonnull(strstr(second, "<a href=\"part0001.xhtml#bk-1\">To B</a>"));
	g_assert_nonnull(strstr(second, "<a href=\"part0001.xhtml#bk-2\">To S</a>"));
	g_assert_nonnull(strstr(second, "<a href=\"part0001.xhtml\">To the start</a>"));
	g_clear_pointer(&raw, g_byte_array_unref);
	g_clear_pointer(&out, g_byte_array_unref);

	/* A part with 10,001 targets is cut. */
	for (i = 0; i < 10001; i++) {
		g_string_append_printf(body, "<p id=\"t%u\">Line %u</p>", i, i);
		g_string_append_printf(links, "<a href=\"part00000.html#t%u\">%u</a>", i, i);
	}
	raw = raw_two(body->str, links->str);
	out = norm_ok(raw, NULL);
	g_clear_pointer(&part, g_free);
	g_clear_pointer(&second, g_free);
	part = part_of(out, 1);
	second = part_of(out, 2);
	/* The raw part of targets is two new parts (the part of 10,001 links,
	 * past 20,000 nodes, is cut too). */
	g_assert_cmpuint(parts_in(out), >=, 3);
	g_assert_nonnull(strstr(part, "<p id=\"bk-1\">Line 0</p>"));
	g_assert_nonnull(strstr(second, "<p id=\"bk-1\">Line "));
	g_assert_null(strstr(second, "Line 0</p>"));
	g_assert_cmpuint(count_of(part, " id=\"bk-"), <=, AXIS_BOOK_NORMALISE_PART_TARGETS);
	g_clear_pointer(&raw, g_byte_array_unref);
	g_clear_pointer(&out, g_byte_array_unref);

	/* 100,001 targets in the book: past_bound. */
	g_string_truncate(body, 0);
	g_string_truncate(links, 0);
	for (i = 0; i < 100001; i++) {
		g_string_append_printf(body, "<p id=\"t%u\">%u</p>", i, i);
		g_string_append_printf(links, "<a href=\"part00000.html#t%u\">%u</a>", i, i);
	}
	raw = raw_two(body->str, links->str);
	g_assert_cmpint(norm(raw, NULL, 0, NULL, NULL), ==, AXIS_BOOK_EXIT_PAST_BOUND);
	g_clear_pointer(&raw, g_byte_array_unref);

	/* Contents: an entry whose fragment names no id leads to its raw
	 * part's first new part; one to a part outside the spine is left out. */
	{
		Item items[3];
		static const gchar ncx[] = "<?xml version=\"1.0\"?><ncx xmlns=\"http://www.daisy.org/z3986/2005/ncx/\" "
			"version=\"2005-1\"><navMap>"
			"<navPoint id=\"n1\"><navLabel><text>Found</text></navLabel><content src=\"part00000.html#b\"/></navPoint>"
			"<navPoint id=\"n2\"><navLabel><text>Missing</text></navLabel>"
			"<content src=\"part00000.html#missing\"/></navPoint>"
			"<navPoint id=\"n3\"><navLabel><text>Outside</text></navLabel><content src=\"other.html\"/></navPoint>"
			"</navMap></ncx>";
		g_autofree gchar *one = html("<h3>Start</h3><p>A</p><h3 id=\"b\">B</h3><p>More</p>");
		g_autofree gchar *two = html("<p>The end.</p>");

		memset(items, 0, sizeof(items));
		items[0].name = "part00000.html";
		items[0].media_type = "application/xhtml+xml";
		items[0].spine = TRUE;
		items[0].data = one;
		items[1].name = "part00001.html";
		items[1].media_type = "application/xhtml+xml";
		items[1].spine = TRUE;
		items[1].data = two;
		items[2].name = "toc.ncx";
		items[2].media_type = "application/x-dtbncx+xml";
		items[2].data = ncx;
		raw = raw_book(items, 3, NULL);
		out = norm_ok(raw, NULL);
		nav = entry_of(out, "OEBPS/nav.xhtml", NULL);
		g_assert_nonnull(strstr(nav, "<li><a href=\"text/part0001.xhtml#bk-1\">Found</a></li>"
		                        "<li><a href=\"text/part0001.xhtml\">Missing</a></li></ol>"));
		g_assert_null(strstr(nav, "Outside"));
	}
}

/* ── The split ──────────────────────────────────────────────────── */

/* A one-part book with an NCX. */
static GByteArray *
raw_with_contents(
	const gchar *body,
	const gchar *nav_points
){
	g_autofree gchar *part = html(body);
	g_autofree gchar *ncx = g_strdup_printf("<?xml version=\"1.0\"?><ncx xmlns=\"http://www.daisy.org/z3986/2005/ncx/\" "
	                                        "version=\"2005-1\"><navMap>%s</navMap></ncx>", nav_points);
	Item items[2];

	memset(items, 0, sizeof(items));
	items[0].name = "part00000.html";
	items[0].media_type = "application/xhtml+xml";
	items[0].spine = TRUE;
	items[0].data = part;
	items[1].name = "toc.ncx";
	items[1].media_type = "application/x-dtbncx+xml";
	items[1].data = ncx;
	return raw_book(items, 2, NULL);
}

static void
assert_same_twice(GByteArray *raw)
{
	g_autoptr(GByteArray) a = norm_ok(raw, NULL);
	g_autoptr(GByteArray) b = norm_ok(raw, NULL);

	g_assert_cmpuint(a->len, ==, b->len);
	g_assert_cmpint(memcmp(a->data, b->data, a->len), ==, 0);
}

static void
test_split_contents(void)
{
	g_autoptr(GByteArray) raw = NULL;
	g_autoptr(GByteArray) out = NULL;
	g_autofree gchar *nav = NULL;
	g_autofree gchar *p2 = NULL;

	raw = raw_with_contents("<h3 id=\"c1\">One</h3><p>First.</p><mbp:pagebreak/><p>Still first.</p>"
	                        "<h3 id=\"c2\">Two</h3><p>Second.</p><h3 id=\"c3\">Three</h3><p>Third.</p>",
	                        "<navPoint id=\"a\"><navLabel><text>One</text></navLabel>"
	                        "<content src=\"part00000.html#c1\"/></navPoint>"
	                        "<navPoint id=\"b\"><navLabel><text>Two</text></navLabel>"
	                        "<content src=\"part00000.html#c2\"/><navPoint id=\"b1\"><navLabel><text>Three</text>"
	                        "</navLabel><content src=\"part00000.html#c3\"/></navPoint></navPoint>");
	out = norm_ok(raw, NULL);
	g_assert_cmpuint(parts_in(out), ==, 3);
	p2 = part_of(out, 2);
	g_assert_nonnull(strstr(p2, "<h3 id=\"bk-1\">Two</h3><p>Second.</p></body>"));
	nav = entry_of(out, "OEBPS/nav.xhtml", NULL);
	g_assert_nonnull(strstr(nav, "<ol><li><a href=\"text/part0001.xhtml#bk-1\">One</a></li><li><a "
	                        "href=\"text/part0002.xhtml#bk-1\">Two</a><ol><li><a href=\"text/part0003.xhtml#bk-1\">"
	                        "Three</a></li></ol></li></ol>"));
	assert_same_twice(raw);
}

static void
test_split_pagebreaks(void)
{
	g_autoptr(GByteArray) raw = NULL;
	g_autoptr(GByteArray) out = NULL;
	g_autofree gchar *p2 = NULL;

	raw = raw_one("<h1>One</h1><p>First.</p><h1>Still one</h1><p>More.</p><mbp:pagebreak/><h1>Two</h1>"
	              "<p>Second.</p>");
	out = norm_ok(raw, NULL);
	g_assert_cmpuint(parts_in(out), ==, 2);
	p2 = part_of(out, 2);
	g_assert_nonnull(strstr(p2, "<body><h1>Two</h1><p>Second.</p></body>"));
	assert_same_twice(raw);
}

static void
test_split_headings(void)
{
	g_autoptr(GByteArray) raw = NULL;
	g_autoptr(GByteArray) out = NULL;
	g_autofree gchar *nav = NULL;

	raw = raw_one("<p>Before.</p><h1>One</h1><p>First.</p><h2>Two</h2><p>Second.</p><h3>Not a cut</h3><p>Third.</p>");
	out = norm_ok(raw, NULL);
	g_assert_cmpuint(parts_in(out), ==, 3);
	nav = entry_of(out, "OEBPS/nav.xhtml", NULL);
	g_assert_nonnull(strstr(nav, ">Part 1</a>"));
	g_assert_nonnull(strstr(nav, ">One</a>"));
	g_assert_nonnull(strstr(nav, ">Two</a>"));
	assert_same_twice(raw);
}

static void
test_split_size(void)
{
	g_autoptr(GByteArray) raw = NULL;
	g_autoptr(GByteArray) out = NULL;
	g_autoptr(GString) body = g_string_new(NULL);
	g_autofree gchar *text = NULL;
	guint n;
	guint k;
	guint i;

	/* 600 KiB of text with no mark: cut by size. */
	for (i = 0; i < 6000; i++)
		g_string_append_printf(body, "<p>Line %05u of a made-up page of the made-up book, and on it goes.....</p>"
		                       "<p>%s</p>", i, "Words that fill the line.");
	raw = raw_one(body->str);
	out = norm_ok(raw, NULL);
	n = parts_in(out);
	g_assert_cmpuint(n, >=, 3);
	for (k = 1; k <= n; k++) {
		g_autofree gchar *part = part_of(out, k);
		g_autoptr(GString) t = g_string_new(NULL);

		text_into(part, TRUE, t);
		g_assert_cmpuint(t->len, <=, AXIS_BOOK_NORMALISE_PART_TEXT);
	}
	text = text_of(out, TRUE);
	g_assert_nonnull(strstr(text, "Line 05999"));
	assert_same_twice(raw);
	g_clear_pointer(&raw, g_byte_array_unref);

	/* 5,001 parts: past_bound; 5,000: made. */
	g_string_truncate(body, 0);
	for (i = 0; i < 5000; i++)
		g_string_append_printf(body, "<h1>%u</h1>", i);
	raw = raw_one(body->str);
	g_assert_cmpint(norm(raw, NULL, 0, NULL, NULL), ==, AXIS_BOOK_EXIT_DONE);
	g_clear_pointer(&raw, g_byte_array_unref);
	g_string_append(body, "<h1>One more</h1>");
	raw = raw_one(body->str);
	g_assert_cmpint(norm(raw, NULL, 0, NULL, NULL), ==, AXIS_BOOK_EXIT_PAST_BOUND);
}

static void
test_split_recursive(void)
{
	g_autoptr(GByteArray) raw = NULL;
	g_autoptr(GByteArray) out = NULL;
	g_autofree gchar *p1 = NULL;
	g_autofree gchar *p2 = NULL;
	g_autofree gchar *p3 = NULL;
	g_autofree gchar *p4 = NULL;
	g_autoptr(GString) big = g_string_new("<p>");
	guint i;

	/* A lone wrapper is opened; each part in a copy of it. */
	raw = raw_one("<div class=\"x\"><h1>A</h1><p>a</p><h1>B</h1><p>b</p></div>");
	out = norm_ok(raw, NULL);
	g_assert_cmpuint(parts_in(out), ==, 2);
	p1 = part_of(out, 1);
	p2 = part_of(out, 2);
	g_assert_nonnull(strstr(p1, "<body><div><h1>A</h1><p>a</p></div></body>"));
	g_assert_nonnull(strstr(p2, "<body><div><h1>B</h1><p>b</p></div></body>"));
	g_clear_pointer(&raw, g_byte_array_unref);
	g_clear_pointer(&out, g_byte_array_unref);
	g_clear_pointer(&p1, g_free);
	g_clear_pointer(&p2, g_free);

	/* A wrapper that is not lone, holding its targets one and two blocks
	 * down; its id in its first part only; an empty a target begins a part,
	 * and one with no text is joined to the next. */
	raw = raw_with_contents("<p>Intro</p><div id=\"w\"><p id=\"t1\">One</p><div><p id=\"t2\">Two</p>"
	                        "<p id=\"t3\">Three</p></div></div><a id=\"t4\"></a><a id=\"t5\"></a><p>Five</p>"
	                        "<p><a href=\"#w\">To the wrapper</a></p>",
	                        "<navPoint id=\"a\"><navLabel><text>1</text></navLabel><content src=\"part00000.html#t1\"/>"
	                        "</navPoint><navPoint id=\"b\"><navLabel><text>2</text></navLabel>"
	                        "<content src=\"part00000.html#t2\"/></navPoint><navPoint id=\"c\"><navLabel><text>3</text>"
	                        "</navLabel><content src=\"part00000.html#t3\"/></navPoint><navPoint id=\"d\"><navLabel>"
	                        "<text>4</text></navLabel><content src=\"part00000.html#t4\"/></navPoint>"
	                        "<navPoint id=\"e\"><navLabel><text>5</text></navLabel>"
	                        "<content src=\"part00000.html#t5\"/></navPoint>");
	out = norm_ok(raw, NULL);
	g_assert_cmpuint(parts_in(out), ==, 5);
	p2 = part_of(out, 2);
	p3 = part_of(out, 3);
	p4 = part_of(out, 4);
	g_assert_nonnull(strstr(p2, "<body><div id=\"bk-1\"><p id=\"bk-2\">One</p></div></body>"));
	g_assert_nonnull(strstr(p3, "<body><div><div><p id=\"bk-1\">Two</p></div></div></body>"));
	g_assert_nonnull(strstr(p4, "<body><div><div><p id=\"bk-1\">Three</p></div></div></body>"));
	g_clear_pointer(&p1, g_free);
	p1 = part_of(out, 5);
	g_assert_nonnull(strstr(p1, "<body><a id=\"bk-1\"></a><a id=\"bk-2\"></a><p>Five</p>"
	                        "<p><a href=\"part0002.xhtml#bk-1\">To the wrapper</a></p></body>"));
	g_clear_pointer(&raw, g_byte_array_unref);

	/* A p of more than 256 KiB of text is never cut. */
	for (i = 0; i < 270 * 1024 / 8; i++)
		g_string_append(big, "Words.. ");
	g_string_append(big, "</p>");
	raw = raw_one(big->str);
	g_assert_cmpint(norm(raw, NULL, 0, NULL, NULL), ==, AXIS_BOOK_EXIT_PAST_BOUND);
}

/* ── Images, output and package ─────────────────────────────────── */

static void
test_images(void)
{
	g_autoptr(GByteArray) gif = gif_of(3, 2);
	g_autoptr(GByteArray) jpeg = jpeg_of(8, 6);
	g_autoptr(GByteArray) raw = NULL;
	g_autoptr(GByteArray) out = NULL;
	g_autofree gchar *part = NULL;
	g_autofree gchar *opf = NULL;
	g_autofree gchar *copy = NULL;
	g_autofree gchar *body = html("<p><img src=\"a.jpg\" alt=\"A jar\"><img src=\"b.gif\" alt=\"A bird\">"
	                              "<img src=\"c.bmp\" alt=\"A bitmap\"><img src=\"d.svg\" alt=\"A sketch\">"
	                              "<img src=\"none.png\" alt=\"Nothing\"></p><p>Words.</p>");
	g_autofree gchar *end = html("<p>The end.</p>");
	AxisBookNormaliseReport report;
	Item items[6];
	gsize length = 0;

	memset(items, 0, sizeof(items));
	items[0].name = "part00000.html";
	items[0].media_type = "application/xhtml+xml";
	items[0].spine = TRUE;
	items[0].data = body;
	items[1].name = "part00001.html";
	items[1].media_type = "application/xhtml+xml";
	items[1].spine = TRUE;
	items[1].data = end;
	items[2].name = "a.jpg";
	items[2].media_type = "image/jpeg";
	items[2].data = (const gchar *)jpeg->data;
	items[2].length = jpeg->len;
	items[3].name = "b.gif";
	items[3].media_type = "image/gif";
	items[3].data = (const gchar *)gif->data;
	items[3].length = gif->len;
	items[4].name = "c.bmp";
	items[4].media_type = "image/bmp";
	items[4].data = "BM\x36\0\0\0\0\0\0\0\x36\0\0\0";
	items[4].length = 14;
	items[5].name = "d.svg";
	items[5].media_type = "image/svg+xml";
	items[5].data = "<svg xmlns=\"http://www.w3.org/2000/svg\"><rect width=\"1\" height=\"1\"/></svg>";
	raw = raw_book(items, 6, "<meta name=\"cover\" content=\"item4\"/>");
	out = norm_ok(raw, &report);
	g_assert_cmpuint(report.images, ==, 2);
	g_assert_cmpuint(report.images_dropped, ==, 2);
	part = part_of(out, 1);
	g_assert_nonnull(strstr(part, "<img alt=\"A jar\" src=\"../images/image0001.jpg\"/>"
	                        "<img alt=\"A bird\" src=\"../images/image0002.gif\"/>"
	                        "<span class=\"book-note\">A bitmap</span><span class=\"book-note\">A sketch</span>"
	                        "<span class=\"book-note\">Nothing</span>"));
	copy = entry_of(out, "OEBPS/images/image0001.jpg", &length);
	g_assert_cmpuint(length, ==, jpeg->len);
	g_assert_cmpint(memcmp(copy, jpeg->data, length), ==, 0);
	g_clear_pointer(&copy, g_free);
	copy = entry_of(out, "OEBPS/images/image0002.gif", &length);
	g_assert_cmpuint(length, ==, gif->len);
	g_assert_cmpint(memcmp(copy, gif->data, length), ==, 0);
	opf = entry_of(out, "OEBPS/package.opf", NULL);
	g_assert_nonnull(strstr(opf, "<item id=\"image0002\" href=\"images/image0002.gif\" media-type=\"image/gif\" "
	                        "properties=\"cover-image\"/>"));
}

/* The entry's name an img's src names, from OEBPS/text/. */
static gboolean
images_named(
	GByteArray  *epub,
	const gchar *part
){
	const gchar *at = part;

	while ((at = strstr(at, " src=\"../")) != NULL) {
		const gchar *from = at + 9;
		const gchar *to = strchr(from, '"');
		g_autofree gchar *name = g_strdup_printf("OEBPS/%.*s", (gint)(to - from), from);
		g_autofree gchar *bytes = entry_of(epub, name, NULL);

		if (bytes == NULL)
			return FALSE;
		at = to;
	}
	return TRUE;
}

static void
test_output(void)
{
	g_autoptr(GByteArray) raw = NULL;
	g_autoptr(GByteArray) out = NULL;
	g_autofree gchar *opf = NULL;
	guint n;
	guint k;

	raw = raw_one("<h1>One</h1><p>First <img src=\"pic.gif\" alt=\"A gull\"> words.</p><h1>Two</h1>"
	              "<p><img src=\"pic.jpg\"></p><p>Second.</p>");
	out = norm_ok(raw, NULL);
	/* mimetype first and stored. */
	g_assert_cmpint(memcmp(out->data, "PK\003\004", 4), ==, 0);
	g_assert_cmpuint(out->data[8], ==, 0);
	g_assert_cmpint(memcmp(out->data + 30, "mimetypeapplication/epub+zip", 28), ==, 0);
	n = parts_in(out);
	g_assert_cmpuint(n, ==, 2);
	for (k = 1; k <= n; k++) {
		g_autofree gchar *part = part_of(out, k);

		g_assert_true(g_str_has_prefix(part, "<?xml version=\"1.0\" encoding=\"utf-8\"?>"));
		g_assert_null(strstr(part, "<body id"));
		g_assert_true(images_named(out, part));
	}
	opf = entry_of(out, "OEBPS/package.opf", NULL);
	g_assert_nonnull(strstr(opf, "<dc:language>en</dc:language>"));
	assert_same_twice(raw);
}

static void
test_package(void)
{
	g_autoptr(GByteArray) raw = raw_one("<p>Words.</p>");
	g_autoptr(GByteArray) other = raw_one("<p>Other words.</p>");
	g_autoptr(GByteArray) out = NULL;
	g_autofree gchar *opf = NULL;
	g_autofree gchar *again = NULL;
	gchar *uid;
	static const gchar words[] = "title The Brass Compass\nauthor Ann Example\nauthor Ben Sample\nlanguage fr\n"
		"isbn 9780000000002\nsha256 00112233445566778899aabbccddeeff00112233445566778899aabbccddeeff\n"
		"modified 2026-12-01T10:00:00Z\nunknown word\n";

	g_assert_cmpint(norm(raw, words, 0, &out, NULL), ==, AXIS_BOOK_EXIT_DONE);
	opf = entry_of(out, "OEBPS/package.opf", NULL);
	g_assert_nonnull(strstr(opf, "<dc:identifier id=\"uid\">urn:uuid:00112233-4455-8677-8899-aabbccddeeff"
	                        "</dc:identifier><dc:identifier>urn:isbn:9780000000002</dc:identifier>"
	                        "<dc:title>The Brass Compass</dc:title><dc:creator>Ann Example</dc:creator>"
	                        "<dc:creator>Ben Sample</dc:creator><dc:language>fr</dc:language>"
	                        "<meta property=\"dcterms:modified\">2026-12-01T10:00:00Z</meta>"));
	uid = strstr(opf, "urn:uuid:");
	g_clear_pointer(&out, g_byte_array_unref);
	/* The same file, another raw EPUB: the same identifier. */
	g_assert_cmpint(norm(other, words, 0, &out, NULL), ==, AXIS_BOOK_EXIT_DONE);
	again = entry_of(out, "OEBPS/package.opf", NULL);
	g_assert_cmpint(strncmp(strstr(again, "urn:uuid:"), uid, 45), ==, 0);
	g_clear_pointer(&out, g_byte_array_unref);
	g_clear_pointer(&opf, g_free);
	/* No words: what the file said. */
	g_assert_cmpint(norm(raw, "", 0, &out, NULL), ==, AXIS_BOOK_EXIT_DONE);
	opf = entry_of(out, "OEBPS/package.opf", NULL);
	g_assert_nonnull(strstr(opf, "<dc:title>The Copper Lanterns</dc:title><dc:creator>Ann Example</dc:creator>"
	                        "<dc:language>en</dc:language><meta property=\"dcterms:modified\">"
	                        "2000-01-01T00:00:00Z</meta>"));
	g_assert_nonnull(strstr(opf, "urn:uuid:"));
}

/* ── The text check ─────────────────────────────────────────────── */

static void
test_text_check_mended_head(void)
{
	g_autoptr(GByteArray) raw = raw_whole("<html><head><title>T</title><body><p>The whole book</p></body></html>");

	g_assert_cmpint(norm(raw, NULL, 0, NULL, NULL), ==, AXIS_BOOK_EXIT_TEXT_CHANGED);
}

static gint
norm_whole(const gchar *part)
{
	g_autoptr(GByteArray) raw = raw_whole(part);

	return norm(raw, NULL, 0, NULL, NULL);
}

static void
test_text_check_rules(void)
{
	g_autoptr(GString) title = g_string_new(NULL);
	g_autoptr(GString) stripped = g_string_new(NULL);
	g_autoptr(GByteArray) raw = NULL;
	g_autoptr(GByteArray) out = NULL;
	g_autofree gchar *text = NULL;
	g_autofree gchar *part = NULL;
	guint i;

	/* Only XML's four characters of white space are taken out. */
	axis_book_shown_whole_strip(stripped, "a \t\n\rb\xc2\xa0" "c\xe2\x80\x83" "d", 13);
	g_assert_cmpstr(stripped->str, ==, "ab\xc2\xa0" "c\xe2\x80\x83" "d");

	/* References and CDATA give their characters, comments and processing
	 * instructions none; style and script are left out, in capitals too. */
	raw = raw_one("<p>Salt &amp; pepper &#65;&#160;<![CDATA[x<y]]><!-- hidden --><?pi hidden?></p>"
	              "<STYLE>p { color: red }</STYLE><script>var hidden = 1;</script>");
	out = norm_ok(raw, NULL);
	text = text_of(out, TRUE);
	g_assert_nonnull(strstr(text, "Salt & pepper A\xc2\xa0x<y"));
	g_assert_null(strstr(text, "hidden"));
	g_assert_null(strstr(text, "color"));

	/* 256 characters in title pass, 257 fail. */
	for (i = 0; i < 256; i++)
		g_string_append_c(title, 'T');
	{
		g_autofree gchar *ok = g_strdup_printf("<html><head><title>%s</title></head><body><p>Words</p></body></html>",
		                                       title->str);
		g_autofree gchar *past = g_strdup_printf("<html><head><title>%sT</title></head><body><p>Words</p></body>"
		                                         "</html>", title->str);

		g_assert_cmpint(norm_whole(ok), ==, AXIS_BOOK_EXIT_DONE);
		g_assert_cmpint(norm_whole(past), ==, AXIS_BOOK_EXIT_TEXT_CHANGED);
	}
	/* A title ended by a mend at its head's own end tag passes; one that
	 * holds an element does not; text in noscript fails. */
	g_assert_cmpint(norm_whole("<html><head><title>Book</head><body><p>Words</p></body></html>"), ==,
	                AXIS_BOOK_EXIT_DONE);
	g_assert_cmpint(norm_whole("<html><head><title>T<body><p>The whole book</p></body></head></html>"), ==,
	                AXIS_BOOK_EXIT_TEXT_CHANGED);
	g_assert_cmpint(norm_whole("<html><body><p>Words</p><noscript>Hidden words</noscript></body></html>"), ==,
	                AXIS_BOOK_EXIT_TEXT_CHANGED);
	/* The text of a head is left out only for the root's child before body
	 * (S3 of the review of task 13.12): a stray head inside the body is
	 * ignored by a reader, which shows its text, so its text counts, and the
	 * copy that loses it is refused.  The head before the body still passes. */
	g_assert_cmpint(norm_whole("<html><head></head><body><p>Before it.</p><head>Lantern words inside a stray head"
	                           "</head><p>After it.</p></body></html>"), ==, AXIS_BOOK_EXIT_TEXT_CHANGED);
	g_assert_cmpint(norm_whole("<html><body><p>Before it.</p><head>Lantern words</head><p>After it.</p></body></html>"),
	                ==, AXIS_BOOK_EXIT_TEXT_CHANGED);
	g_assert_cmpint(norm_whole("<html><head><title>Book</title></head><body><p>Before it.</p><p>After it.</p>"
	                           "<template>Left out</template></body></html>"), ==, AXIS_BOOK_EXIT_DONE);

	/* The notes and addresses that Axis writes are left out of the new
	 * side. */
	g_clear_pointer(&raw, g_byte_array_unref);
	g_clear_pointer(&out, g_byte_array_unref);
	raw = raw_one("<p>See <a href=\"https://lanterns.example/map\">the map</a>.<img src=\"none.gif\" alt=\"Gone\"></p>");
	out = norm_ok(raw, NULL);
	part = part_of(out, 1);
	g_assert_nonnull(strstr(part, "<a>the map</a> <bdi class=\"book-address\" dir=\"ltr\">"
	                        "[https://lanterns.example/map]</bdi>."));
	g_assert_nonnull(strstr(part, "<span class=\"book-note\">Gone</span>"));
}

/* S4 of the review of task 13.12: a spine part that is not XHTML is in neither
 * side of the text check, so it is refused, not skipped: exit 21. */
static void
test_spine_not_xhtml(void)
{
	static const struct
	{
		const gchar *media_type;
		const gchar *name;
		const gchar *data;
	} others[] = {
		{ "text/html", "part00001.html", "<html><body><p>Words of a second part.</p></body></html>" },
		{ "image/svg+xml", "part00001.svg", "<svg xmlns=\"http://www.w3.org/2000/svg\"><text>Words in a picture</text></svg>" },
	};
	guint i;

	for (i = 0; i < G_N_ELEMENTS(others); i++) {
		g_autofree gchar *first = html("<p>The first part.</p>");
		Item items[2];
		g_autoptr(GByteArray) raw = NULL;

		memset(items, 0, sizeof(items));
		items[0].name = "part00000.html";
		items[0].media_type = "application/xhtml+xml";
		items[0].spine = TRUE;
		items[0].data = first;
		items[1].name = others[i].name;
		items[1].media_type = others[i].media_type;
		items[1].spine = TRUE;
		items[1].data = others[i].data;
		raw = raw_book(items, 2, NULL);
		g_assert_cmpint(norm(raw, NULL, 0, NULL, NULL), ==, AXIS_BOOK_EXIT_PART_REFUSED);
		/* The same book with the second part XHTML passes. */
		items[1].media_type = "application/xhtml+xml";
		g_clear_pointer(&raw, g_byte_array_unref);
		raw = raw_book(items, 2, NULL);
		if (i == 0)
			g_assert_cmpint(norm(raw, NULL, 0, NULL, NULL), ==, AXIS_BOOK_EXIT_DONE);
	}
}

/* N3: a failed self-test is exit 1, never a book's code. */
static void
test_self_test_failure(void)
{
	AxisBookNormaliseOptions options;
	AxisBookNormaliseReport report;

	g_assert_cmpint(axis_book_normalise_self_test(-1, &report), ==, AXIS_BOOK_EXIT_DONE);
	memset(&options, 0, sizeof(options));
	options.test = AXIS_BOOK_NORMALISE_TEST_DROP_RUN;
	g_assert_cmpint(axis_book_normalise_self_test_with(-1, &options, &report), ==, 1);
	g_assert_nonnull(report.problem);
}

static void
test_text_kept(void)
{
	g_autoptr(GByteArray) raw = raw_two("<p>First words.</p><p>Second words.</p>", "<p>Third words.</p>");
	g_autoptr(GDir) dir = NULL;
	const gchar *name;
	guint seeds = 0;
	guint accepted = 0;

	g_assert_cmpint(norm(raw, NULL, 0, NULL, NULL), ==, AXIS_BOOK_EXIT_DONE);
	g_assert_cmpint(norm(raw, NULL, AXIS_BOOK_NORMALISE_TEST_DROP_RUN, NULL, NULL), ==, AXIS_BOOK_EXIT_TEXT_CHANGED);
	g_assert_cmpint(norm(raw, NULL, AXIS_BOOK_NORMALISE_TEST_ADD_RUN, NULL, NULL), ==, AXIS_BOOK_EXIT_TEXT_CHANGED);
	g_assert_cmpint(norm(raw, NULL, AXIS_BOOK_NORMALISE_TEST_SWAP_RUNS, NULL, NULL), ==, AXIS_BOOK_EXIT_TEXT_CHANGED);

	/* Over every seed: what is accepted passed the text check and is shown
	 * whole (both inside the run). */
	dir = g_dir_open(SEEDS, 0, NULL);
	g_assert_nonnull(dir);
	while ((name = g_dir_read_name(dir)) != NULL) {
		g_autofree gchar *path = g_build_filename(SEEDS, name, NULL);
		g_autofree gchar *data = NULL;
		gsize length = 0;
		AxisBookNormaliseReport report;
		gint code;

		g_assert_true(g_file_get_contents(path, &data, &length, NULL));
		code = axis_book_normalise_bytes((const guint8 *)data, length, NULL, 0, NULL, NULL, &report);
		g_assert_true(code == 0 || (code >= 20 && code <= 24));
		seeds++;
		if (code == 0)
			accepted++;
	}
	g_assert_cmpuint(seeds, >=, 10);
	g_assert_cmpuint(accepted, >=, 5);
}

/* ── Shown whole ────────────────────────────────────────────────── */

static gboolean
whole(GByteArray *epub)
{
	AxisBookMemorySource src;
	const gchar *problem = NULL;

	axis_book_source_init_memory(&src, epub->data, epub->len);
	return axis_book_shown_whole(&src.source, &problem);
}

static void
test_shown_whole(void)
{
	g_autoptr(GByteArray) raw = raw_one("<h1>One</h1><p>First.</p><h1>Two</h1><p>Second <a href=\"#x\">link</a>"
	                                    "<span id=\"x\">.</span></p>");
	g_autoptr(GByteArray) out = norm_ok(raw, NULL);
	g_autoptr(GByteArray) cut = NULL;
	g_autoptr(GByteArray) ids = NULL;
	g_autoptr(GString) body = g_string_new("<p>");
	g_autofree gchar *chapter = NULL;
	g_autofree gchar *bad_ids = NULL;
	AxisTestEpubPart part;
	guint i;

	g_assert_true(whole(out));

	/* A stand-in's EPUB whose part the reader cuts is not shown whole. */
	for (i = 0; i < 300 * 1024 / 8; i++)
		g_string_append(body, "Words.. ");
	g_string_append(body, "</p>");
	chapter = axis_test_epub_chapter(body->str);
	memset(&part, 0, sizeof(part));
	part.name = "OEBPS/c.xhtml";
	part.media_type = "application/xhtml+xml";
	part.spine = TRUE;
	part.data = chapter;
	cut = axis_test_epub_build("The Copper Lanterns", NULL, &part, 1, NULL);
	g_assert_false(whole(cut));

	/* Ids not numbered from bk-1 in order. */
	bad_ids = axis_test_epub_chapter("<p id=\"bk-2\">Two</p><p id=\"bk-1\">One</p>");
	part.data = bad_ids;
	ids = axis_test_epub_build("The Copper Lanterns", NULL, &part, 1, NULL);
	g_assert_false(whole(ids));
}

/* ── Bounds ─────────────────────────────────────────────────────── */

static void
test_bounds(void)
{
	g_autoptr(GByteArray) raw = NULL;
	g_autoptr(GString) body = NULL;
	gchar *big;
	gsize size;
	Item items[5];
	guint i;

	/* A large buffer that cannot be had. */
	raw = raw_one("<p>Words.</p>");
	g_assert_cmpint(norm(raw, NULL, AXIS_BOOK_NORMALISE_TEST_NO_MEMORY, NULL, NULL), ==, AXIS_BOOK_EXIT_PAST_BOUND);
	g_clear_pointer(&raw, g_byte_array_unref);

	/* A part of more than 64 MiB inflated. */
	size = AXIS_BOOK_NORMALISE_MAX_PART_BYTES + 1;
	big = g_malloc(size + 1);
	memset(big, ' ', size);
	memcpy(big, "<html><body><p>", 15);
	memcpy(big + size - 18, "</p></body></html>", 18);
	big[size] = '\0';
	memset(items, 0, sizeof(items));
	items[0].name = "part00000.html";
	items[0].media_type = "application/xhtml+xml";
	items[0].spine = TRUE;
	items[0].data = big;
	items[0].length = size;
	raw = raw_book(items, 1, NULL);
	g_assert_cmpint(norm(raw, NULL, 0, NULL, NULL), ==, AXIS_BOOK_EXIT_PAST_BOUND);
	g_clear_pointer(&raw, g_byte_array_unref);

	/* A raw file of more than 256 MiB inflated: five parts of 60 MiB. */
	size = 60 * MIB;
	memcpy(big + size - 18, "</p></body></html>", 18);
	for (i = 0; i < 5; i++) {
		items[i] = items[0];
		items[i].name = i == 0 ? "part00000.html" : i == 1 ? "part00001.html" : i == 2 ? "part00002.html" :
		                i == 3 ? "part00003.html" : "part00004.html";
		items[i].length = size;
	}
	raw = raw_book(items, 5, NULL);
	g_assert_cmpint(norm(raw, NULL, 0, NULL, NULL), ==, AXIS_BOOK_EXIT_PAST_BOUND);
	g_clear_pointer(&raw, g_byte_array_unref);
	g_free(big);

	/* A part of 1,000,001 elements. */
	body = g_string_new("<html><body><p>");
	for (i = 0; i < 1000001 - 3; i++)
		g_string_append(body, "<br/>");
	g_string_append(body, "</p></body></html>");
	raw = raw_whole(body->str);
	g_assert_cmpint(norm(raw, NULL, 0, NULL, NULL), ==, AXIS_BOOK_EXIT_PAST_BOUND);
	g_clear_pointer(&raw, g_byte_array_unref);

	/* 2,000,001 elements in a pass: three parts of 700,000. */
	g_string_assign(body, "<html><body><p>");
	for (i = 0; i < 700000 - 3; i++)
		g_string_append(body, "<br/>");
	g_string_append(body, "</p></body></html>");
	memset(items, 0, sizeof(items));
	for (i = 0; i < 3; i++) {
		items[i].name = i == 0 ? "part00000.html" : i == 1 ? "part00001.html" : "part00002.html";
		items[i].media_type = "application/xhtml+xml";
		items[i].spine = TRUE;
		items[i].data = body->str;
		items[i].length = body->len;
	}
	raw = raw_book(items, 3, NULL);
	g_assert_cmpint(norm(raw, NULL, 0, NULL, NULL), ==, AXIS_BOOK_EXIT_PAST_BOUND);
}

/* ── The helper ─────────────────────────────────────────────────── */

/* Runs the helper with descriptors 3, 4 and 5 (each -1 for none), an
 * address-space limit when @as_limit; its exit code, or 128 + the signal. */
static gint
run_helper(
	gint     in,
	gint     out,
	gint     words,
	guint64  as_limit
){
	pid_t pid = fork();
	gint status = 0;

	g_assert_cmpint(pid, >=, 0);
	if (pid == 0) {
		gint fds[3];
		gint i;

		fds[0] = in;
		fds[1] = out;
		fds[2] = words;
		/* Out of the way of 3 to 5 first. */
		for (i = 0; i < 3; i++) {
			if (fds[i] >= 0)
				fds[i] = fcntl(fds[i], F_DUPFD, 10);
		}
		for (i = 0; i < 3; i++) {
			if (fds[i] >= 0)
				dup2(fds[i], 3 + i);
			else
				close(3 + i);
		}
		if (as_limit > 0) {
			struct rlimit rl;

			rl.rlim_cur = rl.rlim_max = as_limit;
			setrlimit(RLIMIT_AS, &rl);
		}
		execl(HELPER, HELPER, (gchar *)NULL);
		_exit(127);
	}
	g_assert_cmpint(waitpid(pid, &status, 0), ==, pid);
	if (WIFSIGNALED(status))
		return 128 + WTERMSIG(status);
	return WEXITSTATUS(status);
}

static gint
file_fd(
	const gchar *dir,
	const gchar *name,
	GByteArray  *bytes
){
	g_autofree gchar *path = g_build_filename(dir, name, NULL);
	gint fd;

	g_assert_true(g_file_set_contents(path, (const gchar *)bytes->data, (gssize)bytes->len, NULL));
	fd = open(path, O_RDONLY | O_CLOEXEC);
	g_assert_cmpint(fd, >=, 0);
	return fd;
}

static gint
out_fd(
	const gchar *dir,
	const gchar *name
){
	g_autofree gchar *path = g_build_filename(dir, name, NULL);
	gint fd = open(path, O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC, 0600);

	g_assert_cmpint(fd, >=, 0);
	return fd;
}

static gint
empty_words(void)
{
	gint p[2];

	g_assert_cmpint(pipe(p), ==, 0);
	close(p[1]);
	return p[0];
}

static void
test_helper(void)
{
	gchar *dir = axis_test_storage_dir_new();
	g_autoptr(GByteArray) good = raw_one("<h1>One</h1><p>Words.</p><mbp:pagebreak/><h1>Two</h1><p>More.</p>");
	g_autoptr(GByteArray) garbage = g_byte_array_new();
	g_autoptr(GByteArray) cut = raw_whole("<html><body><p>Cut short");
	g_autoptr(GByteArray) written = NULL;
	g_autofree gchar *out_path = g_build_filename(dir, "good.out", NULL);
	g_autoptr(GByteArray) many = NULL;
	g_autoptr(GString) body = g_string_new("<html><body><p>");
	gchar *data = NULL;
	gsize length = 0;
	gint in;
	gint out;
	gint words;
	gint code;
	guint i;

	g_byte_array_append(garbage, (const guint8 *)"not a zip at all", 16);

	/* 0, and the same bytes as the run in memory. */
	in = file_fd(dir, "good.in", good);
	out = out_fd(dir, "good.out");
	words = empty_words();
	g_assert_cmpint(run_helper(in, out, words, 0), ==, AXIS_BOOK_EXIT_DONE);
	close(in);
	close(out);
	close(words);
	g_assert_true(g_file_get_contents(out_path, &data, &length, NULL));
	written = norm_ok(good, NULL);
	g_assert_cmpuint(length, ==, written->len);
	g_assert_cmpint(memcmp(data, written->data, length), ==, 0);
	g_free(data);

	/* 14: descriptor 3 a folder, whose reads fail. */
	in = open(dir, O_RDONLY | O_DIRECTORY | O_CLOEXEC);
	out = out_fd(dir, "folder.out");
	words = empty_words();
	g_assert_cmpint(run_helper(in, out, words, 0), ==, AXIS_BOOK_EXIT_IO);
	close(in);
	close(out);
	close(words);

	/* 14: descriptor 4 opened read only, and /dev/full. */
	in = file_fd(dir, "good2.in", good);
	out = open(out_path, O_RDONLY | O_CLOEXEC);
	words = empty_words();
	g_assert_cmpint(run_helper(in, out, words, 0), ==, AXIS_BOOK_EXIT_IO);
	close(out);
	close(words);
	out = open("/dev/full", O_WRONLY | O_CLOEXEC);
	if (out >= 0) {
		words = empty_words();
		g_assert_cmpint(run_helper(in, out, words, 0), ==, AXIS_BOOK_EXIT_IO);
		close(out);
		close(words);
	}
	close(in);

	/* 20 and 21. */
	in = file_fd(dir, "garbage.in", garbage);
	out = out_fd(dir, "garbage.out");
	words = empty_words();
	code = run_helper(in, out, words, 0);
	g_assert_cmpint(code, ==, AXIS_BOOK_EXIT_NOT_EPUB);
	close(in);
	close(out);
	close(words);
	in = file_fd(dir, "cut.in", cut);
	out = out_fd(dir, "cut.out");
	words = empty_words();
	g_assert_cmpint(run_helper(in, out, words, 0), ==, AXIS_BOOK_EXIT_PART_REFUSED);
	close(in);
	close(out);
	close(words);

	/* 24 for a part of 1,000,001 elements, within the address-space limit
	 * of 1 GiB. */
	for (i = 0; i < 1000001 - 3; i++)
		g_string_append(body, "<br/>");
	g_string_append(body, "</p></body></html>");
	many = raw_whole(body->str);
	in = file_fd(dir, "many.in", many);
	out = out_fd(dir, "many.out");
	words = empty_words();
	g_assert_cmpint(run_helper(in, out, words, G_GUINT64_CONSTANT(1) << 30), ==, AXIS_BOOK_EXIT_PAST_BOUND);
	close(in);
	close(out);
	close(words);
	axis_test_storage_dir_free(dir);
}

int
main(int argc, char **argv)
{
	g_test_init(&argc, &argv, NULL);
	signal(SIGPIPE, SIG_IGN);
	g_test_add_func("/book-normalise/no-namespace", test_no_namespace);
	g_test_add_func("/book-normalise/other-namespaces", test_other_namespaces);
	g_test_add_func("/book-normalise/mend", test_mend);
	g_test_add_func("/book-normalise/names-case", test_names_case);
	g_test_add_func("/book-normalise/void-elements", test_void_elements);
	g_test_add_func("/book-normalise/c1-references", test_c1_references);
	g_test_add_func("/book-normalise/unwrap-space", test_unwrap_space);
	g_test_add_func("/book-normalise/mending-mode-only-here", test_mending_mode_only_here);
	g_test_add_func("/book-normalise/spine-not-xhtml", test_spine_not_xhtml);
	g_test_add_func("/book-normalise/self-test-failure", test_self_test_failure);
	g_test_add_func("/book-normalise/text-kept", test_text_kept);
	g_test_add_func("/book-normalise/text-check-mended-head", test_text_check_mended_head);
	g_test_add_func("/book-normalise/text-check-rules", test_text_check_rules);
	g_test_add_func("/book-normalise/table-cells-in-place", test_table_cells_in_place);
	g_test_add_func("/book-normalise/ids-and-links", test_ids_and_links);
	g_test_add_func("/book-normalise/split-contents", test_split_contents);
	g_test_add_func("/book-normalise/split-pagebreaks", test_split_pagebreaks);
	g_test_add_func("/book-normalise/split-headings", test_split_headings);
	g_test_add_func("/book-normalise/split-size", test_split_size);
	g_test_add_func("/book-normalise/split-recursive", test_split_recursive);
	g_test_add_func("/book-normalise/images", test_images);
	g_test_add_func("/book-normalise/output", test_output);
	g_test_add_func("/book-normalise/package", test_package);
	g_test_add_func("/book-normalise/shown-whole", test_shown_whole);
	g_test_add_func("/book-normalise/bounds", test_bounds);
	g_test_add_func("/book-normalise/helper", test_helper);
	return g_test_run();
}
