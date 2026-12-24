/*
 * axis-books-irc-page.c - what a person sees of the IRC source: its card on
 * Book sources, its part of a book's manual search, and its notices
 * SPDX-License-Identifier: AGPL-3.0-or-later
 *
 * (add-books-module, stage 6b, task 11.40: the words are design.md's, section
 * 5b, "Pages and notices".)  The card says before the switch what everyone in
 * the channel sees, where the files come from, and that programs have been
 * banned there.  What strangers said (a topic, a bot's words, a certificate's
 * name) is shown only as text.  Nothing here connects to anything, and there is
 * no script: what follows a visit asks for itself again (htmx).
 */

#include "modules/books/axis-books-irc.h"

#include <string.h>

#include "modules/books/axis-books-irc-words.h"
#include "modules/books/axis-books-source-private.h"
#include "web/axis-web-auth-private.h"
#include "web/axis-web-browser-private.h"
#include "web/axis-web-place.h"
#include "web/axis-web-storage-private.h"

#define ADD axis_web_storage_add

struct _AxisBooksIrcCard
{
	AxisBooksIrc          *irc;
	AxisBooksIrcVisitInfo  visit;
	gboolean               queued;	/* a visit is on its way */
	gchar                 *down;	/* nullable: the outbound interface's problem */
	guint                  searches;	/* that wait */
	guint                  scheduled;	/* of them: the scheduler's */
	guint                  files;
	guint                  asked;	/* in hand: searches and files */
	gint64                 list_us;	/* the last list, 0 for none */
	guint                  n_lines;
	guint                  n_kept;
	gchar                 *failed;	/* nullable: how the last file that a bot did not give failed */
	gint64                 failed_us;
};

static gint64
number_at(
	AxisDbResult *row,
	guint         column
){
	gint64 value = 0;

	(void)axis_db_result_get_int64(row, 0, column, &value);
	return value;
}

void
axis_books_irc_card_free(AxisBooksIrcCard *card)
{
	if (card == NULL)
		return;
	axis_books_irc_free(card->irc);
	axis_books_irc_visit_info_clear(&card->visit);
	g_free(card->down);
	g_free(card->failed);
	g_free(card);
}

G_DEFINE_AUTOPTR_CLEANUP_FUNC(AxisBooksIrcCard, axis_books_irc_card_free)

gboolean
axis_books_irc_card_read(
	AxisBooks         *books,
	AxisBooksIrcCard **card_out,
	GError           **error
){
	g_autoptr(AxisBooksIrcCard) card = g_new0(AxisBooksIrcCard, 1);
	g_autoptr(AxisDbResult) row = NULL;
	g_autoptr(AxisDbResult) list = NULL;
	g_autoptr(AxisDbResult) file = NULL;

	*card_out = NULL;
	if (!axis_books_irc_load(books, &card->irc, error) ||
	    !axis_db_pool_exec(books->pool, "SELECT (SELECT count(*) FROM book_irc_search WHERE state = 'waiting'),"
	        " (SELECT count(*) FROM book_source_fetch f JOIN book_source s ON s.id = f.source_id AND s.kind = 'irc'"
	        "  WHERE f.state = 'queued' AND NOT EXISTS (SELECT 1 FROM book_irc_request r WHERE r.fetch_id = f.id"
	        "  AND r.state <> 'ended')),"
	        " (SELECT count(*) FROM book_irc_search WHERE state = 'asked') + (SELECT count(*) FROM book_irc_request"
	        "  WHERE state <> 'ended'),"
	        " (SELECT count(*) FROM job WHERE kind = '" AXIS_BOOKS_IRC_KIND "' AND state IN ('queued', 'running')),"
	        " (SELECT count(*) FROM book_irc_search WHERE state = 'waiting' AND NOT person)", 0, NULL, &row, error) ||
	    !axis_db_pool_exec(books->pool, "SELECT (extract(epoch FROM ended_at) * 1000000)::bigint, n_lines, n_kept"
	        " FROM book_irc_search WHERE state = 'listed' AND tries > 0 ORDER BY ended_at DESC LIMIT 1", 0, NULL, &list, error) ||
	    /* (A bot's fault only: not one that Axis gave up itself.) */
	    !axis_db_pool_exec(books->pool, "SELECT (extract(epoch FROM ended_at) * 1000000)::bigint, message FROM book_irc_request"
	        " WHERE outcome IN ('bad_file', 'silent', 'not_given', 'bad_offer', 'broke') AND message IS NOT NULL"
	        " ORDER BY ended_at DESC LIMIT 1", 0, NULL, &file, error))
		return FALSE;
	axis_books_irc_visit_info(books, &card->visit);
	card->down = axis_books_source_interface_problem();
	card->searches = (guint)number_at(row, 0);
	card->files = (guint)number_at(row, 1);
	card->asked = (guint)number_at(row, 2);
	card->queued = number_at(row, 3) > 0;
	card->scheduled = (guint)number_at(row, 4);
	if (axis_db_result_get_n_rows(list) > 0) {
		card->list_us = number_at(list, 0);
		card->n_lines = (guint)number_at(list, 1);
		card->n_kept = (guint)number_at(list, 2);
	}
	if (axis_db_result_get_n_rows(file) > 0) {
		card->failed_us = number_at(file, 0);
		card->failed = g_strdup(axis_db_result_get_text(file, 0, 1));
	}
	*card_out = g_steal_pointer(&card);
	return TRUE;
}

/* ── Pieces ─────────────────────────────────────────────────────── */

static HtmxNode *
span_text(const gchar *text)
{
	HtmxSpan *span = htmx_span_new();

	htmx_node_set_text_content(HTMX_NODE(span), text);
	return HTMX_NODE(span);
}

