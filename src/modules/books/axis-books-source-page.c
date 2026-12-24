/*
 * axis-books-source-page.c - the Book sources page of Books: the direct
 * sources, their terms, their hosts, their limits and their switch
 * SPDX-License-Identifier: AGPL-3.0-or-later
 *
 * (add-books-module, stage 6, tasks 8.5 and 8.9.)  For administrators:
 *
 *   GET  /books/sources               every source: the installed ones, and
 *                                     those that Axis ships and that are not
 *                                     installed; and the form for a file
 *   POST /books/sources/install       a definition from a file (multipart)
 *   POST /books/sources/shipped       one that Axis ships (definition=<id>):
 *                                     installed, or its newer version
 *   POST /books/sources/:id/host      host=, empty for none
 *   POST /books/sources/:id/key       key=, or remove=yes
 *   POST /books/sources/:id/limits    lower limits than the definition's
 *   POST /books/sources/:id/on        with confirm=yes and name=, when its
 *                                     terms do not permit programs or do not
 *                                     say; revision=, what the page showed
 *   POST /books/sources/:id/off
 *   POST /books/sources/:id/remove    confirm=yes
 *
 * and of the IRC source, whose card is axis-books-irc-page.c's:
 *
 *   POST /books/sources/irc/settings  nickname=, network=, channel=,
 *                                     search_bot=, list_bot=, searches_day=,
 *                                     files_day=, revision=, saves=
 *   POST /books/sources/irc/on        revision=, saves=
 *   POST /books/sources/irc/off
 *   POST /books/sources/irc/try       Try the connection
 *   POST /books/sources/irc/trust     sha256=, the certificate that was shown
 *   POST /books/sources/irc/untrust   certificate=
 *
 * An installed source's card has the id source-<id>, which its notice links
 * to; one that is not installed shipped-<definition id>.  What a definition
 * says is shown only as text, and its key never.  Nothing on this page asks a
 * site for anything.  No script of its own.
 */

#include "modules/books/axis-books-source.h"

#include <string.h>

#include "modules/books/axis-books-irc.h"
#include "modules/books/axis-books-private.h"
#include "web/axis-web-auth-private.h"
#include "web/axis-web-browser-private.h"
#include "web/axis-web-limits.h"
#include "web/axis-web-notice.h"
#include "web/axis-web-place.h"
#include "web/axis-web-storage-private.h"

#define ADD axis_web_storage_add

/* The field the file is uploaded in, and the largest that is taken for a
 * definition. */
#define FILE_FIELD "definition"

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
guide_line(void)
{
	HtmxP *line = htmx_p_new();

	htmx_element_add_class(HTMX_ELEMENT(line), "help");
	ADD(line, span_text("How to set one up, and what to do when one stops answering: the guide "));
	ADD(line, link_out(AXIS_WEB_BOOK_SOURCES_GUIDE_URL, AXIS_WEB_BOOK_SOURCES_GUIDE_NAME));
	ADD(line, span_text("."));
	return HTMX_NODE(line);
}

static gint64
number_of(const gchar *text)
{
	guint64 value = 0;

	if (text == NULL || text[0] == '\0' || strlen(text) > 18 ||
	    !g_ascii_string_to_unsigned(text, 10, 0, G_MAXINT64, &value, NULL))
		return -1;
	return (gint64)value;
}

static gchar *
action_of(
	const AxisBooksSourceInfo *info,
	const gchar               *what
){
	return g_strdup_printf(AXIS_BOOKS_SOURCES_PATH "/%" G_GINT64_FORMAT "/%s", info->id, what);
}

static gchar *
field_id(
	const AxisBooksSourceInfo *info,
	const gchar               *what
){
	return g_strdup_printf("source-%" G_GINT64_FORMAT "-%s", info->id, what);
}

/* A section of a card that opens: what is needed seldom. */
static HtmxNode *
folded(
	HtmxNode    *card,
	const gchar *summary
){
	HtmxDetails *details = htmx_details_new();
	HtmxSummary *title = htmx_summary_new();

	htmx_element_add_class(HTMX_ELEMENT(details), "guide-more");
	htmx_node_set_text_content(HTMX_NODE(title), summary);
	ADD(details, title);
	ADD(card, details);
	return HTMX_NODE(details);
}

/* What a file in hand comes to when its source is switched off, removed or
 * changed (axis-books-source-fetch.c). */
static gchar *
in_hand_text(const AxisBooksSourceInfo *info)
{
	g_autofree gchar *now = info->fetching == 0 ? g_strdup("Axis is fetching no file from it now.") :
		info->fetching == 1 ? g_strdup("Axis is fetching 1 file from it now, or is about to.") :
		g_strdup_printf("Axis is fetching %u files from it now, or is about to.", info->fetching);

	return g_strconcat(now, " A file that is on its way is given up: its download fails, its book is searched for again, "
		"and the release goes on no blocklist. A file that has arrived is imported as ever.", NULL);
}

/* ── What a source is ───────────────────────────────────────────── */

static HtmxNode *
state_badge(const AxisBooksSourceInfo *info)
{
	if (info->id == 0)
		return axis_web_browser_badge("Not installed", NULL);
	if (!info->usable)
		return axis_web_browser_badge("Cannot be used", "badge-failed");
	if (info->enabled && info->trouble != NULL)
		return axis_web_browser_badge("On, and not asked now", "badge-warn");
	return info->enabled ? axis_web_browser_badge("On", "badge-succeeded") : axis_web_browser_badge("Off", NULL);
}

/* What its terms say of programs, in the definition's words too, and the page
 * of them. */
static HtmxNode *
terms_node(const AxisBooksSourceInfo *info)
{
	HtmxDiv *block = htmx_div_new();

	ADD(block, axis_web_storage_text(NULL, axis_def_source_terms_label(info->terms)));
	if (info->terms_says != NULL)
		ADD(block, axis_web_storage_text(NULL, info->terms_says));
	if (info->terms_address != NULL) {
		HtmxP *line = htmx_p_new();

		ADD(line, link_out(info->terms_address, "Read its terms"));
		ADD(block, line);
	} else {
		ADD(block, axis_web_storage_text("help", "Its definition names no page with its terms."));
	}
	return HTMX_NODE(block);
}

/* Where the contact address is set, for a source that asks for one. */
#define CONTACT_PAGE "/admin/settings#module-" AXIS_BOOKS_MODULE_ID

/* Who gets the contact address, and which address that is now. */
static gchar *
contact_text(const AxisBooksSourceInfo *info)
{
	if (info->contact == NULL)
		return g_strdup_printf("None is set. The source asks programs for one, and Axis would send it to %s alone.",
			info->contact_hosts);
	return g_strdup_printf(info->enabled ? "%s. The source asks programs for one: Axis sends it to %s with each request there, "
		"and to no other host." : "%s. The source asks programs for one: once it is on, Axis sends it to %s with each "
		"request there, and to no other host.", info->contact, info->contact_hosts);
}

/* The way to set the contact address that a source lacks. */
static void
add_contact_link(
	HtmxNode                  *card,
	const AxisBooksSourceInfo *info
){
	HtmxP *line;

	if (info->contact_hosts == NULL || info->contact != NULL)
		return;
	line = htmx_p_new();
	ADD(line, axis_web_browser_link(CONTACT_PAGE, "Set the contact address in Settings"));
	ADD(card, line);
}

