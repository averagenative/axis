/*
 * test-book-read.c - the reader of books in the browser, without a
 * database: the EPUB's container, the XHTML mode, the rebuild of a chapter
 * from the allow-list, its pages, the contents and the reader of an image's
 * header
 * SPDX-License-Identifier: AGPL-3.0-or-later
 *
 * Spec scenarios (books): the rebuilt pages of "Reading a book in the
 * browser", and the images of "A book's images".  design.md, section 6d,
 * "Tests": each /book-read/ test below is one of its list.  Made-up books
 * only.
 */

#ifndef _GNU_SOURCE
#define _GNU_SOURCE
#endif

#include <glib.h>
#include <glib/gstdio.h>
#include <fcntl.h>
#include <htmx-glib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#include "axis-test-epub.h"
#include "import/axis-book-chapter.h"
#include "import/axis-book-epub.h"
#include "import/axis-book-file.h"
#include "import/axis-book-image.h"
#include "modules/books/axis-books-read.h"

/* ── A chapter of a made-up book ────────────────────────────────── */

/* The spine: OEBPS/ch1.xhtml, OEBPS/ch2.xhtml, OEBPS/text/c3.xhtml; the
 * images OEBPS/img/a.jpg (item 5, 30 million pixels) and OEBPS/img/b.png
 * (item 6, 1,000). */
static gint
spine_of(
	const gchar *name,
	gpointer     data
){
	if (strcmp(name, "OEBPS/ch1.xhtml") == 0)
		return 0;
	if (strcmp(name, "OEBPS/ch2.xhtml") == 0)
		return 1;
	if (strcmp(name, "OEBPS/text/c3.xhtml") == 0)
		return 2;
	return -1;
}

static gint
image_of(
	const gchar *name,
	gpointer     data
){
	if (strcmp(name, "OEBPS/img/a.jpg") == 0)
		return 5;
	if (strcmp(name, "OEBPS/img/b.png") == 0)
		return 6;
	return -1;
}

static guint image_reads;

static guint64
image_pixels(
	guint    item,
	gpointer data
){
	image_reads++;
	return item == 5 ? 30000000 : 1000;
}

static void
context(AxisBookChapterContext *ctx)
{
	memset(ctx, 0, sizeof(*ctx));
	ctx->name = "OEBPS/ch1.xhtml";
	ctx->spine = 0;
	ctx->title = "The Saltmere Ledger";
	ctx->spine_of = spine_of;
	ctx->image_of = image_of;
}

static AxisBookChapter *
read_bytes(
	const gchar  *bytes,
	gsize         length,
	const gchar **problem
){
	AxisBookChapterContext ctx;

	context(&ctx);
	return axis_book_chapter_read(bytes, length, &ctx, problem);
}

static void
page_context(
	AxisBookPageContext *page,
	guint                n
){
	memset(page, 0, sizeof(*page));
	page->book_id = 7;
	page->file_id = 9;
	page->spine = 0;
	page->page = n;
	page->image_pixels = image_pixels;
}

static gchar *
page_html(
	AxisBookChapter *chapter,
	guint            n
){
	AxisBookPageContext page;

	page_context(&page, n);
	return axis_book_chapter_page_html(chapter, &page);
}

/* Page 1 of a chapter whose body is @body. */
static gchar *
first_page(const gchar *body)
{
	g_autofree gchar *xhtml = axis_test_epub_chapter(body);
	const gchar *problem = NULL;
	g_autoptr(AxisBookChapter) chapter = read_bytes(xhtml, strlen(xhtml), &problem);

	if (chapter == NULL)
		g_error("refused (%s): %s", problem, body);
	return page_html(chapter, 1);
}

/* Every page of a chapter whose body is @body, one after the other. */
static gchar *
all_pages(const gchar *body)
{
	g_autofree gchar *xhtml = axis_test_epub_chapter(body);
	const gchar *problem = NULL;
	g_autoptr(AxisBookChapter) chapter = read_bytes(xhtml, strlen(xhtml), &problem);
	GString *out = g_string_new(NULL);
	guint i;

	g_assert_nonnull(chapter);
	for (i = 1; i <= axis_book_chapter_get_n_pages(chapter); i++) {
		g_autofree gchar *page = page_html(chapter, i);

		g_string_append(out, page);
	}
	return g_string_free(out, FALSE);
}

/* Why a chapter of @xhtml is not shown. */
static const gchar *
refused(const gchar *xhtml)
{
	const gchar *problem = NULL;
	g_autoptr(AxisBookChapter) chapter = read_bytes(xhtml, strlen(xhtml), &problem);

	if (chapter != NULL)
		g_error("shown: %s", xhtml);
	g_assert_nonnull(problem);
	return problem;
}

static void
assert_page(
	const gchar *body,
	const gchar *expected
){
	g_autofree gchar *html = first_page(body);

	if (strcmp(html, expected) != 0)
		g_error("%s\n gave %s\n not  %s", body, html, expected);
}

static void
assert_contains(
	const gchar *html,
	const gchar *needle
){
	if (strstr(html, needle) == NULL)
		g_error("missing \"%s\" in: %s", needle, html);
}

static void
assert_lacks(
	const gchar *html,
	const gchar *needle
){
	if (strstr(html, needle) != NULL)
		g_error("unexpected \"%s\" in: %s", needle, html);
}

/* ── The rebuild ────────────────────────────────────────────────── */

/* Spec (books): A chapter with script.  Script, style, noscript, template,
 * event attributes, style and class leave nothing but the book's text. */
static void
test_script_and_style(void)
{
	assert_page("<script>alert(1)</script><style>p { color: red }</style><noscript>No script</noscript>"
		"<template><p>Kept for later</p></template><p onclick=\"steal()\" onload=\"x()\" style=\"position: fixed\" "
		"class=\"login-box\">The lanterns were lit.</p><link rel=\"stylesheet\" href=\"style.css\"/>",
		"<p>The lanterns were lit.</p>");
}

/* Only the allow-list's attributes, each within its range, and Axis's own
 * loading and decoding on every img. */
static void
test_attributes(void)
{
	assert_page("<table><tr><td colspan=\"101\" rowspan=\"2\">a</td><th scope=\"col\" colspan=\"0\">b</th></tr></table>",
		"<table><tbody><tr><td rowspan=\"2\">a</td><th scope=\"col\">b</th></tr></tbody></table>");
	assert_page("<p dir=\"sideways\" lang=\"abcdefghijklmnopqrstuvwxyzabcdefghij\">x</p><p dir=\"RTL\" "
		"lang=\"pt-BR\">y</p><p xml:lang=\"fr\" lang=\"de\">z</p>",
		"<p>x</p><p lang=\"pt-BR\" dir=\"rtl\">y</p><p lang=\"fr\">z</p>");
	assert_page("<img src=\"img/b.png\" width=\"0\" height=\"10001\" loading=\"eager\" decoding=\"sync\" "
		"srcset=\"img/a.jpg 2x\" usemap=\"#m\" alt=\"A lantern\"/>",
		"<img alt=\"A lantern\" src=\"/books/7/read/image/9/7\" loading=\"lazy\" decoding=\"async\" />");
	assert_page("<img src=\"img/b.png\" width=\"640\" height=\"480\"/>",
		"<img width=\"640\" height=\"480\" src=\"/books/7/read/image/9/7\" loading=\"lazy\" decoding=\"async\" />");
	assert_page("<ol start=\"-3\" reversed=\"reversed\" type=\"i\"><li value=\"1000001\">a</li><li value=\"4\">b</li>"
		"</ol><ol start=\"1000001\" type=\"x\"><li>c</li></ol>",
		"<ol start=\"-3\" reversed=\"\" type=\"i\"><li>a</li><li value=\"4\">b</li></ol><ol><li>c</li></ol>");
	{
		g_autofree gchar *long_title = g_strnfill(250, 'w');
		g_autofree gchar *body = g_strdup_printf("<abbr title=\"%s\">W</abbr>", long_title);
		g_autofree gchar *html = first_page(body);
		g_autofree gchar *cut = g_strnfill(200, 'w');
		g_autofree gchar *expected = g_strdup_printf("<abbr title=\"%s\">W</abbr>", cut);

		g_assert_cmpstr(html, ==, expected);
	}
	assert_page("<bdo>x</bdo><bdo dir=\"auto\">y</bdo><bdo dir=\"rtl\">z</bdo>", "xy<bdo dir=\"rtl\">z</bdo>");
	assert_page("<p role=\"note\" aria-label=\"n\" epub:type=\"footnote\" xml:base=\"http://site.example/\" "
		"title=\"t\" cite=\"c\" target=\"_blank\" rel=\"x\">n</p>", "<p>n</p>");
}

/* Text that looks like markup: mixed content in its order, text escaped,
 * void elements void. */
static void
test_text_runs(void)
{
	assert_page("<p>a <em>b</em> c</p>", "<p>a <em>b</em> c</p>");
	assert_page("<p>&lt;script&gt;alert(1)&lt;/script&gt; &amp; \"q\" 'a'</p>",
		"<p>&lt;script&gt;alert(1)&lt;/script&gt; &amp; &quot;q&quot; &#39;a&#39;</p>");
	assert_page("<p>x<br/>y<wbr/>z</p><hr/>", "<p>x<br />y<wbr />z</p><hr />");
	assert_page("<p><![CDATA[<b>not bold</b>]]></p>", "<p>&lt;b&gt;not bold&lt;/b&gt;</p>");
	assert_page("<p title=\"&quot;&gt;&lt;script&gt;\">x</p><img src=\"img/b.png\" alt=\"&quot; onerror=&quot;x\"/>",
		"<p>x</p><img alt=\"&quot; onerror=&quot;x\" src=\"/books/7/read/image/9/7\" loading=\"lazy\" "
		"decoding=\"async\" />");
}

