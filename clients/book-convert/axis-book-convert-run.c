/*
 * axis-book-convert-run.c - the conversion of a file of the MOBI family to a
 * raw EPUB with libmobi
 * SPDX-License-Identifier: AGPL-3.0-or-later
 */

#ifndef _GNU_SOURCE
#define _GNU_SOURCE
#endif

#include "axis-book-convert-run.h"

#include <errno.h>
#include <stdio.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#include <mobi.h>

#include "import/axis-book-helpers.h"
#include "import/axis-book-zip-write.h"

#define MIMETYPE "application/epub+zip"
/* The container of libmobi's tool (mobitool.c, EPUB_CONTAINER). */
#define CONTAINER \
	"<?xml version=\"1.0\" encoding=\"UTF-8\"?>\n" \
	"<container version=\"1.0\" xmlns=\"urn:oasis:names:tc:opendocument:xmlns:container\">\n" \
	"  <rootfiles>\n" \
	"    <rootfile full-path=\"OEBPS/content.opf\" media-type=\"application/oebps-package+xml\"/>\n" \
	"  </rootfiles>\n" \
	"</container>"

static void
say(
	GString     *log,
	const gchar *format,
	...
) G_GNUC_PRINTF(2, 3);

static void
say(
	GString     *log,
	const gchar *format,
	...
){
	va_list args;

	if (log == NULL)
		return;
	va_start(args, format);
	g_string_append_vprintf(log, format, args);
	va_end(args);
	g_string_append_c(log, '\n');
}

static guint32
be16(const guint8 *p)
{
	return ((guint32)p[0] << 8) | p[1];
}

static guint32
be32(const guint8 *p)
{
	return ((guint32)p[0] << 24) | ((guint32)p[1] << 16) | ((guint32)p[2] << 8) | p[3];
}

/* Where record @n of the PalmDB in @data begins and ends; FALSE when it is
 * not in the file. */
static gboolean
record_bounds(
	const guint8 *data,
	gsize         length,
	guint         n,
	gsize        *start,
	gsize        *end
){
	guint count;
	guint64 at;
	guint64 next;

	if (length < 78)
		return FALSE;
	count = be16(data + 76);
	if (n >= count || 78 + 8 * (guint64)count > length)
		return FALSE;
	at = be32(data + 78 + 8 * n);
	next = n + 1 < count ? be32(data + 78 + 8 * (n + 1)) : length;
	if (at >= length || next > length || next < at)
		return FALSE;
	*start = (gsize)at;
	*end = (gsize)next;
	return TRUE;
}

/* The encryption field (two bytes at offset 12) of record @n; -1 when the
 * record cannot hold one. */
static gint
encryption_field(
	const guint8 *data,
	gsize         length,
	guint         n
){
	gsize start;
	gsize end;

	if (!record_bounds(data, length, n, &start, &end) || end - start < 14)
		return -1;
	return (gint)be16(data + start + 12);
}

/* The encryption field of the KF8 record 0, record @n, read as the import
 * reads it (read_mobi() in axis-book-file.c): the two bytes at offset 12
 * from where the record list says that the record begins, whatever length
 * the list gives the record, so also when they lie in the records after it;
 * -1 when the list or the two bytes are not in the file.  Read within the
 * record alone (encryption_field()), a record of under 14 bytes had no field
 * and was left to libmobi, which converted the file when it did not take it
 * for a hybrid, while the import read the bytes after it and refused the
 * file as locked (found by fuzz-book-convert): a file that the import calls
 * locked is not converted. */
static gint
kf8_encryption_field(
	const guint8 *data,
	gsize         length,
	guint         n
){
	guint count;
	guint64 at;

	if (length < 78)
		return -1;
	count = be16(data + 76);
	if (n >= count || 78 + 8 * (guint64)count > length)
		return -1;
	at = be32(data + 78 + 8 * (gsize)n);
	if (at + 14 > length)
		return -1;
	return (gint)be16(data + at + 12);
}

/* The KF8 record 0 of a hybrid file: the value of the first record 0's
 * first EXTH record 121 (the KF8 boundary), read as libmobi reads it
 * (mobi_decode_exthvalue): up to 4 bytes of the record's data, big-endian,
 * whatever its length; 0 when there is none. */