/* "3 of 100 today, and at most 3 a minute" */
static gchar *
use_text(
	guint used,
	guint a_day,
	guint a_minute
){
	return g_strdup_printf("%u of %u today, and at most %u a minute", used, a_day, a_minute);
}

static HtmxNode *
facts_of(const AxisBooksSourceInfo *info)
{
	HtmxNode *facts = axis_web_browser_facts_new();
	g_autofree gchar *wait = info->wait_s == 0 ? g_strdup("None") :
		g_strdup_printf("%u %s between two requests, at least", info->wait_s, info->wait_s == 1 ? "second" : "seconds");

	/* (Of a definition that cannot be read there is neither.) */
	if (info->read) {
		axis_web_browser_fact(facts, "Kind", axis_def_source_kind_label(info->kind));
		axis_web_browser_fact_node(facts, "Terms", terms_node(info));
	}
	axis_web_browser_fact(facts, info->host_setting ? "Host" : "Hosts it is asked at", info->hosts[0] != '\0' ? info->hosts :
		"Not set");
	if (info->contact_hosts != NULL) {
		g_autofree gchar *contact = contact_text(info);

		axis_web_browser_fact(facts, "Your contact address", contact);
	}
	if (info->id == 0) {
		g_autofree gchar *searches = g_strdup_printf("At most %u a day and %u a minute", info->searches_day,
			info->searches_minute);
		g_autofree gchar *files = g_strdup_printf("At most %u a day and %u a minute", info->fetches_day,
			info->fetches_minute);

		if (!info->takes_md5)
			axis_web_browser_fact(facts, "Searches", searches);
		axis_web_browser_fact(facts, "Files", files);
		axis_web_browser_fact(facts, "Wait", wait);
		return facts;
	}
	if (!info->takes_md5) {
		g_autofree gchar *count = use_text(info->searches_today, info->searches_day, info->searches_minute);
		g_autofree gchar *searches = info->search_requests > 1 ? g_strdup_printf("%s. Each search is %u requests.", count,
			info->search_requests) : g_strdup(count);

		axis_web_browser_fact(facts, "Searches", searches);
	}
	{
		g_autofree gchar *files = use_text(info->fetches_today, info->fetches_day, info->fetches_minute);

		axis_web_browser_fact(facts, "Files", files);
	}
	axis_web_browser_fact(facts, "Wait", wait);
	if (info->quota_left >= 0) {
		g_autofree gchar *when = axis_web_storage_format_time(info->quota_read_us, "an unknown time");
		g_autofree gchar *left = info->quota_day >= 0 ? g_strdup_printf("%" G_GINT64_FORMAT " of %" G_GINT64_FORMAT
			", as it said on %s", info->quota_left, info->quota_day, when) : g_strdup_printf("%" G_GINT64_FORMAT
			", as it said on %s", info->quota_left, when);

		axis_web_browser_fact(facts, "Downloads left there", left);
	}
	if (info->refusal != NULL) {
		g_autofree gchar *when = axis_web_storage_format_time(info->refused_us, "an unknown time");
		g_autofree gchar *said = g_strdup_printf("%s (%s)", info->refusal, when);

		axis_web_browser_fact(facts, "Its last refusal", said);
	} else {
		axis_web_browser_fact(facts, "Its last refusal", "None");
	}
	{
		g_autofree gchar *when = axis_web_storage_format_time(info->installed_us, "an unknown time");
		g_autofree gchar *installed = g_strdup_printf("Version %d, by %s, %s", info->version, info->installed_by != NULL ?
			info->installed_by : "an administrator", when);

		axis_web_browser_fact(facts, "Installed", installed);
	}
	return facts;
}

/* Whether it is on, since when and by whom, and why it is not asked. */
static void
add_state(
	HtmxNode                  *card,
	const AxisBooksSourceInfo *info
){
	if (info->enabled) {
		g_autofree gchar *when = axis_web_storage_format_time(info->enabled_us, "an unknown time");
		g_autofree gchar *who = g_strdup_printf("Switched on by %s, %s.", info->enabled_by != NULL ? info->enabled_by :
			"an administrator", when);

		ADD(card, axis_web_storage_text(NULL, who));
		if (info->trouble != NULL)
			ADD(card, axis_web_browser_warning(info->trouble));
		add_contact_link(card, info);
		return;
	}
	ADD(card, axis_web_storage_text(NULL, "Off: Axis asks it nothing."));
	if (info->needs != NULL)
		ADD(card, axis_web_browser_warning(info->needs));
	add_contact_link(card, info);
}

/* ── What a person sets ─────────────────────────────────────────── */

static HtmxNode *
new_form(
	HtmxRequest               *request,
	const AxisBooksSourceInfo *info,
	const gchar               *what
){
	g_autofree gchar *action = action_of(info, what);
	HtmxNode *form = axis_web_auth_post_form(request, action);

	htmx_element_add_class(HTMX_ELEMENT(form), "form");
	return form;
}

/* What the person saw: another definition or host meanwhile, and what they
 * save is not for what they looked at (the page answers that). */
static void
add_revision(
	HtmxNode                  *form,
	const AxisBooksSourceInfo *info
){
	g_autofree gchar *revision = g_strdup_printf("%d", info->revision);

	ADD(form, axis_web_auth_hidden("revision", revision));
}

/* What a person typed for a host that was refused, which stays in its field. */
typedef struct
{
	gint64                      id;
	const gchar                *host;
	const AxisBooksIrcSettings *irc;	/* nullable: IRC's settings, the same */
} Typed;

static HtmxNode *
host_form(
	HtmxRequest               *request,
	const AxisBooksSourceInfo *info,
	const Typed               *typed
){
	HtmxNode *form = new_form(request, info, "host");
	g_autofree gchar *id = field_id(info, "host");
	g_autofree gchar *help = g_strdup_printf("The name of the site, such as books.example.org. An address that you copied from "
		"your browser is fine: Axis leaves out the https:// and what follows the name. Axis has no address of %s and does not "
		"look for one.", info->name);
	gboolean again = typed != NULL && typed->id == info->id && typed->host != NULL;

	add_revision(form, info);
	ADD(form, axis_web_storage_text_field(id, "Host", "host", again ? typed->host : info->host, "books.example.org", help));
	if (info->host_status != NULL) {
		g_autoptr(GUri) uri = g_uri_parse(info->host_status, G_URI_FLAGS_NONE, NULL);
		HtmxP *which = htmx_p_new();

		htmx_element_add_class(HTMX_ELEMENT(which), "help");
		ADD(which, span_text("Which addresses answer now: see "));
		ADD(which, link_out(info->host_status, uri != NULL ? g_uri_get_host(uri) : info->host_status));
		ADD(which, span_text("."));
		if (info->host_status_says != NULL) {
			g_autofree gchar *says = g_strconcat(" ", info->host_status_says, NULL);

			ADD(which, span_text(says));
		}
		ADD(form, which);
	}
	if (info->host_help != NULL) {
		g_autofree gchar *where = g_strdup_printf("Where to find it: %s", info->host_help);

		ADD(form, axis_web_storage_text("help", where));
	}
	if (info->host != NULL)
		ADD(form, axis_web_storage_text("help", "With another host, Axis forgets what it found at this one. With none, the "
			"source is switched off."));
	ADD(form, axis_web_auth_button("Save the host", info->host == NULL ? "button-primary" : NULL));
	return form;
}

