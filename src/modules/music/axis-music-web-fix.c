/*
 * axis-music-web-fix.c - the pages of Fix tags
 * SPDX-License-Identifier: AGPL-3.0-or-later
 *
 *   GET  /music/settings/fix-tags    what switching Fix tags on permits, and
 *                                    the button that does it
 *   POST /music/settings/fix-tags    switch=on (from that page), or off
 *
 * And its two cards on Music settings: the switch, and the fields to keep
 * with the share of a disk's room (posted to /music/settings, as the page's
 * other cards are).  (add-music-module, stage 6, task 8.3; design.md section
 * 13.)  Everything here is an administrator's.  Nothing here writes a tag: the
 * switch permits it, and axis-music-web-tags-write.c has the pages that ask a
 * person to confirm each run.  This version renames nothing yet.
 */

#include "modules/music/axis-music-private.h"

#include <string.h>

#include "core/axis-error.h"

#include "web/axis-web-action-row.h"
#include "web/axis-web-auth-private.h"
#include "web/axis-web-browser-private.h"
#include "web/axis-web-place.h"
#include "web/axis-web-private.h"
#include "web/axis-web-storage-private.h"

#define ADD axis_web_storage_add

#define FIX_PAGE  "/music/settings/fix-tags"
#define FIX_PLACE "fix-tags"

#define NOT_YET "This version of Axis does not rename albums yet, and has no button that puts a written album back later."

/* (design.md section 13: the card and the confirmation both say it.) */
#define REPAIRS "While Fix tags is off, Axis still finishes or puts back a write or a rename that it began."

/* Where Axis's Settings page has the time that replaced files are kept. */
#define RETENTION_PLACE "/admin/settings#setting-import-recycle_retention"

/* ── The cards ──────────────────────────────────────────────────── */

HtmxNode *
axis_music_web_fix_card(
	AxisMusic   *self,
	HtmxRequest *request,
	guint64      held
){
	HtmxNode *card = axis_web_storage_card("Fix tags");
	AxisWebActionRow *row = axis_web_action_row_new(request);
	gboolean on = axis_music_fix_tags(self);

	htmx_element_set_id(HTMX_ELEMENT(card), FIX_PLACE);
	ADD(card, axis_web_storage_text("help", "Fix tags is for the MP3 and FLAC files that are already in your Music "
		"folders. While it is off, Axis starts no new write of their tags and no new rename. " REPAIRS));
	ADD(card, axis_web_storage_text(NULL, on ? "Fix tags is on. Axis may write tags and rename albums, only through a "
		"plan that a person reviewed and confirmed." : "Fix tags is off."));
	ADD(card, axis_web_storage_text("help", on ? NOT_YET " The switch stays on when you update Axis." : NOT_YET));
	ADD(card, axis_web_storage_text("help", "Whether it is on or off, Axis can compare the tags of your files with "
		"what it would write, which only reads them. Tag plans has the comparisons."));
	if (held > 0) {
		g_autofree gchar *bytes = axis_web_browser_format_size(held);
		g_autofree gchar *said = g_strdup_printf("Fix tags keeps %s of files in the recycle folders of your disks now, and "
			"removes them after their time. While the Music module is off, nothing removes them. Tag plans says which of them "
			"Axis keeps without an end, if there are any, and why.", bytes);

		ADD(card, axis_web_storage_text("help", said));
	}
	if (on)
		ADD(axis_web_action_row_post(row, AXIS_WEB_ACTION_PLAIN, FIX_PAGE, "Switch Fix tags off"),
			axis_web_auth_hidden("switch", "off"));
	else
		axis_web_action_row_link(row, AXIS_WEB_ACTION_PLAIN, FIX_PAGE, "Switch Fix tags on");
	axis_web_action_row_link(row, AXIS_WEB_ACTION_PLAIN, "/music/tags", "Open Tag plans");
	ADD(card, axis_web_action_row_end(row));
	return card;
}

