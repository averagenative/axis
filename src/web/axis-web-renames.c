/*
 * axis-web-renames.c - on a page: the albums that Rename albums has renamed
 * only in part, and where each of their files is
 * SPDX-License-Identifier: AGPL-3.0-or-later
 */

#include "web/axis-web-renames.h"

#include "web/axis-web-storage-private.h"
#include "web/axis-web-text.h"

#define ADD axis_web_storage_add

static void
add_name(
	gpointer     parent,
	const gchar *name
){
	HtmxBdi *node = htmx_bdi_new();

	ADD(node, axis_web_breakable(name));
	ADD(parent, node);
}

static void
add_words(
	gpointer     parent,
	const gchar *text
){
	HtmxSpan *node = htmx_span_new();

	htmx_node_set_text_content(HTMX_NODE(node), text);
	ADD(parent, node);
}

HtmxNode *
axis_web_renames_files(const AxisLibraryRename *rename)
{
	HtmxUl *list;
	guint i;

	if (rename->files->len == 0)
		return NULL;
	list = htmx_ul_new();
	for (i = 0; i < rename->files->len; i++) {
		const AxisLibraryRenamesFile *file = g_ptr_array_index(rename->files, i);
		HtmxLi *item = htmx_li_new();

		add_name(item, file->was);
		add_words(item, file->lost ? " was not found. It was last at " : " is at ");
		add_name(item, file->name);
		if (!file->lost && file->or_name != NULL) {
			add_words(item, " or ");
			add_name(item, file->or_name);
		}
		ADD(list, item);
	}
	return HTMX_NODE(list);
}

HtmxNode *
axis_web_renames_card(
	GPtrArray   *renames,
	const gchar *text
){
	HtmxNode *card = axis_web_storage_card("Albums that Axis renamed only in part");
	guint i;

	ADD(card, axis_web_storage_text("notice notice-warning", text));
	for (i = 0; i < renames->len; i++) {
		const AxisLibraryRename *rename = g_ptr_array_index(renames, i);
		HtmxNode *files = axis_web_renames_files(rename);
		HtmxP *line = htmx_p_new();

		add_name(line, rename->title);
		add_words(line, rename->folder_lost ? ", in the folder " : ", in ");
		add_name(line, rename->folder);
		add_words(line, rename->folder_lost ? ", which was not there at the last look" : "");
		add_words(line, files != NULL ? ":" : ". Each file has the name that it had.");
		ADD(card, line);
		if (files != NULL)
			ADD(card, files);
	}
	return card;
}

HtmxNode *
axis_web_renames_remove_card(
	GPtrArray   *renames,
	gboolean     music_off,
	const gchar *what,
	const gchar *text
){
	g_autofree gchar *advice = NULL;
	g_autofree gchar *whole = NULL;

	if (!axis_web_renames_wait(renames))
		return axis_web_renames_card(renames, text);
	advice = axis_library_renames_advice(music_off, what);
	whole = g_strdup_printf("You cannot remove this %s yet. Axis has renamed the files below only in part, and only its own "
		"record says which file is which. %s", what, advice);
	return axis_web_renames_card(renames, whole);
}

gboolean
axis_web_renames_wait(GPtrArray *renames)
{
	guint i;

	for (i = 0; i < renames->len; i++) {
		if (!((const AxisLibraryRename *)g_ptr_array_index(renames, i))->may_wait)
			return TRUE;
	}
	return FALSE;
}