/* The address shown after an outside link is in an element of Axis's that
 * isolates it from the text around it (a bdi with dir="ltr"), so that a
 * bidirectional control in the text, before or inside the link, cannot read it
 * backward; the controls are still not in the address. */
static void
test_address_isolated(void)
{
	g_autofree gchar *html = first_page("<p><a href=\"https://www.example.org/login\">Bank&#x202E;</a> after</p>"
		"<p>&#x202E;<a href=\"https://moc.elgoog-ni-ngis.example.org/\">pay</a></p>");
	const gchar *p;
	guint n = 0;

	for (p = html; (p = strstr(p, "[http")) != NULL; p++) {
		g_assert_true(p - html >= 36 && strncmp(p - 36, "<bdi class=\"book-address\" dir=\"ltr\">", 36) == 0);
		g_assert_true(g_str_has_prefix(strchr(p, ']'), "]</bdi>"));
		n++;
	}
	g_assert_cmpuint(n, ==, 2);
	/* The controls of the book's text stay in its text; none is in an address. */
	assert_contains(html, "Bank\xe2\x80\xae</a> <bdi");
	assert_lacks(html, "\xe2\x80\xae</bdi>");
}

/* An image on another host, and addresses that are no link. */
static void
test_addresses(void)
{
	assert_page("<p><a href=\"javascript:alert(1)\">j</a> <a href=\"JaVaScRiPt:alert(1)\">J</a> <a "
		"href=\"data:text/html,x\">d</a> <a href=\"vbscript:x\">v</a> <a href=\"file:///etc/passwd\">f</a> "
		"<a href=\"//tracker.example/x\">s</a> <a href=\"mailto:ann@example.org\">m</a> <a "
		"href=\"java&#9;script:x\">t</a> <a href=\"/etc/passwd\">a</a> <a href=\"../../outside.xhtml\">o</a></p>",
		"<p><a>j</a> <a>J</a> <a>d</a> <a>v</a> <a>f</a> <a>s</a> <a>m</a> <a>t</a> <a>a</a> <a>o</a></p>");
	assert_page("<p><a href=\"https://www.example.org/a&#x202E;b&#x2066;c\">site</a> and <a "
		"href=\"http://lanterns.example/?q=1\">more</a></p>",
		"<p><a>site</a> <bdi class=\"book-address\" dir=\"ltr\">[https://www.example.org/abc]</bdi> and <a>more</a> "
		"<bdi class=\"book-address\" dir=\"ltr\">[http://lanterns.example/?q=1]</bdi></p>");
	assert_page("<p><img src=\"https://images.example/x.jpg\" alt=\"A map\"/><img src=\"data:image/png;base64,AAAA\"/>"
		"<img src=\"img/missing.png\"/><img src=\"img/a.jpg?x=1\"/><img src=\"//images.example/y.png\"/></p>",
		"<p>A map<span class=\"book-note\">[A picture that Axis does not show]</span><span class=\"book-note\">[A "
		"picture that Axis does not show]</span><span class=\"book-note\">[A picture that Axis does not show]</span>"
		"<span class=\"book-note\">[A picture that Axis does not show]</span></p>");
	/* A long address is cut at 200 characters. */
	{
		g_autofree gchar *path = g_strnfill(300, 'x');
		g_autofree gchar *body = g_strdup_printf("<p><a href=\"https://www.example.org/%s\">l</a></p>", path);
		g_autofree gchar *html = first_page(body);
		g_autofree gchar *shown = g_strndup("https://www.example.org/xxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxx"
			"xxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxx"
			"xxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxx", 200);
		g_autofree gchar *expected = g_strdup_printf("<p><a>l</a> <bdi class=\"book-address\" dir=\"ltr\">[%s]</bdi></p>", shown);

		g_assert_cmpstr(html, ==, expected);
	}
}

/* hx-..., data-hx-..., sse-... and name are gone, and ids are bk-N. */
static void
test_htmx_and_ids(void)
{
	assert_page("<p hx-get=\"/admin/users\" hx-trigger=\"load\" data-hx-post=\"/admin/modules\" sse-connect=\"/s\" "
		"ws-connect=\"/w\" name=\"csrf\" id=\"intro\">x</p><p id=\"intro\">second</p><div id=\"content\">y</div>"
		"<p id=\"\">z</p>", "<p id=\"bk-1\">x</p><p>second</p><div id=\"bk-2\">y</div><p>z</p>");
	/* More than 10,000 ids: the later ones dropped. */
	{
		g_autoptr(GString) body = g_string_new(NULL);
		g_autofree gchar *html = NULL;
		guint i;

		for (i = 0; i < AXIS_BOOK_CHAPTER_MAX_IDS + 5; i++)
			g_string_append_printf(body, "<b id=\"n%u\">.</b>", i);
		html = all_pages(body->str);
		assert_contains(html, "id=\"bk-10000\"");
		assert_lacks(html, "id=\"bk-10001\"");
		assert_contains(html, "<b>.</b>");
	}
}

/* A document type with an internal subset; a chapter with <!DOCTYPE html>
 * or XHTML 1.1's declaration is shown with its named references read. */
static void
test_doctype_entities(void)
{
	static const gchar x11[] = "<?xml version=\"1.0\" encoding=\"UTF-8\"?>\n<!DOCTYPE html PUBLIC \"-//W3C//DTD XHTML "
		"1.1//EN\" \"http://www.w3.org/TR/xhtml11/DTD/xhtml11.dtd\">\n<html xmlns=\"http://www.w3.org/1999/xhtml\">"
		"<head><title>t</title></head><body><p>caf&eacute;&nbsp;&mdash; &ldquo;q&rdquo; &euro;5 &amp; &lt;</p></body>"
		"</html>";
	const gchar *problem = NULL;
	g_autoptr(AxisBookChapter) chapter = read_bytes(x11, strlen(x11), &problem);
	g_autofree gchar *html = NULL;

	g_assert_nonnull(chapter);
	html = page_html(chapter, 1);
	g_assert_cmpstr(html, ==, "<p>caf\xc3\xa9\xc2\xa0\xe2\x80\x94 \xe2\x80\x9cq\xe2\x80\x9d \xe2\x82\xac" "5 &amp; "
		"&lt;</p>");
	assert_page("<p>&thetasym;&Omega;&yuml;</p>", "<p>\xcf\x91\xce\xa9\xc3\xbf</p>");
	g_assert_nonnull(strstr(refused("<!DOCTYPE html [<!ENTITY lol \"lol\"><!ENTITY lol2 \"&lol;&lol;\">]>\n<html "
		"xmlns=\"http://www.w3.org/1999/xhtml\"><body><p>&lol2;</p></body></html>"), "internal subset"));
	g_assert_nonnull(strstr(refused("<!DOCTYPE html SYSTEM \"http://www.w3.org/x.dtd\" [ ]><html/>"), "internal subset"));
	g_assert_nonnull(strstr(refused("<!DOCTYPE html>\n<html xmlns=\"http://www.w3.org/1999/xhtml\"><body><p>&lol;</p>"
		"</body></html>"), "XHTML 1.0 names"));
	g_assert_nonnull(strstr(refused("<html xmlns=\"http://www.w3.org/1999/xhtml\"><body><!ENTITY x \"y\"></body></html>"),
		"declaration"));
}

/* A chapter that declares another encoding, one in UTF-16, and one with a
 * second document type declaration are not shown, and say why. */
static void
test_xhtml_mode(void)
{
	static const gchar utf16[] = "\xff\xfe<\0h\0t\0m\0l\0/\0>\0";
	const gchar *problem = NULL;
	g_autoptr(AxisBookChapter) chapter = read_bytes(utf16, sizeof(utf16) - 1, &problem);

	g_assert_null(chapter);
	g_assert_nonnull(strstr(problem, "encoding that Axis does not read"));
	g_assert_nonnull(strstr(refused("<?xml version=\"1.0\" encoding=\"windows-1252\"?>\n<html "
		"xmlns=\"http://www.w3.org/1999/xhtml\"/>"), "encoding that Axis does not read"));
	g_assert_nonnull(strstr(refused("<!DOCTYPE html>\n<!DOCTYPE html>\n<html xmlns=\"http://www.w3.org/1999/xhtml\"/>"),
		"second document type declaration"));
	g_assert_nonnull(strstr(refused("<html xmlns=\"http://www.w3.org/1999/xhtml\"><!DOCTYPE html><body/></html>"),
		"after the root"));
	g_assert_nonnull(strstr(refused("<html xmlns=\"http://www.w3.org/1999/xhtml\"><body><p>\xe9t\xe9</p></body></html>"),
		"not UTF-8"));
}

/* Frames, objects, sound, video, canvas, MathML, forms and their fields
 * give placeholders or their text; the SVG cover form gives its image. */