HtmxNode *
axis_music_web_fix_keep_card(
	AxisMusic   *self,
	HtmxRequest *request,
	gboolean     refused
){
	HtmxNode *card = axis_web_storage_card("What Fix tags keeps");
	HtmxNode *form = axis_web_auth_post_form(request, "/music/settings");
	HtmxFieldset *set = htmx_fieldset_new();
	HtmxLegend *legend = htmx_legend_new();
	const gchar *typed = refused ? htmx_request_get_form_value(request, "room_share") : NULL;
	g_autofree gchar *share = typed != NULL ? g_strdup(typed) :
		g_strdup_printf("%u", axis_music_fix_tags_room_share(self));
	guint keep = axis_music_fix_tags_keep(self);
	guint i;

	htmx_element_set_id(HTMX_ELEMENT(card), "fix-tags-keep");
	ADD(card, axis_web_storage_text("help", "Tick what Fix tags leaves as it is in every album. It never writes or "
		"removes a genre, a comment, lyrics, a picture, a rating or a ReplayGain value, so they are not listed."));
	ADD(form, axis_web_auth_hidden("keep_form", "yes"));
	htmx_node_set_text_content(HTMX_NODE(legend), "Keep in every album");
	ADD(set, legend);
	for (i = 0; i < AXIS_MUSIC_FIX_N_GROUPS; i++) {
		g_autofree gchar *name = g_strdup_printf("keep_%s", axis_music_fix_group_name(i));
		g_autofree gchar *id = g_strdup_printf("fix-keep-%s", axis_music_fix_group_name(i));
		g_autofree gchar *text = g_strdup_printf("%s: %s", axis_music_fix_group_label(i),
			axis_music_fix_group_what(i));
		HtmxDiv *choice = htmx_div_new();
		HtmxInput *box = htmx_input_new(HTMX_INPUT_CHECKBOX);
		HtmxLabel *label = htmx_label_new_for(id);

		htmx_element_add_class(HTMX_ELEMENT(choice), "field-check");
		htmx_element_set_id(HTMX_ELEMENT(box), id);
		htmx_input_set_name(box, name);
		htmx_input_set_value(box, "yes");
		if (refused ? axis_web_storage_form_yes(request, name) : (keep & (1u << i)) != 0)
			htmx_element_set_attribute(HTMX_ELEMENT(box), "checked", "checked");
		ADD(choice, box);
		htmx_node_set_text_content(HTMX_NODE(label), text);
		ADD(choice, label);
		ADD(set, choice);
	}
	ADD(form, set);
	ADD(form, axis_web_storage_text_field("fix-room-share", "Share of a disk's free room for originals, in percent",
		"room_share", share, "50", "From 10 to 90. Fix tags keeps each original in the recycle folder of its disk. This "
		"is the most of the disk's free room that those originals may take. The rest stays for imports."));
	ADD(form, axis_web_auth_button("Save what Fix tags keeps", "button-primary"));
	ADD(card, form);
	return card;
}

gchar *
axis_music_web_fix_keep_posted(HtmxRequest *request)
{
	GString *list = g_string_new(NULL);
	guint i;

	for (i = 0; i < AXIS_MUSIC_FIX_N_GROUPS; i++) {
		g_autofree gchar *name = g_strdup_printf("keep_%s", axis_music_fix_group_name(i));

		if (!axis_web_storage_form_yes(request, name))
			continue;
		if (list->len > 0)
			g_string_append_c(list, '\n');
		g_string_append(list, axis_music_fix_group_name(i));
	}
	return g_string_free(list, FALSE);
}

/* ── Switching it on, and off ───────────────────────────────────── */

/* Where an original goes, and what the setting has to do with it: nothing is
 * written while it is under a day. */
static HtmxNode *
originals_text(AxisMusic *self)
{
	gint64 retention = axis_music_recycle_retention(self);
	g_autofree gchar *kept = axis_music_kept_for(retention);
	g_autofree gchar *text = NULL;
	const AxisSettingInfo *info;
	HtmxP *line;
	HtmxSpan *before;
	HtmxSpan *after;

	if (retention >= 86400)
		return axis_web_storage_text(NULL, "Each original goes to the recycle folder of its disk.");
	/* (Less than the default was set, so the setting is declared.) */
	info = axis_settings_lookup(self->settings, AXIS_IMPORT_SETTING_RETENTION, NULL);
	line = htmx_p_new();
	before = htmx_span_new();
	after = htmx_span_new();
	htmx_node_set_text_content(HTMX_NODE(before), "Each original goes to the recycle folder of its disk. The "
		"setting ");
	ADD(line, before);
	ADD(line, axis_web_browser_link(RETENTION_PLACE, info->label));
	text = g_strdup_printf(" is %s now, and Fix tags writes nothing while it is less than a day.", kept);
	htmx_node_set_text_content(HTMX_NODE(after), text);
	ADD(line, after);
	return HTMX_NODE(line);
}

typedef struct
{
	gboolean  saving;
	gboolean  on;	/* what is asked for */
	GError   *error;
} SwitchWork;