static guint
kf8_record0(
	const guint8 *data,
	gsize         length
){
	gsize start;
	gsize end;
	guint64 header;
	guint64 exth;
	guint64 exth_end;
	guint64 p;
	guint32 count;
	guint i;

	if (!record_bounds(data, length, 0, &start, &end) || end - start < 24 ||
	    memcmp(data + start + 16, "MOBI", 4) != 0)
		return 0;
	header = be32(data + start + 20);
	if (16 + header > end - start || 16 + header < 132 || (be32(data + start + 128) & 0x40) == 0)
		return 0;
	exth = start + 16 + header;
	if (exth + 12 > end || memcmp(data + exth, "EXTH", 4) != 0)
		return 0;
	exth_end = MIN(exth + be32(data + exth + 4), (guint64)end);
	count = be32(data + exth + 8);
	p = exth + 12;
	for (i = 0; i < count && i < 1024; i++) {
		guint32 type;
		guint32 len;

		if (p + 8 > exth_end)
			return 0;
		type = be32(data + p);
		len = be32(data + p + 4);
		if (len < 8 || p + len > exth_end)
			return 0;
		if (type == 121) {
			guint32 value = 0;
			guint64 k;

			for (k = 0; k < MIN((guint64)len - 8, (guint64)4); k++)
				value = (value << 8) | data[p + 8 + k];
			return value;
		}
		p += len;
	}
	return 0;
}

/*
 * The converter's own check, before libmobi reads a byte: the encryption
 * field of the first record 0, and of the KF8 record 0 that a hybrid file's
 * EXTH record 121 names, read from where that record begins
 * (kf8_encryption_field()), as the import reads it.  Any value but 0 is
 * locked.  A record that is not in the file is left to libmobi (it refuses
 * it, or ignores the boundary, as the import does).
 */
static gboolean
header_locked(
	const guint8 *data,
	gsize         length,
	GString      *log
){
	gint field = encryption_field(data, length, 0);
	guint kf8;

	if (field > 0) {
		say(log, "locked: the encryption field of record 0 is %d", field);
		return TRUE;
	}
	kf8 = kf8_record0(data, length);
	if (kf8 > 0 && kf8 < 65536) {
		field = kf8_encryption_field(data, length, kf8);
		if (field > 0) {
			say(log, "locked: the encryption field of the KF8 record 0 (record %u) is %d", kf8, field);
			return TRUE;
		}
	}
	return FALSE;
}

/*
 * The converter's own check of the PalmDB record list, before libmobi reads
 * a byte: the list in the file, and each record's start in the file and not
 * before the one before it.  libmobi takes a record's size as the next
 * one's start less its own, as an unsigned number, and allocates that much
 * before it reads: a start past the end, or before the one before, would
 * ask for up to 4 GiB, which the run's address-space limit refuses as
 * MOBI_MALLOC_FAILED, too large, for a file that is only broken (found by
 * fuzz-book-convert).  A file too short for a PalmDB header is left to
 * libmobi, which refuses it.
 */
static gboolean
records_inside(
	const guint8 *data,
	gsize         length,
	GString      *log
){
	guint count;
	guint64 previous = 0;
	guint i;

	if (length < 78)
		return TRUE;
	count = be16(data + 76);
	if (78 + 8 * (guint64)count > length) {
		say(log, "unreadable: its record list is past the end of the file");
		return FALSE;
	}
	for (i = 0; i < count; i++) {
		guint64 at = be32(data + 78 + 8 * (gsize)i);

		if (at > length || at < previous) {
			say(log, "unreadable: record %u begins outside the file or before the record before it", i);
			return FALSE;
		}
		previous = at;
	}
	return TRUE;
}

/* libmobi's return value as the helper's exit code. */
static gint
refusal(
	MOBI_RET     ret,
	const gchar *step,
	GString     *log
){
	switch (ret) {
	case MOBI_FILE_ENCRYPTED:
		say(log, "locked: libmobi says the document is encrypted (%s)", step);
		return AXIS_BOOK_EXIT_LOCKED;
	case MOBI_MALLOC_FAILED:
		say(log, "too large: libmobi could not get memory (%s)", step);
		return AXIS_BOOK_EXIT_TOO_LARGE;
	default:
		say(log, "unreadable: libmobi refused the file (%s, %d)", step, (int)ret);
		return AXIS_BOOK_EXIT_UNREADABLE;
	}
}

