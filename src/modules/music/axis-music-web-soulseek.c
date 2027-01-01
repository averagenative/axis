/*
 * axis-music-web-soulseek.c - Soulseek on Music settings: its card, the page
 * that confirms the account, the page of a stop, and Allow again
 * SPDX-License-Identifier: AGPL-3.0-or-later
 *
 *   POST /music/settings/soulseek           the card's Save
 *   POST /music/settings/soulseek/test      Try the connection
 *   GET  /music/settings/soulseek/account   under which account Axis will act
 *   POST /music/settings/soulseek/account   Use this account
 *   GET  /music/settings/soulseek/stop      what stopped Soulseek
 *   POST /music/settings/soulseek/stop      Switch Soulseek on again
 *   GET  /music/settings/soulseek/allow     Allow again, asked
 *   POST /music/settings/soulseek/allow     Allow this person again
 *   GET  /music/albums/:id/soulseek         its part of Search by hand (a fragment)
 *
 * (add-music-module, stage 8, task 10.15; design.md section 15, "Pages".)
 * Administrators only, but for the last.  A GET changes nothing.  Only the account's page and
 * what a person presses here ask slskd for anything, and nothing of that
 * reaches the Soulseek network: that is the job's alone, once the switch is on
 * and the account confirmed.  The switch is never on by this page alone: it
 * goes through the account's page, and after a stop through the stop's.
 *
 * The account's name is on its one page and nowhere else: not stored, not
 * logged.  A peer's name and words are strangers' text, in text nodes, and an
 * address names a peer by a digest.
 */

#include "modules/music/axis-music-soulseek-private.h"

#include <string.h>

#include "core/axis-error.h"
#include "download/axis-download-slskd.h"
#include "web/axis-web-action-row.h"
#include "web/axis-web-auth-private.h"
#include "web/axis-web-browser-private.h"
#include "web/axis-web-downloads-private.h"
#include "web/axis-web-place.h"
#include "web/axis-web-private.h"
#include "web/axis-web-storage-private.h"
#include "web/axis-web-table.h"
#include "web/axis-web-text.h"

#define ADD axis_web_storage_add

#define SETTINGS_PAGE "/music/settings"
#define CARD          "soulseek"
#define BASE          "/music/settings/soulseek"

/* A name that the account's page shows is carried in its form. */
#define MAX_ACCOUNT 256

/* The card's numbers, in the order of the form. */
static const struct
{
	const gchar *field;
	const gchar *key;
	const gchar *label;
	const gchar *usual;
	gint64       fallback;
	const gchar *help;
} numbers[] = {
	{ "hour", AXIS_MUSIC_SETTING_SOULSEEK_HOUR, "Searches in an hour", "10", 10,
	  "From 1 to 20. Every search counts, a person's and the schedule's. The schedule uses at most half of them." },
	{ "day", AXIS_MUSIC_SETTING_SOULSEEK_DAY, "Searches in a day", "100", 100,
	  "From 1 to 200, for the day from 00:00 UTC. The schedule uses at most half of them." },
	{ "fetches", AXIS_MUSIC_SETTING_SOULSEEK_FETCHES, "Folders asked for in a day", "10", 10,
	  "From 1 to 20, for the day from 00:00 UTC. The schedule uses at most half of them." },
	{ "queue", AXIS_MUSIC_SETTING_SOULSEEK_QUEUE, "Wait in a person's queue, in minutes", "120", 120,
	  "From 15 to 720. A folder that waits so long with no song coming is given up, and the next release is taken." },
	{ "retry", AXIS_MUSIC_SETTING_SOULSEEK_RETRY, "Days before a failed folder is tried again", "7", 7,
	  "From 1 to 90. It holds for a folder that failed by the fault of the person who shares it." }
};

struct _AxisMusicWebSoulseek
{
	AxisMusicSoulseek      *source;
	AxisMusicSoulseekToday  today;
	gint64                  values[G_N_ELEMENTS(numbers)];
	gint64                  now_us;
	GPtrArray              *clients;	/* AxisDownloadClientInfo, of the kind slskd */
	GPtrArray              *bans;
	gchar                  *refused;	/* (nullable) why the form was not saved */
};

void
axis_music_web_soulseek_free(AxisMusicWebSoulseek *view)
{
	if (view == NULL)
		return;
	g_clear_pointer(&view->source, axis_music_soulseek_free);
	g_clear_pointer(&view->clients, g_ptr_array_unref);
	g_clear_pointer(&view->bans, g_ptr_array_unref);
	g_free(view->refused);
	g_free(view);
}

G_DEFINE_AUTOPTR_CLEANUP_FUNC(AxisMusicWebSoulseek, axis_music_web_soulseek_free)

AxisMusicWebSoulseek *
axis_music_web_soulseek_load(
	AxisMusic  *self,
	GError    **error
){
	g_autoptr(AxisMusicWebSoulseek) view = g_new0(AxisMusicWebSoulseek, 1);
	guint i;

	if (!axis_downloads_list_clients(self->downloads, &view->clients, error) ||
	    !axis_music_soulseek_get(self, &view->source, error) || !axis_music_soulseek_today(self, &view->today, error) ||
	    !axis_music_soulseek_bans(self, NULL, &view->bans, error) ||
	    !axis_music_soulseek_now(self, NULL, &view->now_us, error))
		return NULL;
	for (i = view->clients->len; i > 0; i--) {
		const AxisDownloadClientInfo *client = g_ptr_array_index(view->clients, i - 1);

		if (g_strcmp0(client->kind, AXIS_DOWNLOAD_SLSKD_NAME) != 0)
			g_ptr_array_remove_index(view->clients, i - 1);
	}
	for (i = 0; i < G_N_ELEMENTS(numbers); i++)
		view->values[i] = axis_music_soulseek_limit(self, numbers[i].key, numbers[i].fallback);
	return g_steal_pointer(&view);
}

static const AxisDownloadClientInfo *
chosen_client(const AxisMusicWebSoulseek *view)
{
	guint i;

	for (i = 0; i < view->clients->len; i++) {
		const AxisDownloadClientInfo *client = g_ptr_array_index(view->clients, i);

		if (client->id == view->source->client_id)
			return client;
	}
	return NULL;
}

/* ── Pieces ─────────────────────────────────────────────────────── */

/* A line with a link to another site, in a tab of its own. */
static HtmxNode *
outside_line(
	const gchar *css,
	const gchar *before,
	const gchar *href,
	const gchar *label,
	const gchar *after
){
	HtmxNode *line = axis_web_storage_text(css, before);
	HtmxA *link = htmx_a_new_with_href(href);
	HtmxSpan *tail = htmx_span_new();

	htmx_node_set_text_content(HTMX_NODE(link), label);
	htmx_a_set_target(link, "_blank");
	htmx_a_set_rel(link, "noreferrer noopener");
	htmx_node_set_text_content(HTMX_NODE(tail), after);
	ADD(line, link);
	ADD(line, tail);
	return line;
}

static HtmxNode *
list_of(
	gboolean            ordered,
	const gchar *const *items,
	guint               n
){
	HtmxNode *list = ordered ? HTMX_NODE(htmx_ol_new()) : HTMX_NODE(htmx_ul_new());
	guint i;

	for (i = 0; i < n; i++) {
		HtmxNode *item = HTMX_NODE(htmx_li_new());

		htmx_node_set_text_content(item, items[i]);
		ADD(list, item);
	}
	return list;
}

/* More of a line, and a stranger's text in it: quoted, so that no name is taken
 * for a word of Axis's, and with its own direction. */
static void
say(
	HtmxNode    *line,
	const gchar *text
){
	HtmxNode *span = HTMX_NODE(htmx_span_new());

	htmx_node_set_text_content(span, text);
	ADD(line, span);
}

static void
say_quoted(
	HtmxNode    *line,
	const gchar *text
){
	HtmxNode *words = HTMX_NODE(htmx_bdi_new());

	say(line, "\"");
	ADD(words, axis_web_breakable(text));
	ADD(line, words);
	say(line, "\"");
}

/* A SHA-256 as the pages write one. */
static gboolean
is_digest(const gchar *text)
{
	return text != NULL && strlen(text) == 64 && strspn(text, "0123456789abcdef") == 64;
}

static HtmxNode *
page_heading(const gchar *text)
{
	HtmxNode *heading = HTMX_NODE(htmx_h1_new());

	htmx_node_set_text_content(heading, text);
	return heading;
}

static HtmxNode *
switch_box(
	const gchar *id,
	const gchar *name,
	const gchar *label,
	gboolean     on
){
	HtmxDiv *field = htmx_div_new();
	HtmxInput *box = htmx_input_new(HTMX_INPUT_CHECKBOX);
	HtmxLabel *text = htmx_label_new_for(id);

	htmx_element_add_class(HTMX_ELEMENT(field), "field-check");
	htmx_element_set_id(HTMX_ELEMENT(box), id);
	htmx_input_set_name(box, name);
	htmx_input_set_value(box, "yes");
	if (on)
		htmx_element_set_attribute(HTMX_ELEMENT(box), "checked", "checked");
	htmx_node_set_text_content(HTMX_NODE(text), label);
	ADD(field, box);
	ADD(field, text);
	return HTMX_NODE(field);
}

/* "Try the connection", back to @from ("card", "account" or "stop"). */
static void
add_test(
	AxisWebActionRow *row,
	const gchar      *from
){
	HtmxNode *form = axis_web_action_row_post(row, AXIS_WEB_ACTION_PLAIN, BASE "/test", "Try the connection");

	ADD(form, axis_web_auth_hidden("from", from));
}

/* ── What the state is, in words ────────────────────────────────── */

