/*
 * axis-music-fix.c - Fix tags: its switch, and the fields a person keeps
 * SPDX-License-Identifier: AGPL-3.0-or-later
 *
 * (add-music-module, stage 6, task 8.3; design.md section 13.)  Fix tags
 * writes MusicBrainz's facts into the tags of files that are already in a
 * library, through a plan that a person reviewed.  Here are its settings
 * and the groups of fields that a person may keep; the Fix tags cards of
 * Music settings, and the page that switches it on, are in
 * axis-music-web-fix.c.  Nothing writes a tag yet: the comparison
 * (axis-music-fix-compare.c) only reads, and the run is task 8.7.
 */

#include "modules/music/axis-music-private.h"

#include <string.h>

#define BIT(name) AXIS_MUSIC_TAG_BIT(AXIS_MUSIC_TAG_FIELD_##name)

typedef struct
{
	const gchar *name;	/* as it is stored: the checks of the migration music_tags have it too */
	const gchar *label;
	const gchar *what;
	guint32      fields;
} Group;

/* (design.md section 13, Keeping a field.) */
static const Group groups[AXIS_MUSIC_FIX_N_GROUPS] = {
	{ "title", "Title", "the song's title", BIT(TITLE) },
	{ "artist", "Artist", "the song's artist, with its MusicBrainz ids", BIT(ARTIST) | BIT(ARTIST_ID) },
	{ "album_artist", "Album artist", "the album's artist, with its MusicBrainz ids",
	  BIT(ALBUM_ARTIST) | BIT(ALBUM_ARTIST_ID) },
	{ "album", "Album", "the album's title", BIT(ALBUM) },
	{ "track", "Track number", "the track's number, and the number of tracks", BIT(TRACK) | BIT(TRACK_TOTAL) },
	{ "disc", "Disc number", "the disc's number, and the number of discs", BIT(DISC) | BIT(DISC_TOTAL) },
	{ "date", "Date", "the year that the album first came out, not the date of this edition", BIT(DATE) },
	{ "original_date", "Original date", "the full date, where it is known, and the year that the album first came out",
	  BIT(ORIGINAL) },
	{ "release", "The release", "the MusicBrainz ids of the release, its group, the recording and the track, and the "
	  "release's type, status, country, medium, barcode, catalogue number, label, script, ASIN and disc id",
	  BIT(RELEASE_ID) | BIT(GROUP_ID) | BIT(RECORDING_ID) | BIT(RELEASE_TRACK_ID) | BIT(RELEASE_TYPE) |
	  BIT(RELEASE_STATUS) | BIT(MEDIA) | BIT(BARCODE) | BIT(CATALOGUE) | BIT(LABEL) | BIT(RELEASE_COUNTRY) | BIT(ASIN) |
	  BIT(SCRIPT) | BIT(DISC_ID) },
	{ "compilation", "Compilation", "the mark of an album by various artists", BIT(COMPILATION) }
};

const gchar *
axis_music_fix_group_name(AxisMusicFixGroup group)
{
	g_return_val_if_fail((guint)group < AXIS_MUSIC_FIX_N_GROUPS, groups[0].name);

	return groups[group].name;
}

const gchar *
axis_music_fix_group_label(AxisMusicFixGroup group)
{
	g_return_val_if_fail((guint)group < AXIS_MUSIC_FIX_N_GROUPS, groups[0].label);

	return groups[group].label;
}

const gchar *
axis_music_fix_group_what(AxisMusicFixGroup group)
{
	g_return_val_if_fail((guint)group < AXIS_MUSIC_FIX_N_GROUPS, groups[0].what);

	return groups[group].what;
}

guint32
axis_music_fix_group_fields(AxisMusicFixGroup group)
{
	g_return_val_if_fail((guint)group < AXIS_MUSIC_FIX_N_GROUPS, 0);

	return groups[group].fields;
}

/* ── The settings ───────────────────────────────────────────────── */

static gint
group_of(const gchar *name)
{
	guint i;

	for (i = 0; i < AXIS_MUSIC_FIX_N_GROUPS; i++) {
		if (strcmp(groups[i].name, name) == 0)
			return (gint)i;
	}
	return -1;
}

/* One line of the list of groups kept. */
static gboolean
keep_validate(
	const gchar  *text,
	gchar       **reason
){
	if (group_of(text) >= 0)
		return TRUE;
	*reason = g_strdup("must have on each line one of title, artist, album_artist, album, track, disc, date, "
		"original_date, release and compilation");
	return FALSE;
}

/* "<album's id> <seconds since 1970> <user>". */
static gboolean
tried_validate(
	const gchar  *text,
	gchar       **reason
){
	if (g_regex_match_simple("^[1-9][0-9]{0,17} [1-9][0-9]{0,11} .", text, 0, 0))
		return TRUE;
	*reason = g_strdup("must be the number of an album, a time and a user name");
	return FALSE;
}

void
axis_music_fix_add_validators(void)
{
	axis_setting_set_validator(AXIS_MUSIC_SETTING_FIX_TAGS_KEEP, keep_validate);
	axis_setting_set_validator(AXIS_MUSIC_SETTING_FIX_TAGS_TRIED, tried_validate);
}

static gboolean
declared(
	AxisMusic   *self,
	const gchar *key
){
	return self->settings != NULL && axis_settings_lookup(self->settings, key, NULL) != NULL;
}

gboolean
axis_music_fix_tags(AxisMusic *self)
{
	return declared(self, AXIS_MUSIC_SETTING_FIX_TAGS) &&
		axis_settings_get_boolean(self->settings, AXIS_MUSIC_SETTING_FIX_TAGS);
}

guint
axis_music_fix_tags_keep(AxisMusic *self)
{
	g_auto(GStrv) names = declared(self, AXIS_MUSIC_SETTING_FIX_TAGS_KEEP) ?
		axis_settings_get_string_list(self->settings, AXIS_MUSIC_SETTING_FIX_TAGS_KEEP) : NULL;
	guint keep = 0;
	guint i;

	for (i = 0; names != NULL && names[i] != NULL; i++) {
		gint group = group_of(names[i]);

		if (group >= 0)
			keep |= 1u << group;
	}
	return keep;
}

gchar *
axis_music_fix_tags_keep_array(AxisMusic *self)
{
	const guint keep = axis_music_fix_tags_keep(self);
	GString *out = g_string_new("{");
	guint i;

	for (i = 0; i < AXIS_MUSIC_FIX_N_GROUPS; i++) {
		if ((keep & (1u << i)) != 0)
			g_string_append_printf(out, "%s%s", out->len > 1 ? "," : "", groups[i].name);
	}
	g_string_append_c(out, '}');
	return g_string_free(out, FALSE);
}

guint
axis_music_fix_tags_room_share(AxisMusic *self)
{
	return declared(self, AXIS_MUSIC_SETTING_FIX_TAGS_ROOM_SHARE) ?
		(guint)axis_settings_get_integer(self->settings, AXIS_MUSIC_SETTING_FIX_TAGS_ROOM_SHARE) : 50;
}
