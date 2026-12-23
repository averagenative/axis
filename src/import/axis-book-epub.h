/*
 * axis-book-epub.h - the container of an EPUB or a KEPUB, read within bounds
 * SPDX-License-Identifier: AGPL-3.0-or-later
 *
 * Split out of the reader of a downloaded book's file (axis-book-file.c),
 * and shared by it, by the reader in the browser (books, design.md section
 * 6d) and later by the repair of a copy for a Kindle (section 6c).  An EPUB
 * is hostile input.
 *
 * What axis_book_epub_open() reads, in this order, each failure with its
 * own sentence: the ZIP's central directory at the end (every entry's name
 * checked: no absolute name, no ".." component, no name twice; at most
 * AXIS_BOOK_FILE_MAX_ENTRIES entries in a directory of at most
 * AXIS_BOOK_FILE_MAX_DIRECTORY bytes; no ZIP64, no archive in parts), the
 * an entry "mimetype" (anywhere in the directory, stored or deflated) with "application/epub+zip", the marks of DRM
 * (META-INF/rights.xml, META-INF/license.lcpl, META-INF/sinf.xml, and an
 * encryption in META-INF/encryption.xml other than the two font
 * obfuscations), META-INF/container.xml, and the bytes of the package
 * document it names.  The import's reader reads the package's metadata from
 * those bytes as it did before the split.
 *
 * What axis_book_epub_read_structure() reads of the package document, for
 * the reader: the manifest (each item's id, its address resolved to an
 * entry's name, its media type and its properties; at most
 * AXIS_BOOK_EPUB_MAX_MANIFEST items), the spine (each item and whether it
 * is linear; at most AXIS_BOOK_EPUB_MAX_SPINE), the navigation document
 * (the item whose properties hold "nav"), the NCX (the spine's "toc") and
 * rendition:layout.
 *
 * An entry is inflated through GIO's raw deflate, never past the bound its
 * caller gives or the size the directory states, and never from more than
 * AXIS_BOOK_FILE_MAX_PACKED bytes as stored.  The XML is read by the bounded
 * reader of indexer/axis-indexer-xml.h.
 *
 * The container is kept in memory by AxisBookEpubCache for the last
 * AXIS_BOOK_EPUB_CACHE_FILES files read, keyed by the identity fstat() gives
 * of the descriptor just opened (its device, inode, size, and change and
 * modification times to the nanosecond), each dropped after
 * AXIS_BOOK_EPUB_CACHE_IDLE_US unused.  A container read holds no
 * descriptor: each entry is read through the source its caller gives.
 *
 * The archive itself is read by axis-book-zip.h.
 *
 * GLib and GIO only, no file of its own opened: in the fuzz library.
 */

#ifndef AXIS_BOOK_EPUB_H
#define AXIS_BOOK_EPUB_H

#include <glib.h>

#include "import/axis-book-file.h"
#include "import/axis-book-zip.h"
#include "indexer/axis-indexer-xml.h"

G_BEGIN_DECLS

#define AXIS_BOOK_EPUB_MAX_MANIFEST    10000	/* items of a manifest */
#define AXIS_BOOK_EPUB_MAX_SPINE       5000	/* items of a spine */
#define AXIS_BOOK_EPUB_MAX_PATH        1024	/* bytes of a name resolved */
#define AXIS_BOOK_EPUB_CACHE_FILES     4
#define AXIS_BOOK_EPUB_CACHE_IDLE_US   (G_GINT64_CONSTANT(10) * 60 * G_USEC_PER_SEC)

/**
 * AxisBookEpubItem:
 * @id: its id
 * @name: (nullable): the entry's name its address resolves to, %NULL when
 *   it resolves to none (an address outside the book, or above its top)
 * @media_type: its media type, lower case, without parameters ("" for none)
 * @properties: its properties ("" for none)
 * @entry: the index of its entry in the directory, or -1 when there is none
 */
typedef struct
{
	gchar *id;
	gchar *name;
	gchar *media_type;
	gchar *properties;
	gint   entry;
} AxisBookEpubItem;

typedef struct
{
	guint    item;	/* its index in the manifest */
	gboolean linear;
} AxisBookEpubSpine;