static void
test_objects(void)
{
	assert_page("<iframe srcdoc=\"&lt;script&gt;x&lt;/script&gt;\">i</iframe><object data=\"x.swf\"><param "
		"name=\"a\"/>o</object><embed src=\"x\"/>",
		"<span class=\"book-note\">[Something embedded that Axis does not show]</span><span class=\"book-note\">"
		"[Something embedded that Axis does not show]</span><span class=\"book-note\">[Something embedded that Axis "
		"does not show]</span>");
	assert_page("<audio src=\"a.mp3\">a</audio><video><source src=\"v.mp4\"/></video>",
		"<span class=\"book-note\">[Sound or video that Axis does not show]</span><span class=\"book-note\">[Sound or "
		"video that Axis does not show]</span>");
	assert_page("<canvas>c</canvas><math xmlns=\"http://www.w3.org/1998/Math/MathML\"><mi>x</mi></math>",
		"<span class=\"book-note\">[A drawing that Axis does not show]</span><span class=\"book-note\">[A formula that "
		"Axis does not show]</span>");
	assert_page("<form action=\"https://login.example/\" method=\"post\"><fieldset><legend>Sign in</legend><label>Name"
		"</label><input name=\"user\"/><textarea>t</textarea><select><option>o</option></select><button>Go</button>"
		"</fieldset></form>", "Sign inName");
	assert_page("<div><svg xmlns=\"http://www.w3.org/2000/svg\" xmlns:xlink=\"http://www.w3.org/1999/xlink\" "
		"viewBox=\"0 0 600 800\"><title>Cover</title><image width=\"600\" height=\"800\" xlink:href=\"img/a.jpg\"/>"
		"</svg></div>", "<div><img alt=\"The Saltmere Ledger\" src=\"/books/7/read/image/9/6\" loading=\"lazy\" "
		"decoding=\"async\" /></div>");
	assert_page("<svg xmlns=\"http://www.w3.org/2000/svg\"><image href=\"img/b.png\"/><script>x()</script></svg>"
		"<svg xmlns=\"http://www.w3.org/2000/svg\"><image href=\"img/b.png\"/><image href=\"img/a.jpg\"/></svg>"
		"<svg xmlns=\"http://www.w3.org/2000/svg\"><image href=\"https://images.example/c.jpg\"/></svg>",
		"<span class=\"book-note\">[A drawing that Axis does not show]</span><span class=\"book-note\">[A drawing that "
		"Axis does not show]</span><span class=\"book-note\">[A drawing that Axis does not show]</span>");
	/* epub:switch: its default kept, its cases dropped; other namespaces
	 * dropped with their content. */
	assert_page("<epub:switch><epub:case required-namespace=\"http://www.w3.org/1998/Math/MathML\"><p>case</p>"
		"</epub:case><epub:default><p>default</p></epub:default></epub:switch><x:y xmlns:x=\"urn:made-up\">"
		"<p>other</p></x:y><p xmlns=\"urn:made-up\">not XHTML</p>", "<p>default</p>");
}

/* Each row of the content model gives the exact HTML Axis must write. */
static void
test_content_model(void)
{
	/* A block in a p. */
	assert_page("<p>a<div>b</div>c</p>", "<div>a<div>b</div>c</div>");
	assert_page("<p>a<em><ul><li>b</li></ul></em></p><p>x<p>y</p></p>", "<div>a<em><ul><li>b</li></ul></em></div>"
		"<div>x<p>y</p></div>");
	/* A heading in a heading. */
	assert_page("<h1>a<h2>b</h2></h1><h2><em><h3>c</h3></em></h2>", "<h1>ab</h1><h2><em><h3>c</h3></em></h2>");
	/* What is inside a void element goes after it, as a browser puts it: a
	 * heading in the br of a heading is then a heading in a heading
	 * (add-books-module, task 12.6). */
	assert_page("<h1>a<br><h2>b</h2></br>c</h1>", "<h1>a<br />bc</h1>");
	assert_page("<p>x<wbr><em>y</em></wbr>z<hr><p>w</p></hr></p>", "<div>x<wbr /><em>y</em>z<hr /><p>w</p></div>");
	/* An a in an a. */
	assert_page("<p><a href=\"ch2.xhtml\">x<b><a href=\"text/c3.xhtml\">y</a></b></a></p>",
		"<p><a href=\"/books/7/read/2\">x<b>y</b></a></p>");
	/* A stray li, dt and rt. */
	assert_page("<section><li>x</li></section><dl><dt>t</dt><div><dd>d</dd></div></dl><b><rt>r</rt></b><ruby>k"
		"<rt>r</rt><span><rp>(</rp></span></ruby>", "<div><div>x</div></div><dl><dt>t</dt><div><div>d</div></div></dl>"
		"<b>r</b><ruby>k<rt>r</rt><rp>(</rp></ruby>");
	/* Text and an element in a tr. */
	assert_page("<table><tr>t<td>a</td><em>e</em> </tr></table>",
		"<table><tbody><tr><td>a</td></tr></tbody></table><p>t</p><em>e</em>");
	/* A table in a table, and one in a cell. */
	assert_page("<table><tr><td>a</td></tr><table><tr><td>b</td></tr></table></table>",
		"<table><tbody><tr><td>a</td></tr></tbody></table><table><tbody><tr><td>b</td></tr></tbody></table>");
	assert_page("<table><tr><td><table><tr><td>b</td></tr></table></td></tr></table>",
		"<table><tbody><tr><td><table><tbody><tr><td>b</td></tr></tbody></table></td></tr></tbody></table>");
	/* Cells without a tr, a caption not first, a tr in a cell. */
	assert_page("<table><td>a</td><td>b</td></table><table><tbody><th>c</th><td>d</td></tbody></table>",
		"<table><tbody><tr><td>a</td><td>b</td></tr></tbody></table><table><tbody><tr><th>c</th><td>d</td></tr>"
		"</tbody></table>");
	assert_page("<table><caption>k</caption><thead><tr><th>h</th></tr></thead><tr><td>a</td></tr>"
		"<caption>late</caption></table>", "<table><caption>k</caption><thead><tr><th>h</th></tr></thead><tbody><tr>"
		"<td>a</td></tr></tbody></table><p>late</p>");
	assert_page("<td>stray</td><tr><td>cells</td></tr>", "straycells");
	/* A pre that begins with a line feed. */
	assert_page("<pre>\nx</pre><pre>y</pre>", "<pre>\n\nx</pre><pre>y</pre>");
	/* Elements nested deeper than 32 are unwrapped. */
	{
		g_autoptr(GString) body = g_string_new(NULL);
		g_autofree gchar *html = NULL;
		guint i;
		guint depth = 0;
		guint deepest = 0;
		const gchar *p;

		for (i = 0; i < 40; i++)
			g_string_append(body, "<blockquote>");
		g_string_append(body, "deep");
		for (i = 0; i < 40; i++)
			g_string_append(body, "</blockquote>");
		html = first_page(body->str);
		for (p = html; *p != '\0'; p++) {
			if (g_str_has_prefix(p, "<blockquote>")) {
				depth++;
				deepest = MAX(deepest, depth);
			} else if (g_str_has_prefix(p, "</blockquote>"))
				depth--;
		}
		g_assert_cmpuint(deepest, ==, AXIS_BOOK_CHAPTER_MAX_NESTING);
		assert_contains(html, "deep");
	}
}

/* A link to another chapter, to an id on another page of the chapter, and
 * to an id in another chapter. */
static void
test_links_inside(void)
{
	g_autoptr(GString) body = g_string_new("<p><a href=\"ch2.xhtml\">next</a> <a href=\"text/c3.xhtml#sec%201\">third</a> "
		"<a href=\"#far\">far</a> <a href=\"#near\">near</a> <a href=\"ch1.xhtml#nowhere\">none</a> <a "
		"href=\"\">self</a> <a href=\"content.opf\">package</a></p><p id=\"near\">n</p>");
	g_autofree gchar *xhtml = NULL;
	g_autoptr(AxisBookChapter) chapter = NULL;
	g_autofree gchar *one = NULL;
	g_autofree gchar *two = NULL;
	const gchar *problem = NULL;
	guint i;
	guint far;

	for (i = 0; i < 80; i++)
		g_string_append_printf(body, "<p>%s</p>", "The Saltmere Ledger was kept in a drawer of the lighthouse, and its "
			"pages smelled of salt and lamp oil, and every keeper wrote a line in it before going to sleep. The "
			"Saltmere Ledger was kept in a drawer of the lighthouse, and its pages smelled of salt and lamp oil, and "
			"every keeper wrote a line in it before going to sleep. The Saltmere Ledger was kept in a drawer of the "
			"lighthouse, and its pages smelled of salt and lamp oil, and every keeper wrote a line in it before going "
			"to sleep. The Saltmere Ledger was kept in a drawer of the lighthouse, and its pages smelled of salt and "
			"lamp oil, and every keeper wrote a line in it before going to sleep. The Saltmere Ledger was kept in a "
			"drawer of the lighthouse, and its pages smelled of salt and lamp oil, and every keeper wrote a line "
			"in it before going to sleep. The Saltmere Ledger was kept in a drawer of the lighthouse, and its "
			"pages smelled of salt and lamp oil, and every keeper wrote a line in it before going to sleep.");
	g_string_append(body, "<h2 id=\"far\">Far</h2>");
	xhtml = axis_test_epub_chapter(body->str);
	chapter = read_bytes(xhtml, strlen(xhtml), &problem);
	g_assert_nonnull(chapter);
	g_assert_cmpuint(axis_book_chapter_get_n_pages(chapter), ==, 2);
	far = axis_book_chapter_id_of(chapter, "far");
	g_assert_cmpuint(far, ==, 2);
	g_assert_cmpuint(axis_book_chapter_page_of_id(chapter, far), ==, 2);
	g_assert_cmpuint(axis_book_chapter_page_of_id(chapter, axis_book_chapter_id_of(chapter, "near")), ==, 1);
	one = page_html(chapter, 1);
	assert_contains(one, "<a href=\"/books/7/read/2\">next</a>");
	assert_contains(one, "<a href=\"/books/7/read/3?to=sec%201\">third</a>");
	assert_contains(one, "<a href=\"/books/7/read/1/2#bk-2\">far</a>");
	assert_contains(one, "<a href=\"#bk-1\">near</a>");
	assert_contains(one, "<a>none</a>");
	assert_contains(one, "<a href=\"/books/7/read/1\">self</a>");
	assert_contains(one, "<a>package</a>");
	two = page_html(chapter, 2);
	assert_contains(two, "<h2 id=\"bk-2\">Far</h2>");
	g_assert_null(axis_book_chapter_get_page(chapter, 3));
}

/* A chapter past each bound is not shown, one at the bounds is, and a
 * chapter of 300 KiB of text, and one of 99,000 empty br elements, are cut
 * into the same pages every time. */
