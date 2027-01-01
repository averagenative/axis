/*
 * test-web-attention-reason.c - what an ended notice says of why it ended,
 * and the catalogue of the kinds of notice (ended-notice-says-why)
 * SPDX-License-Identifier: AGPL-3.0-or-later
 *
 * Spec scenarios of attention:
 *   An ended notice says why it ended / Back again, Deleted, Not known
 *     which, Switched off, Counted into one, A worker back again, Every kind
 *     has its own
 *   An ended notice's reason names what it was about / A disk back after
 *     some time, A thing gone that Axis can still name, A thing Axis cannot
 *     name, A kind with no sentence of its own
 * Pure: no database.  The probes' statements, and the reasons the board
 * gives attention_tell(), run against a database in
 * tests/test-web-attention.c (/web-attention/told/reasons...).
 */

#include <string.h>

#include <glib.h>
#include <glib/gstdio.h>

#include "web/axis-web-attention-reason.h"

/* What is known of an ended notice, in short:
 *   "-"            nothing read (no probe, or it failed)
 *   "gone"         the probe found nothing: no longer in Axis
 *   "<state>"      the probe found it, with that state and @name
 *   "module-off"   its source is switched off with its module
 *   "grouped"      the board has the kind's notice for many now
 *   "grouped:<state>"  that, and the probe found it with that state
 *   "split"        the kind's notices are one each now
 * @told is the name the notice was told with, @lasted how long it lasted
 * (seconds), @text its sentence when not the usual one, and @alone whether
 * the reason stands alone. */
typedef struct
{
	const gchar *kind;
	const gchar *subject;
	guint64      count;
	const gchar *how;
	const gchar *name;
	const gchar *told;
	gint64       lasted;
	const gchar *text;
	const gchar *want;
	gboolean     alone;
} Case;

#define ATTIC_TEXT "The disk Attic has been offline for 25 minutes. The directory is no longer a mount point: the disk is " \
	"not mounted."
#define WORKER_TEXT "The worker attic-gpu has not been heard from for 13 minutes."
#define WORKERS_TEXT "3 workers have not been heard from for 12 minutes or longer."
#define VERSION "Archive, version 3"

/* Whether the reason stands alone, in short. */
#define T TRUE
#define F FALSE