/* What slskd does about a login that is lost, as it said at the last read. */
static gchar *
slskd_says(const AxisMusicSoulseek *source)
{
	switch (source->seen) {
	case AXIS_MUSIC_SOULSEEK_LOGGED_IN:
		return g_strdup("slskd is logged in to Soulseek.");
	case AXIS_MUSIC_SOULSEEK_NO_ANSWER:
		return g_strdup("slskd does not answer, so it says nothing.");
	case AXIS_MUSIC_SOULSEEK_LOGGED_OUT:
		if (g_strcmp0(source->watchdog, "vpn") == 0)
			return g_strdup("slskd is not logged in: it waits for its VPN.");
		if (g_strcmp0(source->watchdog, "trying") == 0)
			return g_strdup("slskd is not logged in, and is trying to connect or to log in now.");
		if (g_strcmp0(source->watchdog, "on") == 0) {
			g_autofree gchar *next = axis_web_format_time(source->next_attempt_us, NULL);

			return next[0] != '\0' ? g_strdup_printf("slskd is not logged in, and tries again at %s.", next) :
				g_strdup("slskd is not logged in, and tries again by itself.");
		}
		return g_strdup("slskd is not logged in and does not try again by itself, because its login was refused, another "
			"client logged in under the same name, or someone disconnected it.");
	default:
		return g_strdup("Axis has not read what slskd says yet.");
	}
}

/* When a loss that goes on stops the source. */
static gint64
stops_at(const AxisMusicSoulseek *source)
{
	gint64 after = source->lost_us < source->half_until_us ? AXIS_MUSIC_SOULSEEK_LOSS_SHORT_S : AXIS_MUSIC_SOULSEEK_LOSS_LONG_S;

	return source->lost_us + after * G_USEC_PER_SEC;
}

/* The badge's word, and in *@text what it means now. */
static const gchar *
state_of(
	const AxisMusicWebSoulseek  *view,
	gchar                      **text,
	const gchar                **css
){
	const AxisMusicSoulseek *source = view->source;
	g_autofree gchar *when = NULL;

	*css = "badge-warn";
	if (!source->on) {
		*css = "badge-note";
		*text = g_strdup(source->stopped_us != 0 ? "Nothing is sent. Soulseek was stopped before it was switched off: "
			"switching it on opens the page of that stop first." : "Nothing is sent to slskd or to Soulseek.");
		return "Off";
	}
	if (source->stopped_us != 0) {
		when = axis_web_format_time(source->stopped_us, "");
		*css = "badge-failed";
		*text = g_strdup_printf("Stopped since %s: nothing is sent. Review the stop to switch it on again, or switch it off "
			"here.", when);
		return "Stopped";
	}
	if (source->client_id == 0) {
		*text = g_strdup("Nothing is sent: choose the slskd that Axis asks.");
		return "No slskd chosen";
	}
	if (!source->client_on) {
		*text = g_strdup("Nothing is sent: its slskd client is switched off on Download clients.");
		return "slskd switched off";
	}
	if (!source->confirmed) {
		*text = g_strdup("Nothing is sent: another slskd was chosen, or its address, base path or key changed, and no one has "
			"confirmed the Soulseek account that it uses. Confirm the account to go on.");
		return "Waits for you";
	}
	if (source->seen == AXIS_MUSIC_SOULSEEK_NOT_READ) {
		*text = g_strdup("Axis reads slskd's state within a minute or two.");
		return "Starting";
	}
	if (source->seen != AXIS_MUSIC_SOULSEEK_LOGGED_IN) {
		g_autofree gchar *stop = axis_web_format_time(stops_at(source), "");
		g_autofree gchar *says = slskd_says(source);
		gboolean out = source->seen == AXIS_MUSIC_SOULSEEK_LOGGED_OUT;

		when = axis_web_format_time(source->lost_us, "");
		*text = g_strdup_printf("%s since %s. %s Nothing is sent meanwhile. If it is not logged in again by %s, Axis stops "
			"Soulseek until you switch it on again.", out ? "slskd is not logged in to Soulseek" : "slskd does not answer",
			when, out ? says : "", stop);
		return out ? "Not logged in" : "Not answering";
	}
	if (source->rest_until_us > view->now_us) {
		when = axis_web_format_time(source->rest_until_us, "");
		*text = g_strdup_printf("Resting until %s: nobody answered the last %d searches. If nobody answers the first search "
			"after it either, Axis stops Soulseek.", when, AXIS_MUSIC_SOULSEEK_SILENT);
		return "Resting";
	}
	if (source->quiet_until_us > view->now_us) {
		when = axis_web_format_time(source->quiet_until_us, "");
		*text = g_strdup_printf("slskd is logged in again. Axis waits until %s before it asks for anything.", when);
		return "Waiting";
	}
	if (source->failing_until_us > view->now_us) {
		when = axis_web_format_time(source->failing_until_us, "");
		*text = g_strdup_printf("slskd failed the last %u searches, so the next one is made after %s.", source->failures, when);
		return "Waiting";
	}
	*css = "badge-succeeded";
	*text = g_strdup("slskd is logged in to Soulseek.");
	return "Working";
}

static gchar *
today_line(const AxisMusicSoulseekToday *t)
{
#define N G_GINT64_FORMAT
	return g_strdup_printf("%" N " of %" N " searches today, %" N " of %" N " in the last hour, %" N " of %" N " folders; of "
		"which the schedule's: %" N " of %" N " searches today, %" N " of %" N " in the last hour, %" N " of %" N " folders",
		t->day, t->per_day, t->hour, t->per_hour, t->fetches, t->per_fetches, t->day_schedule, t->per_day / 2,
		t->hour_schedule, t->per_hour / 2, t->fetches_schedule, t->per_fetches / 2);
#undef N
}

static gchar *
shares_line(const AxisMusicSoulseek *source)
{
	if (source->shared_folders < 0 || source->shared_files < 0)
		return g_strdup("Not known yet. What is shared is set in slskd, and Axis never changes it.");
	return g_strdup_printf("slskd shares %" G_GINT64_FORMAT " %s and %" G_GINT64_FORMAT " %s. Some people on Soulseek limit or "
		"refuse those who share nothing. What is shared is set in slskd, and Axis never changes it.", source->shared_folders,
		source->shared_folders == 1 ? "folder" : "folders", source->shared_files, source->shared_files == 1 ? "file" :
		"files");
}

/* ── The card ───────────────────────────────────────────────────── */

static const struct
{
	const gchar *key;
	gboolean     error;
	const gchar *text;
} messages[] = {
	{ "soulseek-saved", FALSE, "Saved." },
	{ "soulseek-on", FALSE, "Search Soulseek is on. Search now on an album asks Soulseek when the indexers have no release of "
	  "a format that its profile prefers." },
	{ "soulseek-confirmed", FALSE, "The account is confirmed. Soulseek is still stopped: review the stop to switch it on "
	  "again." },
	{ "soulseek-tested", FALSE, "The connection was tried: the result is beside slskd, below." },
	{ "soulseek-no-client", TRUE, "No slskd is chosen: add one on Download clients, choose it here and save." },
	{ "soulseek-resumed", FALSE, "Soulseek is switched on again. Axis waits 10 minutes before it asks for anything, and uses "
	  "half the day's budget for 24 hours." },
	{ "soulseek-allowed", FALSE, "Axis may use that person's folders again." }
};

static HtmxNode *
done_line(HtmxRequest *request)
{
	const gchar *done = htmx_request_get_query_param(request, "done");
	guint i;

	for (i = 0; done != NULL && i < G_N_ELEMENTS(messages); i++) {
		if (strcmp(done, messages[i].key) == 0)
			return axis_web_storage_text(messages[i].error ? "notice notice-warning" : "notice notice-ok", messages[i].text);
	}
	return NULL;
}

static HtmxNode *
client_field(const AxisMusicWebSoulseek *view)
{
	HtmxDiv *field = htmx_div_new();
	HtmxLabel *label = htmx_label_new_for("soulseek-client");
	HtmxSelect *select = htmx_select_new_with_name("client");
	HtmxOption *none = htmx_option_new_with_value("0", "None");
	guint i;

	htmx_element_add_class(HTMX_ELEMENT(field), "field");
	htmx_node_set_text_content(HTMX_NODE(label), "slskd that Axis asks");
	htmx_element_set_id(HTMX_ELEMENT(select), "soulseek-client");
	ADD(select, none);
	for (i = 0; i < view->clients->len; i++) {
		const AxisDownloadClientInfo *client = g_ptr_array_index(view->clients, i);
		g_autofree gchar *id = int_text(client->id);
		g_autofree gchar *name = client->enabled ? g_strdup(client->name) : g_strdup_printf("%s (switched off)",
			client->name);
		HtmxOption *option = htmx_option_new_with_value(id, name);

		/* (The one there is, for who chooses for the first time.) */
		if (client->id == view->source->client_id || (view->source->client_id == 0 && view->clients->len == 1))
			htmx_option_set_selected(option, TRUE);
		ADD(select, option);
	}
	ADD(field, label);
	ADD(field, select);
	ADD(field, axis_web_storage_text("help", "A download client of the kind slskd. Its address and its API key are set on "
		"Download clients."));
	return HTMX_NODE(field);
}