static void
test_bounds_and_pages(void)
{
	static const gchar head[] = "<html xmlns=\"http://www.w3.org/1999/xhtml\"><body>";
	static const gchar tail[] = "</body></html>";
	const gchar *problem = NULL;

	/* 8 MiB, and one byte more. */
	{
		gsize size = AXIS_BOOK_CHAPTER_MAX_BYTES;
		gchar *big = g_malloc(size + 2);
		AxisBookChapter *chapter;

		memset(big, 'x', size + 1);
		memcpy(big, head, strlen(head));
		memcpy(big + size - strlen(tail), tail, strlen(tail));
		big[size] = '\0';
		chapter = read_bytes(big, size, &problem);
		g_assert_nonnull(chapter);
		axis_book_chapter_free(chapter);
		memcpy(big + size + 1 - strlen(tail), tail, strlen(tail));
		memset(big + size - strlen(tail), 'x', 1);
		g_assert_null(read_bytes(big, size + 1, &problem));
		g_assert_nonnull(strstr(problem, "larger than Axis shows"));
		g_free(big);
	}
	/* 100,000 elements (html and body among them), and one more. */
	{
		g_autoptr(GString) doc = g_string_new(head);
		guint i;
		AxisBookChapter *chapter;

		for (i = 0; i < AXIS_BOOK_CHAPTER_MAX_ELEMENTS - 2; i++)
			g_string_append(doc, "<br/>");
		g_string_append(doc, tail);
		chapter = read_bytes(doc->str, doc->len, &problem);
		g_assert_nonnull(chapter);
		axis_book_chapter_free(chapter);
		g_string_insert(doc, strlen(head), "<br/>");
		g_assert_null(read_bytes(doc->str, doc->len, &problem));
		g_assert_nonnull(strstr(problem, "too many elements"));
	}
	/* A nesting of 64 (html and body among them), and of 65. */
	{
		g_autoptr(GString) doc = g_string_new(head);
		guint i;
		AxisBookChapter *chapter;

		for (i = 0; i < AXIS_BOOK_CHAPTER_MAX_DEPTH - 2; i++)
			g_string_append(doc, "<div>");
		for (i = 0; i < AXIS_BOOK_CHAPTER_MAX_DEPTH - 2; i++)
			g_string_append(doc, "</div>");
		g_string_append(doc, tail);
		chapter = read_bytes(doc->str, doc->len, &problem);
		g_assert_nonnull(chapter);
		axis_book_chapter_free(chapter);
		g_string_insert(doc, strlen(head), "<div>");
		g_string_insert(doc, doc->len - strlen(tail), "</div>");
		g_assert_null(read_bytes(doc->str, doc->len, &problem));
		g_assert_nonnull(strstr(problem, "nested too deeply"));
	}
	/* 300 KiB of text in paragraphs of 1 KiB: pages of 64 KiB, the same
	 * every time. */
	{
		g_autoptr(GString) doc = g_string_new(head);
		g_autofree gchar *line = g_strnfill(1024, 'a');
		g_autoptr(AxisBookChapter) one = NULL;
		g_autoptr(AxisBookChapter) two = NULL;
		guint i;

		for (i = 0; i < 300; i++)
			g_string_append_printf(doc, "<p>%s</p>", line);
		g_string_append(doc, tail);
		one = read_bytes(doc->str, doc->len, &problem);
		two = read_bytes(doc->str, doc->len, &problem);
		g_assert_cmpuint(axis_book_chapter_get_n_pages(one), ==, 5);
		for (i = 1; i <= 5; i++) {
			g_autofree gchar *a = page_html(one, i);
			g_autofree gchar *b = page_html(two, i);

			g_assert_cmpstr(a, ==, b);
			g_assert_cmpuint(strlen(a), <=, (AXIS_BOOK_CHAPTER_PAGE_TEXT + 1024) + 64 * 7 + 7);
		}
	}
	/* 99,000 empty br: pages of 5,000 nodes. */
	{
		g_autoptr(GString) doc = g_string_new(head);
		g_autoptr(AxisBookChapter) one = NULL;
		g_autoptr(AxisBookChapter) two = NULL;
		g_autofree gchar *first = NULL;
		g_autofree gchar *last = NULL;
		guint i;
		guint n = 0;
		const gchar *p;

		for (i = 0; i < 99000; i++)
			g_string_append(doc, "<br/>");
		g_string_append(doc, tail);
		one = read_bytes(doc->str, doc->len, &problem);
		two = read_bytes(doc->str, doc->len, &problem);
		g_assert_cmpuint(axis_book_chapter_get_n_pages(one), ==, 20);
		g_assert_cmpuint(axis_book_chapter_get_n_pages(two), ==, 20);
		first = page_html(one, 1);
		for (p = first; (p = strstr(p, "<br />")) != NULL; p++)
			n++;
		g_assert_cmpuint(n, ==, AXIS_BOOK_CHAPTER_PAGE_NODES);
		last = page_html(one, 20);
		g_assert_cmpuint(strlen(last), ==, 4000 * strlen("<br />"));
	}
	/* A block past 20,000 nodes is cut, with the note. */
	{
		g_autoptr(GString) doc = g_string_new(head);
		g_autoptr(AxisBookChapter) chapter = NULL;
		g_autofree gchar *html = NULL;
		guint i;

		g_string_append(doc, "<ul>");
		for (i = 0; i < 25000; i++)
			g_string_append(doc, "<li>x</li>");
		g_string_append(doc, "</ul>");
		g_string_append(doc, tail);
		chapter = read_bytes(doc->str, doc->len, &problem);
		g_assert_cmpuint(axis_book_chapter_get_n_pages(chapter), ==, 1);
		html = page_html(chapter, 1);
		/* The note, escaped as every text is. */
		g_assert_true(g_str_has_suffix(html, "</ul><span class=\"book-note\">[The rest of this part is in the "
			"book&#39;s file: Axis shows this much of it.]</span>"));
	}
	/* More than 200 pages: the rest is not shown. */
	{
		g_autoptr(GString) doc = g_string_new(head);
		g_autoptr(AxisBookChapter) chapter = NULL;
		guint i;

		for (i = 0; i < 99990; i++)
			g_string_append(doc, i % 2 == 0 ? "<p>" : "</p>");
		g_string_append(doc, tail);
		chapter = read_bytes(doc->str, doc->len, &problem);
		/* 49,995 empty p: 10 pages, not cut. */
		g_assert_cmpuint(axis_book_chapter_get_n_pages(chapter), ==, 10);
		g_assert_false(axis_book_chapter_get_cut(chapter));
	}
	/* Within the other bounds no chapter reaches 200 pages (at most about
	 * 60 by nodes, 128 by text): the bound is tested at 3. */
	{
		g_autoptr(GString) doc = g_string_new(head);
		g_autoptr(AxisBookChapter) chapter = NULL;
		g_autoptr(AxisBookChapter) whole = NULL;
		g_autofree gchar *line = g_strnfill(1024, 'a');
		guint i;

		for (i = 0; i < 300; i++)
			g_string_append_printf(doc, "<p>%s</p>", line);
		g_string_append(doc, tail);
		whole = read_bytes(doc->str, doc->len, &problem);
		g_assert_cmpuint(axis_book_chapter_get_n_pages(whole), ==, 5);
		g_assert_false(axis_book_chapter_get_cut(whole));
		axis_book_chapter_set_test_max_pages(3);
		chapter = read_bytes(doc->str, doc->len, &problem);
		axis_book_chapter_set_test_max_pages(0);
		g_assert_nonnull(chapter);
		g_assert_cmpuint(axis_book_chapter_get_n_pages(chapter), ==, 3);
		g_assert_true(axis_book_chapter_get_cut(chapter));
		g_assert_null(axis_book_chapter_get_page(chapter, 4));
	}
}

/* Past 100 images or 200 million pixels on a page, later images are their
 * alt; every img is lazy and decoded asynchronously. */
static void
test_image_budget(void)
{
	g_autoptr(GString) body = g_string_new(NULL);
	g_autofree gchar *html = NULL;
	guint i;
	guint shown = 0;
	const gchar *p;

	for (i = 0; i < AXIS_BOOK_CHAPTER_PAGE_IMAGES + 1; i++)
		g_string_append_printf(body, "<img src=\"img/b.png\" alt=\"small %u\"/>", i + 1);
	html = first_page(body->str);
	for (p = html; (p = strstr(p, "<img ")) != NULL; p++)
		shown++;
	g_assert_cmpuint(shown, ==, AXIS_BOOK_CHAPTER_PAGE_IMAGES);
	g_assert_true(g_str_has_suffix(html, "decoding=\"async\" />small 101"));

	/* 30 million pixels each: the seventh passes 200 million. */
	g_string_truncate(body, 0);
	for (i = 0; i < 8; i++)
		g_string_append_printf(body, "<p><img src=\"img/a.jpg\"%s/></p>", i == 7 ? "" : " alt=\"large\"");
	g_clear_pointer(&html, g_free);
	html = first_page(body->str);
	shown = 0;
	for (p = html; (p = strstr(p, "<img ")) != NULL; p++) {
		shown++;
		g_assert_true(g_str_has_prefix(strstr(p, "loading="), "loading=\"lazy\" decoding=\"async\" />"));
	}
	g_assert_cmpuint(shown, ==, 6);
	assert_contains(html, "<p>large</p><p><span class=\"book-note\">[A picture that Axis does not show]</span></p>");
}

/* A page of thousands of images reads the header of 100 of them and no more
 * (counted, not timed). */
static void
test_image_reads_bounded(void)
{
	g_autoptr(GString) body = g_string_new(NULL);
	g_autofree gchar *html = NULL;
	guint i;

	for (i = 0; i < 9980; i++)
		g_string_append(body, "<img src=\"img/b.png\" alt=\"\"/>");
	image_reads = 0;
	html = first_page(body->str);
	g_assert_cmpuint(image_reads, ==, AXIS_BOOK_CHAPTER_PAGE_IMAGES);
	g_assert_cmpuint(image_reads, >, 0);
}

/* ── Images ─────────────────────────────────────────────────────── */

