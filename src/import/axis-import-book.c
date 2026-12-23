/*
 * axis-import-book.c - the run of a book: which file of a download is the
 * book's, read from inside, and whether it may be placed
 * SPDX-License-Identifier: AGPL-3.0-or-later
 *
 * (add-books-module, stage 1c.)  An owner with book_judge() (the Books
 * module) imports one file of a download: of the formats its profile takes
 * (the target's book_formats), the first that the download holds.  That
 * file is opened through the volume guard as the walk found it and read
 * within the bounds of import/axis-book-file.h, and its SHA-256 is taken
 * from the same descriptor.  Nothing else of the download is read, and
 * nothing of it is ever placed beside the book: images, .opf, .nfo and the
 * other formats are not imported.  What becomes of the download afterwards
 * is what becomes of a film's (its client removal, and a Usenet job's
 * leftover folder: axis-import-folder.c).
 *
 * What blocks, and whether a person may import it anyway:
 *
 *  - has_file: the book has a file in the library already (as read once
 *    the run holds the book: existing_again() in axis-import-run.c).  Axis
 *    never replaces a file by itself (no upgrades), so no.
 *  - handover_open: (stage 2) the book's file was handed to an ingest
 *    folder by another import and waits to be taken.  No: it is taken back
 *    first.
 *  - handed_over: (stage 2) a hand-over of the book was taken by the
 *    library application.  Yes: a person may want the file again.
 *  - no_book, format_not_taken, archive: no file of a format the profile
 *    takes.  No.
 *  - pack: several files of the format chosen (a pack of several books, or
 *    one book more than once).  No, but a person may choose the file.
 *  - book_locked: the file is locked by DRM.  Never: the owner puts the
 *    release on the book's blocklist and searches again (its stuck()).
 *  - book_not_format, book_unreadable: not what its name says, or it cannot
 *    be read within the bounds (broken, cut short or hostile).  No.
 *  - book_other: what the file says of itself is another book (its title
 *    and authors, its language, its ISBN: the owner's book_judge()).  Yes.
 */

#include "import/axis-import-private.h"

#include <errno.h>
#include <string.h>
#include <unistd.h>

/* (A test's: the check's SHA-256 is not made, as for a file that could not
 * be read whole.) */
static gint test_no_checksum;

void
axis_import_test_book_no_checksum(gboolean on)
{
	g_atomic_int_set(&test_no_checksum, on ? 1 : 0);
}

gchar *
axis_import_book_checksum(
	gint    fd,
	guint64 size
){
	g_autoptr(GChecksum) sum = g_checksum_new(G_CHECKSUM_SHA256);
	g_autofree guint8 *buffer = g_malloc(1024 * 1024);
	guint64 at = 0;

	while (at < size) {
		gssize n;

		do
			n = pread(fd, buffer, (gsize)MIN((guint64)1024 * 1024, size - at), (off_t)at);
		while (n < 0 && errno == EINTR);
		if (n <= 0)
			return NULL;
		g_checksum_update(sum, buffer, n);
		at += (guint64)n;
	}
	return g_strdup(g_checksum_get_string(sum));
}

static void
block(
	AxisImportVerdict *verdict,
	AxisImportFound   *file,
	const gchar       *code,
	gboolean           overridable,
	const gchar       *text
){
	if (file != NULL)
		axis_import_found_reason(file, code, overridable, "%s", text);
	g_ptr_array_add(verdict->blockers, axis_import_reason_new(code, text, overridable));
}

/* Whether something blocks the import that a person cannot set aside. */
static gboolean
blocked_for_good(const AxisImportVerdict *verdict)
{
	guint i;

	for (i = 0; i < verdict->blockers->len; i++) {
		if (!((const AxisImportReason *)g_ptr_array_index(verdict->blockers, i))->overridable)
			return TRUE;
	}
	return FALSE;
}

/* The place of @format in the profile's order, or -1 when it does not take
 * it. */
