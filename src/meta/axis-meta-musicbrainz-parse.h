/*
 * axis-meta-musicbrainz-parse.h - MusicBrainz's answers, read into the
 * metadata model
 * SPDX-License-Identifier: AGPL-3.0-or-later
 *
 * The answers of MusicBrainz's web service (/ws/2/, fmt=json) to the calls
 * of design.md section 2, read strictly and within bounds: an answer the
 * metadata layer reads at most AXIS_META_MUSICBRAINZ_MAX_ANSWER_BYTES of; no
 * text past AXIS_META_MUSIC_STRING_MAX_BYTES; ids that are UUIDs; dates of
 * the forms "YYYY", "YYYY-MM" and "YYYY-MM-DD"; lengths a whole number of
 * milliseconds below a day.  An entry of a list that is not of that shape is
 * left out, with its reason and its id, and the rest is read: the page then
 * says how many were left out, so that a list is not taken as whole.  An
 * answer whose frame cannot be read (not JSON, not an object, its list
 * missing or not a list) fails with %AXIS_META_ERROR_UNREADABLE and nothing
 * of it is used.
 *
 * GLib only, no I/O: the fuzz target tests/fuzz/fuzz-meta-musicbrainz.c
 * reads every form through these.
 */

#ifndef AXIS_META_MUSICBRAINZ_PARSE_H
#define AXIS_META_MUSICBRAINZ_PARSE_H

#include <glib.h>

#include "meta/axis-meta-music.h"
#include "meta/axis-meta-provider.h"

G_BEGIN_DECLS

#define AXIS_META_MUSICBRAINZ_NAME  "musicbrainz"
#define AXIS_META_MUSICBRAINZ_LABEL "MusicBrainz"

/**
 * AxisMetaMusicbrainzPage:
 * @count: how many the whole list holds, as the answer says ("count" of a
 *   search, "release-group-count" or "release-count" of a browse); -1 when
 *   it does not say
 * @offset: where the page starts, as the answer says; -1 when it does not
 * @listed: how many entries the page held, those left out among them
 * @left_out: how many of them were left out: not of the shape Axis reads, or
 *   past the most Axis keeps of one page (%AXIS_META_MAX_RESULTS of a
 *   search, %AXIS_META_MUSIC_MAX_GROUPS or %AXIS_META_MUSIC_MAX_RELEASES of a
 *   browse); what a page kept and @left_out always make @listed
 * @why: (nullable): why the first was, with its id, safe to show
 */
typedef struct
{
	gint64  count;
	gint64  offset;
	guint   listed;
	guint   left_out;
	gchar  *why;
} AxisMetaMusicbrainzPage;

void
axis_meta_musicbrainz_page_init(AxisMetaMusicbrainzPage *page);

void
axis_meta_musicbrainz_page_clear(AxisMetaMusicbrainzPage *page);

/* An answer of a search of artists: "artists", each with its score. */
gboolean
axis_meta_musicbrainz_parse_artists(
	const gchar               *data,
	gsize                      length,
	GPtrArray                **artists,
	AxisMetaMusicbrainzPage   *page,
	GError                   **error
);

/* An answer of a look-up of one artist (detail). */
gboolean
axis_meta_musicbrainz_parse_artist(
	const gchar           *data,
	gsize                  length,
	AxisMetaMusicArtist  **artist,
	GError               **error
);

/* An answer that lists release groups: a search's ("count") when !@browse,
 * a browse's ("release-group-count") when @browse; each a brief record of
 * the kind album (AxisMetaTitle with its album part). */
gboolean
axis_meta_musicbrainz_parse_groups(
	const gchar               *data,
	gsize                      length,
	gboolean                   browse,
	GPtrArray                **titles,
	AxisMetaMusicbrainzPage   *page,
	GError                   **error
);

/* An answer of a look-up of one release group: its full record. */
gboolean
axis_meta_musicbrainz_parse_group(
	const gchar     *data,
	gsize            length,
	AxisMetaTitle  **title,
	GError         **error
);

/* A browse of a release group's releases ("release-count", "releases"),
 * each with its media, tracks, recordings and credits. */
gboolean
axis_meta_musicbrainz_parse_releases(
	const gchar               *data,
	gsize                      length,
	GPtrArray                **releases,
	AxisMetaMusicbrainzPage   *page,
	GError                   **error
);

/* A look-up of one release with its release group: the release, and the
 * group as a brief record (*@group %NULL when the answer names none). */
gboolean
axis_meta_musicbrainz_parse_release(
	const gchar            *data,
	gsize                   length,
	AxisMetaMusicRelease  **release,
	AxisMetaTitle         **group,
	GError                **error
);

/* An answer of a search of recordings: "recordings". */
gboolean
axis_meta_musicbrainz_parse_recordings(
	const gchar               *data,
	gsize                      length,
	GPtrArray                **recordings,
	AxisMetaMusicbrainzPage   *page,
	GError                   **error
);

/**
 * axis_meta_musicbrainz_date:
 * @text: (nullable): a date as MusicBrainz writes it
 * @date: (out) (transfer full): "YYYY-MM-DD", the first day of its
 *   precision, or %NULL
 * @precision: (out): of it
 *
 * "YYYY", "YYYY-MM" and "YYYY-MM-DD" within the years believed; an empty
 * text is no date.
 *
 * Returns: %FALSE for any other text (an entry with one is left out)
 */
gboolean
axis_meta_musicbrainz_date(
	const gchar            *text,
	gchar                 **date,
	AxisMetaDatePrecision  *precision
);

G_END_DECLS

#endif /* AXIS_META_MUSICBRAINZ_PARSE_H */