/* A link to another site, which learns nothing of where it was followed. */
static HtmxNode *
link_out(
	const gchar *href,
	const gchar *text
){
	HtmxA *link = htmx_a_new_with_href(href);

	htmx_node_set_text_content(HTMX_NODE(link), text);
	htmx_a_set_target(link, "_blank");
	htmx_a_set_rel(link, "noreferrer noopener");
	return HTMX_NODE(link);
}

static HtmxNode *
new_form(
	HtmxRequest *request,
	const gchar *what
){
	g_autofree gchar *action = g_strconcat(AXIS_BOOKS_IRC_PATH "/", what, NULL);
	HtmxNode *form = axis_web_auth_post_form(request, action);

	htmx_element_add_class(HTMX_ELEMENT(form), "form");
	return form;
}

/* What the person saw: with another network, channel or search bot meanwhile,
 * or settings that somebody else saved, what they save is not for what they
 * looked at. */
static void
add_revision(
	HtmxNode           *form,
	const AxisBooksIrc *irc
){
	g_autofree gchar *revision = g_strdup_printf("%d", irc->source->revision);
	g_autofree gchar *saves = g_strdup_printf("%d", irc->saves);

	ADD(form, axis_web_auth_hidden("revision", revision));
	ADD(form, axis_web_auth_hidden("saves", saves));
}

/* "Axis was removed ..." as "axis was removed ...", after a colon. */
static gchar *
as_clause(const gchar *text)
{
	gchar *clause = g_strdup(text);

	if (clause[0] != '\0' && !g_str_has_prefix(clause, "Axis") && !g_str_has_prefix(clause, "IRC"))
		clause[0] = g_ascii_tolower(clause[0]);
	return clause;
}

/* ── The state ──────────────────────────────────────────────────── */

static gboolean
rests_for(
	const AxisBooksIrc *irc,
	const gchar        *reason
){
	return g_strcmp0(irc->source->rest_reason, reason) == 0;
}

/* "Axis connects to the network at 14:05:42 UTC." */
static gchar *
connects_text(gint64 at_us)
{
	g_autoptr(GDateTime) at = g_date_time_new_from_unix_utc((at_us + G_USEC_PER_SEC - 1) / G_USEC_PER_SEC);
	g_autofree gchar *when = at != NULL ? g_date_time_format(at, "%H:%M:%S UTC") : g_strdup("in a minute");

	return g_strdup_printf("Axis connects to the network at %s. It connects once a minute at most.", when);
}

/* What waits, and for what: the next visit, or the next day. */
static gchar *
waits_text(const AxisBooksIrcCard *card)
{
	const AxisBooksSource *source = card->irc->source;
	guint scheduled = axis_books_irc_scheduled_day(source);
	g_autofree gchar *searches = g_strdup_printf("%u %s", card->searches, card->searches == 1 ? "search" : "searches");
	g_autofree gchar *files = g_strdup_printf("%u %s", card->files, card->files == 1 ? "file" : "files");
	g_autofree gchar *own = g_strdup_printf("%u %s", card->scheduled, card->scheduled == 1 ? "search" : "searches");
	const gchar *wait = card->scheduled == 1 ? "waits" : "wait";

	if (card->searches > 0 && source->searches_today >= source->searches_day)
		return g_strdup_printf("Not in the channel. %s and %s wait. The searches of today are used up, and go on from 00:00 UTC.",
			searches, files);
	if (card->scheduled > 0 && scheduled == 0)
		return g_strdup_printf("Not in the channel. %s and %s wait. Axis makes no search by itself with 1 search a day, since half "
			"of them are for people: %s of its own %s until you set more.", searches, files, own, wait);
	if (card->scheduled > 0 && source->searches_today >= scheduled)
		return g_strdup_printf("Not in the channel. %s and %s wait. Half of the day's searches are used, and the others are for "
			"people: %s that Axis makes by itself %s until 00:00 UTC.", searches, files, own, wait);
	return g_strdup_printf("Not in the channel. %s and %s wait for the next visit.", searches, files);
}

/* Where the source stands, in one line. */
static gchar *
state_text(const AxisBooksIrcCard *card)
{
	const AxisBooksIrc *irc = card->irc;
	const AxisBooksSource *source = irc->source;
	const gchar *said = source->refusal != NULL ? source->refusal : "The source rests.";
	g_autofree gchar *until = source->rest_until_us > 0 ? axis_books_source_when_text(source->rest_until_us) : NULL;

	if (card->visit.running && card->visit.joined_us > 0) {
		g_autofree gchar *since = axis_books_source_when_text(card->visit.joined_us);

		return g_strdup_printf("In the channel since %s, as %s. %u %s in hand.", since, card->visit.nick, card->asked,
			card->asked == 1 ? "request is" : "requests are");
	}
	if (card->visit.running)
		return card->visit.connects_us > 0 ? connects_text(card->visit.connects_us) : g_strdup("Axis is connecting to the network.");
	if (rests_for(irc, "certificate"))
		return g_strdup(said);
	if (rests_for(irc, "refused"))
		return g_strdup_printf("%s Nothing is sent until you act. Ask the channel's operators before you try again. Only Try the "
			"connection ends this stop: another network, channel or nickname does not.", said);
	if (card->down != NULL)
		return g_strdup_printf("%c%s. Nothing is sent.", g_ascii_toupper(card->down[0]), card->down + 1);
	/* (Not of a source that Axis was in the channel of since.) */
	if (source->rest_reason != NULL && irc->failures > 0 && irc->failing_us > 0 && irc->joined_us < irc->failing_us) {
		g_autofree gchar *since = axis_books_source_when_text(irc->failing_us);
		g_autofree gchar *clause = as_clause(said);

		return g_strdup_printf("Not reached since %s: %s Axis tries again at %s.", since, clause, until);
	}
	if (source->rest_reason != NULL)
		return g_strdup_printf("%s Axis asks nothing until %s.", said, until);
	if (card->queued && axis_books_irc_connects_at(irc) > 0)
		return connects_text(axis_books_irc_connects_at(irc));
	if (card->searches + card->files > 0)
		return waits_text(card);
	if (irc->joined_us > 0) {
		g_autofree gchar *last = axis_books_source_when_text(irc->joined_us);

		return g_strdup_printf("Not in the channel: nothing waits. Last there on %s.", last);
	}
	return g_strdup("Not in the channel: nothing waits.");
}