static GByteArray *
png_of(
	guint32 width,
	guint32 height,
	guint32 frames
){
	GByteArray *b = g_byte_array_new();
	static const guint8 sig[8] = { 0x89, 'P', 'N', 'G', '\r', '\n', 0x1a, '\n' };
	guint8 ihdr[25] = { 0, 0, 0, 13, 'I', 'H', 'D', 'R' };

	g_byte_array_append(b, sig, 8);
	ihdr[8] = (guint8)(width >> 24);
	ihdr[9] = (guint8)(width >> 16);
	ihdr[10] = (guint8)(width >> 8);
	ihdr[11] = (guint8)width;
	ihdr[12] = (guint8)(height >> 24);
	ihdr[13] = (guint8)(height >> 16);
	ihdr[14] = (guint8)(height >> 8);
	ihdr[15] = (guint8)height;
	ihdr[16] = 8;
	ihdr[17] = 6;
	g_byte_array_append(b, ihdr, sizeof(ihdr));
	if (frames > 0) {
		guint8 actl[20] = { 0, 0, 0, 8, 'a', 'c', 'T', 'L' };

		actl[8] = (guint8)(frames >> 24);
		actl[9] = (guint8)(frames >> 16);
		actl[10] = (guint8)(frames >> 8);
		actl[11] = (guint8)frames;
		g_byte_array_append(b, actl, sizeof(actl));
	}
	g_byte_array_append(b, (const guint8 *)"\0\0\0\0IEND\xae\x42\x60\x82", 12);
	return b;
}

static GByteArray *
gif_of(
	guint16 width,
	guint16 height,
	guint   frames
){
	GByteArray *b = g_byte_array_new();
	guint8 screen[7] = { (guint8)width, (guint8)(width >> 8), (guint8)height, (guint8)(height >> 8), 0, 0, 0 };
	guint i;

	g_byte_array_append(b, (const guint8 *)"GIF89a", 6);
	g_byte_array_append(b, screen, 7);
	for (i = 0; i < frames; i++) {
		guint8 descriptor[10] = { 0x2c, 0, 0, 0, 0, (guint8)width, (guint8)(width >> 8), (guint8)height,
			(guint8)(height >> 8), 0 };
		static const guint8 data[] = { 2, 2, 0x4c, 0x01, 0 };

		g_byte_array_append(b, descriptor, 10);
		g_byte_array_append(b, data, sizeof(data));
	}
	g_byte_array_append(b, (const guint8 *)";", 1);
	return b;
}

static GByteArray *
webp_of(
	guint32 width,
	guint32 height,
	guint   frames
){
	GByteArray *b = g_byte_array_new();
	guint8 vp8x[18] = { 'V', 'P', '8', 'X', 10, 0, 0, 0, frames > 0 ? 0x02 : 0, 0, 0, 0 };
	guint i;

	vp8x[12] = (guint8)((width - 1) & 0xff);
	vp8x[13] = (guint8)(((width - 1) >> 8) & 0xff);
	vp8x[14] = (guint8)(((width - 1) >> 16) & 0xff);
	vp8x[15] = (guint8)((height - 1) & 0xff);
	vp8x[16] = (guint8)(((height - 1) >> 8) & 0xff);
	vp8x[17] = (guint8)(((height - 1) >> 16) & 0xff);
	g_byte_array_append(b, (const guint8 *)"RIFF\0\0\0\0WEBP", 12);
	g_byte_array_append(b, vp8x, sizeof(vp8x));
	for (i = 0; i < frames; i++)
		g_byte_array_append(b, (const guint8 *)"ANMF\x02\0\0\0\0\0", 10);
	return b;
}

static GByteArray *
jpeg_of(
	guint16 width,
	guint16 height,
	guint   app_segments
){
	GByteArray *b = g_byte_array_new();
	guint8 sof[11] = { 0xff, 0xc0, 0, 11, 8, (guint8)(height >> 8), (guint8)height, (guint8)(width >> 8),
		(guint8)width, 1, 0 };
	guint i;

	g_byte_array_append(b, (const guint8 *)"\xff\xd8", 2);
	for (i = 0; i < app_segments; i++)
		g_byte_array_append(b, (const guint8 *)"\xff\xe1\x00\x04xx", 6);
	g_byte_array_append(b, sof, sizeof(sof));
	g_byte_array_append(b, (const guint8 *)"\xff\xd9", 2);
	return b;
}

static gboolean
image_ok(
	GByteArray        *bytes,
	AxisBookImageInfo *info,
	const gchar      **problem
){
	gboolean ok = axis_book_image_read(bytes->data, bytes->len, TRUE, info, problem);

	g_byte_array_unref(bytes);
	return ok;
}

/* Not an image; and only checked images, with their proved type. */
static void
test_image_checked(void)
{
	AxisBookImageInfo info;
	const gchar *problem = NULL;
	static const gchar svg[] = "<svg xmlns=\"http://www.w3.org/2000/svg\"><script>alert(1)</script></svg>";
	static const gchar script[] = "alert(document.cookie)";
	static const gchar html[] = "<!DOCTYPE html><html><body>x</body></html>";

	g_assert_true(image_ok(png_of(640, 480, 0), &info, &problem));
	g_assert_cmpint(info.type, ==, AXIS_BOOK_IMAGE_PNG);
	g_assert_cmpuint(info.width, ==, 640);
	g_assert_cmpuint(info.height, ==, 480);
	g_assert_cmpstr(axis_book_image_content_type(info.type), ==, "image/png");
	g_assert_true(image_ok(jpeg_of(1200, 1600, 3), &info, &problem));
	g_assert_cmpint(info.type, ==, AXIS_BOOK_IMAGE_JPEG);
	g_assert_cmpuint(info.width, ==, 1200);
	g_assert_cmpuint(info.height, ==, 1600);
	g_assert_true(image_ok(gif_of(32, 16, 2), &info, &problem));
	g_assert_cmpint(info.type, ==, AXIS_BOOK_IMAGE_GIF);
	g_assert_cmpuint(info.frames, ==, 2);
	g_assert_true(image_ok(webp_of(300, 200, 0), &info, &problem));
	g_assert_cmpint(info.type, ==, AXIS_BOOK_IMAGE_WEBP);
	g_assert_cmpuint(info.width, ==, 300);
	g_assert_cmpuint(info.height, ==, 200);

	g_assert_false(axis_book_image_read((const guint8 *)svg, strlen(svg), TRUE, &info, &problem));
	g_assert_nonnull(strstr(problem, "first bytes"));
	g_assert_false(axis_book_image_read((const guint8 *)script, strlen(script), TRUE, &info, &problem));
	g_assert_false(axis_book_image_read((const guint8 *)html, strlen(html), TRUE, &info, &problem));
	/* Its dimensions: 10,000 a side, 40 million in all. */
	g_assert_true(image_ok(png_of(10000, 4000, 0), &info, &problem));
	g_assert_false(image_ok(png_of(10001, 10, 0), &info, &problem));
	g_assert_false(image_ok(png_of(7000, 7000, 0), &info, &problem));
	g_assert_false(image_ok(png_of(0, 10, 0), &info, &problem));
	/* A JPEG's frame header past its 200 segments. */
	g_assert_true(image_ok(jpeg_of(10, 10, AXIS_BOOK_IMAGE_JPEG_SEGMENTS - 2), &info, &problem));
	g_assert_false(image_ok(jpeg_of(10, 10, AXIS_BOOK_IMAGE_JPEG_SEGMENTS + 1), &info, &problem));
	/* Larger than 10 MiB. */
	{
		gsize n = AXIS_BOOK_IMAGE_MAX_BYTES + 1;
		guint8 *big = g_malloc0(n);
		GByteArray *png = png_of(10, 10, 0);

		memcpy(big, png->data, png->len);
		g_byte_array_unref(png);
		g_assert_false(axis_book_image_read(big, n, TRUE, &info, &problem));
		g_assert_true(axis_book_image_read(big, n - 1, TRUE, &info, &problem));
		g_free(big);
	}
}

/* Too many frames, or too many pixels across its frames. */
static void
test_image_animated(void)
{
	AxisBookImageInfo info;
	const gchar *problem = NULL;

	g_assert_true(image_ok(gif_of(4, 4, AXIS_BOOK_IMAGE_MAX_FRAMES), &info, &problem));
	g_assert_cmpuint(info.frames, ==, AXIS_BOOK_IMAGE_MAX_FRAMES);
	g_assert_false(image_ok(gif_of(4, 4, AXIS_BOOK_IMAGE_MAX_FRAMES + 1), &info, &problem));
	g_assert_nonnull(strstr(problem, "frames"));
	g_assert_true(image_ok(webp_of(4, 4, AXIS_BOOK_IMAGE_MAX_FRAMES), &info, &problem));
	g_assert_false(image_ok(webp_of(4, 4, AXIS_BOOK_IMAGE_MAX_FRAMES + 1), &info, &problem));
	g_assert_false(image_ok(png_of(4, 4, AXIS_BOOK_IMAGE_MAX_FRAMES + 1), &info, &problem));
	/* 1,000 by 1,000 by 400 frames is 400 million; 401 is past it. */
	g_assert_true(image_ok(gif_of(1000, 1000, 400), &info, &problem));
	g_assert_false(image_ok(gif_of(1000, 1000, 401), &info, &problem));
	g_assert_false(image_ok(webp_of(2000, 2000, 101), &info, &problem));
}

/* A frame that lies past the size counted is refused, in each format, from
 * the seeds of fuzz-book-image (offset included); one inside it passes. */