static gint
place_of(
	const AxisImportTarget *target,
	AxisBookFormat          format
){
	guint i;

	for (i = 0; i < G_N_ELEMENTS(target->book_formats) && target->book_formats[i] != AXIS_BOOK_FORMAT_NONE; i++) {
		if (target->book_formats[i] == format)
			return (gint)i;
	}
	return -1;
}

/* "EPUB, AZW3 and MOBI". */
static gchar *
formats_text(const AxisImportTarget *target)
{
	GString *out = g_string_new(NULL);
	guint n = 0;
	guint i;

	while (n < G_N_ELEMENTS(target->book_formats) && target->book_formats[n] != AXIS_BOOK_FORMAT_NONE)
		n++;
	for (i = 0; i < n; i++)
		g_string_append_printf(out, "%s%s", i == 0 ? "" : i + 1 == n ? " and " : ", ",
			axis_book_format_label(target->book_formats[i]));
	if (n == 0)
		g_string_append(out, "no format");
	return g_string_free(out, FALSE);
}

/* The format of @file: as its name states, and for a .prc file, which may be
 * any of Palm's databases, MOBI when its first bytes are a Mobipocket book's.
 * One that cannot be read now goes for a book: reading it says why, and is
 * tried again. */
static AxisBookFormat
format_of(
	AxisVolumeGuard  *source,
	const gchar      *source_path,
	AxisImportFound  *file
){
	gsize length = strlen(file->name);
	gint dir = -1;
	gint fd = -1;
	gint mobi;

	if (!axis_book_file_name_is_prc(file->name, length))
		return axis_book_file_format_of_name(file->name, length);
	if (!axis_import_open_found(source, source_path, file, &dir, &fd, NULL))
		return AXIS_BOOK_FORMAT_MOBI;
	mobi = axis_book_file_prc_is_mobi_fd(fd);
	close(fd);
	close(dir);
	return mobi != 0 ? AXIS_BOOK_FORMAT_MOBI : AXIS_BOOK_FORMAT_NONE;
}

/* Reads @file: what it says, and the SHA-256 of it.  %FALSE when it could
 * not be opened (gone, or no longer the file found), with *@why. */
static gboolean
read_file(
	AxisVolumeGuard  *source,
	const gchar      *source_path,
	AxisImportFound  *file,
	gchar           **why
){
	g_autoptr(GError) local = NULL;
	gint dir = -1;
	gint fd = -1;

	if (!axis_import_open_found(source, source_path, file, &dir, &fd, &local)) {
		*why = g_strdup(local != NULL ? local->message : "it could not be opened");
		return FALSE;
	}
	g_clear_pointer(&file->book, axis_book_file_free);
	g_clear_pointer(&file->book_sha256, g_free);
	file->book = axis_book_file_read_fd(file->book_format, fd, file->size);
	if (file->book->state == AXIS_BOOK_FILE_OK && !g_atomic_int_get(&test_no_checksum))
		file->book_sha256 = axis_import_book_checksum(fd, file->size);
	close(fd);
	close(dir);
	return TRUE;
}