static void
add_key(
	HtmxNode                  *card,
	HtmxRequest               *request,
	const AxisBooksSourceInfo *info
){
	HtmxNode *form = new_form(request, info, "key");
	g_autofree gchar *id = field_id(info, "key");
	HtmxP *where = htmx_p_new();

	add_revision(form, info);
	ADD(card, axis_web_storage_text(NULL, info->key_set ? "A key is set. Axis shows it nowhere, and sends it to this source "
		"alone." : "No key is set. Axis shows it nowhere once it is, and sends it to this source alone."));
	/* Nothing of a key that is set is in the field. */
	ADD(form, axis_web_auth_field(id, info->key_label, "key", HTMX_INPUT_PASSWORD, "off", NULL));
	htmx_element_add_class(HTMX_ELEMENT(where), "help");
	if (info->key_address != NULL) {
		ADD(where, span_text("Where to find yours: "));
		ADD(where, link_out(info->key_address, "its page at the source"));
		ADD(where, span_text(info->key_paid ? ". It comes with a paid membership." : "."));
	} else {
		ADD(where, span_text(info->host_setting && info->host == NULL ? "Set the host first: this then links to the page of "
			"the source where you find yours." : info->key_paid ? "The source gives it to its members. It comes with a paid "
			"membership." : "The source gives it to its members."));
	}
	ADD(form, where);
	/* The card's one main button is its next step: the host's Save while no
	 * host is set, then this one while no key is. */
	ADD(form, axis_web_auth_button(info->key_set ? "Replace the key" : "Save the key", info->key_set ||
		(info->host_setting && info->host == NULL) ? NULL : "button-primary"));
	ADD(card, form);
	if (info->key_set) {
		HtmxNode *removal = new_form(request, info, "key");

		add_revision(removal, info);
		ADD(removal, axis_web_auth_hidden("remove", "yes"));
		/* It cannot be undone: drawn as what deletes. */
		ADD(removal, axis_web_auth_button("Remove the key, and switch the source off", "button-small button-danger"));
		ADD(card, removal);
	}
}

static HtmxNode *
number_field(
	const AxisBooksSourceInfo *info,
	const gchar               *label,
	const gchar               *name,
	guint                      value,
	guint                      least,
	guint                      most
){
	g_autofree gchar *id = field_id(info, name);
	g_autofree gchar *text = g_strdup_printf("%u", value);
	g_autofree gchar *min = g_strdup_printf("%u", least);
	g_autofree gchar *max = g_strdup_printf("%u", most);
	g_autofree gchar *help = g_strdup_printf("%u to %u.", least, most);
	HtmxDiv *field = htmx_div_new();
	HtmxLabel *title = htmx_label_new_for(id);
	HtmxInput *input = htmx_input_new(HTMX_INPUT_NUMBER);

	htmx_element_add_class(HTMX_ELEMENT(field), "field");
	htmx_node_set_text_content(HTMX_NODE(title), label);
	htmx_element_set_id(HTMX_ELEMENT(input), id);
	htmx_input_set_name(input, name);
	htmx_input_set_value(input, text);
	htmx_element_set_attribute(HTMX_ELEMENT(input), "min", min);
	htmx_element_set_attribute(HTMX_ELEMENT(input), "max", max);
	htmx_element_set_attribute(HTMX_ELEMENT(input), "required", "required");
	ADD(field, title);
	ADD(field, input);
	ADD(field, axis_web_storage_text("help", help));
	return HTMX_NODE(field);
}

static void
add_limits(
	HtmxNode                  *card,
	HtmxRequest               *request,
	const AxisBooksSourceInfo *info
){
	HtmxNode *section = folded(card, "Its limits");
	HtmxNode *form = new_form(request, info, "limits");

	add_revision(form, info);
	ADD(section, axis_web_storage_text(NULL, "Its definition sets how often Axis may ask it. You can ask it less often, and "
		"not more often. A day begins at 00:00 UTC."));
	if (!info->takes_md5) {
		ADD(form, number_field(info, "Searches a day", "searches_day", info->searches_day, 1, info->own.searches_day));
		ADD(form, number_field(info, "Searches a minute", "searches_minute", info->searches_minute, 1,
			info->own.searches_minute));
	}
	ADD(form, number_field(info, "Files a day", "fetches_day", info->fetches_day, 1, info->own.fetches_day));
	ADD(form, number_field(info, "Files a minute", "fetches_minute", info->fetches_minute, 1, info->own.fetches_minute));
	ADD(form, number_field(info, "Seconds between two requests", "wait", info->wait_s, (guint)info->own.wait_s,
		MAX(info->longest_wait_s, (guint)info->own.wait_s)));
	ADD(form, axis_web_auth_button("Save the limits", NULL));
	ADD(section, form);
}

static void
add_switch(
	HtmxNode                  *card,
	HtmxRequest               *request,
	const AxisBooksSourceInfo *info
){
	HtmxNode *form;

	if (info->enabled) {
		g_autofree gchar *help = in_hand_text(info);
		g_autofree gchar *off = g_strdup_printf("Switch %s off", info->name);

		form = new_form(request, info, "off");
		ADD(form, axis_web_storage_text("help", help));
		/* Reversible: an outlined button, as every switch is. */
		ADD(form, axis_web_auth_button(off, NULL));
		ADD(card, form);
		return;
	}
	/* (What is needed first is said above.) */
	if (info->needs != NULL)
		return;
	{
		g_autofree gchar *on = g_strdup_printf("Switch %s on", info->name);
		g_autofree gchar *what = g_strdup_printf("Once it is on, Axis asks %s for each book that it searches for, by "
			"its title, its author or its ISBN, and fetches a file from it when that is the best release found. What its "
			"terms and the law allow you is yours to answer for.", info->name);

		form = new_form(request, info, "on");
		if (info->takes_md5)
			ADD(form, axis_web_storage_text("help", "Once it is on, Axis asks it for the files that other sources list, by "
				"their checksums. What its terms and the law allow you is yours to answer for."));
		else
			ADD(form, axis_web_storage_text("help", what));
		/* A person's address goes to somebody else: said here too, where it is
		 * decided. */
		if (info->contact_hosts != NULL) {
			g_autofree gchar *told = g_strdup_printf("It also sends %s your contact address, %s, with each request, because %s "
				"asks programs whom to contact. You can change the address in ", info->contact_hosts, info->contact, info->name);
			HtmxP *line = htmx_p_new();

			htmx_element_add_class(HTMX_ELEMENT(line), "help");
			ADD(line, span_text(told));
			ADD(line, axis_web_browser_link(CONTACT_PAGE, "Settings"));
			ADD(line, span_text("."));
			ADD(form, line);
		}
		/* (Another definition since is not what the person read.) */
		add_revision(form, info);
		if (info->needs_word) {
			g_autofree gchar *id = field_id(info, "confirm");
			g_autofree gchar *word = g_strdup_printf(info->terms == AXIS_DEF_SOURCE_NOT_PERMITTED ? "Switch %s on, although its "
				"terms do not permit programs such as Axis" : "Switch %s on, although its terms do not say whether programs "
				"such as Axis are permitted", info->name);

			ADD(form, axis_web_auth_hidden("name", info->name));
			ADD(form, axis_web_storage_checkbox(id, word, "confirm", TRUE));
		}
		ADD(form, axis_web_auth_button(on, "button-primary"));
		ADD(card, form);
	}
}