static const Case cases[] = {
	{ "arr.forgotten_movies", "", 2, "-", NULL, NULL, 0, NULL,
	  "No movie from a forgotten connection waits for you to start its search now, down from 2.", T },
	{ "arr.forgotten_movies", "", 1, "-", NULL, NULL, 0, NULL,
	  "No movie from a forgotten connection waits for you to start its search now.", T },
	{ "arr.forgotten_series", "", 3, "-", NULL, NULL, 0, NULL,
	  "No series from a forgotten connection waits for you to start its search now, down from 3.", T },
	{ "arr.waiting", "2", 4, "radarr", "Harbor films", "Harbor films", 0, NULL,
	  "No movie migrated from Radarr (Harbor films) waits for you to start searching now, down from 4.", T },
	{ "arr.waiting", "2", 1, "sonarr", NULL, NULL, 0, NULL,
	  "No series migrated from Sonarr waits for you to start searching now.", T },
	{ "arr.waiting", "2", 4, "radarr", "radarr", NULL, 0, NULL,
	  "No movie migrated from Radarr waits for you to start searching now, down from 4.", T },
	{ "arr.waiting", "2", 4, "gone", NULL, "Harbor films", 0, NULL, "The connection Harbor films was forgotten.", T },
	{ "arr.waiting", "2", 4, "gone", NULL, NULL, 0, NULL, "The migration's connection was forgotten.", F },
	{ "arr.waiting", "2", 4, "-", NULL, "Harbor films", 0, NULL,
	  "No title migrated through the connection Harbor films waits for you to start searching now, down from 4.", T },
	{ "arr.waiting", "2", 4, "-", NULL, NULL, 0, NULL,
	  "No title migrated through the connection waits for you to start searching now, down from 4.", F },
	{ "arr.waiting", "2", 4, "module-off", NULL, "Harbor films", 0, NULL, "Axis no longer counts the titles migrated "
	  "through the connection Harbor films that wait for you: its module is switched off.", T },
	{ "books.attention", "4", 1, "filed", "Copper Lanterns by Bo Sample", "Copper Lanterns by Bo Sample", 0, NULL,
	  "The book Copper Lanterns by Bo Sample is in the library now.", T },
	{ "books.attention", "4", 1, "other", "Copper Lanterns by Bo Sample", NULL, 0, NULL,
	  "The book Copper Lanterns by Bo Sample no longer needs attention.", T },
	{ "books.attention", "4", 1, "gone", NULL, "Copper Lanterns by Bo Sample", 0, NULL,
	  "The book Copper Lanterns by Bo Sample was removed from Axis.", T },
	{ "books.attention", "4", 1, "gone", NULL, NULL, 0, NULL, "The book was removed from Axis.", F },
	{ "books.attention", "4", 1, "-", NULL, NULL, 0, NULL, "The book no longer needs attention.", F },
	{ "books.attention", "4", 1, "module-off", NULL, "Copper Lanterns by Bo Sample", 0, NULL,
	  "Axis no longer checks whether the book Copper Lanterns by Bo Sample needs attention: its module is switched "
	  "off.", T },
	{ "books.attention", "4", 1, "module-off", NULL, NULL, 0, NULL,
	  "Axis no longer checks whether the book needs attention: its module is switched off.", F },
	{ "books.convert", "4", 1, "ready", "Copper Lanterns by Bo Sample", NULL, 0, NULL,
	  "The book Copper Lanterns by Bo Sample has an EPUB copy now.", T },
	{ "books.convert", "4", 1, "no_file", "Copper Lanterns by Bo Sample", NULL, 0, NULL,
	  "The file of the book Copper Lanterns by Bo Sample is no longer in the library.", T },
	{ "books.convert", "4", 1, "other", NULL, "Copper Lanterns by Bo Sample", 0, NULL,
	  "The EPUB copy of the book Copper Lanterns by Bo Sample no longer needs a look.", T },
	{ "books.convert", "4", 1, "gone", NULL, NULL, 0, NULL, "The book was removed from Axis.", F },
	{ "books.convert", "4", 1, "module-off", NULL, "Copper Lanterns by Bo Sample", 0, NULL,
	  "Axis no longer checks whether the book Copper Lanterns by Bo Sample has an EPUB copy: its module is switched "
	  "off.", T },
	{ "books.converter", "", 3, "-", NULL, NULL, 0, NULL,
	  "Axis's book converter works again, or no conversion waits for it now, down from 3.", T },
	{ "books.converter", "", 1, "-", NULL, NULL, 0, NULL,
	  "Axis's book converter works again, or no conversion waits for it now.", T },
	{ "books.converter", "", 1, "module-off", NULL, NULL, 0, NULL,
	  "Axis no longer checks whether its book converter works: its module is switched off.", T },
	{ "books.follow", "3", 1, "series:ok", "Saltmere Cycle", "Saltmere Cycle", 0, NULL,
	  "Axis read the followed series Saltmere Cycle at Hardcover again.", T },
	{ "books.follow", "3", 1, "author:failing", "Ann Example", NULL, 0, NULL,
	  "The followed author Ann Example no longer needs attention.", T },
	{ "books.follow", "3", 1, "gone", NULL, "Saltmere Cycle", 0, NULL,
	  "The followed series or author Saltmere Cycle is no longer followed.", T },
	{ "books.follow", "3", 1, "gone", NULL, NULL, 0, NULL, "The followed series or author is no longer followed.", F },
	{ "books.follow", "3", 1, "module-off", NULL, "Saltmere Cycle", 0, NULL, "Axis no longer checks whether the "
	  "followed series or author Saltmere Cycle can be read at Hardcover: its module is switched off.", T },
	{ "books.handover", "4", 1, "taken", "Copper Lanterns by Bo Sample", NULL, 0, NULL,
	  "The library application took the file of the book Copper Lanterns by Bo Sample.", T },
	{ "books.handover", "4", 1, "taken_back", "Copper Lanterns by Bo Sample", NULL, 0, NULL,
	  "The file of the book Copper Lanterns by Bo Sample was taken back into the recycle folder.", T },
	{ "books.handover", "4", 1, "other", NULL, "Copper Lanterns by Bo Sample", 0, NULL,
	  "The file of the book Copper Lanterns by Bo Sample no longer waits in an ingest folder.", T },
	{ "books.handover", "4", 1, "gone", NULL, "Copper Lanterns by Bo Sample", 0, NULL,
	  "The book Copper Lanterns by Bo Sample was removed from Axis.", T },
	{ "books.handover", "4", 1, "gone", NULL, NULL, 0, NULL, "The book was removed from Axis.", F },
	{ "books.handover", "4", 1, "-", NULL, NULL, 0, NULL, "The file of the book no longer waits in an ingest folder.",
	  F },
	{ "books.handover", "4", 1, "module-off", NULL, "Copper Lanterns by Bo Sample", 0, NULL,
	  "Axis no longer checks whether the file it handed over for the book Copper Lanterns by Bo Sample was taken: its "
	  "module is switched off.", T },
	{ "books.import_folder", "7", 1, "done", "Ann Example/saltmere.epub", NULL, 0, NULL,
	  "Axis filed the file Ann Example/saltmere.epub from the import folder.", T },
	{ "books.import_folder", "7", 1, "dismissed", "notes-17.epub", NULL, 0, NULL, "The file notes-17.epub was "
	  "dismissed: it stays in the import folder, and Axis leaves it alone while it is unchanged.", T },
	{ "books.import_folder", "7", 1, "gone", NULL, "notes-17.epub", 0, NULL,
	  "Axis no longer keeps a row for the file notes-17.epub of the import folder.", T },
	{ "books.import_folder", "7", 1, "settling", NULL, "notes-17.epub", 0, NULL,
	  "Axis is looking at the file notes-17.epub in the import folder again.", T },
	{ "books.import_folder", "7", 1, "waiting", "notes-17.epub", NULL, 0, NULL,
	  "The file notes-17.epub in the import folder no longer waits for you.", T },
	{ "books.import_folder", "7", 1, "gone", NULL, NULL, 0, NULL,
	  "Axis no longer keeps a row for the file of the import folder.", F },
	{ "books.import_folder", "7", 1, "module-off", NULL, "notes-17.epub", 0, NULL, "Axis no longer checks whether "
	  "the file notes-17.epub in the import folder needs you: its module is switched off.", T },
	{ "books.import_folder_group", "7", 5, "settled", "Book inbox", NULL, 0, NULL,
	  "None of the files found together in the import folder Book inbox waits for you now.", T },
	{ "books.import_folder_group", "7", 5, "gone", NULL, "Book inbox", 0, NULL,
	  "Axis no longer keeps the rows of the files found together in the import folder Book inbox.", T },
	{ "books.import_folder_group", "7", 5, "gone", NULL, NULL, 0, NULL,
	  "Axis no longer keeps the rows of the files found together in the import folder.", F },
	{ "books.import_folder_group", "7", 5, "module-off", NULL, "Book inbox", 0, NULL, "Axis no longer checks "
	  "whether the files found together in the import folder Book inbox need you: its module is switched off.", T },
	{ "books.irc", "irc", 1, "-", NULL, NULL, 0, NULL,
	  "The IRC source of books can be asked again, is switched off, or has nothing to do now.", T },
	{ "books.irc", "irc", 1, "module-off", NULL, NULL, 0, NULL,
	  "Axis no longer checks whether the IRC source of books can be asked: its module is switched off.", T },
	{ "books.mail", "smtp.example.com", 1, "-", NULL, NULL, 0, NULL,
	  "The mail server for Send to Kindle took a send or passed Check the server, or sending books is off.", T },
	{ "books.mail", "smtp.example.com", 1, "module-off", NULL, NULL, 0, NULL,
	  "Axis no longer checks the mail server for Send to Kindle: its module is switched off.", T },
	{ "books.signin", "hardcover", 1, "-", NULL, NULL, 0, NULL,
	  "Axis is signed in to Hardcover again, or no longer needs to be.", T },
	{ "books.signin", "hardcover", 1, "module-off", NULL, NULL, 0, NULL,
	  "Axis no longer checks its sign-in to Hardcover: its module is switched off.", T },
	{ "books.source", "2", 1, "ok", "Public Shelf", "Public Shelf", 0, NULL,
	  "Axis can ask the book source Public Shelf again.", T },
	{ "books.source", "2", 1, "off", "Public Shelf", NULL, 0, NULL, "The book source Public Shelf is switched off.", T },
	{ "books.source", "2", 1, "other", "Public Shelf", NULL, 0, NULL,
	  "The book source Public Shelf no longer needs attention.", T },
	{ "books.source", "2", 1, "gone", NULL, "Public Shelf", 0, NULL, "The book source Public Shelf was removed.", T },
	{ "books.source", "2", 1, "gone", NULL, NULL, 0, NULL, "The book source was removed.", F },
	{ "books.source", "2", 1, "module-off", NULL, "Public Shelf", 0, NULL, "Axis no longer checks whether the book source "
	  "Public Shelf answers: its module is switched off.", T },
	{ "books.source_used", "2", 1, "ok", "Public Shelf", "Public Shelf", 0, NULL,
	  "Axis can ask the book source Public Shelf again, or no book waits for it now.", T },
	{ "books.source_used", "2", 1, "other", "Public Shelf", "Public Shelf", 0, NULL,
	  "Axis can ask the book source Public Shelf again, or no book waits for it now.", T },
	{ "books.source_used", "2", 1, "off", "Public Shelf", NULL, 0, NULL, "The book source Public Shelf is switched off.", T },
	{ "books.source_used", "2", 1, "gone", NULL, "Public Shelf", 0, NULL, "The book source Public Shelf was removed.", T },
	{ "books.source_used", "2", 1, "gone", NULL, NULL, 0, NULL, "The book source was removed.", F },
	{ "books.source_used", "2", 1, "module-off", NULL, "Public Shelf", 0, NULL, "Axis no longer checks whether the book "
	  "source Public Shelf has files left today: its module is switched off.", T },
	{ "books.unreadable", "hardcover", 1, "-", NULL, NULL, 0, NULL, "Axis can read Hardcover's answers again.", T },
	{ "books.unreadable", "hardcover", 1, "module-off", NULL, NULL, 0, NULL,
	  "Axis no longer checks whether it can read Hardcover's answers: its module is switched off.", T },
	{ "client.failing", "1", 1, "ok", "Harbor", "Harbor", 2400, NULL,
	  "The download client Harbor works again, after 40 minutes down.", T },
	{ "client.failing", "1", 1, "ok", "Harbor", NULL, 0, NULL, "The download client Harbor works again.", T },
	{ "client.failing", "1", 1, "off", "Harbor", "Harbor", 2400, NULL, "The download client Harbor is switched off.", T },
	{ "client.failing", "1", 1, "gone", NULL, "Harbor", 2400, NULL, "The download client Harbor was deleted.", T },
	{ "client.failing", "1", 1, "gone", NULL, NULL, 2400, NULL, "The download client was deleted.", F },
	{ "client.failing", "1", 1, "unreachable", "Harbor", "Harbor", 2400, NULL,
	  "The download client Harbor no longer needs attention.", T },
	{ "client.failing", "1", 1, "-", NULL, NULL, 0, NULL,
	  "The download client no longer needs attention.", F },
	{ "compat.failing", "1", 1, "ok", "Den", "Den", 2700, NULL,
	  "Axis reaches the media server Den again, after 45 minutes out of reach.", T },
	{ "compat.failing", "1", 1, "failing", "Den", "Den", 2700, NULL,
	  "Axis no longer counts the media server Den as out of reach for 30 minutes or more.", T },
	{ "compat.failing", "1", 1, "gone", NULL, "Den", 0, NULL, "The media server Den was removed from Axis.", T },
	{ "compat.failing", "1", 1, "gone", NULL, NULL, 0, NULL, "The media server was removed from Axis.", F },
	{ "conversion.held", "", 3, "-", NULL, NULL, 0, NULL,
	  "No conversion job or run waits for you to resume conversion work now, down from 3.", T },
	{ "conversion.paused", "12", 1, "running", "12", NULL, 0, NULL, "The conversion run 12 was resumed.", T },
	{ "conversion.paused", "12", 1, "idle", "12", NULL, 0, NULL, "The conversion run 12 was resumed.", T },
	{ "conversion.paused", "12", 1, "finished", "12", NULL, 0, NULL, "The conversion run 12 has ended.", T },
	{ "conversion.paused", "12", 1, "ready", "12", NULL, 0, NULL, "The conversion run 12 is no longer paused.", T },
	{ "conversion.paused", "12", 1, "paused", "12", NULL, 0, NULL,
	  "The conversion run 12 is still paused, but Axis no longer counts it as waiting for you.", T },
	{ "conversion.paused", "12", 1, "-", NULL, NULL, 0, NULL,
	  "Axis no longer counts the conversion run 12 as waiting for you.", T },
	{ "conversion.paused", "12", 1, "gone", NULL, NULL, 0, NULL, "The conversion run 12 was removed.", T },
	{ "conversion.paused", "12", 1, "grouped", NULL, NULL, 0, NULL, "The conversion run 12 no longer has a notice of "
	  "its own: more than five conversion runs are paused or ready, and one notice counts them all.", T },
	{ "conversion.paused", "12", 1, "grouped:paused", "12", NULL, 0, NULL, "The conversion run 12 no longer has a "
	  "notice of its own: more than five conversion runs are paused or ready, and one notice counts them all.", T },
	{ "conversion.paused", "12", 1, "grouped:running", "12", NULL, 0, NULL, "The conversion run 12 was resumed.", T },
	{ "conversion.paused", "12", 1, "module-off", NULL, NULL, 0, NULL,
	  "Axis no longer checks whether the conversion run 12 is paused: its module is switched off.", T },
	{ "conversion.provable", "", 6, "split", NULL, NULL, 0, NULL, "Five or fewer conversion profile versions wait to "
	  "be proved now, down from 6, and each has its own notice.", T },
	{ "conversion.provable", "", 6, "-", NULL, NULL, 0, NULL,
	  "No conversion profile version waits for you to prove it now, down from 6.", T },
	{ "conversion.provable", "7", 1, "grouped", NULL, VERSION, 0, NULL, "The conversion profile version " VERSION
	  " no longer has a notice of its own: more than five conversion profile versions wait to be proved, and one "
	  "notice counts them all.", T },
	{ "conversion.provable", "7", 1, "-", NULL, VERSION, 0, NULL,
	  "The conversion profile version " VERSION " no longer waits for you to prove it.", T },
	{ "conversion.provable", "7", 1, "-", NULL, NULL, 0, NULL,
	  "The conversion profile version no longer waits for you to prove it.", F },
	{ "conversion.ready", "12", 1, "running", "12", NULL, 0, NULL, "The conversion run 12 was started.", T },
	{ "conversion.ready", "12", 1, "paused", "12", NULL, 0, NULL, "The conversion run 12 was started, and is paused now.",
	  T },
	{ "conversion.ready", "12", 1, "ready", "12", NULL, 0, NULL,
	  "The conversion run 12 is still ready, but Axis no longer counts it as waiting for you.", T },
	{ "conversion.ready", "12", 1, "grouped:ready", "12", NULL, 0, NULL, "The conversion run 12 no longer has a notice "
	  "of its own: more than five conversion runs are paused or ready, and one notice counts them all.", T },
	{ "conversion.ready", "12", 1, "grouped:idle", "12", NULL, 0, NULL, "The conversion run 12 was started.", T },
	{ "conversion.ready", "12", 1, "cancelled", "12", NULL, 0, NULL, "The conversion run 12 has ended.", T },
	{ "conversion.ready", "12", 1, "listing", "12", NULL, 0, NULL, "The conversion run 12 no longer waits to be started.",
	  T },
	{ "conversion.ready", "12", 1, "gone", NULL, NULL, 0, NULL, "The conversion run 12 was removed.", T },
	{ "conversion.ready", "12", 1, "-", NULL, NULL, 0, NULL,
	  "Axis no longer counts the conversion run 12 as waiting for you.", T },
	{ "conversion.run", "", 7, "grouped", NULL, NULL, 0, NULL,
	  "No conversion run is paused or waiting to be started now, down from 7.", T },
	{ "conversion.run", "", 7, "split", NULL, NULL, 0, NULL,
	  "Five or fewer conversion runs are paused or ready now, down from 7, and each has its own notice.", T },
	{ "conversion.run", "", 7, "-", NULL, NULL, 0, NULL,
	  "No conversion run is paused or waiting to be started now, down from 7.", T },
	{ "conversion.trial_rejected", "", 6, "split", NULL, NULL, 0, NULL, "Five or fewer conversion profile versions "
	  "have rejected trials now, down from 6, and each has its own notice.", T },
	{ "conversion.trial_rejected", "", 6, "-", NULL, NULL, 0, NULL,
	  "No conversion profile version is held back by a rejected trial now, down from 6.", T },
	{ "conversion.trial_rejected", "7", 2, "grouped", NULL, VERSION, 0, NULL, "The conversion profile version " VERSION
	  " no longer has a notice of its own: more than five conversion profile versions have rejected trials, and one "
	  "notice counts them all.", T },
	{ "conversion.trial_rejected", "7", 2, "-", NULL, VERSION, 0, NULL,
	  "The 2 rejected trials no longer hold back the conversion profile version " VERSION ".", T },
	{ "conversion.trial_rejected", "7", 1, "-", NULL, NULL, 0, NULL,
	  "The rejected trial no longer holds back the conversion profile version.", F },
	{ "database.schema", "", 2, "-", NULL, NULL, 0, NULL, "The database schema check no longer reports a problem.", T },
	{ "download.leftovers", "", 9, "-", NULL, NULL, 0, NULL,
	  "Axis counts no leftovers in the download folders now, down from 9.", T },
	{ "download.stuck", "1", 2, "ok", "Harbor", "Harbor", 0, NULL,
	  "Axis counts no finished download at the download client Harbor as stuck now, down from 2.", T },
	{ "download.stuck", "1", 1, "-", NULL, "Harbor", 0, NULL,
	  "Axis counts no finished download at the download client Harbor as stuck now.", T },
	{ "download.stuck", "1", 2, "-", NULL, NULL, 0, NULL,
	  "Axis counts no finished download at the download client as stuck now, down from 2.", F },
	{ "download.stuck", "1", 2, "gone", NULL, NULL, 0, NULL, "The download client was deleted.", F },
	{ "download.stuck", "1", 2, "module-off", NULL, "Harbor", 0, NULL, "Axis no longer checks the finished downloads "
	  "at the download client Harbor: its module is switched off.", T },
	{ "identify.doubt", "", 1, "-", NULL, NULL, 0, NULL, "No folder that Axis linked by itself is in doubt now.", T },
	{ "identify.review", "", 2, "-", NULL, NULL, 0, NULL,
	  "No movie or series folder waits for you to say which title it is now, down from 2.", T },
	{ "import.audio", "", 6, "split", NULL, NULL, 0, NULL, "Five or fewer imports wait for their audio now, down from 6, "
	  "and each has its own notice.", T },
	{ "import.audio", "", 6, "-", NULL, NULL, 0, NULL, "No import waits for you because of its audio now, down from 6.",
	  T },
	{ "import.audio", "40", 1, "imported", "Example Movie (2019)", "Example Movie (2019)", 0, NULL,
	  "The import of Example Movie (2019) is done.", T },
	{ "import.audio", "40", 1, "dismissed", "Example Movie (2019)", NULL, 0, NULL,
	  "The import of Example Movie (2019) was dismissed.", T },
	{ "import.audio", "40", 1, "gone", NULL, "Example Movie (2019)", 0, NULL,
	  "The import of Example Movie (2019) was removed.", T },
	{ "import.audio", "40", 1, "grouped", NULL, "Example Movie (2019)", 0, NULL, "The import of Example Movie (2019) "
	  "no longer has a notice of its own: more than five imports wait for their audio, and one notice counts them all.",
	  T },
	{ "import.audio", "40", 1, "blocked", "Example Movie (2019)", NULL, 0, NULL,
	  "The import of Example Movie (2019) no longer waits for its audio.", T },
	{ "import.audio", "40", 1, "-", NULL, NULL, 0, NULL, "The import no longer waits for its audio.", F },
	{ "import.audio", "40", 1, "module-off", NULL, "Example Movie (2019)", 0, NULL, "Axis no longer checks whether the "
	  "import of Example Movie (2019) waits for its audio: its module is switched off.", T },
	{ "import.blocked", "", 3, "-", NULL, NULL, 0, NULL, "No import is blocked or partly done now, down from 3.", T },
	{ "import.duplicates", "", 4, "-", NULL, NULL, 0, NULL,
	  "No movie or episode has more than one file at the last hourly count, down from 4.", T },
	{ "import.read_only", "", 1, "-", NULL, NULL, 0, NULL, "No import waits because of Read-only storage now.", T },
	{ "indexer.caps", "3", 1, "read", "Gull", "Gull", 0, NULL, "Axis now knows what the indexer Gull can be searched by.",
	  T },
	{ "indexer.caps", "3", 1, "unread", "Gull", "Gull", 0, NULL,
	  "Axis no longer warns about what the indexer Gull can be searched by.", T },
	{ "indexer.caps", "3", 1, "off", "Gull", "Gull", 0, NULL, "The indexer Gull is switched off.", T },
	{ "indexer.caps", "3", 1, "gone", NULL, "Gull", 0, NULL, "The indexer Gull was deleted.", T },
	{ "indexer.caps", "3", 1, "gone", NULL, NULL, 0, NULL, "The indexer was deleted.", F },
	{ "indexer.caps", "3", 1, "grouped", NULL, "Gull", 0, NULL, "The indexer Gull no longer has a notice of its own: "
	  "more than five indexers have capabilities that Axis could not read, and one notice counts them all.", T },
	{ "indexer.caps", "3", 1, "grouped:read", "Gull", "Gull", 0, NULL,
	  "Axis now knows what the indexer Gull can be searched by.", T },
	{ "indexer.caps", "", 6, "split", NULL, NULL, 0, NULL, "Five or fewer indexers have capabilities that Axis could "
	  "not read now, down from 6, and each has its own notice.", T },
	{ "indexer.caps", "", 6, "-", NULL, NULL, 0, NULL,
	  "No indexer has capabilities that Axis could not read now, down from 6.", T },
	{ "indexer.failing", "3", 1, "ok", "Gull", "Gull", 2700, NULL,
	  "The indexer Gull works again, after 45 minutes down.", T },
	{ "indexer.failing", "3", 1, "off", "Gull", "Gull", 2700, NULL, "The indexer Gull is switched off.", T },
	{ "indexer.failing", "3", 1, "gone", NULL, "Gull", 2700, NULL, "The indexer Gull was deleted.", T },
	{ "indexer.failing", "3", 1, "gone", NULL, NULL, 2700, NULL, "The indexer was deleted.", F },
	{ "indexer.failing", "3", 1, "refused", "Gull", "Gull", 2700, NULL,
	  "Axis no longer counts the indexer Gull as not working.", T },
	{ "indexer.failing", "3", 1, "grouped", NULL, "Gull", 2700, NULL, "The indexer Gull no longer has a notice of its "
	  "own: more than five indexers are not working, and one notice counts them all.", T },
	{ "indexer.failing", "3", 1, "grouped", NULL, NULL, 2700, NULL, "The indexer no longer has a notice of its own: "
	  "more than five indexers are not working, and one notice counts them all.", F },
	{ "indexer.failing", "3", 1, "grouped:refused", "Gull", "Gull", 2700, NULL, "The indexer Gull no longer has a "
	  "notice of its own: more than five indexers are not working, and one notice counts them all.", T },
	{ "indexer.failing", "3", 1, "grouped:ok", "Gull", "Gull", 0, NULL, "The indexer Gull works again.", T },
	{ "indexer.failing", "3", 1, "grouped:off", "Gull", "Gull", 0, NULL, "The indexer Gull is switched off.", T },
	{ "indexer.failing", "", 6, "grouped", NULL, NULL, 2700, NULL,
	  "Axis counts no indexer as not working now, down from 6.", T },
	{ "indexer.failing", "", 6, "split", NULL, NULL, 2700, NULL,
	  "Five or fewer indexers are not working now, down from 6, and each has its own notice.", T },
	{ "indexer.failing", "", 6, "-", NULL, NULL, 0, NULL, "Axis counts no indexer as not working now, down from 6.", T },
	{ "indexer.failing", "", 6, "module-off", NULL, NULL, 0, NULL,
	  "Axis no longer tracks failures of the indexers: its module is switched off.", T },
	{ "indexer.held", "3", 1, "ok", "Gull", "Gull", 0, NULL, "Axis asks the indexer Gull again.", T },
	{ "indexer.held", "3", 1, "off", "Gull", "Gull", 0, NULL, "The indexer Gull is switched off.", T },
	{ "indexer.held", "3", 1, "gone", NULL, "Gull", 0, NULL, "The indexer Gull was deleted.", T },
	{ "indexer.held", "3", 1, "-", NULL, "Gull", 0, NULL, "Axis no longer holds back the indexer Gull.", T },
	{ "indexer.held", "3", 1, "-", NULL, NULL, 0, NULL, "Axis no longer holds back the indexer.", F },
	{ "indexer.no_key", "3", 1, "key", "Gull", "Gull", 0, NULL, "The indexer Gull has its API key now.", T },
	{ "indexer.no_key", "3", 1, "ok", "Gull", "Gull", 0, NULL, "The indexer Gull works without an API key.", T },
	{ "indexer.no_key", "3", 1, "off", "Gull", "Gull", 0, NULL, "The indexer Gull is switched off.", T },
	{ "indexer.no_key", "3", 1, "gone", NULL, NULL, 0, NULL, "The indexer was deleted.", F },
	{ "indexer.no_key", "3", 1, "failing", "Gull", "Gull", 0, NULL,
	  "The indexer Gull is no longer missing an API key that it needs.", T },
	{ "indexer.no_key", "3", 1, "grouped", NULL, "Gull", 0, NULL, "The indexer Gull no longer has a notice of its own: "
	  "more than five indexers lack an API key, and one notice counts them all.", T },
	{ "indexer.no_key", "3", 1, "grouped:key", "Gull", "Gull", 0, NULL, "The indexer Gull has its API key now.", T },
	{ "indexer.no_key", "3", 1, "-", NULL, "Gull", 0, NULL,
	  "The indexer Gull is no longer missing an API key that it needs.", T },
	{ "indexer.no_key", "", 6, "split", NULL, NULL, 0, NULL,
	  "Five or fewer indexers lack an API key now, down from 6, and each has its own notice.", T },
	{ "indexer.no_key", "", 6, "-", NULL, NULL, 0, NULL, "No indexer lacks an API key that it needs now, down from 6.",
	  T },
	{ "job.failed", "", 2, "-", NULL, NULL, 0, NULL,
	  "No job that failed for good waits for you on the Jobs page now, down from 2.", T },
	{ "library.incomplete", "", 1, "-", NULL, NULL, 0, NULL, "No library folder's last scan is incomplete now.", T },
	{ "library.missing", "", 3, "-", NULL, NULL, 0, NULL, "No file in the library is listed as missing now, down from 3.",
	  T },
	{ "library.unread", "", 3, "-", NULL, NULL, 0, NULL,
	  "No file in the library is listed as unreadable now, down from 3.", T },
	{ "library.unscanned", "", 1, "-", NULL, NULL, 0, NULL, "No library folder is without a complete scan now.", T },
	{ "logs.unwritable", "", 1, "-", NULL, NULL, 0, NULL, "Axis writes its log files again.", T },
	{ "meta.no_key", "tmdb", 1, "-", NULL, NULL, 0, NULL, "A TMDb key is set now, or Axis no longer needs one.", T },
	{ "meta.no_key", "tvdb", 1, "-", NULL, NULL, 0, NULL,
	  "A TheTVDB key is set now, or no series follows TheTVDB's numbering any more.", T },
	{ "meta.no_key", "example", 1, "-", NULL, NULL, 0, NULL,
	  "A key is set for the details provider now, or Axis no longer needs one.", F },
	{ "meta.no_key", "tmdb", 1, "module-off", NULL, NULL, 0, NULL,
	  "Axis no longer checks whether it has a key for TMDb: its module is switched off.", T },
	{ "meta.refused", "tvdb", 1, "-", NULL, NULL, 0, NULL, "TheTVDB no longer refuses the key Axis has.", T },
	{ "meta.refused", "example", 1, "-", NULL, NULL, 0, NULL,
	  "The details provider no longer refuses the key Axis has.", F },
	{ "meta.refused", "example", 1, "module-off", NULL, NULL, 0, NULL,
	  "Axis no longer checks whether the details provider takes its key: its module is switched off.", F },
	{ "movies.attention", "", 4, "-", NULL, NULL, 0, NULL, "No movie needs attention at the last count, down from 4.",
	  T },
	{ "movies.hand_failed", "", 1, "-", NULL, NULL, 0, NULL,
	  "No movie waits for you to choose another release by hand now.", T },
	{ "music.chosen_release", "7", 1, "grabbed", "Copperfen Nights by Bo Sample", NULL, 0, NULL,
	  "A release of the album Copperfen Nights by Bo Sample was sent to a download client.", T },
	{ "music.chosen_release", "7", 1, "other", "Copperfen Nights by Bo Sample", NULL, 0, NULL,
	  "The album Copperfen Nights by Bo Sample no longer needs attention.", T },
	{ "music.chosen_release", "7", 1, "gone", NULL, "Copperfen Nights by Bo Sample", 0, NULL,
	  "The album Copperfen Nights by Bo Sample was removed from Axis.", T },
	{ "music.chosen_release", "7", 1, "gone", NULL, NULL, 0, NULL, "The album was removed from Axis.", F },
	{ "music.chosen_release", "7", 1, "module-off", NULL, "Copperfen Nights by Bo Sample", 0, NULL,
	  "Axis no longer checks whether the release chosen for the album Copperfen Nights by Bo Sample is one of its "
	  "own: its module is switched off.", T },
	{ "music.fix_album", "4", 1, "-", NULL, "Copperfen Nights", 0, NULL,
	  "No album of that run of Fix tags is written in part now.", T },
	{ "music.fix_album", "4", 3, "-", NULL, "Copperfen Nights", 0, NULL,
	  "No album of that run of Fix tags is written in part now, down from 3.", T },
	{ "music.fix_album", "4", 1, "module-off", NULL, "Copperfen Nights", 0, NULL,
	  "Axis no longer checks for albums that Fix tags wrote in part: its module is switched off.", T },
	{ "music.rename_part", "4", 1, "-", NULL, "Copperfen Nights", 0, NULL,
	  "That album is not one that Axis renamed in part now.", T },
	{ "music.rename_part", "4", 3, "-", NULL, "Copperfen Nights", 0, NULL,
	  "That album is not one that Axis renamed in part now, down from 3.", T },
	{ "music.rename_part", "4", 1, "module-off", NULL, "Copperfen Nights", 0, NULL,
	  "Axis no longer checks for albums that Axis renamed in part: its module is switched off.", T },
	{ "music.soulseek", "1", 1, "on", NULL, NULL, 0, NULL, "Soulseek was switched on again.", T },
	{ "music.soulseek", "1", 1, "off", NULL, NULL, 0, NULL, "Search Soulseek was switched off.", T },
	{ "music.soulseek", "1", 1, "stopped", NULL, NULL, 0, NULL,
	  "Axis no longer tells you that Soulseek is stopped.", T },
	{ "music.soulseek", "1", 1, "gone", NULL, NULL, 0, NULL,
	  "Axis no longer tells you that Soulseek is stopped.", T },
	{ "music.soulseek", "1", 1, "-", NULL, NULL, 0, NULL,
	  "Axis no longer tells you that Soulseek is stopped.", T },
	{ "music.soulseek", "1", 1, "module-off", NULL, NULL, 0, NULL,
	  "Axis no longer checks whether Soulseek is stopped: its module is switched off.", T },
	{ "music.fix_kept", "4", 1, "over", NULL, "Copperfen Nights", 0, NULL,
	  "Axis no longer tells you of songs that were not as that run of Fix tags left them.", T },
	{ "music.fix_kept", "4", 1, "later", NULL, NULL, 0, NULL,
	  "Axis no longer tells you of songs that were not as that run of Fix tags left them.", T },
	{ "music.fix_kept", "4", 1, "gone", NULL, NULL, 0, NULL,
	  "The record of that run of Fix tags is gone, with its album.", T },
	{ "music.fix_kept", "4", 1, "module-off", NULL, "Copperfen Nights", 0, NULL,
	  "Axis no longer checks whether songs are as Fix tags left them: its module is switched off.", T },
	{ "music.fix_paused", "4", 1, "goes_on", NULL, "Disk one", 0, NULL,
	  "Fix tags is no longer paused, and its run goes on.", T },
	{ "music.fix_paused", "4", 1, "over", NULL, "Disk one", 0, NULL,
	  "The run of Fix tags that was paused is over.", T },
	{ "music.fix_paused", "4", 1, "later", NULL, NULL, 0, NULL, "The run of Fix tags that was paused is over.", T },
	{ "music.fix_paused", "4", 1, "gone", NULL, NULL, 0, NULL,
	  "The run of Fix tags that was paused is gone, with its album.", T },
	{ "music.fix_paused", "4", 1, "module-off", NULL, "Disk one", 0, NULL,
	  "Axis no longer checks whether Fix tags is paused: its module is switched off.", T },
	{ "music.fix_run", "4", 1, "later", NULL, NULL, 0, NULL, "A newer run of Fix tags began.", T },
	{ "music.fix_run", "4", 1, "goes_on", NULL, NULL, 0, NULL, "That run of Fix tags is no longer new.", T },
	{ "music.fix_run", "4", 1, "over", NULL, NULL, 0, NULL, "That run of Fix tags is no longer new.", T },
	{ "music.fix_run", "4", 1, "gone", NULL, NULL, 0, NULL,
	  "The record of that run of Fix tags is gone, with its album.", T },
	{ "music.fix_run", "4", 1, "module-off", NULL, NULL, 0, NULL,
	  "Axis no longer checks how the last run of Fix tags ended: its module is switched off.", T },
	{ "music.follow", "3", 1, "ok", "Bo Sample", "Bo Sample", 0, NULL,
	  "Axis read the followed artist Bo Sample at MusicBrainz again.", T },
	{ "music.follow", "3", 1, "failing", "Bo Sample", NULL, 0, NULL,
	  "The followed artist Bo Sample no longer needs attention.", T },
	{ "music.follow", "3", 1, "gone", NULL, "Bo Sample", 0, NULL,
	  "The followed artist Bo Sample is no longer followed.", T },
	{ "music.follow", "3", 1, "gone", NULL, NULL, 0, NULL, "The followed artist is no longer followed.", F },
	{ "music.follow", "3", 1, "module-off", NULL, "Bo Sample", 0, NULL, "Axis no longer checks whether the "
	  "followed artist Bo Sample can be read at MusicBrainz: its module is switched off.", T },
	{ "music.held", "7", 3, "imported", "Copperfen Nights by Bo Sample", NULL, 0, NULL,
	  "The songs of the download that the album Copperfen Nights by Bo Sample waited on were filed.", T },
	{ "music.held", "7", 3, "deleted", NULL, "Copperfen Nights by Bo Sample", 0, NULL,
	  "The download that the album Copperfen Nights by Bo Sample waited on was deleted.", T },
	{ "music.held", "7", 3, "not_imported", "Copperfen Nights by Bo Sample", NULL, 0, NULL,
	  "The download that the album Copperfen Nights by Bo Sample waited on was refused.", T },
	{ "music.held", "7", 3, "off", "Copperfen Nights by Bo Sample", NULL, 0, NULL,
	  "Axis no longer looks for the album Copperfen Nights by Bo Sample.", T },
	{ "music.held", "7", 3, "other", "Copperfen Nights by Bo Sample", NULL, 0, NULL,
	  "The album Copperfen Nights by Bo Sample no longer waits for you.", T },
	{ "music.held", "7", 3, "gone", NULL, NULL, 0, NULL, "The album was removed from Axis.", F },
	{ "music.held", "7", 3, "module-off", NULL, "Copperfen Nights by Bo Sample", 0, NULL,
	  "Axis no longer checks whether the album Copperfen Nights by Bo Sample waits for you: its module is switched "
	  "off.", T },
	{ "music.import_folder", "", 6, "split", NULL, NULL, 0, NULL, "Three or fewer folders put into an import folder of "
	  "Music wait for you now, down from 6, and each has its own notice.", T },
	{ "music.import_folder", "", 6, "-", NULL, NULL, 0, NULL, "Nothing put into an import folder of Music waits for you "
	  "now, down from 6.", T },
	{ "music.import_folder", "", 6, "module-off", NULL, NULL, 0, NULL, "Axis no longer asks you about the folders in "
	  "an import folder: its module is switched off.", T },
	{ "music.import_folder", "4", 1, "filed", "Bo Sample - Copperfen Nights", NULL, 0, NULL,
	  "Bo Sample - Copperfen Nights was filed into the library.", T },
	{ "music.import_folder", "4", 1, "importing", "Bo Sample - Copperfen Nights", NULL, 0, NULL,
	  "Bo Sample - Copperfen Nights is being filed now.", T },
	{ "music.import_folder", "4", 1, "settling", "Bo Sample - Copperfen Nights", NULL, 0, NULL,
	  "Axis checks Bo Sample - Copperfen Nights again.", T },
	{ "music.import_folder", "4", 1, "left", "Bo Sample - Copperfen Nights", NULL, 0, NULL,
	  "Bo Sample - Copperfen Nights is left in the import folder, as you chose.", T },
	{ "music.import_folder", "4", 1, "waiting", "Bo Sample - Copperfen Nights", NULL, 0, NULL,
	  "Bo Sample - Copperfen Nights no longer waits for you.", T },
	{ "music.import_folder", "4", 1, "gone", NULL, "Bo Sample - Copperfen Nights", 0, NULL,
	  "Bo Sample - Copperfen Nights is no longer in the import folder.", T },
	{ "music.import_folder", "4", 1, "grouped", NULL, "Bo Sample - Copperfen Nights", 0, NULL, "Bo Sample - Copperfen "
	  "Nights no longer has a notice of its own: more of what was put into an import folder of Music waits for you, "
	  "and one notice counts them all.", T },
	{ "music.import_folder", "4", 1, "-", NULL, NULL, 0, NULL, "What was put into the import folder no longer waits "
	  "for you.", F },
	{ "music.import_folder", "4", 1, "module-off", NULL, "Bo Sample - Copperfen Nights", 0, NULL, "Axis no longer "
	  "asks you about the folder Bo Sample - Copperfen Nights in an import folder: its module is switched off.", T },
	{ "music.on_disk", "", 6, "split", NULL, NULL, 0, NULL, "Three or fewer album folders in Music wait for you now, "
	  "down from 6, and each has its own notice.", T },
	{ "music.on_disk", "", 6, "-", NULL, NULL, 0, NULL, "No album folder in Music waits for you now, down from 6.", T },
	{ "music.on_disk", "", 6, "module-off", NULL, NULL, 0, NULL, "Axis no longer asks you about the album folders: its "
	  "module is switched off.", T },
	{ "music.on_disk", "12", 1, "sure", "Bo Sample/Copperfen Nights", "Bo Sample/Copperfen Nights", 0, NULL,
	  "The folder Bo Sample/Copperfen Nights is linked to its album now.", T },
	{ "music.on_disk", "12", 1, "not_recognized", "Bo Sample/Copperfen Nights", NULL, 0, NULL,
	  "The folder Bo Sample/Copperfen Nights is listed as not recognized now.", T },
	{ "music.on_disk", "12", 1, "pending", "Bo Sample/Copperfen Nights", NULL, 0, NULL,
	  "Axis checks the folder Bo Sample/Copperfen Nights again on its next pass.", T },
	{ "music.on_disk", "12", 1, "second_copy", "Bo Sample/Copperfen Nights", NULL, 0, NULL,
	  "The folder Bo Sample/Copperfen Nights is a second copy of an album that has its songs in another folder.", T },
	{ "music.on_disk", "12", 1, "missed", "Bo Sample/Copperfen Nights", NULL, 0, NULL,
	  "The folder Bo Sample/Copperfen Nights is no longer in the library.", T },
	{ "music.on_disk", "12", 1, "gone", NULL, "Bo Sample/Copperfen Nights", 0, NULL,
	  "The folder Bo Sample/Copperfen Nights is no longer in the library.", T },
	{ "music.on_disk", "12", 1, "grouped", NULL, "Bo Sample/Copperfen Nights", 0, NULL, "The folder Bo Sample/"
	  "Copperfen Nights no longer has a notice of its own: more album folders in Music wait for you, and one notice "
	  "counts them all.", T },
	{ "music.on_disk", "12", 1, "asked", "Bo Sample/Copperfen Nights", NULL, 0, NULL,
	  "The folder Bo Sample/Copperfen Nights no longer waits for you.", T },
	{ "music.on_disk", "12", 1, "-", NULL, NULL, 0, NULL, "The folder no longer waits for you.", F },
	{ "music.on_disk", "12", 1, "module-off", NULL, "Bo Sample/Copperfen Nights", 0, NULL, "Axis no longer asks "
	  "you about the album folder Bo Sample/Copperfen Nights: its module is switched off.", T },
	{ "music.unfound", "7", 1, "grabbed", "Copperfen Nights by Bo Sample", "Copperfen Nights by Bo Sample", 0, NULL,
	  "A release of the album Copperfen Nights by Bo Sample was sent to a download client.", T },
	{ "music.unfound", "7", 1, "off", "Copperfen Nights by Bo Sample", NULL, 0, NULL,
	  "Axis no longer looks for the album Copperfen Nights by Bo Sample.", T },
	{ "music.unfound", "7", 1, "other", NULL, "Copperfen Nights by Bo Sample", 0, NULL,
	  "The album Copperfen Nights by Bo Sample no longer needs attention.", T },
	{ "music.unfound", "7", 1, "gone", NULL, NULL, 0, NULL, "The album was removed from Axis.", F },
	{ "music.unfound", "7", 1, "-", NULL, NULL, 0, NULL, "The album no longer needs attention.", F },
	{ "music.unfound", "7", 1, "module-off", NULL, "Copperfen Nights by Bo Sample", 0, NULL,
	  "Axis no longer checks whether the album Copperfen Nights by Bo Sample needs attention: its module is switched "
	  "off.", T },
	{ "music.unfound", "7", 1, "module-off", NULL, NULL, 0, NULL,
	  "Axis no longer checks whether the album needs attention: its module is switched off.", F },
	{ "music.untagged", "7", 1, "tagged", "Copperfen Nights by Bo Sample", NULL, 0, NULL,
	  "The latest songs of the album Copperfen Nights by Bo Sample were filed with Axis's tags.", T },
	{ "music.untagged", "7", 1, "own", NULL, "Copperfen Nights by Bo Sample", 0, NULL,
	  "The latest songs of the album Copperfen Nights by Bo Sample were filed as they came, with \"Write tags at "
	  "import\" off.", T },
	{ "music.untagged", "7", 1, "none", "Copperfen Nights by Bo Sample", NULL, 0, NULL,
	  "The songs of the album Copperfen Nights by Bo Sample that were filed without tags are no longer recorded.", T },
	{ "music.untagged", "7", 1, "untagged", "Copperfen Nights by Bo Sample", NULL, 0, NULL,
	  "The album Copperfen Nights by Bo Sample no longer needs a look for its tags.", T },
	{ "music.untagged", "7", 1, "gone", NULL, NULL, 0, NULL, "The album was removed from Axis.", F },
	{ "music.untagged", "7", 1, "-", NULL, NULL, 0, NULL, "The album no longer needs a look for its tags.", F },
	{ "music.untagged", "7", 1, "module-off", NULL, "Copperfen Nights by Bo Sample", 0, NULL,
	  "Axis no longer checks whether the album Copperfen Nights by Bo Sample was filed without tags: its module is "
	  "switched off.", T },
	{ "music.untagged", "7", 1, "module-off", NULL, NULL, 0, NULL,
	  "Axis no longer checks whether the album was filed without tags: its module is switched off.", F },
	{ "music.unreadable", "musicbrainz", 1, "-", NULL, NULL, 0, NULL, "Axis can read MusicBrainz's answers again.", T },
	{ "music.unreadable", "musicbrainz", 1, "module-off", NULL, NULL, 0, NULL,
	  "Axis no longer checks whether it can read MusicBrainz's answers: its module is switched off.", T },
	{ "outbound.down", "", 1, "up", NULL, NULL, 1500, NULL,
	  "The outbound interface is up again, after 25 minutes down.", T },
	{ "outbound.down", "", 1, "unbound", NULL, NULL, 1500, NULL,
	  "Axis no longer binds its connections to an outbound interface.", T },
	{ "outbound.down", "", 1, "down", NULL, NULL, 1500, NULL,
	  "Axis no longer counts the outbound interface as down for 10 minutes or more.", T },
	{ "outbound.down", "", 1, "-", NULL, NULL, 0, NULL,
	  "Axis no longer counts the outbound interface as down for 10 minutes or more.", T },
	{ "plugins.held", "", 1, "-", NULL, NULL, 0, NULL, "No action is held for a plugin's answer now.", T },
	{ "plugins.not_running", "", 1, "-", NULL, NULL, 0, NULL, "No plugin that is switched on fails to run now.", T },
	{ "plugins.parked", "", 2, "-", NULL, NULL, 0, NULL,
	  "No plugin event from the last seven days is left undelivered now, down from 2.", T },
	{ "requests.no_defaults", "", 1, "-", NULL, NULL, 0, NULL, "The defaults for requested titles are no longer missing.",
	  T },
	{ "requests.not_added", "", 1, "-", NULL, NULL, 0, NULL, "No approved request is left waiting to be added now.", T },
	{ "requests.portal_limit", "", 2, "-", NULL, NULL, 0, NULL,
	  "Axis has not seen the request portal hit a limit in the last 24 hours.", T },
	{ "requests.portal_peers_overlap", "", 1, "-", NULL, NULL, 0, NULL,
	  "The request portal and the trusted reverse proxies no longer share an address.", T },
	{ "requests.waiting", "", 2, "-", NULL, NULL, 0, NULL, "No request waits for approval now, down from 2.", T },
	{ "requests.waiting_book", "4", 1, "-", NULL, "Gull", 0, NULL, "The request for the book Gull no longer waits for "
	  "approval.", T },
	{ "requests.waiting_book", "4", 1, "-", NULL, NULL, 0, NULL, "The request for the book no longer waits for approval.",
	  F },
	{ "requests.waiting_book", "4", 1, "grouped", NULL, "Gull", 0, NULL, "The book Gull no longer has a notice of its "
	  "own: more than five requests for books wait for approval, and one notice counts them all.", T },
	{ "requests.waiting_book", "", 6, "split", NULL, NULL, 0, NULL,
	  "Five or fewer requests for books wait for approval now, down from 6, and each has its own notice.", T },
	{ "requests.waiting_book", "", 6, "-", NULL, NULL, 0, NULL, "No request for a book waits for approval now, down from "
	  "6.", T },
	{ "sandbox.partial", "", 1, "-", NULL, NULL, 0, NULL, "Axis no longer runs the helper programs in a partial sandbox.",
	  T },
	{ "sandbox.refused", "", 1, "-", NULL, NULL, 0, NULL, "The sandbox no longer stops the helper programs from running.",
	  T },
	{ "tv.attention", "", 4, "-", NULL, NULL, 0, NULL, "No series needs attention at the last count, down from 4.", T },
	{ "tv.attention", "", 4, "module-off", NULL, NULL, 0, NULL,
	  "Axis no longer counts the series that need attention: its module is switched off.", T },
	{ "tv.hand_failed", "", 1, "-", NULL, NULL, 0, NULL,
	  "No series waits for you to choose another release by hand now.", T },
	{ "tv.held", "", 1, "-", NULL, NULL, 0, NULL,
	  "No series has an episode that only a person can grab at the last count.", T },
	{ "tv.new_source", "", 1, "-", NULL, NULL, 0, NULL,
	  "New series no longer fall back to TMDb for lack of a TheTVDB key.", T },
	{ "volume.low_space", "3", 1, "online", "Attic", "Attic", 0, NULL,
	  "The disk Attic has as much free space as Settings asks for now.", T },
	{ "volume.low_space", "3", 1, "offline", "Attic", "Attic", 0, NULL, "Axis no longer finds the disk Attic almost full.",
	  T },
	{ "volume.low_space", "3", 1, "gone", NULL, "Attic", 0, NULL, "The disk Attic was removed from Axis.", T },
	{ "volume.low_space", "3", 1, "-", NULL, NULL, 0, NULL, "Axis no longer finds the disk almost full.", F },
	{ "volume.marker", "3", 1, "online", "Attic", "Attic", 0, NULL,
	  "Axis no longer reports a problem with its marker file on the disk Attic.", T },
	{ "volume.marker", "3", 1, "gone", NULL, NULL, 0, NULL, "The disk was removed from Axis.", F },
	{ "volume.mismatch", "3", 1, "online", "Attic", "Attic", 0, NULL, "Axis recognises the disk Attic again.", T },
	{ "volume.mismatch", "3", 1, "read_only", "Attic", "Attic", 0, NULL, "Axis recognises the disk Attic again.", T },
	{ "volume.mismatch", "3", 1, "offline", "Attic", "Attic", 0, NULL,
	  "The disk Attic is no longer unrecognised: it is offline now.", T },
	{ "volume.mismatch", "3", 1, "gone", NULL, NULL, 0, NULL, "The disk was removed from Axis.", F },
	{ "volume.mismatch", "3", 1, "-", NULL, "Attic", 0, NULL, "The disk Attic is no longer unrecognised at its path.", T },
	{ "volume.offline", "3", 1, "online", "Attic", "Attic", 1500, NULL,
	  "The disk Attic is online again, after 25 minutes offline.", T },
	{ "volume.offline", "3", 1, "read_only", "Attic", "Attic", 0, NULL, "The disk Attic is online again.", T },
	/* The name it has now, when it was renamed meanwhile. */
	{ "volume.offline", "3", 1, "online", "Loft", "Attic", 1500, NULL,
	  "The disk Loft is online again, after 25 minutes offline.", T },
	{ "volume.offline", "3", 1, "mismatch", "Attic", "Attic", 1500, NULL,
	  "The disk Attic is no longer offline, but Axis does not recognise what is at its path.", T },
	{ "volume.offline", "3", 1, "offline", "Attic", "Attic", 1500, NULL,
	  "Axis no longer counts the disk Attic as offline for 10 minutes or more.", T },
	{ "volume.offline", "3", 1, "gone", NULL, "Attic", 1500, NULL, "The disk Attic was removed from Axis.", T },
	{ "volume.offline", "3", 1, "gone", NULL, NULL, 1500, NULL, "The disk was removed from Axis.", F },
	{ "volume.offline", "3", 1, "-", NULL, "Attic", 1500, NULL,
	  "Axis no longer counts the disk Attic as offline for 10 minutes or more.", T },
	{ "volume.offline", "3", 1, "-", NULL, NULL, 0, NULL,
	  "Axis no longer counts the disk as offline for 10 minutes or more.", F },
	{ "volume.offline", "3", 1, "module-off", NULL, "Attic", 1500, NULL,
	  "Axis no longer checks whether the disk Attic is offline: its module is switched off.", T },
	{ "volume.offline", "3", 1, "module-off", NULL, NULL, 1500, NULL,
	  "Axis no longer checks whether the disk is offline: its module is switched off.", F },
	{ "volume.read_only", "3", 1, "online", "Attic", "Attic", 0, NULL, "The disk Attic is mounted read-write again.", T },
	{ "volume.read_only", "3", 1, "read_only", "Attic", "Attic", 0, NULL, "The disk Attic is still mounted read-only, "
	  "but Read-only storage is on, so Axis writes nothing to it.", T },
	{ "volume.read_only", "3", 1, "gone", NULL, NULL, 0, NULL, "The disk was removed from Axis.", F },
	{ "volume.read_only", "3", 1, "-", NULL, "Attic", 0, NULL,
	  "The disk Attic is no longer mounted read-only while Axis may write to it.", T },
	{ "web.proxy", "", 1, "-", NULL, "10.0.0.5", 0, NULL,
	  "Axis no longer suggests trusting 10.0.0.5 as a reverse proxy.", T },
	{ "web.proxy", "", 1, "-", NULL, NULL, 0, NULL, "Axis no longer suggests trusting a reverse proxy.", T },
	{ "worker.built_in", "", 1, "-", NULL, NULL, 0, NULL, "Axis no longer reports a problem with this server's own worker.",
	  T },
	{ "worker.paused", "", 1, "-", NULL, NULL, 0, NULL, "No worker is paused after an encoder crash now.", T },
	{ "worker.refused", "", 1, "-", NULL, NULL, 0, NULL, "No worker is refused for running another version of Axis now.",
	  T },
	{ "worker.silent", "", 1, "heard", "attic-gpu", "attic-gpu", 1500, NULL,
	  "The worker attic-gpu is back, after 25 minutes of silence.", T },
	{ "worker.silent", "", 1, "heard", "attic-gpu", "attic-gpu", 0, NULL, "The worker attic-gpu is back.", T },
	{ "worker.silent", "", 1, "back", "attic-gpu", "attic-gpu", 1500, NULL, "The worker attic-gpu came back, after 25 "
	  "minutes of silence, but has not been heard from in the last 2 minutes.", T },
	{ "worker.silent", "", 1, "revoked", "attic-gpu", "attic-gpu", 1500, NULL, "The worker attic-gpu was revoked.", T },
	{ "worker.silent", "", 1, "refused", "attic-gpu", "attic-gpu", 1500, NULL,
	  "The worker attic-gpu is back, but is refused: it runs another version of Axis than this server.", T },
	{ "worker.silent", "", 1, "paused", "attic-gpu", "attic-gpu", 1500, NULL,
	  "The worker attic-gpu is paused now, after its encoder crashed.", T },
	{ "worker.silent", "", 1, "quiet", "attic-gpu", "attic-gpu", 1500, NULL, "The worker attic-gpu has been silent for "
	  "more than a day, so Axis takes it as switched off for good.", T },
	{ "worker.silent", "", 1, "other", "attic-gpu", "attic-gpu", 1500, NULL,
	  "Axis no longer counts the worker attic-gpu as silent.", T },
	{ "worker.silent", "", 1, "gone", NULL, "attic-gpu", 1500, NULL, "The worker attic-gpu was removed from Axis.", T },
	/* Told before Axis recorded names: the name as its sentence said it. */
	{ "worker.silent", "", 1, "gone", NULL, NULL, 1500, NULL, "The worker attic-gpu was removed from Axis.", T },
	{ "worker.silent", "", 1, "-", NULL, NULL, 0, "A worker went quiet.", "Axis no longer counts the worker as silent.",
	  F },
	{ "worker.silent", "", 3, "-", NULL, NULL, 0, NULL, "No worker counts as silent now, down from 3.", T },
	{ "worker.silent", "", 3, "module-off", NULL, NULL, 0, NULL,
	  "Axis no longer watches the workers for silence: its module is switched off.", T },
	{ "worker.silent", "", 1, "module-off", NULL, "attic-gpu", 0, NULL,
	  "Axis no longer watches the worker attic-gpu for silence: its module is switched off.", T },
	{ "youtube.blocked", "", 1, "-", NULL, NULL, 0, NULL,
	  "Axis can run yt-dlp for YouTube now, or YouTube is switched off.", T },
	{ "youtube.failed", "", 2, "-", NULL, NULL, 0, NULL, "No failed YouTube download waits for you now, down from 2.",
	  T },
	/* A kind that has no sentence of its own: with the notice's. */
	{ "podcast.stalled", "", 1, "-", NULL, NULL, 0, NULL, AXIS_ATTENTION_REASON_FALLBACK, F }
};