void
axis_import_book_decide(
	const AxisImportExpect *expect,
	AxisVolumeGuard        *source,
	const gchar            *source_path,
	GPtrArray              *found,
	gint                    attempts,
	AxisImportVerdict      *verdict
){
	const AxisImportTarget *target = expect->target;
	g_autofree gchar *taken = formats_text(target);
	AxisImportFound *book = NULL;
	gint best = -1;
	guint n_best = 0;
	guint n_books = 0;
	gboolean archives = FALSE;
	guint i;

	memset(verdict, 0, sizeof(*verdict));
	verdict->blockers = g_ptr_array_new_with_free_func((GDestroyNotify)axis_import_reason_free);
	verdict->replace = g_ptr_array_new();
	verdict->disc_index = -1;
	verdict->quality = AXIS_QUALITY_UNKNOWN;

	/* What each file is, by its name (a .prc file by its first bytes too). */
	for (i = 0; i < found->len; i++) {
		AxisImportFound *f = g_ptr_array_index(found, i);
		gint place;

		f->accepted = FALSE;
		f->role = NULL;
		if (f->type != AXIS_IMPORT_FOUND_FILE)
			continue;
		f->book_format = format_of(source, source_path, f);
		if (f->book_format == AXIS_BOOK_FORMAT_NONE) {
			archives = archives || f->kind == AXIS_IMPORT_FILE_ARCHIVE;
			continue;
		}
		f->kind = AXIS_IMPORT_FILE_BOOK;
		n_books++;
		/* A file a person chose is the one, whatever its place. */
		if (expect->chosen >= 0 && f->position != expect->chosen)
			continue;
		place = place_of(target, f->book_format);
		if (place < 0)
			continue;
		if (best < 0 || place < best) {
			best = place;
			n_best = 0;
			book = f;
		}
		if (place == best)
			n_best++;
	}

	if (target->existing != NULL && target->existing->len > 0) {
		const AxisImportExisting *e = g_ptr_array_index(target->existing, 0);
		g_autofree gchar *text = g_strdup_printf("The book has a file in the library already (%s): Axis never "
			"replaces a book's file by itself, so nothing of this download is placed. Dismiss this import; the "
			"download stays with its client.", e->rel_path != NULL ? e->rel_path : "its file");

		block(verdict, NULL, "has_file", FALSE, text);
		book = NULL;
	} else if (target->book_handed != NULL && !target->book_handed_taken) {
		g_autofree gchar *text = g_strdup_printf("%s Axis hands a book over once, so nothing of this download is "
			"placed while that file waits to be taken. Take it back on the book's page if it is not taken, then retry "
			"this import; or dismiss it, and the download stays with its client.", target->book_handed);

		block(verdict, NULL, "handover_open", FALSE, text);
		book = NULL;
	} else if (book == NULL) {
		g_autofree gchar *text = NULL;

		if (n_books > 0)
			text = g_strdup_printf("The download holds no file of a format the book's format profile takes (%s): "
				"nothing of it is placed.", taken);
		else if (archives)
			text = g_strdup("The download holds an archive its client did not unpack, and no book file: Axis does "
				"not unpack archives. Unpack it at the download client, then retry the import.");
		else
			text = g_strdup("The download holds no book file (EPUB, KEPUB, AZW3, AZW, MOBI or PDF): nothing of it "
				"is placed.");
		block(verdict, NULL, n_books > 0 ? "format_not_taken" : archives ? "archive" : "no_book", FALSE, text);
	} else if (n_best > 1) {
		g_autofree gchar *text = g_strdup_printf("The download holds %u %s files: a pack of several books, or one "
			"book more than once. Axis imports one file of a book; choose the one that is the book, or dismiss the "
			"import. The other files are not filed, and go with the download once its import is done (a Usenet "
			"download's folder is removed whole): copy any other book that you want out of the download's folder "
			"first, into an import folder of Books, say.", n_best, axis_book_format_label(book->book_format));

		for (i = 0; i < found->len; i++) {
			AxisImportFound *f = g_ptr_array_index(found, i);

			if (f->kind == AXIS_IMPORT_FILE_BOOK && f->book_format == book->book_format)
				axis_import_found_reason(f, "pack", FALSE, "One of several files of the same format.");
		}
		block(verdict, NULL, "pack", FALSE, text);
		book = NULL;
	} else {
		g_autofree gchar *why = NULL;

		book->role = "book";
		if (!read_file(source, source_path, book, &why)) {
			g_autofree gchar *text = NULL;

			/* Not there now (being moved, a disk that went away): looked at
			 * again a few times before a person is asked. */
			if (attempts + 1 < AXIS_IMPORT_PROBE_ATTEMPTS) {
				verdict->film = book;
				verdict->retry_probe = TRUE;
				verdict->code = "book_open";
				verdict->summary = g_strdup_printf("The book's file could not be opened (%s); Axis tries again.", why);
				return;
			}
			text = g_strdup_printf("The book's file could not be opened: %s.", why);
			block(verdict, book, "book_unreadable", FALSE, text);
		} else {
			const AxisBookFile *said = book->book;
			g_autofree gchar *says = axis_book_file_describe(said);
			g_autofree gchar *text = NULL;
			gchar *contradiction = NULL;

			switch (said->state) {
			case AXIS_BOOK_FILE_LOCKED:
				text = g_strdup_printf("The file is locked by DRM (%s). Axis does not import a locked book, and it "
					"cannot be imported anyway: the release is on the book's blocklist, and Axis searches for the "
					"book again.", said->problem);
				block(verdict, book, "book_locked", FALSE, text);
				break;
			case AXIS_BOOK_FILE_NOT_FORMAT:
				text = g_strdup_printf("The file is not what its name says (%s): %s. Nothing of it is placed.",
					axis_book_format_label(book->book_format), said->problem);
				block(verdict, book, "book_not_format", FALSE, text);
				break;
			case AXIS_BOOK_FILE_UNREADABLE:
				text = g_strdup_printf("Axis cannot read the file within its bounds: %s. Nothing of it is placed.",
					said->problem);
				block(verdict, book, "book_unreadable", FALSE, text);
				break;
			default:
				if (said->format == AXIS_BOOK_FORMAT_PDF)
					axis_import_found_reason(book, "book_says", FALSE, "A PDF: Axis reads its header, its end and "
						"whether it is encrypted, not its title or authors, so nothing of it contradicts the book.");
				else
					axis_import_found_reason(book, "book_says", FALSE, "The file says %s.", says);
				if (expect->owner->book_judge != NULL &&
				    !expect->owner->book_judge(expect->owner_data, target, said, &contradiction))
					block(verdict, book, "book_other", TRUE, contradiction != NULL ? contradiction :
						"What the file says of itself is not the book.");
				g_free(contradiction);
				break;
			}
		}
	}

	/* A hand-over of the book that was taken: the library application has
	 * the book, and its default makes a second record of a book handed over
	 * again, so only a person's word places another file.  (After the file's
	 * own checks, so that what a person is asked about is a file that may be
	 * placed.) */
	if (book != NULL && target->book_handed != NULL && target->book_handed_taken && !blocked_for_good(verdict)) {
		g_autofree gchar *text = g_strdup_printf("%s The library application has the book, and Axis does not hand "
			"it over or file it again by itself. If you want this file too, import it anyway.", target->book_handed);

		block(verdict, book, "handed_over", TRUE, text);
	}

	/* Every other file stays where it is. */
	for (i = 0; i < found->len; i++) {
		AxisImportFound *f = g_ptr_array_index(found, i);

		if (f == book || f->type != AXIS_IMPORT_FOUND_FILE || f->kind == AXIS_IMPORT_FILE_IGNORED ||
		    (f->reasons != NULL && f->reasons->len > 0))
			continue;
		/* (Not imported; what becomes of the download after the import is
		 * the same as for a film's: axis-import-folder.c.) */
		if (f->kind == AXIS_IMPORT_FILE_BOOK)
			axis_import_found_reason(f, "other", FALSE, "Not imported: Axis takes one file of a book, of the first "
				"format of its profile (%s) that the download holds.", taken);
		else
			axis_import_found_reason(f, "other", FALSE, "Not a book's file: not imported.");
	}

	/* What a person overrode no longer blocks. */
	for (i = verdict->blockers->len; i > 0; i--) {
		const AxisImportReason *reason = g_ptr_array_index(verdict->blockers, i - 1);

		if (reason->overridable && axis_import_overridden(expect->overrides, reason->code))
			g_ptr_array_remove_index(verdict->blockers, i - 1);
	}
	verdict->film = book;
	verdict->blocked = verdict->blockers->len > 0;
	if (verdict->blocked) {
		const AxisImportReason *first = g_ptr_array_index(verdict->blockers, 0);

		verdict->code = verdict->blockers->len == 1 ? first->code : "several_reasons";
		verdict->summary = g_strdup(first->text);
		return;
	}
	verdict->quality_text = g_strdup(axis_book_format_name(book->book_format));
	book->accepted = TRUE;
}