/* What a person should know before the schedule's switch (question 27). */
static HtmxNode *
schedule_facts(void)
{
	HtmxNode *box = HTMX_NODE(htmx_div_new());

	htmx_element_set_id(HTMX_ELEMENT(box), "soulseek-schedule-facts");
	ADD(box, axis_web_storage_text("help", "Before you switch the schedule on:"));
	ADD(box, outside_line("help", "Soulseek's rules say: \"Spammers, automated clients (robot/bot), combinations of such, or "
		"scripts otherwise failing to implement the full range of Soulseek features are not allowed to connect to the Soulseek "
		"service.\" Read them: ", AXIS_WEB_SOULSEEK_RULES_URL, "Soulseek's rules", "."));
	ADD(box, axis_web_storage_text("help", "slskd sends no wishlist search, which is Soulseek's own way for searches that a "
		"program repeats. So each scheduled search reaches the server as an ordinary one, like a search that you typed. Axis "
		"makes at most one every 12 minutes, the pace that Soulseek gives wishlist searches."));
	ADD(box, axis_web_storage_text("help", "The account is your own. If Soulseek's server ends its access, you lose it for your "
		"own use too. Whether to switch the schedule on is your decision."));
	return box;
}

static HtmxNode *
bans_table(
	HtmxRequest     *request,
	const GPtrArray *bans
){
	static const AxisWebColumn columns[] = {
		{ "Person", AXIS_WEB_COL_NAME },
		{ "Their words", AXIS_WEB_COL_WIDE },
		{ "When", AXIS_WEB_COL_DATE },
		{ "", AXIS_WEB_COL_ACTIONS },
		{ NULL, 0 }
	};
	HtmxNode *table = axis_web_table_new("soulseek-bans", columns);
	HtmxNode *body = HTMX_NODE(htmx_tbody_new());
	guint i;

	for (i = 0; i < bans->len; i++) {
		const AxisMusicSoulseekBan *ban = g_ptr_array_index(bans, i);
		g_autofree gchar *href = g_strdup_printf(BASE "/allow?peer=%s", ban->key);
		g_autofree gchar *when = axis_web_format_time(ban->banned_us, "");
		AxisWebActionRow *actions = axis_web_action_row_new(request);
		HtmxNode *row = HTMX_NODE(htmx_tr_new());
		HtmxNode *cell = HTMX_NODE(htmx_td_new());
		HtmxNode *name = HTMX_NODE(htmx_bdi_new());
		HtmxNode *words = HTMX_NODE(htmx_bdi_new());

		ADD(name, axis_web_breakable(ban->shown));
		ADD(cell, name);
		ADD(row, cell);
		cell = HTMX_NODE(htmx_td_new());
		ADD(words, axis_web_breakable(ban->words != NULL ? ban->words : "None"));
		ADD(cell, words);
		ADD(row, cell);
		ADD(row, htmx_td_new_with_text(when));
		cell = HTMX_NODE(htmx_td_new());
		axis_web_action_row_link(actions, AXIS_WEB_ACTION_DANGER, href, "Allow again");
		ADD(cell, axis_web_action_row_end(actions));
		ADD(row, cell);
		ADD(body, row);
	}
	ADD(table, body);
	return table;
}

HtmxNode *
axis_music_web_soulseek_card(
	HtmxRequest                *request,
	const AxisMusicWebSoulseek *view
){
	HtmxNode *card = axis_web_storage_card("Soulseek");
	const AxisMusicSoulseek *source = view->source;
	const AxisDownloadClientInfo *client = chosen_client(view);
	HtmxNode *facts = axis_web_browser_facts_new();
	HtmxNode *form = axis_web_auth_post_form(request, BASE);
	HtmxNode *done = done_line(request);
	AxisWebActionRow *row;
	g_autofree gchar *means = NULL;
	g_autofree gchar *today = today_line(&view->today);
	g_autofree gchar *shares = shares_line(source);
	const gchar *css;
	const gchar *word = state_of(view, &means, &css);
	guint i;

	htmx_element_set_id(HTMX_ELEMENT(card), CARD);
	if (view->refused != NULL) {
		g_autofree gchar *text = g_strdup_printf("Not saved: %s.", view->refused);

		ADD(card, axis_web_storage_text("notice notice-warning", text));
	} else if (done != NULL) {
		ADD(card, done);
	}
	ADD(card, outside_line("help", "Soulseek is a network on which people share their music with each other. Axis asks it "
		"through slskd, a program that you run yourself and that is logged in with your Soulseek account. Axis asks it only "
		"when the indexers have no release of a format that the album's profile prefers, and never replaces an album that is "
		"in your library. The guide says how to set it up: ", AXIS_WEB_SOULSEEK_GUIDE_URL, AXIS_WEB_SOULSEEK_GUIDE_NAME, "."));

	axis_web_browser_fact_node(facts, "State", axis_web_browser_badge(word, css));
	axis_web_browser_fact(facts, "What that means", means);
	if (source->on && source->stopped_us == 0 && source->half_until_us > view->now_us) {
		g_autofree gchar *until = axis_web_format_time(source->half_until_us, "");
		g_autofree gchar *text = g_strdup_printf("Half the day's budget is all there is until %s, because slskd lost its login "
			"or a stop was ended. If the login is lost again before then, for 5 minutes or longer, Axis stops Soulseek.", until);

		axis_web_browser_fact(facts, "Budget", text);
	}
	if (source->on && source->stopped_us == 0 && source->fetch_failing_until_us > view->now_us) {
		g_autofree gchar *until = axis_web_format_time(source->fetch_failing_until_us, "");
		g_autofree gchar *text = g_strdup_printf("%s No folder is asked for until %s.", g_strcmp0(source->fetch_fault, "setup") ==
			0 ? "slskd is set up so that it cannot take a download of Axis's: try the connection, which says what to change." :
			"slskd failed the last folders.", until);

		axis_web_browser_fact(facts, "Folders", text);
	}
	if (client != NULL) {
		axis_web_browser_fact_node(facts, "slskd", axis_web_downloads_client_badge(client->state, client->state_message));
		if (client->state_message != NULL)
			axis_web_browser_fact(facts, "What slskd said last", client->state_message);
	}
	axis_web_browser_fact(facts, "Used", today);
	axis_web_browser_fact(facts, "Shares", shares);
	ADD(card, facts);

	row = axis_web_action_row_new(request);
	if (source->client_id != 0)
		add_test(row, "card");
	if (source->stopped_us != 0)
		axis_web_action_row_link(row, AXIS_WEB_ACTION_PLAIN, BASE "/stop", "Review the stop");
	if (source->on && source->client_on && !source->confirmed)
		axis_web_action_row_link(row, AXIS_WEB_ACTION_PLAIN, BASE "/account", "Confirm the account");
	if (axis_web_action_row_is_empty(row))
		axis_web_action_row_free(row);
	else
		ADD(card, axis_web_action_row_end(row));

	if (view->clients->len == 0) {
		HtmxNode *line = axis_web_storage_text("notice", "No slskd has been added yet. Add it first, with the API key that you "
			"make for Axis: ");

		ADD(line, axis_web_browser_link("/downloads/clients", "Download clients"));
		ADD(card, line);
	}
	htmx_element_add_class(HTMX_ELEMENT(form), "form");
	ADD(form, switch_box("soulseek-on", "on", "Search Soulseek", source->on));
	ADD(form, axis_web_storage_text("help", "Search now and Search by hand may then ask Soulseek. Before this is switched on, a "
		"page names the account that slskd is logged in with and asks you to confirm it. Nothing is sent before that."));
	ADD(form, switch_box("soulseek-schedule", "schedule", "Search Soulseek on the schedule", source->on_schedule));
	ADD(form, axis_web_storage_text("help", "Axis may then also ask Soulseek by itself for the albums that it still looks for. "
		"It does nothing while Search Soulseek is off."));
	ADD(form, schedule_facts());
	ADD(form, client_field(view));
	for (i = 0; i < G_N_ELEMENTS(numbers); i++) {
		g_autofree gchar *id = g_strdup_printf("soulseek-%s", numbers[i].field);
		const gchar *typed = view->refused != NULL ? htmx_request_get_form_value(request, numbers[i].field) : NULL;
		g_autofree gchar *value = typed != NULL && strlen(typed) <= 20 && g_utf8_validate(typed, -1, NULL) ? g_strdup(typed) :
			int_text(view->values[i]);

		ADD(form, axis_web_storage_text_field(id, numbers[i].label, numbers[i].field, value, numbers[i].usual,
			numbers[i].help));
	}
	ADD(form, axis_web_auth_button("Save", "button-primary"));
	ADD(card, form);

	if (view->bans->len > 0) {
		HtmxNode *title = HTMX_NODE(htmx_h3_new());

		htmx_node_set_text_content(title, "People who banned your account");
		ADD(card, title);
		ADD(card, axis_web_storage_text("help", "Axis asks these people for nothing, and uses none of their folders. Three bans "
			"within 30 days stop Soulseek."));
		ADD(card, bans_table(request, view->bans));
	}
	return card;
}

/* ── Save ───────────────────────────────────────────────────────── */

typedef struct
{
	gboolean              on;
	gboolean              schedule;
	gint64                client_id;
	gchar                *values[G_N_ELEMENTS(numbers)];	/* nullable: not posted */
	gchar                *refused;
	const gchar          *next;	/* the page that comes before it is on; NULL: none */
	gboolean              was_on;
	AxisMusicWebSoulseek *view;
	GError               *error;
} SaveWork;

static void
save_work_free(gpointer data)
{
	SaveWork *work = data;
	guint i;

	for (i = 0; i < G_N_ELEMENTS(numbers); i++)
		g_free(work->values[i]);
	g_free(work->refused);
	axis_music_web_soulseek_free(work->view);
	g_clear_error(&work->error);
	g_free(work);
}

/* Whether @changes were stored; *@refused says why a value was not taken. */
static gboolean
store(
	AxisMusic                *self,
	const AxisSettingChange  *changes,
	guint                     n,
	gchar                   **refused,
	GError                  **error
){
	g_autoptr(GPtrArray) problems = NULL;
	g_autoptr(GError) local = NULL;

	if (axis_settings_set_many(self->settings, changes, n, NULL, &problems, &local))
		return TRUE;
	if (g_error_matches(local, AXIS_ERROR, AXIS_ERROR_SETTING) && refused != NULL)
		*refused = g_strdup(local->message);
	else
		g_propagate_error(error, g_steal_pointer(&local));
	return FALSE;
}