static void
add_removal(
	HtmxNode                  *card,
	HtmxRequest               *request,
	const AxisBooksSourceInfo *info
){
	HtmxNode *section = folded(card, "Remove it");
	HtmxNode *form = new_form(request, info, "remove");
	g_autofree gchar *in_hand = in_hand_text(info);
	g_autofree gchar *id = field_id(info, "remove");
	g_autofree gchar *word = g_strdup_printf("Remove %s for good", info->name);

	ADD(section, axis_web_storage_text(NULL, info->shipped_version > 0 ? "Axis forgets its host, its key, its limits and what "
		"it found. Nothing at the site is changed, and the books that came from it stay. You can install it again on this "
		"page." : "Axis forgets its definition, its host, its key, its limits and what it found. Nothing at the site is "
		"changed, and the books that came from it stay."));
	ADD(section, axis_web_storage_text(NULL, in_hand));
	ADD(form, axis_web_storage_checkbox(id, word, "confirm", TRUE));
	ADD(form, axis_web_auth_button("Remove this source", "button-danger"));
	ADD(section, form);
}

/* A definition that Axis ships: installed, or its newer version. */
static HtmxNode *
shipped_form(
	HtmxRequest               *request,
	const AxisBooksSourceInfo *info,
	const gchar               *label
){
	HtmxNode *form = axis_web_auth_post_form(request, AXIS_BOOKS_SOURCES_PATH "/shipped");

	htmx_element_add_class(HTMX_ELEMENT(form), "form");
	ADD(form, axis_web_auth_hidden("definition", info->definition_id));
	ADD(form, axis_web_auth_button(label, "button-primary"));
	return form;
}

static HtmxNode *
source_card(
	HtmxRequest               *request,
	const AxisBooksSourceInfo *info,
	AxisWebNotice             *notice,
	const Typed               *typed
){
	HtmxNode *card = axis_web_storage_card(info->name);
	g_autofree gchar *id = info->id > 0 ? g_strdup_printf("source-%" G_GINT64_FORMAT, info->id) :
		g_strdup_printf("shipped-%s", info->definition_id);

	htmx_element_set_id(HTMX_ELEMENT(card), id);
	axis_web_notice_put(notice, card, id);
	ADD(card, state_badge(info));
	if (info->description != NULL && info->description[0] != '\0')
		ADD(card, axis_web_storage_text(NULL, info->description));
	if (info->id == 0) {
		g_autofree gchar *label = g_strdup_printf("Install %s", info->name);

		ADD(card, facts_of(info));
		ADD(card, axis_web_storage_text("help", info->host_setting ? "Its definition comes with Axis. Installed, it is off: "
			"you then set its host, and switch it on." : info->contact_hosts != NULL && info->contact == NULL ? "Its definition "
			"comes with Axis. Installed, it is off: you then set your contact address, and switch it on." : "Its definition comes "
			"with Axis. Installed, it is off until you switch it on."));
		add_contact_link(card, info);
		ADD(card, shipped_form(request, info, label));
		return card;
	}
	if (info->takes_md5)
		ADD(card, axis_web_storage_text(NULL, "It is not searched: Axis asks it for the files that other sources list, by "
			"their checksums."));
	add_state(card, info);
	if (info->newer) {
		g_autofree gchar *newer = g_strdup_printf("This Axis comes with version %d of its definition, and version %d is "
			"installed. Installing the newer one switches the source off, because its terms may have changed: read them, and "
			"switch it on again. Its host and its limits stay.", info->shipped_version, info->version);
		g_autofree gchar *label = g_strdup_printf("Install version %d", info->shipped_version);

		ADD(card, axis_web_browser_warning(newer));
		ADD(card, shipped_form(request, info, label));
	}
	ADD(card, facts_of(info));
	/* (One whose definition this Axis cannot use can only be replaced or
	 * removed.) */
	if (info->usable) {
		if (info->host_setting)
			ADD(card, host_form(request, info, typed));
		if (info->takes_key)
			add_key(card, request, info);
		add_switch(card, request, info);
		add_limits(card, request, info);
	}
	add_removal(card, request, info);
	return card;
}

/* ── The page ───────────────────────────────────────────────────── */

static HtmxNode *
install_card(
	HtmxRequest   *request,
	AxisWebNotice *notice
){
	HtmxNode *card = axis_web_storage_card("Install a source from a file");
	HtmxNode *form = axis_web_auth_post_form(request, AXIS_BOOKS_SOURCES_PATH "/install");
	HtmxDiv *field = htmx_div_new();
	HtmxLabel *label = htmx_label_new_for("source-file");
	HtmxInput *input = htmx_input_new(HTMX_INPUT_FILE);

	htmx_element_set_id(HTMX_ELEMENT(card), "install");
	axis_web_notice_put(notice, card, "install");
	ADD(card, axis_web_storage_text(NULL, "A source is described by a definition, a small text file that says which hosts it "
		"may reach, how it is searched, how a file is fetched, what its terms say and how often it may be asked. Axis reads "
		"it as data and runs nothing in it. Install only one that you trust and have the right to use."));
	htmx_element_add_class(HTMX_ELEMENT(form), "form");
	htmx_element_set_attribute(HTMX_ELEMENT(form), "enctype", "multipart/form-data");
	htmx_element_add_class(HTMX_ELEMENT(field), "field");
	htmx_node_set_text_content(HTMX_NODE(label), "Definition file");
	htmx_element_set_id(HTMX_ELEMENT(input), "source-file");
	htmx_input_set_name(input, FILE_FIELD);
	htmx_element_set_attribute(HTMX_ELEMENT(input), "accept", ".yml,.yaml");
	htmx_element_set_attribute(HTMX_ELEMENT(input), "required", "required");
	ADD(field, label);
	ADD(field, input);
	ADD(field, axis_web_storage_text("help", "A YAML file of at most 256 KiB. It is installed switched off. One with the id of "
		"an installed source takes its place, and switches it off when it says something else. The definitions of indexers "
		"are not of this form: install those on the Indexers page."));
	ADD(form, field);
	ADD(form, axis_web_auth_button("Install the definition", NULL));
	ADD(card, form);
	return card;
}

static gchar *
done_text(
	const gchar *done,
	const gchar *host
){
	static const gchar *const words[][2] = {
		{ "installed", "Installed, and off. Read what its terms say before you switch it on." },
		{ "replaced", "The definition was replaced, and the source is switched off, because its terms may have changed. Read "
			"them, and switch it on again." },
		{ "unchanged", "That is the definition that was installed already: nothing has changed." },
		{ "host", "The host is saved." },
		{ "host-none", "The host is emptied, and the source is off." },
		{ "key", "The key is saved." },
		{ "key-removed", "The key is removed, and the source is off." },
		{ "limits", "The limits are saved." },
		{ "on", "Switched on. The next search of a book asks it too." },
		{ "off", "Switched off. Axis asks it nothing." },
		{ "removed", "The source is removed." },
		{ "irc-settings", "The settings of IRC are saved." },
		{ "irc-on", "Switched on. Axis goes to the channel when a book is to be asked for there." },
		{ "irc-off", "Switched off. Axis leaves the channel, and asks nothing." },
		{ "irc-try", "Axis tries the connection now. This card says what came of it." },
		{ "irc-try-soon", "Axis connects once a minute at most, and did a moment ago. It tries the connection when the minute is over: "
		  "this card says when, and what came of it." },
		{ "irc-trusted", "The server is trusted. What waits goes on within a minute, or try the connection now." },
		{ "irc-untrusted", "The server is not trusted any more. Axis asks you when it meets it." }
	};
	guint i;

	/* The host as it was saved: what was typed may be an address that was cut. */
	if (done != NULL && host != NULL && strcmp(done, "host") == 0)
		return g_strdup_printf("The host is saved: %s.", host);
	for (i = 0; done != NULL && i < G_N_ELEMENTS(words); i++) {
		if (strcmp(words[i][0], done) == 0)
			return g_strdup(words[i][1]);
	}
	return NULL;
}

