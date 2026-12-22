/*
 * axis-download-words.h - why a download failed, in words a person reads
 * SPDX-License-Identifier: AGPL-3.0-or-later
 *
 * A download client says why a download failed in its own words, and
 * SABnzbd adds a link to its own help ("Aborted, cannot be completed -
 * https://sabnzbd.org/not-complete").  Axis shows a person its own plain
 * sentence for each text it knows, and the client's text without any address
 * for one it does not (notice-grouping).  GLib only, no I/O; fuzzed through
 * tests/fuzz/fuzz-download-sabnzbd.c.
 */

#ifndef AXIS_DOWNLOAD_WORDS_H
#define AXIS_DOWNLOAD_WORDS_H

#include <glib.h>

G_BEGIN_DECLS

/* What a failure was, for a count of several: "incomplete" (the posting is
 * incomplete on the Usenet servers), "retention" (older than the servers
 * keep), "repair" (could not be repaired), "password" (an archive asks for
 * one, or is encrypted), "unpack" (could not be unpacked), "space" (the
 * client could not write, or a file is too large), "refused" (the client
 * refused it), "aborted" (the client stopped it), "fetch" (the client could
 * not fetch the release file), "files" (the client lost its files),
 * "source" (a direct source's file that was not fetched for a reason that is
 * not the release's, the source's or Axis's own, which its built-in kind
 * says: AxisDownloadItem.source_fault) and "other" (any other reason, or
 * none). */
#define AXIS_DOWNLOAD_FAILURE_KINDS \
	"incomplete retention repair password unpack space refused aborted fetch files source other"

/* @text, a client's reason for a failure (nullable), as Axis says it: a
 * plain sentence for a text Axis knows, and otherwise @text with every
 * address taken out ("http://", "https://" and "www." up to the next space)
 * and its spaces made one.  Never %NULL: no reason at all, or one that was
 * only an address, is "The client says it failed, without saying why."
 * What it returns, given to it again, comes back the same.  @kind (nullable)
 * is set to one of AXIS_DOWNLOAD_FAILURE_KINDS (a static string). */
gchar *
axis_download_failure_words(
	const gchar  *text,
	const gchar **kind
);

/* @text without its addresses, as above; %NULL for %NULL. */
gchar *
axis_download_text_without_addresses(const gchar *text);

G_END_DECLS

#endif /* AXIS_DOWNLOAD_WORDS_H */