#undef T
#undef F

/* @c as the board would give it. */
static void
end_of(
	const Case       *c,
	AxisAttentionEnd *end
){
	memset(end, 0, sizeof(*end));
	end->kind = c->kind;
	end->subject = c->subject;
	end->count = c->count;
	end->told_name = c->told;
	end->lasted_s = c->lasted;
	end->text = c->text != NULL ? c->text : strcmp(c->kind, "worker.silent") == 0 ?
		(c->count == 1 ? WORKER_TEXT : WORKERS_TEXT) : ATTIC_TEXT;
	if (strcmp(c->how, "module-off") == 0) {
		end->off = TRUE;
	} else if (strcmp(c->how, "grouped") == 0) {
		end->grouped = TRUE;
	} else if (g_str_has_prefix(c->how, "grouped:")) {
		end->grouped = TRUE;
		end->probed = TRUE;
		end->state = c->how + strlen("grouped:");
		end->name = c->name;
	} else if (strcmp(c->how, "split") == 0) {
		end->split = TRUE;
	} else if (strcmp(c->how, "gone") == 0) {
		end->probed = TRUE;
		end->gone = TRUE;
	} else if (strcmp(c->how, "-") != 0) {
		end->probed = TRUE;
		end->state = c->how;
		end->name = c->name;
	}
}