/* The page, after a refusal with its reason (@refused) at the top. */
static HtmxResponse *
page_respond(
	HtmxRequest  *request,
	GPtrArray    *sources,
	GPtrArray    *shipped,
	const AxisBooksIrcCard *irc,
	const gchar  *refused,
	guint         status,
	const Typed  *typed
){
	g_autoptr(HtmxDiv) content = htmx_div_new();
	HtmxHeading *h1 = htmx_h1_new();
	g_autofree gchar *where = NULL;
	AxisWebNotice notice;
	HtmxResponse *response;
	const gchar *saved = NULL;
	guint i;

	/* The card that was saved, by the place that the redirect named. */
	if (refused == NULL && g_strcmp0(htmx_request_get_query_param(request, "done"), "host") == 0 &&
	    axis_web_place_of(request) != NULL)
		where = g_strdup(axis_web_place_of(request));
	for (i = 0; where != NULL && i < sources->len; i++) {
		const AxisBooksSourceInfo *info = g_ptr_array_index(sources, i);
		g_autofree gchar *card = g_strdup_printf("source-%" G_GINT64_FORMAT, info->id);

		if (strcmp(card, where) == 0 && info->host != NULL)
			saved = info->host;
	}

	htmx_node_set_text_content(HTMX_NODE(h1), "Book sources");
	ADD(content, h1);
	ADD(content, axis_web_page_intro("Sites that Axis searches for your books, and fetches the files from itself, with no "
		"download client between. Each is off until you switch it on. Your indexers and download clients work as before."));
	axis_web_notice_begin(&notice, request, refused != NULL, refused != NULL ? g_strdup(refused) :
		done_text(htmx_request_get_query_param(request, "done"), saved), HTMX_NODE(content));
	ADD(content, guide_line());
	for (i = 0; i < sources->len; i++)
		ADD(content, source_card(request, g_ptr_array_index(sources, i), &notice, typed));
	for (i = 0; i < shipped->len; i++)
		ADD(content, source_card(request, g_ptr_array_index(shipped, i), &notice, typed));
	{
		HtmxNode *card = axis_books_irc_card_node(request, irc, typed != NULL ? typed->irc : NULL);

		axis_web_notice_put(&notice, card, AXIS_BOOKS_IRC_PLACE);
		ADD(content, card);
	}
	ADD(content, install_card(request, &notice));
	axis_web_notice_end(&notice);
	response = axis_web_page_respond(request, "Book sources", HTMX_NODE(content));
	if (status != 200)
		htmx_response_set_status(response, status);
	return response;
}

typedef enum
{
	ACT_SHOW,
	ACT_INSTALL,
	ACT_SHIPPED,
	ACT_HOST,
	ACT_KEY,
	ACT_LIMITS,
	ACT_ON,
	ACT_OFF,
	ACT_REMOVE,
	ACT_IRC_SETTINGS,
	ACT_IRC_ON,
	ACT_IRC_OFF,
	ACT_IRC_TRY,
	ACT_IRC_TRUST,
	ACT_IRC_UNTRUST
} Act;

typedef struct
{
	Act         act;
	gint64      id;
	gchar      *user;
	GBytes     *file;	/* nullable: none was sent */
	gchar      *text;	/* nullable: the definition's id, the host, the key (a secret) or the name */
	gint64      numbers[5];	/* the limits, or first the revision shown; -1: not a number, or not sent */
	gint64      revision;	/* of the source as the form showed it; -1: not sent */
	gint64      stop_us;	/* when IRC was stopped, as its card showed it; 0: not stopped */
	AxisBooksIrcSettings settings;	/* IRC's, as typed: borrowed from @words */
	gchar      *words[5];
	const gchar *done;	/* what was done, for the redirect */
	GPtrArray  *sources;
	GPtrArray  *shipped;
	AxisBooksIrcCard *irc;
	GError     *error;
	GError     *list_error;
} Work;

static void
work_free(gpointer data)
{
	Work *work = data;
	guint i;

	g_free(work->user);
	g_clear_pointer(&work->file, g_bytes_unref);
	if (work->text != NULL)
		memset(work->text, 0, strlen(work->text));
	g_free(work->text);
	for (i = 0; i < G_N_ELEMENTS(work->words); i++)
		g_free(work->words[i]);
	axis_books_irc_card_free(work->irc);
	g_clear_pointer(&work->sources, g_ptr_array_unref);
	g_clear_pointer(&work->shipped, g_ptr_array_unref);
	g_clear_error(&work->error);
	g_clear_error(&work->list_error);
	g_free(work);
}

/* Installs @text, saying whether it is new, another text or the same. */
static void
install(
	AxisBooks   *self,
	Work        *work,
	const gchar *text,
	gsize        length
){
	g_autoptr(GPtrArray) before = NULL;
	g_autoptr(AxisBooksSourceInfo) now = NULL;
	guint i;

	if (!axis_books_sources_list(self, &before, &work->error) ||
	    !axis_books_sources_install(self, text, length, work->user, &work->id, &work->error) ||
	    !axis_books_sources_get(self, work->id, &now, &work->error))
		return;
	work->done = "installed";
	for (i = 0; i < before->len; i++) {
		const AxisBooksSourceInfo *was = g_ptr_array_index(before, i);

		/* (The same text leaves the switch as it was; another one is told by
		 * its row's revision.) */
		if (was->id == work->id)
			work->done = was->revision == now->revision ? "unchanged" : "replaced";
	}
}

/* The name in what a person pasted: the address of a page, as the browser
 * shows it, has "https://" before the name and a path after it.  "http://" goes
 * too, since Axis asks over https in any case.  What is left may still be no
 * name, which the check of the name says. */
static gchar *
host_pasted(const gchar *text)
{
	g_autofree gchar *plain = g_strstrip(g_strdup(text != NULL ? text : ""));
	const gchar *start = plain;
	gchar *slash;

	if (g_ascii_strncasecmp(start, "https://", 8) == 0)
		start += 8;
	else if (g_ascii_strncasecmp(start, "http://", 7) == 0)
		start += 7;
	slash = strchr(start, '/');
	return slash != NULL ? g_strndup(start, (gsize)(slash - start)) : g_strdup(start);
}

/* The limits as they were typed: the definition's own where they are those,
 * so that a later definition's hold. */