/* A server that nobody knows, with the button that trusts it. */
static void
add_unknown(
	HtmxNode                      *block,
	HtmxRequest                   *request,
	const AxisBooksIrcCertificate *unknown
){
	HtmxNode *facts = axis_web_browser_facts_new();
	HtmxNode *form = new_form(request, "trust");

	axis_web_browser_fact(facts, "Its address", unknown->address);
	axis_web_browser_fact(facts, "Its certificate names", unknown->subject != NULL ? unknown->subject : "Nobody");
	if (unknown->ends_us != 0) {
		g_autofree gchar *when = axis_books_source_when_text(unknown->ends_us);
		g_autofree gchar *text = unknown->ends_us < g_get_real_time() ? g_strdup_printf("Ended on %s", when) : g_strdup(when);

		axis_web_browser_fact(facts, "The certificate ends", text);
	}
	axis_web_browser_fact(facts, "SHA-256", unknown->sha256);
	ADD(block, facts);
	ADD(form, axis_web_storage_text("help", "The servers of this network may sign their own certificates, so that nobody else "
		"vouches for them. Axis cannot tell whether this one is genuine: somebody between Axis and the network could be answering "
		"in its place. If you trust it, Axis connects to a server that has exactly this certificate, and stops if it ever meets "
		"another."));
	/* (The one that was seen: one that is met since is not trusted by this.) */
	ADD(form, axis_web_auth_hidden("sha256", unknown->sha256));
	ADD(form, axis_web_auth_button("Trust this server", NULL));
	ADD(block, form);
}

/* The part of the card that follows a visit: it asks for itself while one runs
 * or is on its way. */
static HtmxNode *
state_node(
	HtmxRequest            *request,
	const AxisBooksIrcCard *card
){
	const AxisBooksIrc *irc = card->irc;
	HtmxDiv *block = htmx_div_new();
	g_autofree gchar *text = NULL;

	htmx_element_set_id(HTMX_ELEMENT(block), "irc-state");
	if (!irc->source->enabled) {
		ADD(block, axis_web_storage_text(NULL, "Off: Axis holds no connection and asks nothing."));
		if (irc->nickname == NULL)
			ADD(block, axis_web_browser_warning("Choose a nickname first."));
		return HTMX_NODE(block);
	}
	if (card->visit.running || card->queued) {
		htmx_element_set_attribute(HTMX_ELEMENT(block), "hx-get", AXIS_BOOKS_IRC_PATH "/state");
		htmx_element_set_attribute(HTMX_ELEMENT(block), "hx-trigger", "every 5s");
		htmx_element_set_attribute(HTMX_ELEMENT(block), "hx-swap", "outerHTML");
	}
	{
		g_autofree gchar *when = axis_books_source_when_text(irc->source->enabled_us);
		g_autofree gchar *who = g_strdup_printf("Switched on by %s, %s.", irc->source->enabled_by != NULL ?
			irc->source->enabled_by : "an administrator", when);

		ADD(block, axis_web_storage_text(NULL, who));
	}
	text = state_text(card);
	ADD(block, irc->source->rest_reason != NULL || (card->down != NULL && !card->visit.running) ?
		axis_web_browser_warning(text) : axis_web_storage_text(NULL, text));
	if (rests_for(irc, "certificate") && irc->unknown != NULL)
		add_unknown(HTMX_NODE(block), request, irc->unknown);
	/* The nickname belongs to someone else there. */
	if (irc->source->rest_reason == NULL && irc->source->refusal != NULL && g_str_has_prefix(irc->source->refusal, "The network gave"))
		ADD(block, axis_web_browser_warning(irc->source->refusal));
	if (irc->offered_by != NULL) {
		g_autofree gchar *offered = g_strdup_printf("%s offered a list for the last question, and Axis did not take it. If it is the "
			"channel's second list bot, enter it as List bot.", irc->offered_by);

		ADD(block, axis_web_browser_warning(offered));
	}
	return HTMX_NODE(block);
}

/* ── What is set ────────────────────────────────────────────────── */

static HtmxNode *
number_field(
	const gchar *id,
	const gchar *label,
	const gchar *name,
	gint64       value,
	guint        most,
	const gchar *more
){
	g_autofree gchar *text = g_strdup_printf("%" G_GINT64_FORMAT, value);
	g_autofree gchar *max = g_strdup_printf("%u", most);
	g_autofree gchar *help = g_strdup_printf("1 to %u. A day begins at 00:00 UTC.%s", most, more);
	HtmxDiv *field = htmx_div_new();
	HtmxLabel *title = htmx_label_new_for(id);
	HtmxInput *input = htmx_input_new(HTMX_INPUT_NUMBER);

	htmx_element_add_class(HTMX_ELEMENT(field), "field");
	htmx_node_set_text_content(HTMX_NODE(title), label);
	htmx_element_set_id(HTMX_ELEMENT(input), id);
	htmx_input_set_name(input, name);
	htmx_input_set_value(input, text);
	htmx_element_set_attribute(HTMX_ELEMENT(input), "min", "1");
	htmx_element_set_attribute(HTMX_ELEMENT(input), "max", max);
	htmx_element_set_attribute(HTMX_ELEMENT(input), "required", "required");
	ADD(field, title);
	ADD(field, input);
	ADD(field, axis_web_storage_text("help", help));
	return HTMX_NODE(field);
}