/* Spec (attention): the reason of each kind, in each way it can end that
 * Axis can tell, and whether it stands alone. */
static void
test_every_kind(void)
{
	g_autoptr(GHashTable) tested = g_hash_table_new(g_str_hash, g_str_equal);
	const AxisAttentionKind *kinds;
	guint n;
	guint i;

	for (i = 0; i < G_N_ELEMENTS(cases); i++) {
		AxisAttentionEnd end;
		g_autofree gchar *got = NULL;
		gboolean alone = !cases[i].alone;

		end_of(&cases[i], &end);
		got = axis_attention_reason(&end, &alone);
		if (strcmp(got, cases[i].want) != 0)
			g_error("%s (%s, %s): \"%s\", not \"%s\"", cases[i].kind, cases[i].subject, cases[i].how, got,
				cases[i].want);
		if (alone != cases[i].alone)
			g_error("%s (%s, %s): \"%s\" %s", cases[i].kind, cases[i].subject, cases[i].how, got,
				alone ? "stands alone, and should not" : "does not stand alone, and should");
		g_hash_table_add(tested, (gpointer)cases[i].kind);
	}
	kinds = axis_attention_kinds(&n);
	for (i = 0; i < n; i++) {
		if (!g_hash_table_contains(tested, kinds[i].kind))
			g_error("the reason of %s is not tested", kinds[i].kind);
	}
}