static void
set_limits(
	AxisBooks *self,
	Work      *work
){
	static const gchar *const names[] = { "searches a day", "searches a minute", "files a day", "files a minute" };
	g_autoptr(AxisBooksSourceInfo) info = NULL;
	AxisBooksSourceLimits limits;
	guint most[4];
	guint i;

	if (!axis_books_sources_get(self, work->id, &info, &work->error))
		return;
	most[0] = info->own.searches_day;
	most[1] = info->own.searches_minute;
	most[2] = info->own.fetches_day;
	most[3] = info->own.fetches_minute;
	for (i = info->takes_md5 ? 2 : 0; i < 4; i++) {
		if (work->numbers[i] < 1 || work->numbers[i] > (gint64)most[i]) {
			g_set_error(&work->error, AXIS_BOOKS_ERROR, AXIS_BOOKS_ERROR_INVALID, "%s: set 1 to %u %s. Its definition allows "
				"no more.", info->name, most[i], names[i]);
			return;
		}
	}
	if (work->numbers[4] < (gint64)info->own.wait_s || work->numbers[4] > (gint64)AXIS_DEF_SOURCE_MAX_WAIT_S) {
		g_set_error(&work->error, AXIS_BOOKS_ERROR, AXIS_BOOKS_ERROR_INVALID, "%s: set %d to %u seconds between two requests.",
			info->name, info->own.wait_s, info->longest_wait_s);
		return;
	}
	memset(&limits, 0, sizeof(limits));
	if (!info->takes_md5) {
		limits.searches_day = work->numbers[0] < (gint64)most[0] ? (guint)work->numbers[0] : 0;
		limits.searches_minute = work->numbers[1] < (gint64)most[1] ? (guint)work->numbers[1] : 0;
	}
	limits.fetches_day = work->numbers[2] < (gint64)most[2] ? (guint)work->numbers[2] : 0;
	limits.fetches_minute = work->numbers[3] < (gint64)most[3] ? (guint)work->numbers[3] : 0;
	limits.wait_s = work->numbers[4] > (gint64)info->own.wait_s ? (gint)work->numbers[4] : -1;
	if (axis_books_sources_set_limits(self, work->id, work->revision, &limits, &work->error))
		work->done = "limits";
}

/* Switches IRC on, for what the page showed, or off. */
static void
switch_irc(
	AxisBooks *self,
	Work      *work,
	gboolean   on
){
	g_autoptr(AxisBooksIrc) irc = NULL;

	if (!axis_books_irc_load(self, &irc, &work->error))
		return;
	if (on && work->revision >= 0 && work->revision != irc->source->revision)
		g_set_error_literal(&work->error, AXIS_BOOKS_ERROR, AXIS_BOOKS_ERROR_REFUSED, "IRC was changed since you opened this page: "
			"it has another network, channel or search bot. Look at its card again, and then switch it on.");
	else if (on && work->settings.saves > 0 && work->settings.saves != irc->saves)
		g_set_error_literal(&work->error, AXIS_BOOKS_ERROR, AXIS_BOOKS_ERROR_REFUSED, "IRC was changed since you opened this page: "
			"somebody saved its settings. Look at what they are now, and then switch it on.");
	else if (axis_books_sources_set_enabled(self, irc->source->id, on, NULL, work->user, &work->error))
		work->done = on ? "irc-on" : "irc-off";
}

/* Try the connection, and whether the minute since the last one is to be waited
 * for.  A person ends the stop that they looked at, and not one that came since
 * they opened the page. */
static void
try_irc(
	AxisBooks *self,
	Work      *work
){
	g_autoptr(AxisBooksIrc) seen = NULL;
	g_autoptr(AxisBooksIrc) irc = NULL;

	if (!axis_books_irc_load(self, &seen, &work->error))
		return;
	if (axis_books_irc_stopped_at(seen) != 0 && axis_books_irc_stopped_at(seen) != work->stop_us) {
		g_set_error(&work->error, AXIS_BOOKS_ERROR, AXIS_BOOKS_ERROR_REFUSED, "IRC has stopped since you opened this page. %s Look "
			"at its card, and then decide again.", seen->source->refusal != NULL ? seen->source->refusal : "");
		return;
	}
	if (axis_books_irc_try(self, &work->error) && axis_books_irc_load(self, &irc, &work->error))
		work->done = axis_books_irc_connects_at(irc) > 0 ? "irc-try-soon" : "irc-try";
}

static void
run(
	AxisBooks *self,
	gpointer   data
){
	Work *work = data;

	switch (work->act) {
	case ACT_INSTALL: {
		gsize length = 0;
		const gchar *bytes = work->file != NULL ? g_bytes_get_data(work->file, &length) : NULL;

		if (length == 0)
			g_set_error_literal(&work->error, AXIS_BOOKS_ERROR, AXIS_BOOKS_ERROR_INVALID, "Choose a definition file to "
				"install.");
		else
			install(self, work, bytes, length);
		break;
	}
	case ACT_SHIPPED: {
		const gchar *text = axis_books_sources_shipped_text(work->text);

		if (text == NULL)
			g_set_error_literal(&work->error, AXIS_BOOKS_ERROR, AXIS_BOOKS_ERROR_NOT_FOUND, "Axis ships no such definition.");
		else
			install(self, work, text, strlen(text));
		break;
	}
	case ACT_HOST: {
		g_autofree gchar *host = host_pasted(work->text);

		if (axis_books_sources_set_host(self, work->id, work->revision, host, &work->error))
			work->done = host[0] != '\0' ? "host" : "host-none";
		break;
	}
	case ACT_KEY:
		if (axis_books_sources_set_key(self, work->id, work->revision, work->text, &work->error))
			work->done = work->text != NULL ? "key" : "key-removed";
		break;
	case ACT_LIMITS:
		set_limits(self, work);
		break;
	case ACT_ON: {
		g_autoptr(AxisBooksSourceInfo) now = NULL;

		if (!axis_books_sources_get(self, work->id, &now, &work->error))
			break;
		if (work->numbers[0] >= 0 && work->numbers[0] != now->revision)
			g_set_error(&work->error, AXIS_BOOKS_ERROR, AXIS_BOOKS_ERROR_REFUSED, "%s was changed since you opened this page: it "
				"has another host or another definition. Look at its card again, and then switch it on.", now->name);
		else if (axis_books_sources_set_enabled(self, work->id, TRUE, work->text, work->user, &work->error))
			work->done = "on";
		break;
	}
	case ACT_OFF:
		if (axis_books_sources_set_enabled(self, work->id, FALSE, NULL, work->user, &work->error))
			work->done = "off";
		break;
	case ACT_REMOVE:
		if (axis_books_sources_remove(self, work->id, &work->error))
			work->done = "removed";
		break;
	case ACT_IRC_SETTINGS:
		if (axis_books_irc_set(self, work->revision, &work->settings, &work->error))
			work->done = "irc-settings";
		break;
	case ACT_IRC_ON:
	case ACT_IRC_OFF:
		switch_irc(self, work, work->act == ACT_IRC_ON);
		break;
	case ACT_IRC_TRY:
		try_irc(self, work);
		break;
	case ACT_IRC_TRUST:
		if (axis_books_irc_trust(self, work->text, work->user, &work->error))
			work->done = "irc-trusted";
		break;
	case ACT_IRC_UNTRUST:
		if (axis_books_irc_untrust(self, work->id, &work->error))
			work->done = "irc-untrusted";
		break;
	default:
		break;
	}
	/* The page: asked for, or after a refusal. */
	if (work->act == ACT_SHOW || (work->error != NULL && work->error->domain == AXIS_BOOKS_ERROR))
		(void)(axis_books_sources_list(self, &work->sources, &work->list_error) &&
			axis_books_irc_card_read(self, &work->irc, &work->list_error) &&
			axis_books_sources_list_shipped(self, &work->shipped, &work->list_error));
}