static void
add_settings(
	HtmxNode                    *card,
	HtmxRequest                 *request,
	const AxisBooksIrc          *irc,
	const AxisBooksIrcSettings  *typed
){
	HtmxNode *form = new_form(request, "settings");

	add_revision(form, irc);
	ADD(form, axis_web_storage_text_field("irc-nickname", "Nickname", "nickname", typed != NULL ? typed->nickname : irc->nickname,
		"", "The name others in the channel see. Choose one that you use nowhere else, and not your real name. Axis keeps it: the "
		"operators dislike names that a program makes up. 3 to 24 letters, digits, \"-\" and \"_\"."));
	ADD(form, axis_web_storage_text_field("irc-network", "Network", "network", typed != NULL ? typed->network : irc->network_set ?
		irc->network : NULL, AXIS_BOOKS_IRC_NETWORK, "The host of the network, and its port for TLS. Empty for the one shown."));
	ADD(form, axis_web_storage_text_field("irc-channel", "Channel", "channel", typed != NULL ? typed->channel : irc->channel_set ?
		irc->channel : NULL, AXIS_BOOKS_IRC_CHANNEL, "Empty for the one shown."));
	ADD(form, axis_web_storage_text_field("irc-search-bot", "Search bot", "search_bot", typed != NULL ? typed->search_bot :
		irc->search_bot_set ? irc->search_bot : NULL, AXIS_BOOKS_IRC_SEARCH_BOT, "The nickname that answers a search in the "
		"channel. Empty for the one shown. Another network, channel or search bot forgets the lists that Axis has kept."));
	ADD(form, axis_web_storage_text_field("irc-list-bot", "List bot", "list_bot", typed != NULL ? typed->list_bot : irc->list_bot,
		"", "A second nickname whose list Axis takes. Leave it empty unless this row says that a nickname offered a list."));
	ADD(form, number_field("irc-searches", "Searches a day", "searches_day", typed != NULL ? typed->searches_day :
		(gint64)irc->source->searches_day, AXIS_BOOKS_IRC_SEARCHES_DAY, " The searches that Axis makes by itself use half of them "
		"at most, rounded down: with 1, it makes none."));
	ADD(form, number_field("irc-files", "Files a day", "files_day", typed != NULL ? typed->files_day :
		(gint64)irc->source->fetches_day, AXIS_BOOKS_IRC_FILES_DAY, ""));
	ADD(form, axis_web_auth_button("Save the settings", irc->nickname == NULL ? "button-primary" : NULL));
	ADD(card, form);
}

/* The servers that an administrator has trusted, each with a way to remove
 * it. */
static void
add_trusted(
	HtmxNode           *card,
	HtmxRequest        *request,
	const AxisBooksIrc *irc
){
	HtmxHeading *heading = htmx_h3_new();
	guint i;

	htmx_node_set_text_content(HTMX_NODE(heading), "Trusted servers");
	ADD(card, heading);
	ADD(card, axis_web_storage_text("help", irc->trusted->len == 0 ? "None. Axis connects to a server whose certificate verifies in "
		"the usual way, and asks you about any other before it sends it anything." : "Axis connects to a server whose certificate "
		"verifies in the usual way, or is one of these. It asks you about any other before it sends it anything. Another network "
		"forgets them all."));
	for (i = 0; i < irc->trusted->len; i++) {
		const AxisBooksIrcCertificate *one = g_ptr_array_index(irc->trusted, i);
		HtmxNode *form = new_form(request, "untrust");
		g_autofree gchar *when = axis_books_source_when_text(one->trusted_us);
		g_autofree gchar *ends = one->ends_us != 0 ? axis_books_source_when_text(one->ends_us) : NULL;
		g_autofree gchar *text = g_strdup_printf("%s, %s, trusted by %s on %s.%s%s%s SHA-256: %s", one->address, one->subject !=
			NULL ? one->subject : "no name", one->trusted_by, when, ends != NULL ? (one->ends_us < g_get_real_time() ?
			" Its certificate ended on " : " Its certificate ends on ") : "", ends != NULL ? ends : "", ends != NULL ? "." : "",
			one->sha256);
		g_autofree gchar *id = g_strdup_printf("%" G_GINT64_FORMAT, one->id);
		g_autofree gchar *aria = g_strdup_printf("Remove the server %s", one->address);
		/* Drawn as what deletes. */
		HtmxNode *button = axis_web_auth_button("Remove", "button-small button-danger");

		ADD(form, axis_web_storage_text(NULL, text));
		ADD(form, axis_web_auth_hidden("certificate", id));
		htmx_element_set_attribute(HTMX_ELEMENT(button), "aria-label", aria);
		ADD(form, button);
		ADD(form, axis_web_storage_text("help", "Axis asks you again when it meets this server."));
		ADD(card, form);
	}
}