static void
test_image_frames_inside(void)
{
	static const struct
	{
		const gchar *seed;
		gboolean     passes;
	} cases[] = {
		{ "gif-frame-past-screen", FALSE }, { "gif-frame-offset-past", FALSE }, { "gif-frame-offset-inside", TRUE },
		{ "apng-frame-past-canvas", FALSE }, { "apng-frame-offset-past", FALSE }, { "apng-frame-inside", TRUE },
		{ "webp-frame-past-canvas", FALSE }, { "webp-frame-offset-past", FALSE }, { "webp-frame-inside", TRUE },
		{ "webp-still-bitstream-past", FALSE }, { "webp-still-bitstream-inside", TRUE },
	};
	guint i;

	for (i = 0; i < G_N_ELEMENTS(cases); i++) {
		g_autofree gchar *path = g_build_filename("tests/fuzz/corpus/fuzz-book-image", cases[i].seed, NULL);
		g_autofree gchar *bytes = NULL;
		gsize length = 0;
		AxisBookImageInfo info;
		const gchar *problem = NULL;

		g_assert_true(g_file_get_contents(path, &bytes, &length, NULL));
		if (axis_book_image_read((const guint8 *)bytes, length, TRUE, &info, &problem) != cases[i].passes)
			g_error("%s: %s", cases[i].seed, cases[i].passes ? problem : "was passed");
		if (cases[i].passes) {
			if (strstr(cases[i].seed, "still") == NULL)
				g_assert_cmpuint(info.frame_right, >, 0);
			g_assert_cmpuint(info.frame_right, <=, info.width);
			g_assert_cmpuint(info.frame_bottom, <=, info.height);
		} else {
			g_assert_nonnull(strstr(problem, "extends past"));
		}
	}
}

/* ── The container ──────────────────────────────────────────────── */

static GByteArray *
saltmere(void)
{
	g_autofree gchar *one = axis_test_epub_chapter("<h1>One</h1><p id=\"start\">The lanterns.</p>");
	g_autofree gchar *two = axis_test_epub_chapter("<h1>Two</h1>");
	static const gchar nav[] = "<?xml version=\"1.0\" encoding=\"UTF-8\"?>\n<!DOCTYPE html>\n<html "
		"xmlns=\"http://www.w3.org/1999/xhtml\" xmlns:epub=\"http://www.idpf.org/2007/ops\"><head><title>Contents"
		"</title></head><body><nav epub:type=\"landmarks\"><ol><li><a href=\"ch1.xhtml\">Landmark</a></li></ol></nav>"
		"<nav epub:type=\"toc\" id=\"toc\"><h1>Contents</h1><ol><li><a href=\"ch1.xhtml\">  Chapter\n One </a><ol>"
		"<li><a href=\"ch1.xhtml#start\">The <em>start</em></a></li></ol></li><li><span>Part two</span><ol><li><a "
		"href=\"text/ch2.xhtml\">Chapter Two</a></li></ol></li><li><a href=\"https://www.example.org/\">Outside</a>"
		"</li></ol></nav></body></html>\n";
	static const gchar ncx[] = "<?xml version=\"1.0\" encoding=\"UTF-8\"?>\n<!DOCTYPE ncx PUBLIC \"-//NISO//DTD ncx "
		"2005-1//EN\" \"ncx-2005-1.dtd\">\n<ncx xmlns=\"http://www.daisy.example/z3986/2005/ncx/\" version=\"2005-1\">"
		"<navMap><navPoint id=\"p1\"><navLabel><text>First</text></navLabel><content src=\"ch1.xhtml\"/><navPoint "
		"id=\"p2\"><navLabel><text>Inner</text></navLabel><content src=\"ch1.xhtml#start\"/></navPoint></navPoint>"
		"</navMap></ncx>\n";
	AxisTestEpubPart parts[] = {
		{ "OEBPS/nav.xhtml", "application/xhtml+xml", "nav", FALSE, FALSE, nav, 0 },
		{ "OEBPS/toc.ncx", "application/x-dtbncx+xml", NULL, FALSE, FALSE, ncx, 0 },
		{ "OEBPS/ch1.xhtml", "application/xhtml+xml", NULL, TRUE, FALSE, one, 0 },
		{ "OEBPS/notes.css", "text/css", NULL, TRUE, FALSE, "p { color: red }", 0 },
		{ "OEBPS/text/ch2.xhtml", "application/xhtml+xml; charset=utf-8", NULL, TRUE, TRUE, two, 0 },
		{ "OEBPS/img/a.jpg", "image/jpeg", "cover-image", FALSE, FALSE, "\xff\xd8\xff", 3 },
	};

	return axis_test_epub_build("The Saltmere Ledger", "pre-paginated", parts, G_N_ELEMENTS(parts), NULL);
}

/* The container split out of the import's reader: what the import read
 * before (the seeds read as their names say, in test-book-file too), and
 * the manifest, the spine, the navigation document, the NCX and
 * rendition:layout. */
static void
test_epub_structure(void)
{
	g_autoptr(GByteArray) bytes = saltmere();
	AxisBookMemorySource src;
	g_autoptr(AxisBookEpub) epub = NULL;
	const gchar *problem = NULL;
	const AxisBookEpubItem *item;
	g_autoptr(AxisBookFile) file = NULL;
	g_autofree gchar *chapter = NULL;
	gsize length = 0;

	axis_book_source_init_memory(&src, bytes->data, bytes->len);
	g_assert_cmpint(axis_book_epub_open(&src.source, &epub, &problem), ==, AXIS_BOOK_FILE_OK);
	g_assert_cmpstr(axis_book_epub_get_package_name(epub), ==, "OEBPS/content.opf");
	g_assert_cmpint(axis_book_epub_read_structure(epub, &problem), ==, AXIS_BOOK_FILE_OK);
	g_assert_cmpuint(axis_book_epub_get_n_items(epub), ==, 6);
	item = axis_book_epub_get_item(epub, 4);
	g_assert_cmpstr(item->id, ==, "item5");
	g_assert_cmpstr(item->name, ==, "OEBPS/text/ch2.xhtml");
	g_assert_cmpstr(item->media_type, ==, "application/xhtml+xml");
	g_assert_cmpint(item->entry, >=, 0);
	g_assert_cmpuint(axis_book_epub_get_n_spine(epub), ==, 3);
	g_assert_cmpuint(axis_book_epub_get_spine(epub, 0)->item, ==, 2);
	g_assert_true(axis_book_epub_get_spine(epub, 0)->linear);
	g_assert_false(axis_book_epub_get_spine(epub, 2)->linear);
	g_assert_cmpint(axis_book_epub_get_nav(epub), ==, 0);
	g_assert_cmpint(axis_book_epub_get_ncx(epub), ==, 1);
	g_assert_true(axis_book_epub_get_pre_paginated(epub));
	g_assert_cmpint(axis_book_epub_find_item(epub, "OEBPS/img/a.jpg"), ==, 5);
	g_assert_cmpint(axis_book_epub_spine_of_item(epub, 4), ==, 2);
	g_assert_cmpint(axis_book_epub_read_item(epub, &src.source, 2, AXIS_BOOK_CHAPTER_MAX_BYTES, &chapter, &length,
		&problem), ==, AXIS_BOOK_FILE_OK);
	g_assert_nonnull(strstr(chapter, "The lanterns."));

	/* The import's reader reads the same file as before. */
	file = axis_book_file_read_bytes(AXIS_BOOK_FORMAT_EPUB, bytes->data, bytes->len);
	g_assert_cmpint(file->state, ==, AXIS_BOOK_FILE_OK);
	g_assert_cmpstr(file->title, ==, "The Saltmere Ledger");

	/* Addresses resolved as the reader resolves them. */
	{
		gchar *name = NULL;

		g_assert_true(axis_book_epub_resolve("OEBPS/text/c.xhtml", "../img/a%20b.jpg", 16, &name));
		g_assert_cmpstr(name, ==, "OEBPS/img/a b.jpg");
		g_free(name);
		g_assert_true(axis_book_epub_resolve("OEBPS/c.xhtml", "./x.xhtml", 9, &name));
		g_assert_cmpstr(name, ==, "OEBPS/x.xhtml");
		g_free(name);
		g_assert_false(axis_book_epub_resolve("OEBPS/c.xhtml", "../../x", 7, &name));
		g_assert_false(axis_book_epub_resolve("OEBPS/c.xhtml", "%2e%2e/%2e%2e/x", 15, &name));
		g_assert_false(axis_book_epub_resolve("OEBPS/c.xhtml", "a//b", 4, &name));
		g_assert_false(axis_book_epub_resolve("OEBPS/c.xhtml", "/etc/passwd", 11, &name));
		g_assert_false(axis_book_epub_resolve("OEBPS/c.xhtml", "%ff.xhtml", 9, &name));
		g_assert_false(axis_book_epub_resolve("OEBPS/c.xhtml", "a%00b", 5, &name));
	}
	/* A manifest past 10,000 items is not read. */
	{
		AxisTestEpubPart *many = g_new0(AxisTestEpubPart, AXIS_BOOK_EPUB_MAX_MANIFEST + 1);
		g_autoptr(GPtrArray) names = g_ptr_array_new_with_free_func(g_free);
		g_autoptr(GByteArray) big = NULL;
		g_autoptr(AxisBookEpub) other = NULL;
		AxisBookMemorySource src2;
		guint i;

		for (i = 0; i <= AXIS_BOOK_EPUB_MAX_MANIFEST; i++) {
			gchar *name = g_strdup_printf("OEBPS/p%u.xhtml", i);

			g_ptr_array_add(names, name);
			many[i].name = name;
			many[i].media_type = "application/xhtml+xml";
			/* Only the first has an entry: the ZIP's own bound of entries
			 * is not what refuses it. */
			many[i].data = i == 0 ? "x" : NULL;
			many[i].spine = i < 3;
		}
		big = axis_test_epub_build("Copper Lanterns", NULL, many, AXIS_BOOK_EPUB_MAX_MANIFEST + 1, NULL);
		axis_book_source_init_memory(&src2, big->data, big->len);
		g_assert_cmpint(axis_book_epub_open(&src2.source, &other, &problem), ==, AXIS_BOOK_FILE_OK);
		g_assert_cmpint(axis_book_epub_read_structure(other, &problem), ==, AXIS_BOOK_FILE_UNREADABLE);
		g_assert_nonnull(strstr(problem, "manifest has more items"));
		g_clear_pointer(&other, axis_book_epub_unref);
		g_clear_pointer(&big, g_byte_array_unref);
		/* 10,000 items are read. */
		big = axis_test_epub_build("Copper Lanterns", NULL, many, AXIS_BOOK_EPUB_MAX_MANIFEST, NULL);
		axis_book_source_init_memory(&src2, big->data, big->len);
		g_assert_cmpint(axis_book_epub_open(&src2.source, &other, &problem), ==, AXIS_BOOK_FILE_OK);
		g_assert_cmpint(axis_book_epub_read_structure(other, &problem), ==, AXIS_BOOK_FILE_OK);
		g_assert_cmpuint(axis_book_epub_get_n_items(other), ==, AXIS_BOOK_EPUB_MAX_MANIFEST);
		g_assert_cmpint(axis_book_epub_get_item(other, 1)->entry, ==, -1);
		g_free(many);
	}
}