/* Whether a record 0 that libmobi read says it is locked. */
static gboolean
parsed_locked(const MOBIData *m)
{
	if (m->rh != NULL && m->rh->encryption_type != 0)
		return TRUE;
	return m->next != NULL && m->next->rh != NULL && m->next->rh->encryption_type != 0;
}

typedef struct
{
	gchar        *name;
	const guint8 *data;
	gsize         length;
} Entry;

static void
entry_clear(gpointer data)
{
	g_free(((Entry *)data)->name);
}

/* The entries of the raw EPUB, in libmobi's tool's order and names. */
static GArray *
entries_of(const MOBIRawml *rawml)
{
	GArray *entries = g_array_new(FALSE, TRUE, sizeof(Entry));
	const MOBIPart *part;
	Entry e;

	g_array_set_clear_func(entries, entry_clear);
	e.name = g_strdup("mimetype");
	e.data = (const guint8 *)MIMETYPE;
	e.length = strlen(MIMETYPE);
	g_array_append_val(entries, e);
	e.name = g_strdup("META-INF/container.xml");
	e.data = (const guint8 *)CONTAINER;
	e.length = strlen(CONTAINER);
	g_array_append_val(entries, e);
	for (part = rawml->markup; part != NULL; part = part->next) {
		MOBIFileMeta meta = mobi_get_filemeta_by_type(part->type);

		e.name = g_strdup_printf("OEBPS/part%05" G_GSIZE_MODIFIER "u.%s", (gsize)part->uid, meta.extension);
		e.data = part->data;
		e.length = part->size;
		g_array_append_val(entries, e);
		if (entries->len > AXIS_BOOK_CONVERT_MAX_ENTRIES)
			return entries;
	}
	/* The first flow is the raw HTML, which the parts are made of. */
	for (part = rawml->flow != NULL ? rawml->flow->next : NULL; part != NULL; part = part->next) {
		MOBIFileMeta meta = mobi_get_filemeta_by_type(part->type);

		e.name = g_strdup_printf("OEBPS/flow%05" G_GSIZE_MODIFIER "u.%s", (gsize)part->uid, meta.extension);
		e.data = part->data;
		e.length = part->size;
		g_array_append_val(entries, e);
		if (entries->len > AXIS_BOOK_CONVERT_MAX_ENTRIES)
			return entries;
	}
	for (part = rawml->resources; part != NULL; part = part->next) {
		MOBIFileMeta meta = mobi_get_filemeta_by_type(part->type);

		if (part->size == 0)
			continue;
		if (meta.type == T_OPF)
			e.name = g_strdup("OEBPS/content.opf");
		else
			e.name = g_strdup_printf("OEBPS/resource%05" G_GSIZE_MODIFIER "u.%s", (gsize)part->uid,
			                         meta.extension);
		e.data = part->data;
		e.length = part->size;
		g_array_append_val(entries, e);
		if (entries->len > AXIS_BOOK_CONVERT_MAX_ENTRIES)
			return entries;
	}
	return entries;
}

/* Writes the entries; the writer's state says how it went. */
static void
write_entries(
	AxisBookZipWriter *writer,
	GArray            *entries,
	gboolean           store
){
	guint i;

	for (i = 0; i < entries->len; i++) {
		const Entry *e = &g_array_index(entries, Entry, i);

		if (!axis_book_zip_writer_add(writer, e->name, e->data, e->length, !store && i > 0))
			return;
	}
	(void)axis_book_zip_writer_finish(writer);
}

/* The writer's state as an exit code. */
static gint
written(
	const AxisBookZipWriter *writer,
	gint                    *write_errno,
	GString                 *log
){
	switch (axis_book_zip_writer_state(writer)) {
	case AXIS_BOOK_ZIP_WRITE_OK:
		return AXIS_BOOK_EXIT_DONE;
	case AXIS_BOOK_ZIP_WRITE_IO:
		if (write_errno != NULL)
			*write_errno = axis_book_zip_writer_errno(writer);
		say(log, "output: %s: %s", axis_book_zip_writer_problem(writer),
		    g_strerror(axis_book_zip_writer_errno(writer)));
		return AXIS_BOOK_EXIT_IO;
	default:
		say(log, "too large: %s", axis_book_zip_writer_problem(writer));
		return AXIS_BOOK_EXIT_TOO_LARGE;
	}
}