static void
switch_work_free(gpointer data)
{
	SwitchWork *work = data;

	g_clear_error(&work->error);
	g_free(work);
}

static void
switch_run(
	AxisMusic *self,
	gpointer   data
){
	SwitchWork *work = data;

	if (!work->saving)
		return;
	if (self->settings == NULL) {
		g_set_error(&work->error, AXIS_ERROR, AXIS_ERROR_SETTING, "Axis has no settings to store it in");
		return;
	}
	if (axis_settings_set(self->settings, AXIS_MUSIC_SETTING_FIX_TAGS, work->on ? "true" : "false", &work->error) &&
	    !work->on)
		(void)axis_music_fix_run_stop_any(self, &work->error);
}

static HtmxResponse *
switch_done(
	AxisMusic   *self,
	HtmxRequest *request,
	gpointer     data
){
	SwitchWork *work = data;
	g_autoptr(HtmxDiv) content = htmx_div_new();
	HtmxHeading *title;
	HtmxNode *card;
	AxisWebActionRow *row;

	if (work->error != NULL)
		return axis_web_internal_error(request, work->error);
	if (work->saving) {
		axis_web_storage_audit(request, "Fix tags switched %s", work->on ? "on" : "off");
		return axis_web_place_redirect(request, "/music/settings", "saved", FIX_PLACE);
	}
	if (axis_music_fix_tags(self))
		return axis_web_place_redirect(request, "/music/settings", NULL, FIX_PLACE);

	title = htmx_h1_new();
	htmx_node_set_text_content(HTMX_NODE(title), "Switch Fix tags on?");
	ADD(content, title);
	card = axis_web_storage_card("What it permits");
	ADD(card, axis_web_storage_text(NULL, "Axis may then write the tags of albums in your Music folders, and rename "
		"them to the naming choice, only through a plan that a person reviewed and confirmed. The switch itself "
		"writes nothing."));
	ADD(card, originals_text(self));
	ADD(card, axis_web_storage_text(NULL, "You can switch it off again at any time. " REPAIRS));
	ADD(card, axis_web_storage_text(NULL, "The plan of an album then has the button Write these tags. It opens a page that "
		"says what happens to which files, and nothing is written until a person confirms there. The first time, Axis "
		"writes one album and waits until a person says that it looks right."));
	ADD(card, axis_web_storage_text("notice", NOT_YET " The switch stays on when you update Axis: a later version that can "
		"rename is then permitted to, and does not show this page again."));
	ADD(content, card);
	row = axis_web_action_row_new(request);
	ADD(axis_web_action_row_post(row, AXIS_WEB_ACTION_MAIN, FIX_PAGE, "Switch Fix tags on"),
		axis_web_auth_hidden("switch", "on"));
	axis_web_action_row_link(row, AXIS_WEB_ACTION_PLAIN, "/music/settings#" FIX_PLACE, "Leave it off");
	ADD(content, axis_web_action_row_end(row));
	return axis_web_page_respond(request, "Switch Fix tags on?", HTMX_NODE(content));
}

static HtmxResponse *
handle_switch_page(HtmxRequest *request, GHashTable *params, gpointer user_data)
{
	(void)params;
	return axis_music_web_dispatch(user_data, request, switch_run, switch_done, g_new0(SwitchWork, 1),
		switch_work_free);
}

static HtmxResponse *
handle_switch(HtmxRequest *request, GHashTable *params, gpointer user_data)
{
	const gchar *asked = htmx_request_get_form_value(request, "switch");
	SwitchWork *work;

	(void)params;
	/* Only the page's own words: anything else switches nothing. */
	if (g_strcmp0(asked, "on") != 0 && g_strcmp0(asked, "off") != 0)
		return axis_web_error_respond(request, 400, "Not changed", "Open Music settings again, and switch Fix tags on "
			"or off there.");
	work = g_new0(SwitchWork, 1);
	work->saving = TRUE;
	work->on = strcmp(asked, "on") == 0;
	return axis_music_web_dispatch(user_data, request, switch_run, switch_done, work, switch_work_free);
}

void
axis_music_web_fix_register(
	AxisMusic *self,
	AxisWeb   *web
){
	axis_web_route_full(web, HTMX_METHOD_GET, FIX_PAGE, AXIS_WEB_ROUTE_ADMIN, handle_switch_page, self);
	axis_web_route_full(web, HTMX_METHOD_POST, FIX_PAGE, AXIS_WEB_ROUTE_ADMIN, handle_switch, self);
}
