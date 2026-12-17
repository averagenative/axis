/*
 * axis-test-epub.c - made-up EPUB files for the tests (see
 * axis-test-epub.h)
 * SPDX-License-Identifier: AGPL-3.0-or-later
 */

#include "axis-test-epub.h"

#include <string.h>

static guint32
crc32_of(
	const guint8 *p,
	gsize         n
){
	guint32 crc = 0xffffffff;
	gsize i;
	guint k;

	for (i = 0; i < n; i++) {
		crc ^= p[i];
		for (k = 0; k < 8; k++)
			crc = (crc >> 1) ^ (0xedb88320 & (0 - (crc & 1)));
	}
	return ~crc;
}

static void
put16(
	GByteArray *out,
	guint       v
){
	guint8 b[2] = { (guint8)(v & 0xff), (guint8)((v >> 8) & 0xff) };

	g_byte_array_append(out, b, 2);
}

static void
put32(
	GByteArray *out,
	guint32     v
){
	guint8 b[4] = { (guint8)(v & 0xff), (guint8)((v >> 8) & 0xff), (guint8)((v >> 16) & 0xff), (guint8)(v >> 24) };

	g_byte_array_append(out, b, 4);
}

static void
add_entry(
	GByteArray   *out,
	GByteArray   *dir,
	const gchar  *name,
	const guint8 *data,
	gsize         n
){
	guint32 crc = crc32_of(data, n);
	guint32 at = out->len;

	put32(out, 0x04034b50);
	put16(out, 20);
	put16(out, 0);
	put16(out, 0);
	put32(out, 0);
	put32(out, crc);
	put32(out, (guint32)n);
	put32(out, (guint32)n);
	put16(out, (guint)strlen(name));
	put16(out, 0);
	g_byte_array_append(out, (const guint8 *)name, strlen(name));
	g_byte_array_append(out, data, n);
	put32(dir, 0x02014b50);
	put16(dir, 20);
	put16(dir, 20);
	put16(dir, 0);
	put16(dir, 0);
	put32(dir, 0);
	put32(dir, crc);
	put32(dir, (guint32)n);
	put32(dir, (guint32)n);
	put16(dir, (guint)strlen(name));
	put16(dir, 0);
	put16(dir, 0);
	put16(dir, 0);
	put16(dir, 0);
	put32(dir, 0);
	put32(dir, at);
	g_byte_array_append(dir, (const guint8 *)name, strlen(name));
}

GByteArray *
axis_test_epub_build(
	const gchar            *title,
	const gchar            *layout,
	const AxisTestEpubPart *parts,
	guint                   n_parts,
	const gchar            *extra
){
	static const gchar container[] = "<?xml version=\"1.0\" encoding=\"UTF-8\"?>\n<container version=\"1.0\" "
		"xmlns=\"urn:oasis:names:tc:opendocument:xmlns:container\"><rootfiles><rootfile full-path=\"OEBPS/content.opf\" "
		"media-type=\"application/oebps-package+xml\"/></rootfiles></container>\n";
	g_autoptr(GString) opf = g_string_new(NULL);
	g_autoptr(GString) manifest = g_string_new(NULL);
	g_autoptr(GString) spine = g_string_new(NULL);
	g_autoptr(GByteArray) dir = g_byte_array_new();
	GByteArray *out = g_byte_array_new();
	g_autofree gchar *toc = NULL;
	guint entries = 0;
	guint i;

	for (i = 0; i < n_parts; i++) {
		const AxisTestEpubPart *p = &parts[i];
		g_autofree gchar *id = g_strdup_printf("item%u", i + 1);
		g_autofree gchar *href = NULL;
		g_autofree gchar *escaped = NULL;

		if (p->media_type == NULL)
			continue;
		href = g_str_has_prefix(p->name, "OEBPS/") ? g_strdup(p->name + 6) : g_strconcat("../", p->name, NULL);
		escaped = g_markup_escape_text(href, -1);
		g_string_append_printf(manifest, "<item id=\"%s\" href=\"%s\" media-type=\"%s\"%s%s%s/>", id, escaped,
			p->media_type, p->properties != NULL ? " properties=\"" : "", p->properties != NULL ? p->properties : "",
			p->properties != NULL ? "\"" : "");
		if (p->spine)
			g_string_append_printf(spine, "<itemref idref=\"%s\"%s/>", id, p->not_linear ? " linear=\"no\"" : "");
		if (strcmp(p->media_type, "application/x-dtbncx+xml") == 0 && toc == NULL)
			toc = g_strdup(id);
	}
	g_string_append_printf(opf, "<?xml version=\"1.0\" encoding=\"UTF-8\"?>\n<package "
		"xmlns=\"http://www.idpf.org/2007/opf\" version=\"3.0\" unique-identifier=\"id\"><metadata "
		"xmlns:dc=\"http://purl.org/dc/elements/1.1/\"><dc:identifier id=\"id\">urn:uuid:made-up</dc:identifier>"
		"<dc:title>%s</dc:title><dc:creator>Ann Example</dc:creator><dc:language>en</dc:language>%s%s%s</metadata>"
		"<manifest>%s</manifest><spine%s%s%s>%s</spine></package>\n", title,
		layout != NULL ? "<meta property=\"rendition:layout\">" : "", layout != NULL ? layout : "",
		layout != NULL ? "</meta>" : "", manifest->str, toc != NULL ? " toc=\"" : "", toc != NULL ? toc : "",
		toc != NULL ? "\"" : "", spine->str);

	add_entry(out, dir, "mimetype", (const guint8 *)"application/epub+zip", 20);
	add_entry(out, dir, "META-INF/container.xml", (const guint8 *)container, strlen(container));
	add_entry(out, dir, "OEBPS/content.opf", (const guint8 *)opf->str, opf->len);
	entries = 3;
	if (extra != NULL) {
		add_entry(out, dir, extra, (const guint8 *)"<x/>", 4);
		entries++;
	}
	for (i = 0; i < n_parts; i++) {
		gsize n;

		/* In the manifest only: no entry. */
		if (parts[i].data == NULL)
			continue;
		n = parts[i].length != 0 ? parts[i].length : strlen(parts[i].data);
		add_entry(out, dir, parts[i].name, (const guint8 *)parts[i].data, n);
		entries++;
	}
	{
		guint32 at = out->len;

		g_byte_array_append(out, dir->data, dir->len);
		put32(out, 0x06054b50);
		put16(out, 0);
		put16(out, 0);
		put16(out, entries);
		put16(out, entries);
		put32(out, dir->len);
		put32(out, at);
		put16(out, 0);
	}
	return out;
}

gchar *
axis_test_epub_chapter(const gchar *body)
{
	return g_strdup_printf("<?xml version=\"1.0\" encoding=\"UTF-8\"?>\n<!DOCTYPE html>\n<html "
		"xmlns=\"http://www.w3.org/1999/xhtml\" xmlns:epub=\"http://www.idpf.org/2007/ops\" lang=\"en\"><head>"
		"<title>A chapter</title></head><body>%s</body></html>\n", body);
}