static gboolean
switch_on(
	AxisMusic  *self,
	GError    **error
){
	AxisSettingChange change;

	memset(&change, 0, sizeof(change));
	change.key = AXIS_MUSIC_SETTING_SOULSEEK;
	change.text = "true";
	return store(self, &change, 1, NULL, error) && axis_music_soulseek_start(self, error);
}

static void
save_run(
	AxisMusic *self,
	gpointer   data
){
	SaveWork *work = data;
	g_autoptr(AxisMusicSoulseek) source = NULL;
	AxisSettingChange changes[G_N_ELEMENTS(numbers) + 2];
	guint n = 0;
	guint i;

	if (self->downloads == NULL || self->settings == NULL) {
		g_set_error_literal(&work->error, AXIS_MUSIC_ERROR, AXIS_MUSIC_ERROR_UNUSABLE, "this Axis has no download clients");
		return;
	}
	if (work->on && work->client_id == 0)
		work->refused = g_strdup("choose the slskd that Axis asks before you switch Search Soulseek on");
	memset(changes, 0, sizeof(changes));
	for (i = 0; i < G_N_ELEMENTS(numbers); i++) {
		if (work->values[i] == NULL)
			continue;
		changes[n].key = numbers[i].key;
		changes[n++].text = work->values[i];
	}
	changes[n].key = AXIS_MUSIC_SETTING_SOULSEEK_SCHEDULE;
	changes[n++].text = work->schedule ? "true" : "false";
	/* Off at once.  On only below, once nothing stands before it. */
	if (!work->on) {
		changes[n].key = AXIS_MUSIC_SETTING_SOULSEEK;
		changes[n++].text = "false";
	}
	if (work->refused == NULL && !axis_music_soulseek_get(self, &source, &work->error))
		return;
	if (work->refused != NULL || !store(self, changes, n, &work->refused, &work->error)) {
		if (work->error == NULL)
			work->view = axis_music_web_soulseek_load(self, &work->error);
		if (work->view != NULL)
			work->view->refused = g_strdup(work->refused);
		return;
	}
	work->was_on = source->on;
	if (work->client_id != source->client_id && !axis_music_soulseek_choose_client(self, work->client_id, &work->error))
		return;
	if (!work->on)
		return;
	g_clear_pointer(&source, axis_music_soulseek_free);
	if (!axis_music_soulseek_get(self, &source, &work->error))
		return;
	if (source->stopped_us != 0 && !work->was_on)
		work->next = BASE "/stop";
	else if (!source->confirmed)
		work->next = BASE "/account";
	else if (!work->was_on)
		(void)switch_on(self, &work->error);
}

static HtmxResponse *
save_done(
	AxisMusic   *self,
	HtmxRequest *request,
	gpointer     data
){
	SaveWork *work = data;

	(void)self;
	if (g_error_matches(work->error, AXIS_MUSIC_ERROR, AXIS_MUSIC_ERROR_NOT_FOUND))
		return axis_web_error_respond(request, 400, "Not saved", "That slskd is not among the download clients any more. Go "
			"back to Music settings and choose another.");
	if (work->error != NULL)
		return axis_web_internal_error(request, work->error);
	if (work->view != NULL) {
		g_autoptr(HtmxDiv) content = htmx_div_new();
		HtmxResponse *response;

		ADD(content, page_heading("Music settings"));
		ADD(content, axis_music_web_soulseek_card(request, work->view));
		ADD(content, axis_web_browser_link(SETTINGS_PAGE, "Back to Music settings"));
		response = axis_web_page_respond(request, "Music settings", HTMX_NODE(content));
		htmx_response_set_status(response, 400);
		return response;
	}
	axis_web_storage_audit(request, "the settings of Soulseek changed (%s)", work->next != NULL ? "to be switched on" :
		work->on ? "on" : "off");
	if (work->next != NULL)
		return axis_web_place_redirect(request, work->next, NULL, NULL);
	return axis_web_place_redirect(request, SETTINGS_PAGE, work->on && !work->was_on ? "soulseek-on" : "soulseek-saved", CARD);
}

static HtmxResponse *
handle_save(HtmxRequest *request, GHashTable *params, gpointer user_data)
{
	SaveWork *work = g_new0(SaveWork, 1);
	guint64 client = 0;
	guint i;

	(void)params;
	work->on = axis_web_storage_form_yes(request, "on");
	work->schedule = axis_web_storage_form_yes(request, "schedule");
	if (axis_web_storage_form_u64(request, "client", &client) && client <= G_MAXINT64)
		work->client_id = (gint64)client;
	for (i = 0; i < G_N_ELEMENTS(numbers); i++) {
		const gchar *value = htmx_request_get_form_value(request, numbers[i].field);

		work->values[i] = value != NULL ? g_strstrip(g_strdup(value)) : NULL;
	}
	return axis_music_web_dispatch(user_data, request, save_run, save_done, work, save_work_free);
}

/* ── Try the connection ─────────────────────────────────────────── */

typedef struct
{
	const gchar *page;
	gboolean     no_client;
	GError      *error;
} TestWork;

static void
test_work_free(gpointer data)
{
	TestWork *work = data;

	g_clear_error(&work->error);
	g_free(work);
}

static void
test_run(
	AxisMusic *self,
	gpointer   data
){
	TestWork *work = data;
	g_autoptr(AxisMusicSoulseek) source = NULL;

	if (!axis_music_soulseek_get(self, &source, &work->error))
		return;
	if (source->client_id == 0) {
		work->no_client = TRUE;
		return;
	}
	if (!axis_downloads_test_client(self->downloads, source->client_id, NULL, &work->error))
		return;
	/* A source that is off and was not stopped is not looked at: a loss seen
	 * now would count from now, and stop it the day it is switched on. */
	if (source->client_on && (source->on || source->stopped_us != 0))
		(void)axis_music_soulseek_look_at(self, source->client_id, NULL, &work->error);
}

static HtmxResponse *
test_done(
	AxisMusic   *self,
	HtmxRequest *request,
	gpointer     data
){
	TestWork *work = data;

	(void)self;
	if (work->error != NULL && !g_error_matches(work->error, AXIS_DOWNLOAD_ERROR, AXIS_DOWNLOAD_ERROR_NOT_FOUND))
		return axis_web_internal_error(request, work->error);
	if (work->no_client || work->error != NULL)
		return axis_web_place_redirect(request, SETTINGS_PAGE, "soulseek-no-client", CARD);
	if (work->page != NULL)
		return axis_web_place_redirect(request, work->page, "tested", NULL);
	return axis_web_place_redirect(request, SETTINGS_PAGE, "soulseek-tested", CARD);
}

static HtmxResponse *
handle_test(HtmxRequest *request, GHashTable *params, gpointer user_data)
{
	const gchar *from = htmx_request_get_form_value(request, "from");
	TestWork *work = g_new0(TestWork, 1);

	(void)params;
	work->page = g_strcmp0(from, "account") == 0 ? BASE "/account" : g_strcmp0(from, "stop") == 0 ? BASE "/stop" : NULL;
	return axis_music_web_dispatch(user_data, request, test_run, test_done, work, test_work_free);
}

/* ── The account ────────────────────────────────────────────────── */

typedef struct
{
	gboolean  confirm;
	gchar    *shown;	/* the name that the page showed */
	gchar    *seen;		/* and of which slskd: slskd_digest() */
	gchar    *user;
	AxisMusicSoulseek *source;
	gchar    *account;	/* (nullable) the name by now */
	gchar    *problem;	/* (nullable) why none can be confirmed */
	gboolean  changed;
	gboolean  done;
	GError   *error;
} AccountWork;

static void
account_work_free(gpointer data)
{
	AccountWork *work = data;

	g_free(work->shown);
	g_free(work->seen);
	g_free(work->user);
	g_free(work->account);
	g_free(work->problem);
	g_clear_pointer(&work->source, axis_music_soulseek_free);
	g_clear_error(&work->error);
	g_free(work);
}

/* The slskd that the page's account was read of: which client it is, where, and
 * when its key was set. */
static gchar *
slskd_digest(const AxisMusicSoulseek *source)
{
	g_autofree gchar *text = g_strdup_printf("%" G_GINT64_FORMAT "\n%s\n%s\n%" G_GINT64_FORMAT, source->client_id,
		source->client_address != NULL ? source->client_address : "", source->client_path != NULL ? source->client_path : "",
		source->client_key_us);

	return g_compute_checksum_for_string(G_CHECKSUM_SHA256, text, -1);
}

/* The chosen slskd, and then the account that it uses. */
static void
account_read(
	AxisMusic   *self,
	AccountWork *work
){
	g_autoptr(AxisSlskdState) state = NULL;
	g_autoptr(GError) local = NULL;

	g_clear_pointer(&work->source, axis_music_soulseek_free);
	g_clear_pointer(&work->account, g_free);
	if (!axis_music_soulseek_get(self, &work->source, &work->error))
		return;
	if (work->source->client_id == 0) {
		work->problem = g_strdup("No slskd is chosen. Choose it on Music settings first.");
		return;
	}
	if (!work->source->client_on) {
		work->problem = g_strdup("The chosen slskd is switched off on Download clients.");
		return;
	}
	if (!axis_slskd_get_state(self->downloads, work->source->client_id, NULL, &state, &local) ||
	    (state->logged_in && !axis_slskd_get_account(self->downloads, work->source->client_id, NULL, &work->account, &local))) {
		if (local->domain != AXIS_DOWNLOAD_ERROR) {
			work->error = g_steal_pointer(&local);
			return;
		}
		/* (The reason is the test's to say: slskd's own words may name the
		 * account.) */
		work->problem = g_strdup("slskd did not say which account it uses: it does not answer, or it refused the key. Try the "
			"connection to see why.");
		return;
	}
	if (!state->logged_in) {
		work->problem = g_strdup("slskd is not logged in to Soulseek, so there is no account to confirm. The account's name and "
			"its password are set in slskd, not in Axis. Log slskd in, then try the connection.");
		return;
	}
	if (work->account == NULL || strlen(work->account) > MAX_ACCOUNT) {
		g_clear_pointer(&work->account, g_free);
		work->problem = g_strdup("slskd is logged in to Soulseek and does not say under which name.");
	}
}