static void
add_switch(
	HtmxNode           *card,
	HtmxRequest        *request,
	const AxisBooksIrc *irc
){
	HtmxNode *form;

	if (irc->source->enabled) {
		/* (The stop that this card shows: one that came after it is not ended.) */
		g_autofree gchar *stop = g_strdup_printf("%" G_GINT64_FORMAT, axis_books_irc_stopped_at(irc));

		form = new_form(request, "try");
		ADD(form, axis_web_auth_hidden("stop", stop));
		ADD(form, axis_web_storage_text("help", "Axis connects, joins the channel, reads its topic and leaves. It sends no message to "
			"the channel. This ends a rest, and a stop that waits for you."));
		ADD(form, axis_web_auth_button("Try the connection", NULL));
		ADD(card, form);
		form = new_form(request, "off");
		ADD(form, axis_web_storage_text("help", "Axis leaves the channel. A file that is on its way is given up: its download fails, "
			"its book is searched for again, and the release goes on no blocklist."));
		/* It can be switched on again: outlined, as every switch is. */
		ADD(form, axis_web_auth_button("Switch IRC off", NULL));
		ADD(card, form);
		return;
	}
	if (irc->nickname == NULL)
		return;
	form = new_form(request, "on");
	add_revision(form, irc);
	ADD(form, axis_web_storage_text("help", "Once it is on, Axis asks in the channel for a book that your other sources do not have, "
		"and for each book that you search for by hand."));
	ADD(form, axis_web_auth_button("Switch IRC on", "button-primary"));
	ADD(card, form);
}

/* What is known of the channel, and how much was asked of it. */
static HtmxNode *
facts_of(const AxisBooksIrcCard *card)
{
	const AxisBooksIrc *irc = card->irc;
	HtmxNode *facts = axis_web_browser_facts_new();
	g_autofree gchar *today = g_strdup_printf("%u of %u searches and %u of %u files today", irc->source->searches_today,
		irc->source->searches_day, irc->source->fetches_today, irc->source->fetches_day);

	axis_web_browser_fact(facts, "Network", irc->network);
	axis_web_browser_fact(facts, "Channel", irc->channel);
	axis_web_browser_fact(facts, "Use", today);
	if (irc->topic != NULL) {
		g_autofree gchar *when = axis_books_source_when_text(irc->joined_us);
		g_autofree gchar *topic = g_strdup_printf("%s (read on %s)", irc->topic, when);

		axis_web_browser_fact(facts, "The channel's topic, with its rules", topic);
	} else {
		axis_web_browser_fact(facts, "The channel's topic, with its rules", "Not read yet");
	}
	if (irc->said != NULL) {
		g_autofree gchar *when = axis_books_source_when_text(irc->said_us);
		g_autofree gchar *said = g_strdup_printf("%s: \"%s\" (%s)", irc->said_by != NULL ? irc->said_by : "The network", irc->said,
			when);

		axis_web_browser_fact(facts, "The last words to Axis", said);
	}
	if (card->list_us > 0) {
		g_autofree gchar *when = axis_books_source_when_text(card->list_us);
		g_autofree gchar *list = g_strdup_printf("%u %s, %u kept (%s)", card->n_lines, card->n_lines == 1 ? "line" : "lines",
			card->n_kept, when);

		axis_web_browser_fact(facts, "The last list", list);
	}
	if (card->failed != NULL) {
		g_autofree gchar *when = axis_books_source_when_text(card->failed_us);
		g_autofree gchar *failed = g_strdup_printf("%s (%s)", card->failed, when);

		axis_web_browser_fact(facts, "The last file that a bot did not give", failed);
	}
	return facts;
}

HtmxNode *
axis_books_irc_card_node(
	HtmxRequest                 *request,
	const AxisBooksIrcCard      *card,
	const AxisBooksIrcSettings  *typed
){
	const AxisBooksIrc *irc = card->irc;
	HtmxNode *node = axis_web_storage_card("IRC");
	gboolean stopped = irc->source->rest_reason != NULL || card->down != NULL;
	HtmxP *rules = htmx_p_new();
	HtmxP *guide = htmx_p_new();

	htmx_element_set_id(HTMX_ELEMENT(node), AXIS_BOOKS_IRC_PLACE);
	ADD(node, !irc->source->enabled ? axis_web_browser_badge("Off", NULL) : stopped ?
		axis_web_browser_badge("On, and not asked now", "badge-warn") : axis_web_browser_badge("On", "badge-succeeded"));
	ADD(node, axis_web_storage_text(NULL, "Axis joins a channel of an IRC network, asks its search bot for a book, and takes the "
		"file from a member's bot that has it."));
	/* What a person must know before the switch. */
	ADD(node, axis_web_storage_text(NULL, "Everyone in the channel can see the nickname and each title that Axis asks for. Others in "
		"the channel may see your internet address, or a part of it. The bot that gives a file always sees it. The files come from "
		"strangers, unencrypted. Axis checks each one before it keeps it."));
	/* (Of another network nothing is known here.) */
	ADD(rules, span_text(irc->network_set ? "Axis does not know the rules of this network, which may forbid programs: read them before "
		"you switch IRC on. The channel's operators set its rules, name them in its topic, and can ban a program that searches too "
		"much. Whether you may use the channel, and what you may take from it, is yours to answer for." : "The network's rules "
		"tolerate programs that do not abuse it, and do not support them. The channel's operators set its rules, name them in its "
		"topic, and have banned programs that searched too much. Whether you may use the channel, and what you may take from it, is "
		"yours to answer for. "));
	if (!irc->network_set)
		ADD(rules, link_out(AXIS_BOOKS_IRC_RULES_URL, "The network's rules"));
	ADD(node, rules);
	ADD(node, state_node(request, card));
	ADD(node, facts_of(card));
	add_settings(node, request, irc, typed);
	add_switch(node, request, irc);
	add_trusted(node, request, irc);
	htmx_element_add_class(HTMX_ELEMENT(guide), "help");
	ADD(guide, span_text("How to use it, and what to do when it stops: the guide "));
	ADD(guide, link_out(AXIS_WEB_BOOKS_IRC_GUIDE_URL, AXIS_WEB_BOOKS_IRC_GUIDE_NAME));
	ADD(guide, span_text("."));
	ADD(node, guide);
	return node;
}