/* The navigation document, else the NCX, within their bounds; the note for
 * a book laid out page by page is the container's pre_paginated. */
static void
test_contents(void)
{
	g_autoptr(GByteArray) bytes = saltmere();
	AxisBookMemorySource src;
	g_autoptr(AxisBookEpub) epub = NULL;
	const gchar *problem = NULL;
	g_autofree gchar *nav = NULL;
	g_autofree gchar *ncx = NULL;
	gsize length = 0;
	g_autoptr(GPtrArray) entries = NULL;
	g_autoptr(GPtrArray) ncx_entries = NULL;
	AxisBookContentsEntry *e;

	axis_book_source_init_memory(&src, bytes->data, bytes->len);
	g_assert_cmpint(axis_book_epub_open(&src.source, &epub, &problem), ==, AXIS_BOOK_FILE_OK);
	g_assert_cmpint(axis_book_epub_read_structure(epub, &problem), ==, AXIS_BOOK_FILE_OK);
	g_assert_cmpint(axis_book_epub_read_item(epub, &src.source, 0, AXIS_BOOK_CHAPTER_MAX_BYTES, &nav, &length, &problem),
		==, AXIS_BOOK_FILE_OK);
	g_assert_true(axis_book_contents_read(AXIS_BOOK_CONTENTS_NAV, nav, length, "OEBPS/nav.xhtml", &entries, &problem));
	g_assert_cmpuint(entries->len, ==, 5);
	e = g_ptr_array_index(entries, 0);
	g_assert_cmpstr(e->label, ==, "Chapter One");
	g_assert_cmpuint(e->level, ==, 1);
	g_assert_cmpstr(e->name, ==, "OEBPS/ch1.xhtml");
	g_assert_null(e->fragment);
	e = g_ptr_array_index(entries, 1);
	g_assert_cmpstr(e->label, ==, "The start");
	g_assert_cmpuint(e->level, ==, 2);
	g_assert_cmpstr(e->fragment, ==, "start");
	e = g_ptr_array_index(entries, 2);
	g_assert_cmpstr(e->label, ==, "Part two");
	g_assert_null(e->name);
	e = g_ptr_array_index(entries, 4);
	g_assert_cmpstr(e->label, ==, "Outside");
	g_assert_null(e->name);

	g_assert_cmpint(axis_book_epub_read_item(epub, &src.source, 1, AXIS_BOOK_CHAPTER_MAX_BYTES, &ncx, &length, &problem),
		==, AXIS_BOOK_FILE_OK);
	g_assert_true(axis_book_contents_read(AXIS_BOOK_CONTENTS_NCX, ncx, length, "OEBPS/toc.ncx", &ncx_entries,
		&problem));
	g_assert_cmpuint(ncx_entries->len, ==, 2);
	e = g_ptr_array_index(ncx_entries, 1);
	g_assert_cmpstr(e->label, ==, "Inner");
	g_assert_cmpuint(e->level, ==, 2);
	g_assert_cmpstr(e->name, ==, "OEBPS/ch1.xhtml");
	g_assert_cmpstr(e->fragment, ==, "start");

	/* Bounds: 2,000 entries, 6 levels, 300 characters a label. */
	{
		g_autoptr(GString) doc = g_string_new("<html xmlns=\"http://www.w3.org/1999/xhtml\" "
			"xmlns:epub=\"http://www.idpf.org/2007/ops\"><body><nav epub:type=\"toc\">");
		g_autoptr(GPtrArray) list = NULL;
		g_autofree gchar *long_label = g_strnfill(400, 'L');
		guint i;

		for (i = 0; i < 8; i++)
			g_string_append_printf(doc, "<ol><li><a href=\"ch1.xhtml\">%s%u</a>", i == 0 ? long_label : "Level ", i + 1);
		for (i = 0; i < 8; i++)
			g_string_append(doc, "</li></ol>");
		g_string_append(doc, "<ol>");
		for (i = 0; i < AXIS_BOOK_CONTENTS_MAX_ENTRIES; i++)
			g_string_append_printf(doc, "<li><a href=\"ch1.xhtml\">Entry %u</a></li>", i);
		g_string_append(doc, "</ol></nav></body></html>");
		g_assert_true(axis_book_contents_read(AXIS_BOOK_CONTENTS_NAV, doc->str, doc->len, "OEBPS/nav.xhtml", &list,
			&problem));
		g_assert_cmpuint(list->len, ==, AXIS_BOOK_CONTENTS_MAX_ENTRIES);
		g_assert_cmpuint(g_utf8_strlen(((AxisBookContentsEntry *)g_ptr_array_index(list, 0))->label, -1), ==,
			AXIS_BOOK_CONTENTS_MAX_LABEL);
		g_assert_cmpuint(((AxisBookContentsEntry *)g_ptr_array_index(list, 5))->level, ==, 6);
		g_assert_cmpuint(((AxisBookContentsEntry *)g_ptr_array_index(list, 7))->level, ==, 6);
		g_assert_cmpstr(((AxisBookContentsEntry *)g_ptr_array_index(list, 7))->label, ==, "Level 8");
	}
	/* A label cut where a space falls ends without it (a case the fuzz
	 * target found). */
	{
		g_autoptr(GString) doc = g_string_new("<html xmlns=\"http://www.w3.org/1999/xhtml\" "
			"xmlns:epub=\"http://www.idpf.org/2007/ops\"><body><nav epub:type=\"toc\"><ol><li><a href=\"ch1.xhtml\">");
		g_autoptr(GPtrArray) list = NULL;
		const gchar *label;
		guint i;

		for (i = 0; i < 100; i++)
			g_string_append(doc, "Long ");
		g_string_append(doc, "</a></li></ol></nav></body></html>");
		g_assert_true(axis_book_contents_read(AXIS_BOOK_CONTENTS_NAV, doc->str, doc->len, "OEBPS/nav.xhtml", &list,
			&problem));
		label = ((AxisBookContentsEntry *)g_ptr_array_index(list, 0))->label;
		g_assert_cmpuint(g_utf8_strlen(label, -1), ==, AXIS_BOOK_CONTENTS_MAX_LABEL - 1);
		g_assert_true(g_str_has_suffix(label, "Long"));
	}
	/* A navigation document the reader refuses says why. */
	{
		GPtrArray *list = NULL;

		g_assert_false(axis_book_contents_read(AXIS_BOOK_CONTENTS_NAV, "<!DOCTYPE x [<!ENTITY a \"b\">]><x/>", 33,
			"OEBPS/nav.xhtml", &list, &problem));
		g_assert_null(list);
		g_assert_nonnull(strstr(problem, "internal subset"));
	}
}

/* ── The container kept in memory ───────────────────────────────── */

static gchar *
write_epub(
	const gchar *dir,
	const gchar *name,
	GByteArray  *bytes
){
	gchar *path = g_build_filename(dir, name, NULL);
	g_autoptr(GError) error = NULL;

	g_assert_true(g_file_set_contents(path, (const gchar *)bytes->data, (gssize)bytes->len, &error));
	g_assert_no_error(error);
	return path;
}

static AxisBookEpub *
cache_open(
	AxisBookEpubCache *cache,
	const gchar       *path,
	gint64             now
){
	gint fd = open(path, O_RDONLY | O_CLOEXEC);
	AxisBookFileState state;
	const gchar *problem = NULL;
	AxisBookEpub *epub;

	g_assert_cmpint(fd, >=, 0);
	epub = axis_book_epub_cache_open(cache, fd, now, &state, &problem);
	close(fd);
	g_assert_cmpint(state, ==, AXIS_BOOK_FILE_OK);
	return epub;
}

/* A second image of a file does not read its directory again; a file
 * replaced or changed in place is read again; the last 4 files are kept,
 * each for 10 minutes unused. */