static void
account_run(
	AxisMusic *self,
	gpointer   data
){
	AccountWork *work = data;
	g_autofree gchar *now = NULL;
	gboolean confirmed = FALSE;

	account_read(self, work);
	if (!work->confirm || work->error != NULL)
		return;
	if (work->account == NULL) {
		/* (It may not have answered because it was changed meanwhile.) */
		g_clear_pointer(&work->source, axis_music_soulseek_free);
		if (!axis_music_soulseek_get(self, &work->source, &work->error))
			return;
	}
	now = slskd_digest(work->source);
	work->changed = strcmp(now, work->seen) != 0 || (work->account != NULL && strcmp(work->account, work->shown) != 0);
	if (work->changed || work->account == NULL)
		return;
	/* (Of the slskd that was read before it was asked, and of no other: another
	 * may be chosen, or this one changed, while it answers.) */
	if (!axis_music_soulseek_confirm_account(self, work->source, work->user, &confirmed, &work->error))
		return;
	if (!confirmed) {
		work->changed = TRUE;
		account_read(self, work);
		return;
	}
	/* (A stop is ended on its own page alone.) */
	if (work->source->stopped_us == 0 && !switch_on(self, &work->error))
		return;
	work->done = TRUE;
}

static HtmxResponse *
account_page(
	HtmxRequest       *request,
	const AccountWork *work
){
	static const gchar title[] = "Use this Soulseek account?";
	g_autoptr(HtmxDiv) content = htmx_div_new();
	HtmxNode *card = axis_web_storage_card("The account");
	AxisWebActionRow *row = axis_web_action_row_new(request);
	HtmxResponse *response;

	ADD(content, page_heading(work->account != NULL ? title : "No account to confirm yet"));
	if (work->changed)
		ADD(content, axis_web_storage_text("notice notice-warning", work->account != NULL ? "slskd, or the account that it is "
			"logged in with, changed since this page was drawn, so nothing was confirmed. This is the account now." : "slskd "
			"changed since this page was drawn, so nothing was confirmed."));
	if (work->account == NULL) {
		ADD(card, axis_web_storage_text("notice notice-warning", work->problem));
		ADD(card, axis_web_storage_text(NULL, !work->source->on ? "Search Soulseek stays off, and nothing is sent to Soulseek." :
			work->source->confirmed ? "Search Soulseek is on, and the account that was confirmed before still counts." :
			"Search Soulseek is on, and nothing is sent to Soulseek until an account is confirmed."));
	} else {
		HtmxNode *line = axis_web_storage_text(NULL, "Axis will search and download on Soulseek as ");
		HtmxNode *name = HTMX_NODE(htmx_bdi_new());
		HtmxNode *tail = HTMX_NODE(htmx_span_new());

		ADD(name, axis_web_breakable(work->account));
		htmx_element_set_id(HTMX_ELEMENT(name), "soulseek-account");
		ADD(line, name);
		htmx_node_set_text_content(tail, ", the account that your slskd is logged in with. Other people see this name.");
		ADD(line, tail);
		ADD(card, line);
		ADD(card, axis_web_storage_text(NULL, "If Soulseek's server ends this account's access, you lose it for your own use "
			"too, with any privileges you bought. A person who bans it stops your own downloads from them too."));
		ADD(card, axis_web_storage_text(NULL, "What slskd shares with other people is set in slskd. Axis shares nothing itself and "
			"changes nothing of it."));
		ADD(card, axis_web_storage_text(NULL, work->source->stopped_us != 0 ? "Use this account confirms the account. Soulseek "
			"stays stopped until you switch it on again on the stop's page." : work->source->on ? "Use this account lets Axis go "
			"on with searches and downloads on Soulseek under it." : "Use this account also switches Search Soulseek on. Until "
			"then it stays off, and nothing is sent to Soulseek."));
		ADD(card, axis_web_storage_text("help", "Axis keeps who confirmed it and when, and not the name. If you give the same "
			"slskd another account later, Axis does not notice."));
	}
	ADD(content, card);
	if (work->account != NULL) {
		HtmxNode *form = axis_web_action_row_post(row, AXIS_WEB_ACTION_MAIN, BASE "/account", "Use this account");
		g_autofree gchar *seen = slskd_digest(work->source);

		ADD(form, axis_web_auth_hidden("account", work->account));
		ADD(form, axis_web_auth_hidden("slskd", seen));
	} else if (work->source->client_id != 0) {
		add_test(row, "account");
	}
	axis_web_action_row_link(row, AXIS_WEB_ACTION_PLAIN, SETTINGS_PAGE "#" CARD, "Cancel");
	ADD(content, axis_web_action_row_end(row));
	response = axis_web_page_respond(request, title, HTMX_NODE(content));
	if (work->changed || (work->confirm && work->account == NULL))
		htmx_response_set_status(response, 409);
	return response;
}

static HtmxResponse *
account_done(
	AxisMusic   *self,
	HtmxRequest *request,
	gpointer     data
){
	AccountWork *work = data;

	(void)self;
	if (work->error != NULL)
		return axis_web_internal_error(request, work->error);
	if (!work->done)
		return account_page(request, work);
	axis_web_storage_audit(request, "the Soulseek account of download client %" G_GINT64_FORMAT " confirmed",
		work->source->client_id);
	if (work->source->stopped_us != 0 && !work->source->on)
		return axis_web_place_redirect(request, BASE "/stop", NULL, NULL);
	return axis_web_place_redirect(request, SETTINGS_PAGE, work->source->stopped_us != 0 ? "soulseek-confirmed" : "soulseek-on",
		CARD);
}

static HtmxResponse *
handle_account_page(HtmxRequest *request, GHashTable *params, gpointer user_data)
{
	(void)params;
	return axis_music_web_dispatch(user_data, request, account_run, account_done, g_new0(AccountWork, 1), account_work_free);
}

static HtmxResponse *
handle_account(HtmxRequest *request, GHashTable *params, gpointer user_data)
{
	const gchar *shown = htmx_request_get_form_value(request, "account");
	const gchar *seen = htmx_request_get_form_value(request, "slskd");
	AccountWork *work;

	(void)params;
	if (shown == NULL || shown[0] == '\0' || strlen(shown) > MAX_ACCOUNT || !is_digest(seen))
		return axis_web_error_respond(request, 400, "Nothing was confirmed", "The account is confirmed on the page that names "
			"it.");
	work = g_new0(AccountWork, 1);
	work->confirm = TRUE;
	work->shown = g_strdup(shown);
	work->seen = g_strdup(seen);
	work->user = g_strdup(axis_web_request_get_username(request));
	return axis_music_web_dispatch(user_data, request, account_run, account_done, work, account_work_free);
}

/* ── The stop ───────────────────────────────────────────────────── */

typedef struct
{
	gboolean                resume;
	gchar                  *user;
	AxisMusicSoulseek      *source;
	AxisDownloadClientInfo *client;	/* nullable */
	GPtrArray              *bans;
	GPtrArray              *did;
	gchar                  *problem;	/* (nullable) why it stays stopped */
	gboolean                resumed;
	gboolean                unconfirmed;	/* and the account's page comes next */
	GError                 *error;
} StopWork;

static void
stop_work_free(gpointer data)
{
	StopWork *work = data;

	g_free(work->user);
	g_free(work->problem);
	g_clear_pointer(&work->source, axis_music_soulseek_free);
	g_clear_pointer(&work->client, axis_download_client_info_free);
	g_clear_pointer(&work->bans, g_ptr_array_unref);
	g_clear_pointer(&work->did, g_ptr_array_unref);
	g_clear_error(&work->error);
	g_free(work);
}

static gboolean
stop_read(
	AxisMusic *self,
	StopWork  *work
){
	g_autoptr(GError) local = NULL;

	g_clear_pointer(&work->source, axis_music_soulseek_free);
	g_clear_pointer(&work->client, axis_download_client_info_free);
	if (!axis_music_soulseek_get(self, &work->source, &work->error))
		return FALSE;
	if (work->source->client_id != 0 &&
	    !axis_downloads_get_client(self->downloads, work->source->client_id, &work->client, &local) &&
	    !g_error_matches(local, AXIS_DOWNLOAD_ERROR, AXIS_DOWNLOAD_ERROR_NOT_FOUND)) {
		work->error = g_steal_pointer(&local);
		return FALSE;
	}
	return TRUE;
}