/* Every kind declares its form, and keeps to it: a kind that stands alone
 * does in every case above, and a kind that names its thing has a case where
 * the name is not known and the reason does not stand alone. */
static void
test_form(void)
{
	const AxisAttentionKind *kinds;
	guint n;
	guint i;

	kinds = axis_attention_kinds(&n);
	for (i = 0; i < n; i++) {
		gboolean not_alone = FALSE;
		guint k;

		if (kinds[i].form != AXIS_ATTENTION_FORM_ALONE && kinds[i].form != AXIS_ATTENTION_FORM_NAMED)
			g_error("%s declares no form", kinds[i].kind);
		for (k = 0; k < G_N_ELEMENTS(cases); k++) {
			if (strcmp(cases[k].kind, kinds[i].kind) == 0 && !cases[k].alone)
				not_alone = TRUE;
		}
		if (kinds[i].form == AXIS_ATTENTION_FORM_ALONE && not_alone)
			g_error("%s stands alone, and has a case that does not", kinds[i].kind);
		if (kinds[i].form == AXIS_ATTENTION_FORM_NAMED && !not_alone)
			g_error("%s names its thing, and no case tests one whose name is not known", kinds[i].kind);
	}
}

/* How long it lasted, in the largest unit that fits, rounded down; nothing
 * when it was less than a minute, or not known. */