typedef struct _AxisBookEpub AxisBookEpub;

/**
 * axis_book_epub_open:
 * @epub: (out) (transfer full): the container, when %AXIS_BOOK_FILE_OK
 * @problem: (out): why not, a fixed sentence fragment; at most a name of the
 *   XML EncName form from the file, in a buffer that the next call on the
 *   thread overwrites
 *
 * Returns: %AXIS_BOOK_FILE_OK, or what the file is instead
 */
AxisBookFileState
axis_book_epub_open(
	const AxisBookSource  *src,
	AxisBookEpub         **epub,
	const gchar          **problem
);

AxisBookEpub *
axis_book_epub_ref(AxisBookEpub *self);

void
axis_book_epub_unref(AxisBookEpub *self);

G_DEFINE_AUTOPTR_CLEANUP_FUNC(AxisBookEpub, axis_book_epub_unref)

/* The package document (NUL-ended), and its name.  It is as stored in the
 * file, except when it was written in ISO-8859-1 or windows-1252 with a byte
 * at or above 0x80: then it is those bytes decoded into UTF-8 (design.md,
 * section 6f), and axis_book_epub_get_package_decoded() is %TRUE.  A copy of
 * the file never edits a decoded document by its spans. */
const gchar *
axis_book_epub_get_package(
	AxisBookEpub *self,
	gsize        *length
);

gboolean
axis_book_epub_get_package_decoded(AxisBookEpub *self);

const gchar *
axis_book_epub_get_package_name(AxisBookEpub *self);

/* The manifest, the spine, the navigation document, the NCX and
 * rendition:layout, from the package document; once. */
AxisBookFileState
axis_book_epub_read_structure(
	AxisBookEpub  *self,
	const gchar  **problem
);

guint
axis_book_epub_get_n_items(AxisBookEpub *self);

const AxisBookEpubItem *
axis_book_epub_get_item(
	AxisBookEpub *self,
	guint         index
);

/* The index of the item whose entry is @name, or -1. */
gint
axis_book_epub_find_item(
	AxisBookEpub *self,
	const gchar  *name
);

guint
axis_book_epub_get_n_spine(AxisBookEpub *self);

const AxisBookEpubSpine *
axis_book_epub_get_spine(
	AxisBookEpub *self,
	guint         index
);

/* The first index of the spine that is the item @item, or -1. */
gint
axis_book_epub_spine_of_item(
	AxisBookEpub *self,
	guint         item
);

/* The navigation document's item and the NCX's, or -1. */
gint
axis_book_epub_get_nav(AxisBookEpub *self);

gint
axis_book_epub_get_ncx(AxisBookEpub *self);

/* Whether its rendition:layout is pre-paginated. */
gboolean
axis_book_epub_get_pre_paginated(AxisBookEpub *self);

/* The bytes of item @item through @src, at most @max of them inflated and
 * AXIS_BOOK_FILE_MAX_PACKED as stored, NUL-ended. */
AxisBookFileState
axis_book_epub_read_item(
	AxisBookEpub          *self,
	const AxisBookSource  *src,
	guint                  item,
	gsize                  max,
	gchar                **bytes,
	gsize                 *length,
	const gchar          **problem
);

/* The first @want bytes of item @item inflated (fewer when it is
 * shorter), inflating no further: what an image's header is read from. */
AxisBookFileState
axis_book_epub_read_item_head(
	AxisBookEpub          *self,
	const AxisBookSource  *src,
	guint                  item,
	gsize                  want,
	guint8               **bytes,
	gsize                 *length,
	const gchar          **problem
);

/* How many entries the directory has, and the stated inflated size of the
 * item's entry (0 when it has none). */
guint32
axis_book_epub_get_item_size(
	AxisBookEpub *self,
	guint         item
);

/* The unpacked sizes that the directory states of the entries named .xhtml,
 * .html and .htm, summed; 0 for sizes that cannot be so in a file of
 * @file_size bytes: an entry of more than deflate can make of its packed
 * bytes, a stored one of another size than its packed one, or packed bytes
 * that are more than the file has.  Nothing is unpacked. */
guint64
axis_book_epub_get_text_size(
	AxisBookEpub *self,
	guint64       file_size
);