static void
stop_run(
	AxisMusic *self,
	gpointer   data
){
	StopWork *work = data;

	if (!stop_read(self, work))
		return;
	if (work->resume && work->source->stopped_us != 0) {
		gboolean on = work->source->on;

		if (work->client == NULL || !work->client->enabled) {
			work->problem = g_strdup("Its slskd client is switched off or gone: Soulseek stays stopped.");
		} else {
			/* The test first, as the page says: then slskd's login once more. */
			if (!axis_downloads_test_client(self->downloads, work->client->id, NULL, &work->error) ||
			    !stop_read(self, work))
				return;
			if (work->client == NULL || work->client->state != AXIS_DOWNLOAD_CLIENT_OK)
				work->problem = g_strdup_printf("Axis cannot use slskd as it is now, so Soulseek stays stopped. %s",
					work->client != NULL && work->client->state_message != NULL ? work->client->state_message : "");
			else if (!axis_music_soulseek_resume(self, work->user, NULL, &work->problem, &work->error))
				return;
		}
		if (work->problem == NULL) {
			work->resumed = TRUE;
			work->unconfirmed = !work->source->confirmed;
			/* (Without the account confirmed, its page switches it on.) */
			if (!on && !work->unconfirmed)
				(void)switch_on(self, &work->error);
			return;
		}
		if (!stop_read(self, work))
			return;
	}
	if (work->source->stopped_us == 0)
		return;
	if (g_strcmp0(work->source->stop_kind, "bans") == 0 && !axis_music_soulseek_bans(self, NULL, &work->bans, &work->error))
		return;
	(void)axis_music_soulseek_did(self, work->source->stop_since_us != 0 ? work->source->stop_since_us :
		work->source->stopped_us, &work->did, &work->error);
}

/* What was seen of the loss that stopped it. */
static gchar *
loss_words(const AxisMusicSoulseek *source)
{
	g_autofree gchar *since = axis_web_format_time(source->stop_since_us, "a time that is not known");

	if (g_strcmp0(source->stop_seen, "no_answer") == 0)
		return g_strdup_printf("slskd did not answer from %s, for longer than an hour, so Axis does not know whether it was "
			"logged in.", since);
	if (g_strcmp0(source->stop_seen, "both") == 0)
		return g_strdup_printf("slskd did not answer or was not logged in to Soulseek from %s, for longer than an hour.",
			since);
	return g_strdup_printf("slskd lost its login to Soulseek at %s, and it was gone for longer than an hour.", since);
}

static void
add_what_happened(
	HtmxNode       *card,
	const StopWork *work
){
	const AxisMusicSoulseek *source = work->source;
	const gchar *kind = source->stop_kind != NULL ? source->stop_kind : "";
	g_autofree gchar *stopped = axis_web_format_time(source->stopped_us, "");
	g_autofree gchar *line = g_strdup_printf("Axis stopped Soulseek at %s. Since then it has sent nothing.", stopped);
	g_autoptr(GPtrArray) items = g_ptr_array_new_with_free_func(g_free);
	g_autofree gchar *text = NULL;
	HtmxNode *list = NULL;
	guint i;

	ADD(card, axis_web_storage_text(NULL, line));
	if (strcmp(kind, "lost") == 0) {
		text = loss_words(source);
	} else if (strcmp(kind, "lost_twice") == 0) {
		text = g_strdup("slskd lost its login twice within 24 hours, for 5 minutes or longer each time. A router or a VPN that "
			"reconnects slowly is often the cause. The login was lost at:");
	} else if (strcmp(kind, "lost_after_requests") == 0) {
		text = g_strdup("The connection to Soulseek was lost after each of Axis's last three requests. They were made at:");
	} else if (strcmp(kind, "bans") == 0) {
		text = g_strdup("Three people banned your account within 30 days. The latest bans:");
	} else {
		text = g_strdup("Nobody answered Axis's last searches, nor the first one after a day's rest.");
	}
	ADD(card, axis_web_storage_text(NULL, text));
	for (i = 0; i < source->stop_times->len; i++)
		g_ptr_array_add(items, axis_web_format_time(g_array_index(source->stop_times, gint64, i), ""));
	if (items->len > 0 || (work->bans != NULL && work->bans->len > 0)) {
		list = list_of(FALSE, (const gchar *const *)items->pdata, items->len);
		ADD(card, list);
	}
	for (i = 0; work->bans != NULL && i < MIN(work->bans->len, 3); i++) {
		const AxisMusicSoulseekBan *ban = g_ptr_array_index(work->bans, i);
		g_autofree gchar *when = axis_web_format_time(ban->banned_us, "");
		g_autofree gchar *on = g_strdup_printf(", on %s%s", when, ban->words != NULL ? ", in the words " : "");
		HtmxNode *item = HTMX_NODE(htmx_li_new());

		say_quoted(item, ban->shown);
		say(item, on);
		if (ban->words != NULL)
			say_quoted(item, ban->words);
		ADD(list, item);
	}
	if (source->stop_good_us != 0 && g_str_has_prefix(kind, "lost")) {
		g_autofree gchar *good = axis_web_format_time(source->stop_good_us, "");
		g_autofree gchar *last = g_strdup_printf("The last time before it that Axis found slskd logged in was %s.", good);

		ADD(card, axis_web_storage_text(NULL, last));
	}
	ADD(card, axis_web_storage_text(NULL, "Axis cannot tell a ban from an outage of the server or of your own network."));
}

static HtmxNode *
did_table(const GPtrArray *did)
{
	static const AxisWebColumn columns[] = {
		{ "When", AXIS_WEB_COL_DATE },
		{ "What Axis asked for", AXIS_WEB_COL_WIDE },
		{ "By", AXIS_WEB_COL_TEXT },
		{ NULL, 0 }
	};
	HtmxNode *table = axis_web_table_new("soulseek-did", columns);
	HtmxNode *body = HTMX_NODE(htmx_tbody_new());
	guint i;

	for (i = 0; i < did->len; i++) {
		const AxisMusicSoulseekDid *one = g_ptr_array_index(did, i);
		g_autofree gchar *when = axis_web_format_time(one->at_us, "");
		HtmxNode *row = HTMX_NODE(htmx_tr_new());
		HtmxNode *cell = HTMX_NODE(htmx_td_new());
		HtmxNode *what = HTMX_NODE(htmx_bdi_new());

		ADD(row, htmx_td_new_with_text(when));
		ADD(what, axis_web_breakable(one->what));
		ADD(cell, what);
		ADD(row, cell);
		ADD(row, htmx_td_new_with_text(one->person ? "A person" : "The schedule"));
		ADD(body, row);
	}
	ADD(table, body);
	return table;
}

static HtmxResponse *
stop_page(
	HtmxRequest    *request,
	const StopWork *work
){
	static const gchar *const look[] = {
		"The log's lines \"Disconnected from the Soulseek server\", with their reason, and whether slskd keeps trying to log in.",
		"The Downloads list, for transfers rejected with \"Banned\" or \"File not shared.\".",
		"Private messages from other people, which Axis never reads.",
		"Whether searches find much less than they used to."
	};
	static const gchar title[] = "Soulseek is stopped";
	const AxisMusicSoulseek *source = work->source;
	g_autoptr(HtmxDiv) content = htmx_div_new();
	AxisWebActionRow *row = axis_web_action_row_new(request);
	HtmxNode *card;
	HtmxResponse *response;
	g_autofree gchar *says = slskd_says(source);
	g_autofree gchar *read = axis_web_format_time(source->state_read_us, "never");
	g_autofree gchar *read_line = g_strdup_printf("Last read: %s.", read);
	gboolean ready = source->seen == AXIS_MUSIC_SOULSEEK_LOGGED_IN && source->client_on && work->client != NULL &&
		work->client->state == AXIS_DOWNLOAD_CLIENT_OK;

	ADD(content, page_heading(title));
	if (work->problem != NULL)
		ADD(content, axis_web_storage_text("notice notice-warning", work->problem));
	else if (g_strcmp0(htmx_request_get_query_param(request, "done"), "tested") == 0)
		ADD(content, axis_web_storage_text(ready ? "notice notice-ok" : "notice notice-warning", ready ?
			"The connection works, and slskd is logged in to Soulseek." :
			"The connection was tried. What slskd says now is below: Soulseek cannot be switched on again yet."));

	card = axis_web_storage_card("What happened");
	add_what_happened(card, work);
	ADD(content, card);

	card = axis_web_storage_card("What slskd says now");
	ADD(card, axis_web_storage_text(NULL, source->client_id == 0 ? "No slskd is chosen on Music settings." : says));
	if (source->client_id != 0)
		ADD(card, axis_web_storage_text("help", read_line));
	if (work->client != NULL && work->client->state != AXIS_DOWNLOAD_CLIENT_OK && work->client->state_message != NULL)
		ADD(card, axis_web_storage_text("notice notice-warning", work->client->state_message));
	ADD(card, axis_web_storage_text(NULL, "While slskd is not logged in, it keeps trying by itself, at most about 5 minutes "
		"apart. Axis never changes that. If you think that the account is banned, disconnect slskd on its own page, under "
		"System."));
	ADD(content, card);

	card = axis_web_storage_card("What Axis asked for in the 24 hours before");
	if (work->did == NULL || work->did->len == 0)
		ADD(card, axis_web_storage_text(NULL, "Nothing."));
	else
		ADD(card, did_table(work->did));
	ADD(content, card);

	card = axis_web_storage_card("What to look at in slskd before you go on");
	ADD(card, list_of(FALSE, look, G_N_ELEMENTS(look)));
	ADD(content, card);

	card = axis_web_storage_card("Switch it on again");
	ADD(card, axis_web_storage_text(NULL, ready ? "Axis then tries the connection once more, waits 10 minutes before it asks for "
		"anything, and uses half the day's budget for 24 hours. If slskd loses its login again in those 24 hours, for 5 minutes "
		"or longer, Axis stops Soulseek again." : "Soulseek can be switched on again once the connection works and slskd is logged "
		"in. Try the connection to see whether it is."));
	if (!source->on)
		ADD(card, axis_web_storage_text(NULL, "Search Soulseek is switched off now. Switching Soulseek on again switches it on "
			"too."));
	add_test(row, "stop");
	if (ready)
		(void)axis_web_action_row_post(row, AXIS_WEB_ACTION_MAIN, BASE "/stop", "Switch Soulseek on again");
	axis_web_action_row_link(row, AXIS_WEB_ACTION_PLAIN, SETTINGS_PAGE "#" CARD, "Keep it stopped");
	ADD(card, axis_web_action_row_end(row));
	ADD(content, card);
	response = axis_web_page_respond(request, title, HTMX_NODE(content));
	if (work->problem != NULL)
		htmx_response_set_status(response, 409);
	return response;
}