static void
test_lasted(void)
{
	static const struct
	{
		gint64       lasted;
		const gchar *want;
	} lasted[] = {
		{ -60, "The disk Attic is online again." },
		{ 0, "The disk Attic is online again." },
		{ 59, "The disk Attic is online again." },
		{ 60, "The disk Attic is online again, after 1 minute offline." },
		{ 119 * 60 + 59, "The disk Attic is online again, after 119 minutes offline." },
		{ 120 * 60, "The disk Attic is online again, after 2 hours offline." },
		{ 47 * 3600 + 3599, "The disk Attic is online again, after 47 hours offline." },
		{ 48 * 3600, "The disk Attic is online again, after 2 days offline." },
		{ 400 * 86400, "The disk Attic is online again, after 400 days offline." }
	};
	guint i;

	for (i = 0; i < G_N_ELEMENTS(lasted); i++) {
		Case c = { "volume.offline", "3", 1, "online", "Attic", "Attic", lasted[i].lasted, NULL, NULL, TRUE };
		AxisAttentionEnd end;
		g_autofree gchar *got = NULL;

		end_of(&c, &end);
		got = axis_attention_reason(&end, NULL);
		g_assert_cmpstr(got, ==, lasted[i].want);
	}
}

/* Spec (attention): Every kind has its own.  However a notice of a kind in
 * the catalogue ended, as far as Axis can tell, its reason is its own and
 * never the fallback: a sentence, in plain words, with nothing left to fill
 * in; and a kind that stands alone does, whatever is known. */