/* ── The manual search ──────────────────────────────────────────── */

void
axis_books_irc_look_free(AxisBooksIrcLook *look)
{
	if (look == NULL)
		return;
	axis_books_irc_part_clear(&look->part);
	g_free(look);
}

gboolean
axis_books_irc_look_read(
	AxisBooks         *books,
	gint64             book_id,
	AxisBooksIrcLook **look_out,
	GError           **error
){
	AxisBooksIrcLook *look = g_new0(AxisBooksIrcLook, 1);
	g_autoptr(AxisDbResult) row = NULL;
	g_autofree gchar *id = g_strdup_printf("%" G_GINT64_FORMAT, book_id);
	const gchar *params[1] = { id };

	*look_out = NULL;
	/* (The part first: a search that it has asked for since is then seen as
	 * running, and never missed.) */
	if (!axis_books_irc_part(books, book_id, &look->part, error) ||
	    !axis_db_pool_exec(books->pool, "SELECT coalesce((SELECT max(id) FROM book_search WHERE book_id = $1::bigint AND cause ="
	        " 'list' AND finished_at IS NOT NULL), 0), EXISTS (SELECT 1 FROM job WHERE dedupe_key = '" AXIS_BOOKS_SEARCH_KEY_PREFIX
	        "' || $1::bigint::text || ':list' AND state IN ('queued', 'running'))", 1, params, &row, error)) {
		axis_books_irc_look_free(look);
		return FALSE;
	}
	look->list_id = number_at(row, 0);
	axis_db_result_get_boolean(row, 0, 1, &look->running);
	*look_out = look;
	return TRUE;
}

/* What the part says. */
static gchar *
look_text(const AxisBooksIrcPart *part)
{
	g_autofree gchar *when = NULL;

	if (part->asked_us > 0) {
		when = axis_books_source_when_text(part->asked_us);
		return g_strdup_printf("IRC: asked at %s. Its files join this list when the answer comes; you can also reload the page.",
			when);
	}
	if (part->waiting)
		return g_strdup("IRC: waiting for its turn. Axis writes in the channel once a minute at most.");
	if (part->answered_us > 0) {
		g_autofree gchar *again = part->why != NULL ? g_strdup_printf(" It is not asked again. %s", part->why) : g_strdup("");

		when = axis_books_source_when_text(part->answered_us);
		if (part->files == 0 && part->listed)
			return g_strdup_printf("IRC: the search bot sent a list on %s, and it has no file that Axis can use.%s", when, again);
		if (part->files == 0)
			return g_strdup_printf("IRC: the search bot found nothing on %s.%s", when, again);
		return g_strdup_printf("IRC: %u %s, from the answer of %s.%s", part->files, part->files == 1 ? "file" : "files", when,
			again);
	}
	if (part->why != NULL)
		return g_strdup_printf("IRC: not asked. %s", part->why);
	return g_strdup("IRC: not asked yet. A manual search asks the channel too.");
}

/* How the page is sorted and filtered, so that a list that is drawn anew stays
 * so: "&sort=...", or "". */
static gchar *
order_of(HtmxRequest *request)
{
	static const gchar *const names[] = { "sort", "dir", "indexer", "protocol" };
	GString *out = g_string_new(NULL);
	guint i;

	for (i = 0; i < G_N_ELEMENTS(names); i++) {
		const gchar *value = htmx_request_get_query_param(request, names[i]);
		g_autofree gchar *escaped = value != NULL && value[0] != '\0' && strlen(value) <= 400 && g_utf8_validate(value, -1, NULL) ?
			g_uri_escape_string(value, NULL, FALSE) : NULL;

		if (escaped != NULL)
			g_string_append_printf(out, "&%s=%s", names[i], escaped);
	}
	return g_string_free(out, FALSE);
}

HtmxNode *
axis_books_irc_look_node(
	HtmxRequest             *request,
	gint64                   book_id,
	const AxisBooksIrcLook  *look,
	gint64                   seen
){
	const AxisBooksIrcPart *part = &look->part;
	gboolean follows = part->waiting || part->asked_us > 0 || part->arriving || look->running;
	g_autofree gchar *text = NULL;
	g_autofree gchar *order = NULL;
	HtmxDiv *block;

	if (!part->on)
		return NULL;
	block = htmx_div_new();
	htmx_element_set_id(HTMX_ELEMENT(block), "irc-part");
	order = order_of(request);
	text = look_text(part);
	ADD(block, axis_web_storage_text(NULL, text));
	if (follows) {
		g_autofree gchar *here = g_strdup_printf("/books/%" G_GINT64_FORMAT "/irc?seen=%" G_GINT64_FORMAT "%s", book_id, seen,
			order);

		htmx_element_set_attribute(HTMX_ELEMENT(block), "hx-get", here);
		htmx_element_set_attribute(HTMX_ELEMENT(block), "hx-trigger", "every 5s");
		htmx_element_set_attribute(HTMX_ELEMENT(block), "hx-swap", "outerHTML");
	} else if (look->list_id > seen) {
		/* The search with the answer has ended: the list is drawn anew, once. */
		g_autofree gchar *list = g_strdup_printf("/books/%" G_GINT64_FORMAT "/manual?level=book%s&part=results", book_id, order);
		HtmxDiv *anew = htmx_div_new();

		htmx_element_set_attribute(HTMX_ELEMENT(anew), "hx-get", list);
		htmx_element_set_attribute(HTMX_ELEMENT(anew), "hx-trigger", "load");
		htmx_element_set_attribute(HTMX_ELEMENT(anew), "hx-target", "#manual-results");
		htmx_element_set_attribute(HTMX_ELEMENT(anew), "hx-swap", "outerHTML");
		ADD(block, HTMX_NODE(anew));
	}
	if (part->again && !follows && axis_web_request_is_admin(request)) {
		g_autofree gchar *action = g_strdup_printf("/books/%" G_GINT64_FORMAT "/irc", book_id);
		HtmxNode *form = axis_web_auth_post_form(request, action);

		ADD(form, axis_web_auth_button("Ask the channel again", "button-small"));
		ADD(block, form);
	}
	return HTMX_NODE(block);
}