static HtmxResponse *
stop_done(
	AxisMusic   *self,
	HtmxRequest *request,
	gpointer     data
){
	StopWork *work = data;

	(void)self;
	if (work->error != NULL)
		return axis_web_internal_error(request, work->error);
	if (work->resumed) {
		axis_web_storage_audit(request, "Soulseek switched on again after a stop");
		if (work->unconfirmed)
			return axis_web_place_redirect(request, BASE "/account", NULL, NULL);
		return axis_web_place_redirect(request, SETTINGS_PAGE, "soulseek-resumed", CARD);
	}
	if (work->source->stopped_us == 0) {
		g_autoptr(HtmxDiv) content = htmx_div_new();

		ADD(content, page_heading("Soulseek is not stopped"));
		ADD(content, axis_web_storage_text(NULL, "There is no stop to review. The card Soulseek on Music settings says how it "
			"stands."));
		ADD(content, axis_web_browser_link(SETTINGS_PAGE "#" CARD, "Open Music settings"));
		return axis_web_page_respond(request, "Soulseek is not stopped", HTMX_NODE(content));
	}
	return stop_page(request, work);
}

static HtmxResponse *
handle_stop_page(HtmxRequest *request, GHashTable *params, gpointer user_data)
{
	(void)params;
	return axis_music_web_dispatch(user_data, request, stop_run, stop_done, g_new0(StopWork, 1), stop_work_free);
}

static HtmxResponse *
handle_stop(HtmxRequest *request, GHashTable *params, gpointer user_data)
{
	StopWork *work = g_new0(StopWork, 1);

	(void)params;
	work->resume = TRUE;
	work->user = g_strdup(axis_web_request_get_username(request));
	return axis_music_web_dispatch(user_data, request, stop_run, stop_done, work, stop_work_free);
}

/* ── Allow again ────────────────────────────────────────────────── */

typedef struct
{
	gboolean   allow;
	gchar     *key;
	gchar     *user;
	GPtrArray *bans;
	gboolean   allowed;
	GError    *error;
} AllowWork;

static void
allow_work_free(gpointer data)
{
	AllowWork *work = data;

	g_free(work->key);
	g_free(work->user);
	g_clear_pointer(&work->bans, g_ptr_array_unref);
	g_clear_error(&work->error);
	g_free(work);
}

static void
allow_run(
	AxisMusic *self,
	gpointer   data
){
	AllowWork *work = data;

	if (!axis_music_soulseek_bans(self, work->key, &work->bans, &work->error) || work->bans->len == 0 || !work->allow)
		return;
	(void)axis_music_soulseek_allow_peer(self, ((const AxisMusicSoulseekBan *)g_ptr_array_index(work->bans, 0))->user,
		work->user, &work->allowed, &work->error);
}

static HtmxResponse *
allow_done(
	AxisMusic   *self,
	HtmxRequest *request,
	gpointer     data
){
	AllowWork *work = data;
	const AxisMusicSoulseekBan *ban;
	g_autoptr(HtmxDiv) content = htmx_div_new();
	HtmxNode *card = NULL;
	AxisWebActionRow *row;
	HtmxNode *heading;
	HtmxNode *line;
	HtmxNode *form;
	g_autofree gchar *when = NULL;
	g_autofree gchar *banned = NULL;

	(void)self;
	if (work->error != NULL)
		return axis_web_internal_error(request, work->error);
	if (work->allowed) {
		axis_web_storage_audit(request, "a person on Soulseek who banned the account is allowed again");
		return axis_web_place_redirect(request, SETTINGS_PAGE, "soulseek-allowed", CARD);
	}
	if (work->bans->len == 0)
		return axis_web_error_respond(request, 404, "Not found", "No such ban stands: it was allowed again already, or there was "
			"none.");
	ban = g_ptr_array_index(work->bans, 0);
	when = axis_web_format_time(ban->banned_us, "");
	banned = g_strdup_printf(", and ask this person for files. This person banned your account on %s, %s", when,
		ban->words != NULL ? "in the words " : "and may ban it again.");
	heading = page_heading("Allow the person ");
	say_quoted(heading, ban->shown);
	say(heading, " again?");
	ADD(content, heading);
	card = axis_web_storage_card("What happens");
	line = axis_web_storage_text(NULL, "Axis may again use the folders of the person ");
	say_quoted(line, ban->shown);
	say(line, banned);
	if (ban->words != NULL) {
		say_quoted(line, ban->words);
		say(line, ", and may ban it again.");
	}
	ADD(card, line);
	ADD(card, axis_web_storage_text(NULL, "It changes nothing at the other person's: their ban stands until they lift it. Nothing "
		"is asked of them by this alone."));
	ADD(content, card);
	row = axis_web_action_row_new(request);
	axis_web_action_row_link(row, AXIS_WEB_ACTION_PLAIN, SETTINGS_PAGE "#" CARD, "Cancel");
	form = axis_web_action_row_post(row, AXIS_WEB_ACTION_DANGER, BASE "/allow", "Allow this person again");
	ADD(form, axis_web_auth_hidden("peer", ban->key));
	ADD(content, axis_web_action_row_end(row));
	return axis_web_page_respond(request, "Allow a person on Soulseek again?", HTMX_NODE(content));
}

static HtmxResponse *
start_allow(
	HtmxRequest *request,
	gpointer     user_data,
	gboolean     allow
){
	const gchar *key = allow ? htmx_request_get_form_value(request, "peer") : htmx_request_get_query_param(request, "peer");
	AllowWork *work;

	if (!is_digest(key))
		return axis_web_error_respond(request, 404, "Not found", "There is nothing at this address.");
	work = g_new0(AllowWork, 1);
	work->allow = allow;
	work->key = g_strdup(key);
	work->user = g_strdup(axis_web_request_get_username(request));
	return axis_music_web_dispatch(user_data, request, allow_run, allow_done, work, allow_work_free);
}

static HtmxResponse *
handle_allow_page(HtmxRequest *request, GHashTable *params, gpointer user_data)
{
	(void)params;
	return start_allow(request, user_data, FALSE);
}

static HtmxResponse *
handle_allow(HtmxRequest *request, GHashTable *params, gpointer user_data)
{
	(void)params;
	return start_allow(request, user_data, TRUE);
}

/* ── Search by hand ─────────────────────────────────────────────── */

struct _AxisMusicWebSoulseekLook
{
	gchar    *line;	/* nullable: nothing to say */
	gchar    *left_out;	/* nullable */
	gboolean  soon;
};

void
axis_music_web_soulseek_look_free(AxisMusicWebSoulseekLook *look)
{
	if (look == NULL)
		return;
	g_free(look->line);
	g_free(look->left_out);
	g_free(look);
}

AxisMusicWebSoulseekLook *
axis_music_web_soulseek_look(
	AxisMusic  *self,
	gint64      album_id,
	GError    **error
){
	AxisMusicWebSoulseekLook *look = g_new0(AxisMusicWebSoulseekLook, 1);

	if (axis_music_soulseek_says(self, album_id, &look->line, &look->soon, &look->left_out, error))
		return look;
	axis_music_web_soulseek_look_free(look);
	return NULL;
}

/* A word for the list as it is: another one once an answer joined it. */
static gchar *
list_word(
	const AxisAcquireSearchInfo *search,
	const GPtrArray             *candidates
){
	g_autofree gchar *text = search == NULL ? g_strdup("none") : g_strdup_printf("%" G_GINT64_FORMAT " %u %s", search->id,
		candidates != NULL ? candidates->len : 0, search->how != NULL ? search->how : "");
	g_autofree gchar *sum = g_compute_checksum_for_string(G_CHECKSUM_SHA256, text, -1);

	return g_strndup(sum, 16);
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
		g_autofree gchar *escaped = value != NULL && value[0] != '\0' && strlen(value) <= 400 &&
			g_utf8_validate(value, -1, NULL) ? g_uri_escape_string(value, NULL, FALSE) : NULL;

		if (escaped != NULL)
			g_string_append_printf(out, "&%s=%s", names[i], escaped);
	}
	return g_string_free(out, FALSE);
}

HtmxNode *
axis_music_web_soulseek_look_node(
	HtmxRequest                    *request,
	gint64                          album_id,
	const AxisMusicWebSoulseekLook *look,
	const AxisAcquireSearchInfo    *search,
	const GPtrArray                *candidates,
	const gchar                    *seen
){
	HtmxNode *block;
	g_autofree gchar *order = NULL;
	g_autofree gchar *word = NULL;

	if (look->line == NULL)
		return NULL;
	block = HTMX_NODE(htmx_div_new());
	htmx_element_set_id(HTMX_ELEMENT(block), "soulseek-part");
	ADD(block, axis_web_storage_text(NULL, look->line));
	if (look->left_out != NULL)
		ADD(block, axis_web_storage_text("help", look->left_out));
	order = order_of(request);
	word = list_word(search, candidates);
	if (look->soon) {
		g_autofree gchar *here = g_strdup_printf("/music/albums/%" G_GINT64_FORMAT "/soulseek?seen=%s%s", album_id,
			seen != NULL ? seen : word, order);

		ADD(block, axis_web_storage_text("help", "Its folders join this list when the answer comes. You can also reload the "
			"page."));
		htmx_element_set_attribute(HTMX_ELEMENT(block), "hx-get", here);
		htmx_element_set_attribute(HTMX_ELEMENT(block), "hx-trigger", "every 5s");
		htmx_element_set_attribute(HTMX_ELEMENT(block), "hx-swap", "outerHTML");
	} else if (seen != NULL && strcmp(seen, word) != 0) {
		/* The answer has joined the list: it is drawn anew, once. */
		g_autofree gchar *list = g_strdup_printf("/music/albums/%" G_GINT64_FORMAT "/manual?level=album%s&part=results",
			album_id, order);
		HtmxNode *anew = HTMX_NODE(htmx_div_new());

		htmx_element_set_attribute(HTMX_ELEMENT(anew), "hx-get", list);
		htmx_element_set_attribute(HTMX_ELEMENT(anew), "hx-trigger", "load");
		htmx_element_set_attribute(HTMX_ELEMENT(anew), "hx-target", "#manual-results");
		htmx_element_set_attribute(HTMX_ELEMENT(anew), "hx-swap", "outerHTML");
		ADD(block, anew);
	}
	return block;
}

