/*
 * fuzz-irc-dcc.c - libFuzzer target for the offer of a file
 * (irc/axis-irc-line.h) and what it is judged by
 * (modules/books/axis-books-irc-list.h)
 * SPDX-License-Identifier: AGPL-3.0-or-later
 *
 * The input is the text of a message, between two \001 or not.  Whatever it
 * is, the code returns without crashing or reading outside it, and:
 *
 *  - an offer that is good has a name, a port from 1024 to 65535 and a size
 *    from 1 byte, and is the same offer when it is written out in quotation
 *    marks and read again;
 *  - one that is not good has no address, no port and no size that could
 *    be used, and says why;
 *  - what is no offer says nothing;
 *  - a CTCP message asks for the command that it says;
 *  - an offer is taken for a file only when it is good, of the file's key and
 *    ending, within the largest size and between half and twice the size
 *    listed; and for a list only when it is good, of the question's key and
 *    at most 4 MiB.
 *
 * Seeds (tests/fuzz/corpus/fuzz-irc-dcc): names in quotation marks, with
 * spaces and with "_", port 0 with and without a token, an IPv6 address,
 * numbers past their range, a size of 0 and one that is missing, other CTCP
 * messages, and the offer of a list.
 */

#include <glib.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "import/axis-book-file.h"
#include "irc/axis-irc-line.h"
#include "modules/books/axis-books-irc-list.h"

int
LLVMFuzzerTestOneInput(const uint8_t *data, size_t size);

#define FAIL(why) do { fprintf(stderr, "fuzz-irc-dcc: %s\n", why); abort(); } while (0)

#define LISTED    "!ShelfBot Ann Example - The Saltmere Ledger.epub  ::INFO:: 1000KB"
#define QUESTION  "saltmereledgerexample"
#define MAX_BYTES (G_GINT64_CONSTANT(50) * 1024 * 1024)

static void
check_offer(const AxisIrcOffer *offer)
{
	const gchar *p;

	if (strlen(offer->name) >= AXIS_IRC_LINE_MAX_BYTES)
		FAIL("a name that is too long");
	for (p = offer->name; *p != '\0'; p++) {
		if (g_ascii_iscntrl(*p))
			FAIL("a name with a control character");
	}
	if ((axis_irc_offer_state_describe(offer->state) == NULL) != (offer->state == AXIS_IRC_OFFER_GOOD))
		FAIL("an offer that cannot be taken and says no reason, or the other way");
	if (offer->state != AXIS_IRC_OFFER_GOOD) {
		if (offer->address != 0 || offer->port != 0 || offer->size != 0)
			FAIL("something to use of an offer that cannot be taken");
		return;
	}
	if (offer->name[0] == '\0' || offer->port < AXIS_IRC_OFFER_MIN_PORT || offer->size < 1)
		FAIL("a good offer out of its ranges");
}

/* The same offer again, as a bot would write it with quotation marks. */
static void
check_again(const AxisIrcOffer *offer)
{
	g_autofree gchar *address = axis_irc_offer_dup_address(offer);
	g_autofree gchar *text = g_strdup_printf("\001DCC SEND \"%s\" %u %u %" G_GINT64_FORMAT "\001", offer->name,
		offer->address, offer->port, offer->size);
	AxisIrcOffer again;

	if (!g_hostname_is_ip_address(address))
		FAIL("an address that is none");
	/* (Two marks and a long name may be past the line's length.) */
	if (strlen(text) >= AXIS_IRC_LINE_MAX_BYTES)
		return;
	if (!axis_irc_offer_parse(text, &again) || again.state != offer->state || again.address != offer->address ||
	    again.port != offer->port || again.size != offer->size || strcmp(again.name, offer->name) != 0)
		FAIL("an offer written out again is another");
}

static void
check_taken(
	const AxisIrcOffer *offer,
	gint64              smallest,
	gint64              largest
){
	if (offer->state != AXIS_IRC_OFFER_GOOD)
		FAIL("an offer is taken that is not good");
	if (offer->size < smallest || offer->size > largest)
		FAIL("an offer is taken of a size that is not about the one listed");
}

int
LLVMFuzzerTestOneInput(const uint8_t *data, size_t size)
{
	g_autofree gchar *text = g_strndup((const gchar *)data, size);
	g_autoptr(AxisBooksIrcFile) listed = axis_books_irc_file_new(LISTED, strlen(LISTED));
	g_autofree gchar *key = NULL;
	AxisIrcOffer offer;
	AxisIrcCtcp ctcp;

	if (listed == NULL)
		FAIL("the listed line is not read");
	if (axis_irc_ctcp_parse(text, &ctcp)) {
		if (ctcp.command[0] == '\0' || strspn(ctcp.command, "ABCDEFGHIJKLMNOPQRSTUVWXYZ") != strlen(ctcp.command) ||
		    ctcp.text < text || ctcp.text + ctcp.length > text + strlen(text) - 1 ||
		    memchr(ctcp.text, '\001', ctcp.length) != NULL)
			FAIL("a CTCP message that is none");
		if (!axis_irc_ctcp_asks(text, ctcp.command))
			FAIL("a CTCP message that does not ask for what it says");
	} else if (ctcp.command[0] != '\0' || ctcp.length != 0) {
		FAIL("what is no CTCP message says something");
	}
	if (!axis_irc_offer_parse(text, &offer)) {
		if (offer.state == AXIS_IRC_OFFER_GOOD || offer.name[0] != '\0' || offer.port != 0 || offer.size != 0)
			FAIL("what is no offer says something");
		return 0;
	}
	check_offer(&offer);
	if (offer.state == AXIS_IRC_OFFER_GOOD)
		check_again(&offer);
	key = axis_books_irc_key(offer.name, -1);
	if (axis_books_irc_offer_of_file(&offer, listed, MAX_BYTES) == AXIS_BOOKS_IRC_OFFER_TAKE) {
		check_taken(&offer, 512000, 2048000);
		if (axis_book_file_format_of_name(offer.name, strlen(offer.name)) != AXIS_BOOK_FORMAT_EPUB ||
		    strcmp(key, "annexamplethesaltmereledgerepub") != 0)
			FAIL("the offer of another file is taken");
	}
	if (axis_books_irc_offer_of_list(&offer, QUESTION) == AXIS_BOOKS_IRC_OFFER_TAKE) {
		check_taken(&offer, 1, AXIS_BOOKS_IRC_LIST_MAX_BYTES);
		if (strstr(offer.name, "_results_for") == NULL || strstr(key, QUESTION) == NULL)
			FAIL("the offer of another list is taken");
	}
	return 0;
}