gboolean
axis_books_irc_where(
	AxisBooks        *books,
	const GPtrArray  *candidates,
	GPtrArray       **where,
	GError          **error
){
	g_autoptr(GString) ids = g_string_new("{");
	g_autoptr(GHashTable) bots = g_hash_table_new_full(g_int64_hash, g_int64_equal, g_free, g_free);
	g_autoptr(AxisDbResult) rows = NULL;
	const gchar *params[1];
	guint i;

	*where = NULL;
	for (i = 0; candidates != NULL && i < candidates->len; i++) {
		const AxisAcquireCandidate *c = g_ptr_array_index(candidates, i);

		if (c->protocol == AXIS_DOWNLOAD_DIRECT && c->release_id > 0)
			g_string_append_printf(ids, "%s%" G_GINT64_FORMAT, ids->len > 1 ? "," : "", c->release_id);
	}
	if (ids->len == 1)
		return TRUE;
	g_string_append_c(ids, '}');
	params[0] = ids->str;
	if (!axis_db_pool_exec(books->pool, "SELECT r.id, s.name, (SELECT count(*) FROM jsonb_object_keys(r.fields) k WHERE k LIKE"
	        " 'line%') FROM book_source_release r JOIN book_source s ON s.id = r.source_id AND s.kind = 'irc'"
	        " WHERE r.id = ANY ($1::bigint[])", 1, params, &rows, error))
		return FALSE;
	if (axis_db_result_get_n_rows(rows) == 0)
		return TRUE;
	for (i = 0; i < axis_db_result_get_n_rows(rows); i++) {
		gint64 *id = g_new0(gint64, 1);
		gint64 n = 0;

		(void)axis_db_result_get_int64(rows, i, 0, id);
		(void)axis_db_result_get_int64(rows, i, 2, &n);
		g_hash_table_replace(bots, id, g_strdup_printf("%s, %" G_GINT64_FORMAT " %s", axis_db_result_get_text(rows, i, 1), n,
			n == 1 ? "bot" : "bots"));
	}
	*where = g_ptr_array_new_with_free_func(g_free);
	for (i = 0; i < candidates->len; i++) {
		const AxisAcquireCandidate *c = g_ptr_array_index(candidates, i);

		g_ptr_array_add(*where, c->protocol == AXIS_DOWNLOAD_DIRECT ? g_strdup(g_hash_table_lookup(bots, &c->release_id)) : NULL);
	}
	return TRUE;
}

/* ── The routes ─────────────────────────────────────────────────── */

typedef struct
{
	gint64            book_id;	/* 0: the card's state */
	gint64            seen;
	gboolean          ask;
	AxisBooksIrcCard *card;
	AxisBooksIrcLook *look;
	AxisBooksIrcAsked asked;
	GError           *error;
} Work;

static void
work_free(gpointer data)
{
	Work *work = data;

	axis_books_irc_card_free(work->card);
	axis_books_irc_look_free(work->look);
	g_clear_error(&work->error);
	g_free(work);
}

static void
run(
	AxisBooks *self,
	gpointer   data
){
	Work *work = data;

	if (work->book_id == 0)
		(void)axis_books_irc_card_read(self, &work->card, &work->error);
	else if (work->ask)
		(void)axis_books_irc_ask(self, work->book_id, TRUE, TRUE, TRUE, &work->asked, NULL, &work->error);
	else
		(void)axis_books_irc_look_read(self, work->book_id, &work->look, &work->error);
}

static HtmxResponse *
done(
	AxisBooks   *self,
	HtmxRequest *request,
	gpointer     data
){
	Work *work = data;
	g_autoptr(HtmxNode) node = NULL;
	g_autofree gchar *markup = NULL;
	HtmxResponse *response;

	(void)self;
	if (work->error != NULL)
		return axis_web_internal_error(request, work->error);
	if (work->ask) {
		g_autofree gchar *page = g_strdup_printf("/books/%" G_GINT64_FORMAT "/manual?level=book", work->book_id);

		axis_web_storage_audit(request, "book %" G_GINT64_FORMAT ": the IRC channel asked again", work->book_id);
		return axis_web_place_redirect(request, page, NULL, "irc-part");
	}
	node = work->card != NULL ? state_node(request, work->card) : axis_books_irc_look_node(request, work->book_id, work->look,
		work->seen);
	markup = node != NULL ? htmx_element_render(HTMX_ELEMENT(node)) : g_strdup("");
	response = htmx_response_new();
	htmx_response_set_content(response, markup);
	htmx_response_set_content_type(response, "text/html; charset=utf-8");
	return response;
}

static gint64
number_of(const gchar *text)
{
	guint64 value = 0;

	if (text == NULL || text[0] == '\0' || strlen(text) > 18 ||
	    !g_ascii_string_to_unsigned(text, 10, 0, G_MAXINT64, &value, NULL))
		return 0;
	return (gint64)value;
}