static HtmxResponse *
done(
	AxisBooks   *self,
	HtmxRequest *request,
	gpointer     data
){
	Work *work = data;
	g_autofree gchar *place = NULL;
	gboolean irc = work->act >= ACT_IRC_SETTINGS;

	(void)self;
	if (work->error != NULL && (work->error->domain != AXIS_BOOKS_ERROR || work->shipped == NULL))
		return axis_web_internal_error(request, work->error);
	if (work->list_error != NULL)
		return axis_web_internal_error(request, work->list_error);
	if (!irc && g_error_matches(work->error, AXIS_BOOKS_ERROR, AXIS_BOOKS_ERROR_NOT_FOUND))
		return axis_web_error_respond_link(request, 404, "Not found", "There is no such book source: it may have been "
			"removed.", AXIS_BOOKS_SOURCES_PATH, "Open Book sources");
	if (work->error != NULL) {
		g_autofree gchar *message = g_strdup_printf("%c%s%s", g_ascii_toupper(work->error->message[0]),
			work->error->message + 1, g_str_has_suffix(work->error->message, ".") ? "" : ".");
		Typed typed;

		typed.id = work->id;
		/* What was typed for a host stays in its field. */
		typed.host = work->act == ACT_HOST ? work->text : NULL;
		/* IRC's fields too, but not for a card that is out of date: what is set
		 * now is what the person has to look at. */
		typed.irc = work->act == ACT_IRC_SETTINGS && !g_error_matches(work->error, AXIS_BOOKS_ERROR, AXIS_BOOKS_ERROR_REFUSED) ?
			&work->settings : NULL;
		return page_respond(request, work->sources, work->shipped, work->irc, message, 400, &typed);
	}
	if (work->act == ACT_SHOW)
		return page_respond(request, work->sources, work->shipped, work->irc, NULL, 200, NULL);
	if (irc) {
		axis_web_storage_audit(request, "book source IRC: %s", work->done + strlen("irc-"));
		return axis_web_place_redirect(request, AXIS_BOOKS_SOURCES_PATH, work->done, AXIS_BOOKS_IRC_PLACE);
	}
	axis_web_storage_audit(request, "book source %" G_GINT64_FORMAT ": %s", work->id, work->done);
	place = work->act != ACT_REMOVE ? g_strdup_printf("source-%" G_GINT64_FORMAT, work->id) : NULL;
	return axis_web_place_redirect(request, AXIS_BOOKS_SOURCES_PATH, work->done, place);
}

/* ── The handlers ───────────────────────────────────────────────── */

static HtmxResponse *
start(
	HtmxRequest *request,
	gpointer     self,
	Work        *work
){
	work->user = g_strdup(axis_web_request_get_username(request));
	return axis_books_web_dispatch(self, request, run, done, work, work_free);
}

static HtmxResponse *
handle_page(HtmxRequest *request, GHashTable *params, gpointer user_data)
{
	(void)params;
	return start(request, user_data, g_new0(Work, 1));
}

/* The uploaded file of the multipart form (one that is too large is refused
 * by the reader, saying so). */
static GBytes *
uploaded_file(HtmxRequest *request)
{
	const gchar *content_type = htmx_request_get_content_type(request);
	GBytes *body = htmx_request_get_body_bytes(request);
	g_autoptr(GPtrArray) files = NULL;
	GHashTable *fields = NULL;
	GBytes *found = NULL;
	guint i;

	if (content_type == NULL || body == NULL || g_ascii_strncasecmp(content_type, "multipart/form-data", 19) != 0 ||
	    !axis_web_limits_multipart_ok(content_type))
		return NULL;
	files = htmx_uploaded_file_parse_multipart(content_type, body, &fields, NULL);
	g_clear_pointer(&fields, g_hash_table_unref);
	for (i = 0; files != NULL && i < files->len && found == NULL; i++) {
		const HtmxUploadedFile *file = g_ptr_array_index(files, i);

		if (g_strcmp0(htmx_uploaded_file_get_field_name(file), FILE_FIELD) == 0 &&
		    htmx_uploaded_file_get_data(file) != NULL && htmx_uploaded_file_get_size(file) > 0)
			found = g_bytes_ref(htmx_uploaded_file_get_data(file));
	}
	return found;
}

static HtmxResponse *
handle_install(HtmxRequest *request, GHashTable *params, gpointer user_data)
{
	Work *work = g_new0(Work, 1);

	(void)params;
	work->act = ACT_INSTALL;
	work->file = uploaded_file(request);
	return start(request, user_data, work);
}

static HtmxResponse *
handle_shipped(HtmxRequest *request, GHashTable *params, gpointer user_data)
{
	Work *work = g_new0(Work, 1);

	(void)params;
	work->act = ACT_SHIPPED;
	work->text = g_strdup(htmx_request_get_form_value(request, "definition"));
	return start(request, user_data, work);
}

/* What is posted about one source; %NULL when there can be none of the id. */
static Work *
work_for(
	GHashTable *params,
	Act         act
){
	gint64 id = number_of(params != NULL ? g_hash_table_lookup(params, "id") : NULL);
	Work *work;

	if (id <= 0)
		return NULL;
	work = g_new0(Work, 1);
	work->act = act;
	work->id = id;
	work->revision = -1;
	return work;
}

static HtmxResponse *
no_source(HtmxRequest *request)
{
	return axis_web_error_respond_link(request, 404, "Not found", "There is no such book source.", AXIS_BOOKS_SOURCES_PATH,
		"Open Book sources");
}

static HtmxResponse *
handle_host(HtmxRequest *request, GHashTable *params, gpointer user_data)
{
	Work *work = work_for(params, ACT_HOST);

	if (work == NULL)
		return no_source(request);
	work->revision = number_of(htmx_request_get_form_value(request, "revision"));
	work->text = g_strdup(htmx_request_get_form_value(request, "host"));
	return start(request, user_data, work);
}

static HtmxResponse *
handle_key(HtmxRequest *request, GHashTable *params, gpointer user_data)
{
	Work *work = work_for(params, ACT_KEY);
	const gchar *key = htmx_request_get_form_value(request, "key");

	if (work == NULL)
		return no_source(request);
	work->revision = number_of(htmx_request_get_form_value(request, "revision"));
	/* An empty field is no wish to remove the key: that is a button of its
	 * own. */
	if (!axis_web_storage_form_yes(request, "remove")) {
		if (key == NULL || key[0] == '\0') {
			work_free(work);
			return axis_web_error_respond_link(request, 400, "Not saved", "Type the key, or use the button that removes it.",
				AXIS_BOOKS_SOURCES_PATH, "Open Book sources");
		}
		work->text = g_strdup(key);
	}
	return start(request, user_data, work);
}

static HtmxResponse *
handle_limits(HtmxRequest *request, GHashTable *params, gpointer user_data)
{
	static const gchar *const names[] = { "searches_day", "searches_minute", "fetches_day", "fetches_minute", "wait" };
	Work *work = work_for(params, ACT_LIMITS);
	guint i;

	if (work == NULL)
		return no_source(request);
	work->revision = number_of(htmx_request_get_form_value(request, "revision"));
	for (i = 0; i < G_N_ELEMENTS(names); i++)
		work->numbers[i] = number_of(htmx_request_get_form_value(request, names[i]));
	return start(request, user_data, work);
}