static void
test_own_sentence(void)
{
	static const gchar *const hows[] = { "-", "gone", "ok", "off", "online", "offline", "grouped", "split", "heard",
		"module-off" };
	static const gchar *const subjects[] = { "", "3" };
	static const gchar *const names[] = { NULL, "Attic" };
	const AxisAttentionKind *kinds;
	guint n;
	guint i;
	guint k;

	kinds = axis_attention_kinds(&n);
	g_assert_cmpuint(n, >, 50);
	for (i = 0; i < n; i++) {
		for (k = 0; k < G_N_ELEMENTS(hows); k++) {
			guint s;
			guint m;

			for (s = 0; s < G_N_ELEMENTS(subjects); s++) {
				for (m = 0; m < G_N_ELEMENTS(names); m++) {
					Case c = { kinds[i].kind, subjects[s], 1, hows[k], names[m], names[m], 1500, "Something.", NULL,
						FALSE };
					AxisAttentionEnd end;
					g_autofree gchar *got = NULL;
					gboolean alone = FALSE;
					const gchar *p;

					end_of(&c, &end);
					got = axis_attention_reason(&end, &alone);
					if (strcmp(got, AXIS_ATTENTION_REASON_FALLBACK) == 0)
						g_error("%s (%s, %s) has no sentence of its own", kinds[i].kind, subjects[s], hows[k]);
					/* (A run's notice always has its number.) */
					if (kinds[i].form == AXIS_ATTENTION_FORM_ALONE && !alone &&
					    !(strcmp(axis_attention_kind_group(kinds[i].kind), "conversion.run") == 0 && *subjects[s] == '\0'))
						g_error("%s (%s, %s): \"%s\" does not stand alone", kinds[i].kind, subjects[s], hows[k], got);
					g_assert_true(g_ascii_isupper(got[0]));
					g_assert_true(g_str_has_suffix(got, "."));
					g_assert_null(strstr(got, "%"));
					g_assert_null(strstr(got, "  "));
					g_assert_null(strstr(got, " ."));
					g_assert_null(strstr(got, " ,"));
					for (p = got; *p != '\0'; p++)
						g_assert_true(g_ascii_isprint(*p));
				}
			}
		}
	}
}

/* A kind added later without a sentence ends with the fallback, which does
 * not stand alone; a source switched off says so for any kind of the
 * catalogue, and what Axis no longer does. */
static void
test_fallback(void)
{
	AxisAttentionEnd end;
	g_autofree gchar *unknown = NULL;
	g_autofree gchar *off = NULL;
	gboolean alone = TRUE;

	memset(&end, 0, sizeof(end));
	end.kind = "podcast.stalled";
	end.subject = "";
	end.count = 1;
	end.text = "A podcast stalled.";
	end.told_name = "Example";
	unknown = axis_attention_reason(&end, &alone);
	g_assert_cmpstr(unknown, ==, "This no longer applies.");
	g_assert_false(alone);
	end.kind = "import.blocked";
	end.off = TRUE;
	off = axis_attention_reason(&end, &alone);
	g_assert_cmpstr(off, ==, "Axis no longer counts the imports that are blocked or partly done: its module is "
		"switched off.");
	g_assert_true(alone);
	g_assert_true(g_str_has_suffix(off, AXIS_ATTENTION_REASON_OFF));
}

/* The conversion runs' notices of one run and for many are counted as one
 * kind; every other kind is its own. */
static void
test_kind_group(void)
{
	g_assert_cmpstr(axis_attention_kind_group("conversion.paused"), ==, "conversion.run");
	g_assert_cmpstr(axis_attention_kind_group("conversion.ready"), ==, "conversion.run");
	g_assert_cmpstr(axis_attention_kind_group("conversion.run"), ==, "conversion.run");
	g_assert_cmpstr(axis_attention_kind_group("indexer.failing"), ==, "indexer.failing");
	g_assert_cmpstr(axis_attention_kind_group("podcast.stalled"), ==, "podcast.stalled");
}