static HtmxResponse *
handle_state(HtmxRequest *request, GHashTable *params, gpointer user_data)
{
	(void)params;
	return axis_books_web_dispatch(user_data, request, run, done, g_new0(Work, 1), work_free);
}

static HtmxResponse *
start_look(
	HtmxRequest *request,
	GHashTable  *params,
	gpointer     user_data,
	gboolean     ask
){
	gint64 id = number_of(params != NULL ? g_hash_table_lookup(params, "id") : NULL);
	Work *work;

	if (id <= 0)
		return axis_web_error_respond_link(request, 404, "Not found", "There is no such book.", "/books", "Open Books");
	work = g_new0(Work, 1);
	work->book_id = id;
	work->ask = ask;
	work->seen = number_of(htmx_request_get_query_param(request, "seen"));
	return axis_books_web_dispatch(user_data, request, run, done, work, work_free);
}

static HtmxResponse *
handle_look(HtmxRequest *request, GHashTable *params, gpointer user_data)
{
	return start_look(request, params, user_data, FALSE);
}

static HtmxResponse *
handle_ask(HtmxRequest *request, GHashTable *params, gpointer user_data)
{
	return start_look(request, params, user_data, TRUE);
}

void
axis_books_irc_register(
	AxisBooks *self,
	AxisWeb   *web
){
	axis_web_route_full(web, HTMX_METHOD_GET, AXIS_BOOKS_IRC_PATH "/state", AXIS_WEB_ROUTE_ADMIN, handle_state, self);
	axis_web_route_full(web, HTMX_METHOD_GET, "/books/:id/irc", AXIS_WEB_ROUTE_DEFAULT, handle_look, self);
	axis_web_route_full(web, HTMX_METHOD_POST, "/books/:id/irc", AXIS_WEB_ROUTE_ADMIN, handle_ask, self);
}

/* ── The notices ────────────────────────────────────────────────── */

gboolean
axis_books_irc_attention(
	AxisBooks                   *self,
	const AxisAttentionReading  *reading,
	GPtrArray                   *items,
	GError                     **error
){
	g_autoptr(AxisDbResult) row = NULL;
	const gchar *reason;
	const gchar *refusal;
	g_autofree gchar *plain = NULL;
	g_autofree gchar *tail = NULL;
	AxisAttentionItem *item;
	gboolean stopped;
	gint64 waiting;
	gint64 since;

	/* One statement: the source while it is on, why it rests, since when it is
	 * not reached (none, when Axis was in the channel since), and how many
	 * books wait for it. */
	if (!axis_db_pool_query_bounded(self->pool, "SELECT s.rest_reason, s.refusal, coalesce((extract(epoch FROM s.refused_at) *"
	        " 1000000)::bigint, 0), CASE WHEN i.failing_since < now() - interval '" G_STRINGIFY(AXIS_BOOKS_IRC_NOTICE_S) " seconds'"
	        " AND (i.joined_at IS NULL OR i.joined_at < i.failing_since) THEN (extract(epoch FROM i.failing_since) * 1000000)::bigint"
	        " ELSE 0 END, (SELECT count(DISTINCT q.book_id) FROM book_irc_search q WHERE q.source_id = s.id AND q.state = 'waiting') +"
	        " (SELECT count(*) FROM book_source_fetch f WHERE f.source_id = s.id AND f.state = 'queued')"
	        " FROM book_source s JOIN book_irc i ON i.source_id = s.id WHERE s.kind = 'irc' AND s.enabled", reading->deadline_ms,
	        &row, error))
		return FALSE;
	if (axis_db_result_get_n_rows(row) == 0)
		return TRUE;
	reason = axis_db_result_get_text(row, 0, 0);
	/* Axis's own words: what the network said, even blanked, is the card's
	 * alone, and a notice goes beyond Axis. */
	plain = axis_books_irc_refusal_plain(axis_db_result_get_text(row, 0, 1));
	refusal = plain;
	waiting = number_at(row, 4);
	since = number_at(row, 3);
	stopped = g_strcmp0(reason, "refused") == 0 || g_strcmp0(reason, "certificate") == 0;
	if (stopped) {
		g_autofree gchar *clause = refusal != NULL ? as_clause(refusal) : g_strdup("it was refused.");

		since = number_at(row, 2);
		tail = strcmp(reason, "certificate") == 0 ? g_strdup(" has stopped: a server of the network has a certificate that Axis does "
			"not know. Nothing is sent until you act.") : g_strdup_printf(" has stopped: %s Nothing is sent until you act.", clause);
	} else if (since > 0 && waiting > 0) {
		g_autofree gchar *when = axis_books_source_when_text(since);
		g_autofree gchar *clause = as_clause(refusal != NULL ? refusal : "the network does not answer.");

		tail = g_strdup_printf(" cannot be reached since %s: %s %" G_GINT64_FORMAT " %s for it.", when, clause, waiting,
			waiting == 1 ? "book waits" : "books wait");
	} else {
		return TRUE;
	}
	item = axis_attention_item_new("books.irc", "irc", stopped ? AXIS_ATTENTION_WAITING : AXIS_ATTENTION_LOOK, 1,
		since / G_USEC_PER_SEC);
	axis_attention_item_say(item, "", "IRC", tail);
	axis_attention_item_link(item, AXIS_BOOKS_SOURCES_PATH "#" AXIS_BOOKS_IRC_PLACE, "Open Book sources");
	item->since_us = since;
	g_ptr_array_add(items, item);
	return TRUE;
}
