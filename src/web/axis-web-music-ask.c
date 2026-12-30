/*
 * axis-web-music-ask.c - the part of a page that waits for MusicBrainz
 * (axis-web-music-ask.h)
 * SPDX-License-Identifier: AGPL-3.0-or-later
 */

#include "web/axis-web-music-ask.h"

#include <string.h>

#include "web/axis-web-storage-private.h"

#define ADD axis_web_storage_add

/* The first look comes soon, since an answer often does. */
#define LOOK_TRIGGER "load delay:400ms, every 1s"

/* What the line's address says that it shows. */
static const gchar *
seen_word(AxisMetaMusicAskState state)
{
	return state == AXIS_META_MUSIC_ASK_BUSY ? "busy" : "asking";
}

static HtmxNode *
hidden(
	const gchar *name,
	const gchar *value
){
	HtmxInput *input = htmx_input_new(HTMX_INPUT_HIDDEN);

	htmx_input_set_name(input, name);
	htmx_input_set_value(input, value);
	return HTMX_NODE(input);
}

static gchar *
look_href(
	const AxisWebMusicAskPart *part,
	AxisMetaMusicAskState      state
){
	g_autoptr(GString) href = g_string_new(part->path);
	guint i;

	g_string_append_printf(href, "?seen=%s", seen_word(state));
	for (i = 0; part->fields[i] != NULL; i += 2) {
		g_autofree gchar *value = g_uri_escape_string(part->fields[i + 1], NULL, FALSE);

		g_string_append_printf(href, "&%s=%s", part->fields[i], value);
	}
	return g_string_free(g_steal_pointer(&href), FALSE);
}

static HtmxNode *
again_form(const AxisWebMusicAskPart *part)
{
	HtmxForm *form = htmx_form_new();
	HtmxButton *button = htmx_button_new_submit();
	g_autofree gchar *target = g_strdup_printf("#%s", part->id);
	g_autofree gchar *aria = g_strdup_printf("Try again to find %s on MusicBrainz", part->what);
	guint i;

	htmx_element_set_attribute(HTMX_ELEMENT(form), "method", "get");
	htmx_element_set_attribute(HTMX_ELEMENT(form), "action", part->page);
	htmx_element_set_attribute(HTMX_ELEMENT(form), "hx-get", part->path);
	htmx_element_set_attribute(HTMX_ELEMENT(form), "hx-target", target);
	htmx_element_set_attribute(HTMX_ELEMENT(form), "hx-swap", "outerHTML");
	if (part->include != NULL)
		htmx_element_set_attribute(HTMX_ELEMENT(form), "hx-include", part->include);
	for (i = 0; part->fields[i] != NULL; i += 2)
		ADD(form, hidden(part->fields[i], part->fields[i + 1]));
	ADD(form, hidden("again", "1"));
	ADD(form, axis_web_music_ask_wait_field());
	htmx_node_set_text_content(HTMX_NODE(button), "Try again");
	htmx_element_set_attribute(HTMX_ELEMENT(button), "aria-label", aria);
	ADD(form, button);
	return HTMX_NODE(form);
}

/* What to do where nothing looks for the outcome. */
static HtmxNode *
reload_words(void)
{
	HtmxNoscript *only = htmx_noscript_new();

	ADD(only, axis_web_storage_text("help", "Reload the page to see what it found."));
	return HTMX_NODE(only);
}

HtmxNode *
axis_web_music_ask_line(
	const AxisWebMusicAskPart *part,
	const AxisMetaMusicAsk    *ask,
	AxisMetaMusicAskState      state
){
	HtmxDiv *line = htmx_div_new();
	g_autofree gchar *text = NULL;

	htmx_element_set_id(HTMX_ELEMENT(line), part->id);
	if (ask != NULL && state == AXIS_META_MUSIC_ASK_FOUND)
		return HTMX_NODE(line);
	htmx_element_add_class(HTMX_ELEMENT(line), "music-ask");
	htmx_element_set_attribute(HTMX_ELEMENT(line), "role", "status");
	if (ask != NULL && !axis_meta_music_ask_ended(state)) {
		g_autofree gchar *href = look_href(part, state);

		htmx_element_set_attribute(HTMX_ELEMENT(line), "hx-get", href);
		htmx_element_set_attribute(HTMX_ELEMENT(line), "hx-trigger", LOOK_TRIGGER);
		htmx_element_set_attribute(HTMX_ELEMENT(line), "hx-swap", "outerHTML");
		if (part->include != NULL)
			htmx_element_set_attribute(HTMX_ELEMENT(line), "hx-include", part->include);
		text = state == AXIS_META_MUSIC_ASK_BUSY ? g_strdup("MusicBrainz is busy. Axis is asking again.") :
			g_strdup_printf("Asking MusicBrainz for %s.", part->what);
		ADD(line, axis_web_storage_text("help", text));
		ADD(line, reload_words());
		return HTMX_NODE(line);
	}
	if (ask == NULL)
		text = g_strdup("Axis no longer has MusicBrainz's answer to this search.");
	else if (state == AXIS_META_MUSIC_ASK_STILL_BUSY)
		text = g_strdup("MusicBrainz is still busy. Axis asked again for about a minute, and has stopped.");
	ADD(line, axis_web_storage_text(ask != NULL && state == AXIS_META_MUSIC_ASK_FAILED ? "notice notice-warning" :
		"help", text != NULL ? text : ask->problem));
	ADD(line, again_form(part));
	return HTMX_NODE(line);
}

AxisMetaMusicAskHow
axis_web_music_ask_how(
	HtmxRequest *request,
	gboolean     poll
){
	if (g_strcmp0(htmx_request_get_query_param(request, "again"), "1") == 0)
		return AXIS_META_MUSIC_ASK_AGAIN;
	return poll ? AXIS_META_MUSIC_ASK_POLL : AXIS_META_MUSIC_ASK_PAGE;
}

gboolean
axis_web_music_ask_seen(
	HtmxRequest           *request,
	AxisMetaMusicAskState  state
){
	return !axis_meta_music_ask_ended(state) &&
		g_strcmp0(htmx_request_get_query_param(request, "seen"), seen_word(state)) == 0;
}

HtmxResponse *
axis_web_music_ask_respond(
	HtmxNode *line,
	HtmxNode *found
){
	HtmxResponse *response = htmx_response_new();

	htmx_response_add_header(response, "Vary", "HX-Request, HX-History-Restore-Request");
	if (line == NULL) {
		htmx_response_set_status(response, 204);
	} else {
		g_autoptr(HtmxFragment) both = htmx_fragment_new();
		g_autofree gchar *markup = NULL;

		ADD(both, line);
		if (found != NULL) {
			htmx_element_set_attribute(HTMX_ELEMENT(found), "hx-swap-oob", "true");
			ADD(both, found);
		}
		markup = htmx_element_render(HTMX_ELEMENT(both));
		htmx_response_set_content(response, markup);
		htmx_response_set_content_type(response, "text/html; charset=utf-8");
	}
	return response;
}

gboolean
axis_web_music_ask_waits(HtmxRequest *request)
{
	/* (htmx reads the field in a part that it swaps in, since it parses it
	 * as a browser without script does; what it sends does not wait.) */
	return !htmx_request_is_htmx(request) && g_strcmp0(htmx_request_get_query_param(request, "wait"), "1") == 0;
}

HtmxNode *
axis_web_music_ask_wait_field(void)
{
	HtmxNoscript *only = htmx_noscript_new();

	ADD(only, hidden("wait", "1"));
	return HTMX_NODE(only);
}