gboolean
axis_music_web_soulseek_listed(
	AxisMusic          *self,
	gint64              album_id,
	AxisWebManualRead  *read,
	GError            **error
){
	g_autoptr(GHashTable) listed = NULL;
	gboolean any = FALSE;
	guint i;

	for (i = 0; read->candidates != NULL && i < read->candidates->len; i++)
		any = any || ((const AxisAcquireCandidate *)g_ptr_array_index(read->candidates, i))->protocol ==
			AXIS_DOWNLOAD_SOULSEEK;
	if (!any)
		return TRUE;
	if (!axis_music_soulseek_listed(self, album_id, &listed, error))
		return FALSE;
	read->names = g_ptr_array_new_with_free_func(g_free);
	read->notes = g_ptr_array_new_with_free_func(g_free);
	read->where = g_ptr_array_new_with_free_func(g_free);
	for (i = 0; i < read->candidates->len; i++) {
		const AxisAcquireCandidate *c = g_ptr_array_index(read->candidates, i);
		const AxisMusicSoulseekListed *one = c->protocol == AXIS_DOWNLOAD_SOULSEEK ? g_hash_table_lookup(listed,
			&c->release_id) : NULL;

		/* (One that is gone keeps the name that the list has.) */
		g_ptr_array_add(read->names, one != NULL ? g_strdup(one->tail) : NULL);
		g_ptr_array_add(read->notes, one != NULL ? g_strdup_printf("%s\n%s", one->files, one->claims) : NULL);
		g_ptr_array_add(read->where, one != NULL ? g_strdup(one->user) : NULL);
	}
	return TRUE;
}

typedef struct
{
	gint64                    album_id;
	gchar                    *seen;
	AxisMusicWebSoulseekLook *look;
	AxisAcquireSearchInfo    *search;
	GPtrArray                *candidates;
	gboolean                  running;
	GError                   *error;
} LookWork;

static void
look_work_free(gpointer data)
{
	LookWork *work = data;

	g_free(work->seen);
	axis_music_web_soulseek_look_free(work->look);
	g_clear_pointer(&work->search, axis_acquire_search_info_free);
	g_clear_pointer(&work->candidates, g_ptr_array_unref);
	g_clear_error(&work->error);
	g_free(work);
}

static void
look_run(
	AxisMusic *self,
	gpointer   data
){
	LookWork *work = data;

	work->look = axis_music_web_soulseek_look(self, work->album_id, &work->error);
	if (work->look == NULL || !axis_music_get_search(self, work->album_id, TRUE, &work->search, &work->candidates,
	        &work->running, &work->error))
		return;
	/* (The list is being made again with the answer.) */
	work->look->soon = work->look->soon || work->running;
}

static HtmxResponse *
look_done(
	AxisMusic   *self,
	HtmxRequest *request,
	gpointer     data
){
	LookWork *work = data;
	g_autoptr(HtmxNode) node = NULL;
	g_autofree gchar *markup = NULL;
	HtmxResponse *response;

	(void)self;
	if (work->error != NULL)
		return axis_web_internal_error(request, work->error);
	node = axis_music_web_soulseek_look_node(request, work->album_id, work->look, work->search, work->candidates, work->seen);
	markup = node != NULL ? htmx_element_render(HTMX_ELEMENT(node)) : g_strdup("");
	response = htmx_response_new();
	htmx_response_set_content(response, markup);
	htmx_response_set_content_type(response, "text/html; charset=utf-8");
	return response;
}

static HtmxResponse *
handle_look(HtmxRequest *request, GHashTable *params, gpointer user_data)
{
	const gchar *text = params != NULL ? g_hash_table_lookup(params, "id") : NULL;
	const gchar *seen = htmx_request_get_query_param(request, "seen");
	guint64 id = 0;
	LookWork *work;

	if (text == NULL || strlen(text) > 18 || !g_ascii_string_to_unsigned(text, 10, 1, G_MAXINT64, &id, NULL))
		return axis_web_error_respond(request, 404, "Not found", "There is no such album in Music.");
	work = g_new0(LookWork, 1);
	work->album_id = (gint64)id;
	/* (It goes into an address again: a word of ours, or none.) */
	work->seen = g_strdup(seen != NULL && strlen(seen) == 16 && strspn(seen, "0123456789abcdef") == 16 ? seen : "none");
	return axis_music_web_dispatch(user_data, request, look_run, look_done, work, look_work_free);
}

/* ── Needs attention ────────────────────────────────────────────── */

/*
 * The source is stopped: one notice, ended when a person switches it on again
 * or off.  While slskd does not answer, the notice of its download client
 * stands for the one cause, and this one is not known.
 */
static gboolean
stopped_source(
	const AxisAttentionReading  *reading,
	GPtrArray                   *items,
	gpointer                     user_data,
	GError                     **error
){
	AxisMusic *self = user_data;
	g_autoptr(AxisMusicSoulseek) source = NULL;
	g_autofree gchar *since = NULL;
	g_autofree gchar *text = NULL;
	AxisAttentionItem *item;
	const gchar *kind;

	(void)reading;
	if (self->downloads == NULL)
		return TRUE;
	if (!axis_music_soulseek_get(self, &source, error))
		return FALSE;
	if (!source->on || source->stopped_us == 0)
		return TRUE;
	if (source->client_on && source->seen == AXIS_MUSIC_SOULSEEK_NO_ANSWER) {
		axis_attention_not_known(items, "music.soulseek", "1");
		return TRUE;
	}
	kind = source->stop_kind != NULL ? source->stop_kind : "";
	since = axis_web_format_time(source->stop_since_us != 0 ? source->stop_since_us : source->stopped_us, "");
	if (strcmp(kind, "lost") == 0)
		text = g_strdup_printf("Soulseek is stopped: %s from %s, for longer than an hour.", g_strcmp0(source->stop_seen,
			"no_answer") == 0 ? "slskd did not answer" : g_strcmp0(source->stop_seen, "both") == 0 ? "slskd did not answer or "
			"was not logged in" : "slskd lost its login", since);
	else if (strcmp(kind, "lost_twice") == 0)
		text = g_strdup_printf("Soulseek is stopped: slskd lost its login twice within 24 hours, the last time at %s.", since);
	else if (strcmp(kind, "lost_after_requests") == 0)
		text = g_strdup("Soulseek is stopped: slskd lost its login after each of Axis's last three requests.");
	else if (strcmp(kind, "bans") == 0)
		text = g_strdup("Soulseek is stopped: three people banned your account within 30 days.");
	else
		text = g_strdup("Soulseek is stopped: nobody answered its searches, even after a day's rest.");
	item = axis_attention_item_new("music.soulseek", "1", AXIS_ATTENTION_LOOK, 1, source->stopped_us / G_USEC_PER_SEC);
	axis_attention_item_say(item, text, NULL, " Nothing is sent until you switch it on again.");
	axis_attention_item_link(item, BASE "/stop", "Review the stop");
	item->since_us = source->stopped_us;
	g_ptr_array_add(items, item);
	return TRUE;
}

/* ── The routes ─────────────────────────────────────────────────── */

void
axis_music_web_soulseek_register(
	AxisMusic *self,
	AxisWeb   *web
){
	axis_web_add_attention_source(web, "the stop of Soulseek", stopped_source, self);
	if (self->downloads == NULL)
		return;
	axis_web_route_full(web, HTMX_METHOD_GET, "/music/albums/:id/soulseek", AXIS_WEB_ROUTE_DEFAULT, handle_look, self);
	axis_web_route_full(web, HTMX_METHOD_POST, BASE, AXIS_WEB_ROUTE_ADMIN, handle_save, self);
	axis_web_route_full(web, HTMX_METHOD_POST, BASE "/test", AXIS_WEB_ROUTE_ADMIN, handle_test, self);
	axis_web_route_full(web, HTMX_METHOD_GET, BASE "/account", AXIS_WEB_ROUTE_ADMIN, handle_account_page, self);
	axis_web_route_full(web, HTMX_METHOD_POST, BASE "/account", AXIS_WEB_ROUTE_ADMIN, handle_account, self);
	axis_web_route_full(web, HTMX_METHOD_GET, BASE "/stop", AXIS_WEB_ROUTE_ADMIN, handle_stop_page, self);
	axis_web_route_full(web, HTMX_METHOD_POST, BASE "/stop", AXIS_WEB_ROUTE_ADMIN, handle_stop, self);
	axis_web_route_full(web, HTMX_METHOD_GET, BASE "/allow", AXIS_WEB_ROUTE_ADMIN, handle_allow_page, self);
	axis_web_route_full(web, HTMX_METHOD_POST, BASE "/allow", AXIS_WEB_ROUTE_ADMIN, handle_allow, self);
}