static void
test_container_cache(void)
{
	g_autofree gchar *dir = g_dir_make_tmp("axis-book-read-XXXXXX", NULL);
	g_autoptr(GByteArray) bytes = saltmere();
	g_autofree gchar *path = write_epub(dir, "a.epub", bytes);
	g_autoptr(AxisBookEpubCache) cache = axis_book_epub_cache_new(NULL, NULL, NULL);
	g_auto(GStrv) others = g_new0(gchar *, AXIS_BOOK_EPUB_CACHE_FILES + 1);
	gint64 now = 1000;
	gint held;
	guint i;

	axis_book_epub_unref(cache_open(cache, path, now));
	g_assert_cmpuint(axis_book_epub_cache_get_reads(cache), ==, 1);
	axis_book_epub_unref(cache_open(cache, path, now + 1));
	g_assert_cmpuint(axis_book_epub_cache_get_reads(cache), ==, 1);

	/* Changed in place: another size and another time. */
	{
		gint fd = open(path, O_WRONLY | O_APPEND | O_CLOEXEC);
		struct timespec times[2] = { { 1000000, 0 }, { 1000000, 0 } };

		g_assert_cmpint(fd, >=, 0);
		g_assert_cmpint(write(fd, "\n", 1), ==, 1);
		g_assert_cmpint(futimens(fd, times), ==, 0);
		close(fd);
	}
	axis_book_epub_unref(cache_open(cache, path, now + 2));
	g_assert_cmpuint(axis_book_epub_cache_get_reads(cache), ==, 2);

	/* Replaced by another file, the old one held open so that its inode
	 * cannot be the new one's. */
	held = open(path, O_RDONLY | O_CLOEXEC);
	{
		g_autofree gchar *other = write_epub(dir, "b.epub", bytes);

		g_assert_cmpint(g_rename(other, path), ==, 0);
	}
	axis_book_epub_unref(cache_open(cache, path, now + 3));
	g_assert_cmpuint(axis_book_epub_cache_get_reads(cache), ==, 3);
	close(held);

	/* Four more files: the first is no longer kept.  Each stays until the
	 * end, so that no two of them can have the same inode. */
	for (i = 0; i < AXIS_BOOK_EPUB_CACHE_FILES; i++) {
		g_autofree gchar *name = g_strdup_printf("c%u.epub", i);

		others[i] = write_epub(dir, name, bytes);
		axis_book_epub_unref(cache_open(cache, others[i], now + 10 + i));
	}
	g_assert_cmpuint(axis_book_epub_cache_get_reads(cache), ==, 3 + AXIS_BOOK_EPUB_CACHE_FILES);
	axis_book_epub_unref(cache_open(cache, path, now + 20));
	g_assert_cmpuint(axis_book_epub_cache_get_reads(cache), ==, 4 + AXIS_BOOK_EPUB_CACHE_FILES);
	/* Kept while used; dropped after 10 minutes unused. */
	axis_book_epub_unref(cache_open(cache, path, now + 20 + AXIS_BOOK_EPUB_CACHE_IDLE_US - 1));
	g_assert_cmpuint(axis_book_epub_cache_get_reads(cache), ==, 4 + AXIS_BOOK_EPUB_CACHE_FILES);
	axis_book_epub_unref(cache_open(cache, path, now + 20 + 2 * AXIS_BOOK_EPUB_CACHE_IDLE_US));
	g_assert_cmpuint(axis_book_epub_cache_get_reads(cache), ==, 5 + AXIS_BOOK_EPUB_CACHE_FILES);

	for (i = 0; i < AXIS_BOOK_EPUB_CACHE_FILES; i++)
		g_unlink(others[i]);
	g_unlink(path);
	g_rmdir(dir);
}

/* ── The page the reader's views write ──────────────────────────── */

/* The views write each page with htmx-glib's nodes, text as fragments; the
 * HTML is the writer's of axis-book-chapter.c, attributes aside (htmx-glib
 * writes them in the order of its table). */
static gint
compare_strings(
	gconstpointer a,
	gconstpointer b
){
	return strcmp(*(const gchar *const *)a, *(const gchar *const *)b);
}

static gchar *
sorted_attributes(const gchar *html)
{
	g_autoptr(GString) out = g_string_new(NULL);
	const gchar *p = html;

	while (*p != '\0') {
		const gchar *lt = strchr(p, '<');
		const gchar *gt;
		g_autoptr(GPtrArray) attrs = g_ptr_array_new_with_free_func(g_free);
		const gchar *s;
		guint i;

		if (lt == NULL) {
			g_string_append(out, p);
			break;
		}
		g_string_append_len(out, p, lt - p);
		gt = strchr(lt, '>');
		g_assert_nonnull(gt);
		s = lt + 1;
		while (*s != ' ' && *s != '>' && s < gt)
			s++;
		g_string_append_len(out, lt, s - lt);
		while (s < gt && *s == ' ' && s[1] != '/') {
			const gchar *q = strchr(strchr(s, '"') + 1, '"');

			g_ptr_array_add(attrs, g_strndup(s, (gsize)(q + 1 - s)));
			s = q + 1;
		}
		g_ptr_array_sort(attrs, compare_strings);
		for (i = 0; i < attrs->len; i++)
			g_string_append(out, g_ptr_array_index(attrs, i));
		g_string_append_len(out, s, gt + 1 - s);
		p = gt + 1;
	}
	return g_string_free(g_steal_pointer(&out), FALSE);
}

static void
test_views_write_the_same(void)
{
	static const gchar *const bodies[] = {
		"<p>a <em>b</em> c &lt;x&gt; &amp; \"q\" 'a'</p><hr/><p>x<br/>y</p>",
		"<table><caption>k</caption><tr><td colspan=\"2\" rowspan=\"3\">a</td><th scope=\"row\">b</th></tr></table>",
		"<p id=\"one\" lang=\"en\" dir=\"ltr\"><a href=\"ch2.xhtml\">n</a> <a href=\"#one\">self</a> <a "
		"href=\"https://www.example.org/\">out</a></p><img src=\"img/b.png\" alt=\"pic\" width=\"10\" height=\"20\"/>",
		"<iframe/><ol start=\"3\" reversed=\"\" type=\"a\"><li value=\"2\">x</li></ol><abbr title=\"t\">T</abbr>"
		"<bdo dir=\"rtl\">r</bdo><pre>\nline</pre>",
		"<div id=\"wrap\" lang=\"fr\"><p>alone in a div</p></div>",
		NULL
	};
	guint i;

	for (i = 0; bodies[i] != NULL; i++) {
		g_autofree gchar *xhtml = axis_test_epub_chapter(bodies[i]);
		const gchar *problem = NULL;
		g_autoptr(AxisBookChapter) chapter = read_bytes(xhtml, strlen(xhtml), &problem);
		AxisBookPageContext page;
		g_autoptr(HtmxNode) node = NULL;
		g_autofree gchar *mine = NULL;
		g_autofree gchar *views = NULL;
		g_autofree gchar *a = NULL;
		g_autofree gchar *b = NULL;

		page_context(&page, 1);
		mine = axis_book_chapter_page_html(chapter, &page);
		node = axis_books_read_page_content(chapter, &page);
		views = htmx_element_render(HTMX_ELEMENT(node));
		a = sorted_attributes(mine);
		b = sorted_attributes(views);
		if (strcmp(a, b) != 0)
			g_error("the views write\n %s\nnot\n %s", views, mine);
	}
}

/* The same, for every chapter of the fuzz targets' seeds (hostile ones
 * among them) and every page of each: the writer that is served writes what
 * the string writer does. */
static void
test_views_write_the_same_on_seeds(void)
{
	g_autoptr(GDir) dir = g_dir_open("tests/fuzz/corpus/fuzz-book-chapter", 0, NULL);
	const gchar *name;
	guint compared = 0;

	g_assert_nonnull(dir);
	while ((name = g_dir_read_name(dir)) != NULL) {
		g_autofree gchar *path = g_build_filename("tests/fuzz/corpus/fuzz-book-chapter", name, NULL);
		g_autofree gchar *bytes = NULL;
		gsize length = 0;
		const gchar *problem = NULL;
		g_autoptr(AxisBookChapter) chapter = NULL;
		guint n;

		g_assert_true(g_file_get_contents(path, &bytes, &length, NULL));
		chapter = read_bytes(bytes, length, &problem);
		if (chapter == NULL)
			continue;
		for (n = 1; n <= axis_book_chapter_get_n_pages(chapter); n++) {
			AxisBookPageContext page;
			g_autoptr(HtmxNode) node = NULL;
			g_autofree gchar *mine = NULL;
			g_autofree gchar *views = NULL;
			g_autofree gchar *a = NULL;
			g_autofree gchar *b = NULL;

			page_context(&page, n);
			mine = axis_book_chapter_page_html(chapter, &page);
			node = axis_books_read_page_content(chapter, &page);
			views = htmx_element_render(HTMX_ELEMENT(node));
			a = sorted_attributes(mine);
			b = sorted_attributes(views);
			if (strcmp(a, b) != 0)
				g_error("%s page %u: the views write\n %s\nnot\n %s", name, n, views, mine);
			compared++;
		}
	}
	g_assert_cmpuint(compared, >, 20);
}

int
main(int argc, char **argv)
{
	g_test_init(&argc, &argv, NULL);
	g_test_add_func("/book-read/chapter/script-and-style", test_script_and_style);
	g_test_add_func("/book-read/chapter/attributes", test_attributes);
	g_test_add_func("/book-read/chapter/text-runs", test_text_runs);
	g_test_add_func("/book-read/chapter/addresses", test_addresses);
	g_test_add_func("/book-read/chapter/htmx-and-ids", test_htmx_and_ids);
	g_test_add_func("/book-read/chapter/doctype-entities", test_doctype_entities);
	g_test_add_func("/book-read/chapter/xhtml-mode", test_xhtml_mode);
	g_test_add_func("/book-read/chapter/objects", test_objects);
	g_test_add_func("/book-read/chapter/content-model", test_content_model);
	g_test_add_func("/book-read/chapter/links-inside", test_links_inside);
	g_test_add_func("/book-read/chapter/bounds-and-pages", test_bounds_and_pages);
	g_test_add_func("/book-read/chapter/address-isolated", test_address_isolated);
	g_test_add_func("/book-read/image/checked", test_image_checked);
	g_test_add_func("/book-read/image/animated", test_image_animated);
	g_test_add_func("/book-read/image/frames-inside", test_image_frames_inside);
	g_test_add_func("/book-read/image/budget", test_image_budget);
	g_test_add_func("/book-read/image/reads-bounded", test_image_reads_bounded);
	g_test_add_func("/book-read/epub/structure", test_epub_structure);
	g_test_add_func("/book-read/contents", test_contents);
	g_test_add_func("/book-read/container-cache", test_container_cache);
	g_test_add_func("/book-read/views-write-the-same", test_views_write_the_same);
	g_test_add_func("/book-read/views-write-the-same-on-seeds", test_views_write_the_same_on_seeds);
	return g_test_run();
}
