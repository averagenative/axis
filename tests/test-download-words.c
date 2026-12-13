/*
 * test-download-words.c - why a download failed, in Axis's plain words
 * (download/axis-download-words.h)
 * SPDX-License-Identifier: AGPL-3.0-or-later
 *
 * Each text a client is known to give is said in a plain sentence, with its
 * kind; any other text is kept without its addresses; and what comes out,
 * given again, comes back the same.
 */

#include <glib.h>
#include <string.h>

#include "download/axis-download-words.h"

static void
words_are(
	const gchar *text,
	const gchar *want,
	const gchar *want_kind
){
	const gchar *kind = NULL;
	const gchar *again_kind = NULL;
	g_autofree gchar *words = axis_download_failure_words(text, &kind);
	g_autofree gchar *again = axis_download_failure_words(words, &again_kind);

	g_assert_cmpstr(words, ==, want);
	g_assert_cmpstr(kind, ==, want_kind);
	g_assert_nonnull(strstr(AXIS_DOWNLOAD_FAILURE_KINDS, kind));
	/* Given again, the same words. */
	g_assert_cmpstr(again, ==, words);
	g_assert_null(strstr(words, "http://"));
	g_assert_null(strstr(words, "https://"));
	g_assert_null(strstr(words, "sabnzbd.org"));
}

#define INCOMPLETE "The posting is incomplete on the Usenet servers: too many of its parts are missing, so it cannot be " \
	"completed."

/* SABnzbd's reasons, with and without the link to its help. */
static void
test_sabnzbd(void)
{
	words_are("Aborted, cannot be completed - https://sabnzbd.org/not-complete", INCOMPLETE, "incomplete");
	words_are("Aborted, cannot be completed", INCOMPLETE, "incomplete");
	words_are("Aborted, cannot be completed - see the log", INCOMPLETE, "incomplete");
	words_are("Download might fail, only 71.2% of required 98.0% available", INCOMPLETE, "incomplete");
	words_are("Not on your server(s)", "Its parts are not on your Usenet servers.", "incomplete");
	words_are("Out of your server's retention", "It is older than your Usenet servers keep posts.", "retention");
	words_are("Repair failed, not enough repair blocks (187 short)",
		"It could not be repaired: it is 187 repair blocks short.", "repair");
	words_are("Repair failed, not enough repair blocks (1 short)", "It could not be repaired: it is 1 repair block short.",
		"repair");
	words_are("Repair failed, not enough repair blocks", "It could not be repaired: it does not have enough repair blocks.",
		"repair");
	words_are("Repair failed", "It could not be repaired.", "repair");
	words_are("Invalid par2 files", "It could not be repaired: its repair files are not valid.", "repair");
	words_are("Unpacking failed, archive requires a password",
		"It could not be unpacked: its archive asks for a password.", "password");
	words_are("Aborted, encryption detected", "The download client stopped it: its archive is encrypted.", "password");
	words_are("Unpacking failed, write error or disk is full?",
		"It could not be unpacked: the download client could not write its files, and its disk may be full.", "space");
	words_are("Unpacking failed, file too large for filesystem (FAT?)",
		"It could not be unpacked: a file is too large for the download client's file system.", "space");
	words_are("Unpacking failed, CRC error", "It could not be unpacked: an archive in it is damaged.", "unpack");
	words_are("Unpacking failed, path is too long", "It could not be unpacked: a path in it is too long.", "unpack");
	words_are("Unpacking failed, see log", "It could not be unpacked. The download client's log says why.", "unpack");
	words_are("Unpacking failed, unable to find the archive", "It could not be unpacked.", "unpack");
	words_are("Aborted, unwanted extension detected",
		"The download client refused it: it holds a kind of file that the client is set to refuse.", "refused");
	words_are("Duplicate NZB", "The download client refused it as a duplicate of a download it had.", "refused");
	words_are("PostProcessing was aborted (see logfile)", "The download client stopped working on it after the download.",
		"aborted");
	words_are("URL Fetching failed; Server returned 404 - https://indexer.example.com/getnzb/1",
		"The download client could not fetch the release file from the indexer.", "fetch");
}

/* Axis's own words for a torrent client's states, and no reason at all. */
static void
test_torrents_and_none(void)
{
	words_are("qBittorrent reports that the files of this torrent are missing",
		"qBittorrent reports that the files of this torrent are missing", "files");
	words_are("qBittorrent reports this torrent as in error", "qBittorrent reports this torrent as in error", "other");
	words_are(NULL, "The client says it failed, without saying why.", "other");
	words_are("", "The client says it failed, without saying why.", "other");
	words_are("https://sabnzbd.org/not-complete", "The client says it failed, without saying why.", "other");
}

/* A text Axis does not know is kept, without any address, and with what an
 * address leaves behind taken away. */
static void
test_unknown_without_addresses(void)
{
	words_are("Tracker says: torrent not registered (https://tracker.example.com/faq)",
		"Tracker says: torrent not registered", "other");
	words_are("Something odd - http://client.example.com:8080/help#x, try again",
		"Something odd, try again", "other");
	words_are("See www.example.com for more", "See for more", "other");
	words_are("Errors   with\tspaces  ", "Errors with spaces", "other");
	/* A word that holds "http" is no address; an address run into a word is
	 * (found by the fuzz target), and so is one in capitals. */
	words_are("The httpd answered strangely", "The httpd answered strangely", "other");
	words_are("Aborted, cannohttps://pleted", "Aborted, canno", "other");
	words_are("Moved to HTTP://CLIENT.EXAMPLE.COM now", "Moved to now", "other");
	words_are("awww.example.com stays", "awww.example.com stays", "other");
	/* Brackets that hold nothing go only as a pair, so that the words are
	 * the same when made again (found by the fuzz target). */
	words_are("Odd ( >x", "Odd (>x", "other");
	words_are("Odd ( ) here", "Odd here", "other");
	words_are("Odd <( https://x.example.com )> here", "Odd here", "other");
	{
		g_autofree gchar *plain = axis_download_text_without_addresses("a https://x.example.com b");

		g_assert_cmpstr(plain, ==, "a b");
		g_assert_null(axis_download_text_without_addresses(NULL));
	}
}

int
main(
	int    argc,
	char **argv
){
	g_test_init(&argc, &argv, NULL);

	g_test_add_func("/download-words/sabnzbd", test_sabnzbd);
	g_test_add_func("/download-words/torrents-and-none", test_torrents_and_none);
	g_test_add_func("/download-words/unknown-without-addresses", test_unknown_without_addresses);

	return g_test_run();
}
