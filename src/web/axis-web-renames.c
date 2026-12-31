/*
 * axis-web-renames.c - on a page: the albums that Rename albums has renamed
 * only in part, and where each of their files is
 * SPDX-License-Identifier: AGPL-3.0-or-later
 */

#include "web/axis-web-renames.h"

#include "web/axis-web-auth-private.h"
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

/* The files of an album that Fix tags has in hand, or left. */
static HtmxNode *
tags_files(const AxisLibraryRename *album)
{
	HtmxUl *list;
	guint i;

	if (album->files->len == 0)
		return NULL;
	list = htmx_ul_new();
	for (i = 0; i < album->files->len; i++) {
		const AxisLibraryRenamesFile *file = g_ptr_array_index(album->files, i);
		HtmxLi *item = htmx_li_new();

		add_name(item, file->was);
		if (file->name != NULL) {
			add_words(item, ", with ");
			add_name(item, file->name);
			add_words(item, " beside it");
		}
		if (file->or_name != NULL) {
			add_words(item, file->name != NULL ? " and its original at " : ", with its original at ");
			add_name(item, file->or_name);
		}
		ADD(list, item);
	}
	return HTMX_NODE(list);
}

/* A card of the albums @some of Fix tags, all of one kind. */
static HtmxNode *
tags_card(
	GPtrArray   *some,
	const gchar *heading,
	const gchar *text
){
	HtmxNode *card = axis_web_storage_card(heading);
	HtmxUl *list = NULL;
	guint i;

	ADD(card, axis_web_storage_text("notice notice-warning", text));
	for (i = 0; i < some->len; i++) {
		const AxisLibraryRename *album = g_ptr_array_index(some, i);

		if (album->kind == AXIS_LIBRARY_RENAME_ORIGINALS) {
			g_autofree gchar *count = g_strdup_printf(": %u original %s in ", album->originals, album->originals == 1 ? "file" :
				"files");
			HtmxLi *item = htmx_li_new();

			add_name(item, album->title);
			add_words(item, count);
			add_name(item, album->folder);
			if (album->elsewhere > 0) {
				g_autofree gchar *others = g_strdup_printf(". %u more of this album %s to songs in another library folder. Once "
					"this folder is removed, the album cannot go back whole: only those files can", album->elsewhere,
					album->elsewhere == 1 ? "belongs" : "belong");

				add_words(item, others);
			}
			if (list == NULL) {
				list = htmx_ul_new();
				ADD(card, list);
			}
			ADD(list, item);
			if (album->more > 0) {
				g_autofree gchar *more = g_strdup_printf("and %u more", album->more);

				ADD(list, htmx_li_new_with_text(more));
			}
		} else {
			HtmxNode *files = tags_files(album);
			HtmxP *line = htmx_p_new();

			add_name(line, album->title);
			add_words(line, ", in ");
			add_name(line, album->folder);
			add_words(line, files != NULL ? ":" : ". No file of it has changed yet.");
			ADD(card, line);
			if (files != NULL)
				ADD(card, files);
		}
	}
	return card;
}

HtmxNode *
axis_web_renames_place_cards(
	GPtrArray   *renames,
	gboolean     music_off,
	gboolean     gone,
	const gchar *what
){
	g_autoptr(GPtrArray) names = axis_library_renames_of_kind(renames, AXIS_LIBRARY_RENAME_NAMES);
	g_autoptr(GPtrArray) tags = axis_library_renames_of_kind(renames, AXIS_LIBRARY_RENAME_TAGS);
	g_autoptr(GPtrArray) originals = axis_library_renames_of_kind(renames, AXIS_LIBRARY_RENAME_ORIGINALS);
	HtmxNode *all;

	if (renames->len == 0)
		return NULL;
	all = HTMX_NODE(htmx_div_new());
	if (names->len > 0) {
		g_autofree gchar *text = g_strdup_printf("If you remove this %s, these files stay as they are, and Axis stops looking for "
			"them. The run's page under Music, Album names keeps this list.", what);

		ADD(all, gone ? axis_web_renames_card(names, text) : axis_web_renames_remove_card(names, music_off, what, text));
	}
	if (tags->len > 0) {
		const gboolean waits = !gone && axis_library_renames_wait(tags);
		g_autofree gchar *advice = axis_library_renames_tags_advice(music_off, what);
		g_autofree gchar *text = waits ? g_strdup_printf("You cannot remove this %s yet. Fix tags has the files below in hand, "
			"and only its own record says which file is which. %s", what, advice) : g_strdup_printf("If you remove this %s, "
			"these files stay as they are, and Axis looks after them no more. The run's page under Music, Tag plans keeps this "
			"list.", what);

		ADD(all, tags_card(tags, waits ? "Albums that Fix tags has in hand" : "Albums that Fix tags left in part", text));
	}
	if (originals->len > 0) {
		g_autofree gchar *text = NULL;
		guint going = 0;
		guint i;

		for (i = 0; i < originals->len; i++)
			going += ((const AxisLibraryRename *)g_ptr_array_index(originals, i))->going;
		text = g_strdup_printf("Fix tags holds the original files of these albums for an undo. If you remove this %s, the songs "
			"keep the tags that they have now, the originals stay in these folders, and Axis cannot put them back any more. %sIf "
			"you want the old tags again, undo the run first, under Music, Tag plans.", what, going == 0 ? "" :
			strcmp(what, "disk") == 0 ? "That is so too of those whose time in the recycle folder already has an end: Axis deletes "
			"nothing on a disk that was removed. " : "Those whose time in the recycle folder already has an end are deleted then. ");

		ADD(all, tags_card(originals, "Originals that Fix tags holds", text));
		if (!gone && axis_library_renames_wait(originals)) {
			g_autofree gchar *advice = axis_library_renames_originals_advice(music_off);
			g_autofree gchar *whole = g_strdup_printf("You cannot remove this %s yet. Some of these originals are of albums that are "
				"no longer in Axis, and only Axis's own record says where they are. %s", what, advice);

			ADD(all, axis_web_storage_text("notice notice-warning", whole));
		}
	}
	return all;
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

void
axis_web_renames_told(
	HtmxNode  *form,
	GPtrArray *renames
){
	g_autofree gchar *listed = axis_library_renames_listed(renames);

	if (renames->len > 0)
		ADD(form, axis_web_auth_hidden(AXIS_WEB_RENAMES_TOLD, "yes"));
	if (listed != NULL)
		ADD(form, axis_web_auth_hidden(AXIS_WEB_RENAMES_LISTED, listed));
}

gboolean
axis_web_renames_wait(GPtrArray *renames)
{
	return axis_library_renames_wait(renames);
}