/*
 * The conversion of @data, written by @write into a writer it makes.
 * Nothing is written until libmobi has read and parsed the whole file and
 * the entries are counted.
 */
static gint
convert(
	const guint8                 *data,
	gsize                         length,
	const AxisBookConvertOptions *options,
	gint                          out_fd,
	GByteArray                  **out,
	gint                         *write_errno,
	GString                      *log
){
	MOBIData *m = NULL;
	MOBIRawml *rawml = NULL;
	GArray *entries = NULL;
	AxisBookZipWriter *writer = NULL;
	FILE *file;
	MOBI_RET ret;
	gint code;
	gboolean check = options == NULL || !options->skip_header_check;

	if (length >= 8 && memcmp(data, "\352DRMION\356", 8) == 0) {
		say(log, "not convertible: a KFX container (locked)");
		return AXIS_BOOK_EXIT_NOT_CONVERTIBLE;
	}
	if (length >= 4 && memcmp(data, "CONT", 4) == 0) {
		say(log, "not convertible: a KFX container");
		return AXIS_BOOK_EXIT_NOT_CONVERTIBLE;
	}
	if (length == 0) {
		say(log, "unreadable: the file is empty");
		return AXIS_BOOK_EXIT_UNREADABLE;
	}
	if (check && header_locked(data, length, log))
		return AXIS_BOOK_EXIT_LOCKED;
	if (!records_inside(data, length, log))
		return AXIS_BOOK_EXIT_UNREADABLE;

	m = mobi_init();
	if (m == NULL) {
		say(log, "too large: no memory for libmobi");
		return AXIS_BOOK_EXIT_TOO_LARGE;
	}
	/* fmemopen() reads the bytes in place: "r" never writes them. */
	file = fmemopen((void *)data, length, "r");
	if (file == NULL) {
		say(log, "too large: the file could not be opened in memory: %s", g_strerror(errno));
		code = AXIS_BOOK_EXIT_TOO_LARGE;
		goto out;
	}
	ret = mobi_load_file(m, file);
	(void)fclose(file);
	if (ret != MOBI_SUCCESS) {
		code = refusal(ret, "load", log);
		goto out;
	}
	if (check && (parsed_locked(m) || mobi_is_encrypted(m))) {
		say(log, "locked: libmobi read an encryption type that is not 0");
		code = AXIS_BOOK_EXIT_LOCKED;
		goto out;
	}
	if (mobi_is_replica(m)) {
		say(log, "not convertible: a print replica");
		code = AXIS_BOOK_EXIT_NOT_CONVERTIBLE;
		goto out;
	}
	rawml = mobi_init_rawml(m);
	if (rawml == NULL) {
		say(log, "too large: no memory for the parts");
		code = AXIS_BOOK_EXIT_TOO_LARGE;
		goto out;
	}
	ret = mobi_parse_rawml_opt(rawml, m, true, false, true);
	if (ret != MOBI_SUCCESS) {
		code = refusal(ret, "parse", log);
		goto out;
	}
	entries = entries_of(rawml);
	if (entries->len > AXIS_BOOK_CONVERT_MAX_ENTRIES) {
		say(log, "too large: more than %d entries", AXIS_BOOK_CONVERT_MAX_ENTRIES);
		code = AXIS_BOOK_EXIT_TOO_LARGE;
		goto out;
	}
	writer = out_fd >= 0 ? axis_book_zip_writer_new_fd(out_fd) : axis_book_zip_writer_new_memory();
	write_entries(writer, entries, options != NULL && options->store);
	code = written(writer, write_errno, log);
	if (code == AXIS_BOOK_EXIT_DONE && out != NULL)
		*out = axis_book_zip_writer_steal(writer);

out:
	if (writer != NULL)
		axis_book_zip_writer_free(writer);
	if (entries != NULL)
		g_array_unref(entries);
	if (rawml != NULL)
		mobi_free_rawml(rawml);
	mobi_free(m);
	return code;
}