/* The characters that a person reads in the same entries, without their
 * markup, of the first @max bytes that they unpack to, and in *@unpacked how
 * many bytes those were.  An entry that cannot be read is left out. */
guint64
axis_book_epub_count_text(
	AxisBookEpub         *self,
	const AxisBookSource *src,
	gsize                 max,
	guint64              *unpacked
);

/**
 * axis_book_epub_resolve:
 * @base: the entry's name of the document that holds the address
 * @path: the address's path, without its fragment, as written
 * @length: its length in bytes
 * @name: (out) (transfer full): the entry's name it resolves to
 *
 * Resolves a relative address as the reader does: percent-decoded (valid
 * UTF-8 only, no NUL), against the folder of @base, "." dropped, ".." taking
 * off one folder and refused above the top, an empty segment refused, at
 * most AXIS_BOOK_EPUB_MAX_PATH bytes.  An empty @path is @base itself.  A
 * path that starts with '/' is refused.  The caller tells an address outside
 * the book (a scheme, "//", a query) apart first.
 *
 * Returns: whether it resolves
 */
gboolean
axis_book_epub_resolve(
	const gchar  *base,
	const gchar  *path,
	gsize         length,
	gchar       **name
);

/*
 * Makes a document named @what (in the problem: "its <what> is written in
 * UTF-16...") one the XML reader reads: one declared ISO-8859-1 or
 * windows-1252 with a byte at or above 0x80 is decoded into UTF-8 by a
 * fixed table, *@bytes replaced (owned, g_free) and *@decoded set; one of
 * only ASCII or UTF-8 is left; UTF-16 and any other encoding are refused.
 * *@problem: a sentence in a buffer of the thread, valid until its next
 * call.
 */
AxisBookFileState
axis_book_epub_decode_declared(
	const gchar   *what,
	gchar        **bytes,
	gsize         *length,
	gboolean      *decoded,
	const gchar  **problem
);

/* The limits the package document and container.xml are read with: the
 * declaration of ISO-8859-1 or windows-1252 is taken, since open() decoded
 * the document or it is ASCII. */
AxisXmlLimits
axis_book_epub_xml_limits(gsize length);

/* Data that a user of the cache keeps with a container read (the reader's
 * contents), made once by the cache's prepare function. */
gpointer
axis_book_epub_get_data(AxisBookEpub *self);

/* ── The container kept in memory ───────────────────────────────── */

typedef struct _AxisBookEpubCache AxisBookEpubCache;

/* Called once for a container just read, before it is kept: reads what its
 * user needs of it (its structure, its contents) through @src, and returns
 * the data to keep with it (axis_book_epub_get_data()), or sets *@problem
 * and returns %NULL with a state other than OK in *@state. */
typedef gpointer (*AxisBookEpubPrepare)(AxisBookEpub          *epub,
                                        const AxisBookSource  *src,
                                        AxisBookFileState     *state,
                                        const gchar          **problem,
                                        gpointer               user_data);

AxisBookEpubCache *
axis_book_epub_cache_new(
	AxisBookEpubPrepare prepare,
	GDestroyNotify      free_data,
	gpointer            user_data
);

void
axis_book_epub_cache_free(AxisBookEpubCache *self);

G_DEFINE_AUTOPTR_CLEANUP_FUNC(AxisBookEpubCache, axis_book_epub_cache_free)

/**
 * axis_book_epub_cache_open:
 * @fd: the file, just opened
 * @now_us: the monotonic time, for the expiry of entries unused
 * @state: (out): %AXIS_BOOK_FILE_OK, or what the file is instead
 *
 * The container of the file @fd, from memory when a file of the same
 * identity was read and kept, else read now through @fd and kept.
 *
 * Returns: (transfer full) (nullable): the container, %NULL when not OK
 */
AxisBookEpub *
axis_book_epub_cache_open(
	AxisBookEpubCache  *self,
	gint                fd,
	gint64              now_us,
	AxisBookFileState  *state,
	const gchar       **problem
);

/* How many containers the cache read from a file (not from memory). */
guint
axis_book_epub_cache_get_reads(AxisBookEpubCache *self);

G_END_DECLS

#endif /* AXIS_BOOK_EPUB_H */