static HtmxResponse *
handle_on(HtmxRequest *request, GHashTable *params, gpointer user_data)
{
	Work *work = work_for(params, ACT_ON);

	if (work == NULL)
		return no_source(request);
	work->numbers[0] = number_of(htmx_request_get_form_value(request, "revision"));
	/* The name that the person was shown, and ticked. */
	if (axis_web_storage_form_yes(request, "confirm"))
		work->text = g_strdup(htmx_request_get_form_value(request, "name"));
	return start(request, user_data, work);
}

static HtmxResponse *
handle_off(HtmxRequest *request, GHashTable *params, gpointer user_data)
{
	Work *work = work_for(params, ACT_OFF);

	return work != NULL ? start(request, user_data, work) : no_source(request);
}

static HtmxResponse *
handle_remove(HtmxRequest *request, GHashTable *params, gpointer user_data)
{
	Work *work = work_for(params, ACT_REMOVE);

	if (work == NULL)
		return no_source(request);
	if (!axis_web_storage_form_yes(request, "confirm")) {
		work_free(work);
		return axis_web_error_respond_link(request, 400, "Not removed", "Tick the box to remove the source.",
			AXIS_BOOKS_SOURCES_PATH, "Open Book sources");
	}
	return start(request, user_data, work);
}

/* IRC's forms. */
static HtmxResponse *
start_irc(
	HtmxRequest *request,
	gpointer     user_data,
	Act          act
){
	static const gchar *const names[] = { "nickname", "network", "channel", "search_bot", "list_bot" };
	Work *work = g_new0(Work, 1);
	guint i;

	work->act = act;
	work->revision = number_of(htmx_request_get_form_value(request, "revision"));
	/* (A form without it is of no card that is there: -1 is no number of saves.) */
	work->settings.saves = number_of(htmx_request_get_form_value(request, "saves"));
	work->stop_us = number_of(htmx_request_get_form_value(request, "stop"));
	if (act == ACT_IRC_SETTINGS) {
		for (i = 0; i < G_N_ELEMENTS(names); i++)
			work->words[i] = g_strdup(htmx_request_get_form_value(request, names[i]));
		work->settings.nickname = work->words[0];
		work->settings.network = work->words[1];
		work->settings.channel = work->words[2];
		work->settings.search_bot = work->words[3];
		work->settings.list_bot = work->words[4];
		work->settings.searches_day = number_of(htmx_request_get_form_value(request, "searches_day"));
		work->settings.files_day = number_of(htmx_request_get_form_value(request, "files_day"));
	} else if (act == ACT_IRC_TRUST) {
		work->text = g_strdup(htmx_request_get_form_value(request, "sha256"));
	} else if (act == ACT_IRC_UNTRUST) {
		work->id = number_of(htmx_request_get_form_value(request, "certificate"));
	}
	return start(request, user_data, work);
}

static HtmxResponse *
handle_irc_settings(HtmxRequest *request, GHashTable *params, gpointer user_data)
{
	(void)params;
	return start_irc(request, user_data, ACT_IRC_SETTINGS);
}

static HtmxResponse *
handle_irc_on(HtmxRequest *request, GHashTable *params, gpointer user_data)
{
	(void)params;
	return start_irc(request, user_data, ACT_IRC_ON);
}

static HtmxResponse *
handle_irc_off(HtmxRequest *request, GHashTable *params, gpointer user_data)
{
	(void)params;
	return start_irc(request, user_data, ACT_IRC_OFF);
}

static HtmxResponse *
handle_irc_try(HtmxRequest *request, GHashTable *params, gpointer user_data)
{
	(void)params;
	return start_irc(request, user_data, ACT_IRC_TRY);
}

static HtmxResponse *
handle_irc_trust(HtmxRequest *request, GHashTable *params, gpointer user_data)
{
	(void)params;
	return start_irc(request, user_data, ACT_IRC_TRUST);
}

static HtmxResponse *
handle_irc_untrust(HtmxRequest *request, GHashTable *params, gpointer user_data)
{
	(void)params;
	return start_irc(request, user_data, ACT_IRC_UNTRUST);
}

void
axis_books_sources_register(
	AxisBooks *self,
	AxisWeb   *web
){
	axis_web_route_full(web, HTMX_METHOD_GET, AXIS_BOOKS_SOURCES_PATH, AXIS_WEB_ROUTE_ADMIN, handle_page, self);
	axis_web_route_full(web, HTMX_METHOD_POST, AXIS_BOOKS_SOURCES_PATH "/install", AXIS_WEB_ROUTE_ADMIN, handle_install,
		self);
	axis_web_route_full(web, HTMX_METHOD_POST, AXIS_BOOKS_SOURCES_PATH "/shipped", AXIS_WEB_ROUTE_ADMIN, handle_shipped,
		self);
	/* (Before those with an id in its place.) */
	axis_web_route_full(web, HTMX_METHOD_POST, AXIS_BOOKS_IRC_PATH "/settings", AXIS_WEB_ROUTE_ADMIN, handle_irc_settings, self);
	axis_web_route_full(web, HTMX_METHOD_POST, AXIS_BOOKS_IRC_PATH "/on", AXIS_WEB_ROUTE_ADMIN, handle_irc_on, self);
	axis_web_route_full(web, HTMX_METHOD_POST, AXIS_BOOKS_IRC_PATH "/off", AXIS_WEB_ROUTE_ADMIN, handle_irc_off, self);
	axis_web_route_full(web, HTMX_METHOD_POST, AXIS_BOOKS_IRC_PATH "/try", AXIS_WEB_ROUTE_ADMIN, handle_irc_try, self);
	axis_web_route_full(web, HTMX_METHOD_POST, AXIS_BOOKS_IRC_PATH "/trust", AXIS_WEB_ROUTE_ADMIN, handle_irc_trust, self);
	axis_web_route_full(web, HTMX_METHOD_POST, AXIS_BOOKS_IRC_PATH "/untrust", AXIS_WEB_ROUTE_ADMIN, handle_irc_untrust, self);
	axis_web_route_full(web, HTMX_METHOD_POST, AXIS_BOOKS_SOURCES_PATH "/:id/host", AXIS_WEB_ROUTE_ADMIN, handle_host,
		self);
	axis_web_route_full(web, HTMX_METHOD_POST, AXIS_BOOKS_SOURCES_PATH "/:id/key", AXIS_WEB_ROUTE_ADMIN, handle_key, self);
	axis_web_route_full(web, HTMX_METHOD_POST, AXIS_BOOKS_SOURCES_PATH "/:id/limits", AXIS_WEB_ROUTE_ADMIN, handle_limits,
		self);
	axis_web_route_full(web, HTMX_METHOD_POST, AXIS_BOOKS_SOURCES_PATH "/:id/on", AXIS_WEB_ROUTE_ADMIN, handle_on, self);
	axis_web_route_full(web, HTMX_METHOD_POST, AXIS_BOOKS_SOURCES_PATH "/:id/off", AXIS_WEB_ROUTE_ADMIN, handle_off, self);
	axis_web_route_full(web, HTMX_METHOD_POST, AXIS_BOOKS_SOURCES_PATH "/:id/remove", AXIS_WEB_ROUTE_ADMIN, handle_remove,
		self);
}