gint
axis_book_convert_bytes(
	const guint8                 *data,
	gsize                         length,
	const AxisBookConvertOptions *options,
	GByteArray                  **out,
	GString                      *log
){
	if (out != NULL)
		*out = NULL;
	if (length > AXIS_BOOK_CONVERT_MAX_INPUT) {
		say(log, "too large: more than %d bytes", AXIS_BOOK_CONVERT_MAX_INPUT);
		return AXIS_BOOK_EXIT_TOO_LARGE;
	}
	return convert(data, length, options, -1, out, NULL, log);
}

/* Reads @fd whole into a buffer of its own: 0, 13 past the bound or for
 * want of memory, 14 for any error of the read. */
static gint
read_whole(
	gint     fd,
	guint8 **data,
	gsize   *length,
	GString *log
){
	struct stat st;
	gsize capacity = 1 << 16;
	gsize used = 0;
	guint8 *buffer;

	*data = NULL;
	*length = 0;
	if (fstat(fd, &st) != 0) {
		say(log, "input: %s", g_strerror(errno));
		return AXIS_BOOK_EXIT_IO;
	}
	if (S_ISREG(st.st_mode)) {
		if ((guint64)st.st_size > AXIS_BOOK_CONVERT_MAX_INPUT) {
			say(log, "too large: more than %d bytes", AXIS_BOOK_CONVERT_MAX_INPUT);
			return AXIS_BOOK_EXIT_TOO_LARGE;
		}
		capacity = (gsize)st.st_size + 1;
	}
	buffer = g_try_malloc(capacity);
	if (buffer == NULL) {
		say(log, "too large: no memory for the file");
		return AXIS_BOOK_EXIT_TOO_LARGE;
	}
	for (;;) {
		gssize n;

		if (used == capacity) {
			guint8 *bigger;

			if (capacity > AXIS_BOOK_CONVERT_MAX_INPUT) {
				g_free(buffer);
				say(log, "too large: more than %d bytes", AXIS_BOOK_CONVERT_MAX_INPUT);
				return AXIS_BOOK_EXIT_TOO_LARGE;
			}
			bigger = g_try_realloc(buffer, MIN(capacity * 2, (gsize)AXIS_BOOK_CONVERT_MAX_INPUT + 1));
			if (bigger == NULL) {
				g_free(buffer);
				say(log, "too large: no memory for the file");
				return AXIS_BOOK_EXIT_TOO_LARGE;
			}
			buffer = bigger;
			capacity = MIN(capacity * 2, (gsize)AXIS_BOOK_CONVERT_MAX_INPUT + 1);
		}
		n = read(fd, buffer + used, capacity - used);
		if (n < 0 && errno == EINTR)
			continue;
		if (n < 0) {
			say(log, "input: %s", g_strerror(errno));
			g_free(buffer);
			return AXIS_BOOK_EXIT_IO;
		}
		if (n == 0)
			break;
		used += (gsize)n;
		if (used > AXIS_BOOK_CONVERT_MAX_INPUT) {
			g_free(buffer);
			say(log, "too large: more than %d bytes", AXIS_BOOK_CONVERT_MAX_INPUT);
			return AXIS_BOOK_EXIT_TOO_LARGE;
		}
	}
	*data = buffer;
	*length = used;
	return AXIS_BOOK_EXIT_DONE;
}

gint
axis_book_convert_fds(
	gint                          in_fd,
	gint                          out_fd,
	const AxisBookConvertOptions *options,
	gint                         *write_errno,
	GString                      *log
){
	g_autofree guint8 *data = NULL;
	gsize length = 0;
	gint code;

	*write_errno = 0;
	code = read_whole(in_fd, &data, &length, log);
	if (code == AXIS_BOOK_EXIT_DONE)
		code = convert(data, length, options, out_fd, NULL, write_errno, log);
	if (close(out_fd) != 0 && code == AXIS_BOOK_EXIT_DONE) {
		*write_errno = errno;
		say(log, "output: the output could not be closed: %s", g_strerror(errno));
		code = AXIS_BOOK_EXIT_IO;
	}
	return code;
}

const gchar *
axis_book_convert_libmobi_version(void)
{
	return mobi_version();
}