/* What a probe reads a thing by. */
static void
test_probe_key(void)
{
	static const struct
	{
		const gchar *kind;
		const gchar *subject;
		guint64      count;
		const gchar *name;
		const gchar *text;
		const gchar *want;
	} keys[] = {
		{ "volume.offline", "3", 1, "Attic", ATTIC_TEXT, "3" },
		{ "volume.offline", "", 1, "Attic", ATTIC_TEXT, NULL },
		{ "volume.offline", "3a", 1, "Attic", ATTIC_TEXT, NULL },
		{ "indexer.failing", "", 7, NULL, "7 indexers are not working. The others still answer.", NULL },
		{ "indexer.failing", "12", 1, "Gull", "The indexer Gull refused its API key.", "12" },
		/* A worker by the name recorded, or else as its sentence says it. */
		{ "worker.silent", "", 1, "attic-gpu", "A worker went quiet.", "attic-gpu" },
		{ "worker.silent", "", 1, NULL, WORKER_TEXT, "attic-gpu" },
		{ "worker.silent", "", 1, "Attic", WORKER_TEXT, "attic-gpu" },
		{ "worker.silent", "", 3, NULL, WORKERS_TEXT, NULL },
		/* Not a name of the form the table keeps. */
		{ "worker.silent", "", 1, "Attic", "A worker went quiet.", NULL },
		{ "worker.silent", "", 1, NULL, "The worker Attic has not been heard from for 13 minutes.", NULL },
		{ "worker.silent", "", 1, NULL, "The worker  has not been heard from for 13 minutes.", NULL },
		{ "worker.silent", "", 1, NULL, "The worker attic gpu has not been heard from for 13 minutes.", NULL },
		{ "worker.silent", "", 1, NULL, "A worker went quiet.", NULL },
		/* No probe. */
		{ "tv.attention", "", 1, NULL, "1 series needs attention.", NULL },
		{ "meta.refused", "tmdb", 1, NULL, "TMDb refused the key Axis has.", NULL },
		{ "outbound.down", "", 1, NULL, "The outbound interface has not been up for 12 minutes.", NULL },
		{ "podcast.stalled", "3", 1, NULL, "A podcast stalled.", NULL }
	};
	guint i;

	for (i = 0; i < G_N_ELEMENTS(keys); i++) {
		g_autofree gchar *got = axis_attention_probe_key(axis_attention_kind_find(keys[i].kind), keys[i].subject,
			keys[i].count, keys[i].name, keys[i].text);

		if (g_strcmp0(got, keys[i].want) != 0)
			g_error("the key of %s (%s, \"%s\") is \"%s\", not \"%s\"", keys[i].kind, keys[i].subject, keys[i].text,
				got != NULL ? got : "(none)", keys[i].want != NULL ? keys[i].want : "(none)");
	}
}

/* The catalogue: in the order of the kinds, each once, of the form a kind
 * has, from a source, and a probe that reads by $1. */
static void
test_catalogue_form(void)
{
	g_autoptr(GRegex) form = g_regex_new("^[a-z][a-z0-9_]*\\.[a-z0-9_.]+$", 0, 0, NULL);
	const AxisAttentionKind *kinds;
	guint n;
	guint i;

	kinds = axis_attention_kinds(&n);
	for (i = 0; i < n; i++) {
		g_assert_true(g_regex_match(form, kinds[i].kind, 0, NULL));
		g_assert_cmpuint(strlen(kinds[i].kind), <=, 63);
		g_assert_true(g_str_has_prefix(kinds[i].source, "the ") || g_str_has_prefix(kinds[i].source, "what "));
		g_assert_true(kinds[i].probe == NULL || strstr(kinds[i].probe, "$1") != NULL);
		g_assert_cmpstr(axis_attention_kind_find(kinds[i].kind)->source, ==, kinds[i].source);
		if (i > 0 && strcmp(kinds[i - 1].kind, kinds[i].kind) >= 0)
			g_error("the catalogue has %s after %s", kinds[i].kind, kinds[i - 1].kind);
	}
	g_assert_null(axis_attention_kind_find("podcast.stalled"));
	g_assert_null(axis_attention_kind_find(NULL));
}

/* ── The catalogue against the code ─────────────────────────────── */

/* The calls that make a notice of a kind written in them: the item's
 * constructor, the answer "not known yet", and the two helpers that pass a
 * kind on to the constructor (the workers' and the indexers'). */
static const gchar *const makers[] = { "axis_attention_item_new(", "axis_attention_not_known(", "worker_item(",
	"add_named(" };

/* Each string written in the arguments of each call of @call in @text, into
 * @found (literal -> file), when it has the form of a kind (@form). */
static void
scan_calls(
	const gchar *text,
	const gchar *call,
	GRegex      *form,
	const gchar *file,
	GHashTable  *found,
	gboolean     first_only
){
	const gchar *p = text;

	while ((p = strstr(p, call)) != NULL) {
		const gchar *q = p + strlen(call);
		gint depth = 1;
		gboolean taken = FALSE;

		if (p > text && (g_ascii_isalnum(p[-1]) || p[-1] == '_')) {
			p = q;
			continue;
		}
		while (*q != '\0' && depth > 0) {
			if (*q == '"') {
				const gchar *start = ++q;
				g_autofree gchar *literal = NULL;

				while (*q != '\0' && *q != '"') {
					if (*q == '\\' && q[1] != '\0')
						q++;
					q++;
				}
				literal = g_strndup(start, (gsize)(q - start));
				if (!taken && (form == NULL || g_regex_match(form, literal, 0, NULL))) {
					g_hash_table_insert(found, g_steal_pointer(&literal), g_strdup(file));
					taken = first_only;
				}
				if (*q != '\0')
					q++;
				continue;
			}
			if (*q == '\'') {
				q++;
				if (*q == '\\' && q[1] != '\0')
					q++;
				if (*q != '\0')
					q++;
				if (*q == '\'')
					q++;
				continue;
			}
			if (*q == '(')
				depth++;
			else if (*q == ')')
				depth--;
			q++;
		}
		p = q;
	}
}

/* Every .c file under @dir, into @files. */
static void
list_sources(
	const gchar *dir,
	GPtrArray   *files
){
	g_autoptr(GDir) handle = g_dir_open(dir, 0, NULL);
	const gchar *name;

	g_assert_nonnull(handle);
	while ((name = g_dir_read_name(handle)) != NULL) {
		g_autofree gchar *path = g_build_filename(dir, name, NULL);

		if (g_file_test(path, G_FILE_TEST_IS_DIR))
			list_sources(path, files);
		else if (g_str_has_suffix(name, ".c"))
			g_ptr_array_add(files, g_steal_pointer(&path));
	}
}

/* Spec (attention): Every kind has its own.  Every kind that a source in
 * src/ gives is in the catalogue, so that its end has a sentence of its own,
 * and the catalogue has no kind that no source gives; and each kind's source
 * is one that is registered by that name. */
static void
test_catalogue_against_sources(void)
{
	g_autoptr(GRegex) form = g_regex_new("^[a-z][a-z0-9_]*\\.[a-z0-9_.]+$", 0, 0, NULL);
	g_autoptr(GPtrArray) files = g_ptr_array_new_with_free_func(g_free);
	g_autoptr(GHashTable) given = g_hash_table_new_full(g_str_hash, g_str_equal, g_free, g_free);
	g_autoptr(GHashTable) sources = g_hash_table_new_full(g_str_hash, g_str_equal, g_free, g_free);
	const AxisAttentionKind *kinds;
	GHashTableIter iter;
	gpointer key;
	gpointer value;
	guint n;
	guint i;

	list_sources(AXIS_SOURCE_DIR "/src", files);
	g_assert_cmpuint(files->len, >, 100);
	for (i = 0; i < files->len; i++) {
		const gchar *path = g_ptr_array_index(files, i);
		g_autofree gchar *text = NULL;
		guint k;

		g_assert_true(g_file_get_contents(path, &text, NULL, NULL));
		for (k = 0; k < G_N_ELEMENTS(makers); k++)
			scan_calls(text, makers[k], form, path + strlen(AXIS_SOURCE_DIR "/"), given, FALSE);
		/* The name a source is registered with: the first string. */
		scan_calls(text, "axis_web_add_attention_source(", NULL, path + strlen(AXIS_SOURCE_DIR "/"), sources, TRUE);
	}
	/* The scan finds what it is for: the disks' kinds, the workers' through
	 * their helper, the indexers' through theirs. */
	g_assert_true(g_hash_table_contains(given, "volume.offline"));
	g_assert_true(g_hash_table_contains(given, "worker.paused"));
	g_assert_true(g_hash_table_contains(given, "indexer.no_key"));
	g_assert_true(g_hash_table_contains(given, "conversion.ready"));
	g_assert_true(g_hash_table_contains(sources, "the disks"));

	g_hash_table_iter_init(&iter, given);
	while (g_hash_table_iter_next(&iter, &key, &value)) {
		if (axis_attention_kind_find(key) == NULL)
			g_error("%s gives the kind %s, which is not in the catalogue of kinds"
				" (src/web/axis-web-attention-reason.c): its end would have no sentence of its own",
				(const gchar *)value, (const gchar *)key);
	}
	kinds = axis_attention_kinds(&n);
	for (i = 0; i < n; i++) {
		if (!g_hash_table_contains(given, kinds[i].kind))
			g_error("the catalogue of kinds has %s, which no source gives", kinds[i].kind);
		if (!g_hash_table_contains(sources, kinds[i].source))
			g_error("the catalogue has %s from \"%s\", and no source is registered by that name", kinds[i].kind,
				kinds[i].source);
	}
}

int
main(
	int    argc,
	char **argv
){
	g_test_init(&argc, &argv, NULL);

	g_test_add_func("/attention-reason/every-kind", test_every_kind);
	g_test_add_func("/attention-reason/form", test_form);
	g_test_add_func("/attention-reason/lasted", test_lasted);
	g_test_add_func("/attention-reason/own-sentence", test_own_sentence);
	g_test_add_func("/attention-reason/fallback", test_fallback);
	g_test_add_func("/attention-reason/kind-group", test_kind_group);
	g_test_add_func("/attention-reason/probe-key", test_probe_key);
	g_test_add_func("/attention-reason/catalogue-form", test_catalogue_form);
	g_test_add_func("/attention-reason/catalogue-against-sources", test_catalogue_against_sources);

	return g_test_run();
}
