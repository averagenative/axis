/*
 * axis-library-keep.h - the two questions a library file's marks answer: may
 * a conversion replace it, and may another release replace it
 * (brought-over-not-kept)
 * SPDX-License-Identifier: AGPL-3.0-or-later
 *
 * A link of a file to its title (movie_file, series_file) carries two marks:
 *
 *   kept      Axis takes no other release for the file by itself.
 *   kept_how  'brought' (with hand_how 'brought'): the mark was set because
 *             the file was brought over from Radarr or Sonarr, by no person's
 *             choice (0073_arr_brought_kept.sql).  NULL: a person keeps it.
 *
 * So a kept link is one of two things, and each question is asked in one
 * place only, so that the engine and the pages cannot disagree:
 *
 *  - kept by hand (kept, not brought over): a person keeps the file.  No
 *    other release replaces it by itself, and no conversion replaces it
 *    unless an administrator chose to convert kept files.  The pages call it
 *    "Kept by hand".
 *  - brought over (kept, kept_how and hand_how 'brought'): Axis does not
 *    upgrade it by itself ("Brought over: not upgraded automatically").  A
 *    conversion treats it as any other file.
 *
 * And the setting quality.upgrades ("Better releases", default "never")
 * says whether Axis replaces a file it has with a better release by itself
 * at all, whatever the quality profiles say.
 */

#ifndef AXIS_LIBRARY_KEEP_H
#define AXIS_LIBRARY_KEEP_H

#include <glib.h>

#include "core/axis-settings.h"

G_BEGIN_DECLS

/* The kept_how of a link kept because it was brought over. */
#define AXIS_LIBRARY_KEPT_HOW_BROUGHT "brought"

/*
 * SQL: the link @t (the alias of a movie_file or series_file row, a string
 * literal) is brought over and not let go of: kept, with kept_how and
 * hand_how 'brought' (a link a person made by hand since has another
 * hand_how).  Never NULL.
 */
#define AXIS_LIBRARY_SQL_BROUGHT(t) \
	"coalesce(" t ".kept AND " t ".kept_how = '" AXIS_LIBRARY_KEPT_HOW_BROUGHT "' AND " t ".hand_how = 'brought', false)"

/*
 * SQL: the link @t is kept by hand: kept, and not brought over.  The one
 * definition of "kept" for conversions: their gate "kept", a run's list and
 * its reason "Kept by hand", and every count of kept files a page shows.
 */
#define AXIS_LIBRARY_SQL_KEPT_BY_HAND(t) \
	"(" t ".kept AND NOT " AXIS_LIBRARY_SQL_BROUGHT(t) ")"

/* SQL: the library file whose id is the expression @f has a link kept by
 * hand (a file is linked to a movie or to a series, never to both). */
#define AXIS_LIBRARY_SQL_FILE_KEPT_BY_HAND(f) \
	"(EXISTS (SELECT 1 FROM movie_file khm WHERE khm.file_id = " f " AND " AXIS_LIBRARY_SQL_KEPT_BY_HAND("khm") ")" \
	" OR EXISTS (SELECT 1 FROM series_file khs WHERE khs.file_id = " f " AND " AXIS_LIBRARY_SQL_KEPT_BY_HAND("khs") "))"

/* SQL: the library file @f has a link brought over and not let go of. */
#define AXIS_LIBRARY_SQL_FILE_BROUGHT(f) \
	"(EXISTS (SELECT 1 FROM movie_file kbm WHERE kbm.file_id = " f " AND " AXIS_LIBRARY_SQL_BROUGHT("kbm") ")" \
	" OR EXISTS (SELECT 1 FROM series_file kbs WHERE kbs.file_id = " f " AND " AXIS_LIBRARY_SQL_BROUGHT("kbs") "))"

/* ── May a conversion replace it? ────────────────────────────────── */

/*
 * May a conversion replace the file with its converted file?  @kept_by_hand:
 * a link of it is kept by hand (AXIS_LIBRARY_SQL_FILE_KEPT_BY_HAND, read
 * now); @convert_kept: an administrator chose to convert kept files for this
 * conversion or run (convert-kept-files).  A file brought over is not kept
 * for this question: it is converted as any other file, and stays brought
 * over (the marks are never written by a conversion).  The gate "kept", a
 * run's list and the pages ask this and nothing else.
 */
gboolean
axis_library_conversion_may_replace(
	gboolean kept_by_hand,
	gboolean convert_kept
);

/* ── May another release replace it? ─────────────────────────────── */

/* The setting "Better releases": its key, values and the default. */
#define AXIS_LIBRARY_SETTING_UPGRADES       "quality.upgrades"
#define AXIS_LIBRARY_UPGRADES_NEVER         "never"
#define AXIS_LIBRARY_UPGRADES_PROFILE       "profile"

/*
 * Whether quality.upgrades is "never" (the default, also while the setting
 * is not declared or @settings is %NULL): Axis replaces no file it has with
 * another release by itself, whatever a quality profile says.  The one
 * reader of the setting; a job that needs a steady view reads it once (the
 * modules' rules, an import's settings, a search's context).  Any thread.
 */
gboolean
axis_library_upgrades_never(AxisSettings *settings);

/**
 * AxisLibraryRelease:
 * @AXIS_LIBRARY_RELEASE_MAY: Axis may take a better release for it by
 *   itself; the quality profile says what is better
 * @AXIS_LIBRARY_RELEASE_NEVER: Settings, Better releases, is "never"
 * @AXIS_LIBRARY_RELEASE_BROUGHT: brought over and not let go of: not
 *   upgraded automatically
 * @AXIS_LIBRARY_RELEASE_KEPT: a person keeps it by hand
 *
 * Why no release replaces a file without a person's own grab, the reason
 * that binds most last.
 */
typedef enum
{
	AXIS_LIBRARY_RELEASE_MAY = 0,
	AXIS_LIBRARY_RELEASE_NEVER,
	AXIS_LIBRARY_RELEASE_BROUGHT,
	AXIS_LIBRARY_RELEASE_KEPT
} AxisLibraryRelease;

/*
 * May another release replace a file Axis has, with no person's own grab of
 * it: a scheduled search, Search now, a search after a request's approval or
 * a change of profile, a one-click grab, the import of a grab Axis made?
 * @upgrades_never: axis_library_upgrades_never(), read by the caller once;
 * @kept: the link is kept (movie_file.kept, series_file.kept); @brought: with
 * @kept, it is kept because it was brought over (AXIS_LIBRARY_SQL_BROUGHT).
 *
 * The setting is read first: with "never" nothing replaces a file by itself,
 * whatever the marks say.  The answer is the refusal that binds most, for
 * the words and for a person's own grab: a file kept by hand, or brought
 * over, is replaced by a person's grab only with the tick that names it
 * (axis_library_release_needs_tick()); under "never" a person's grab from a
 * manual search replaces it after a confirmation that says so.  The one test
 * of the engine's paths and the pages' words.
 */
AxisLibraryRelease
axis_library_release_may_replace(
	gboolean upgrades_never,
	gboolean kept,
	gboolean brought
);

/* Whether @refusal holds against a person's own grab too, until they tick
 * the file on its confirmation: kept by hand, or brought over. */
gboolean
axis_library_release_needs_tick(AxisLibraryRelease refusal);

/* The refusal the words name (a search's report, a release's reason, a
 * page): @refusal, except that while Settings say never a brought-over file
 * is said as any file Axis has, since nothing is upgraded automatically then
 * and "not upgraded automatically" would say nothing.  Words only: the tick
 * is still axis_library_release_needs_tick() of @refusal itself. */
AxisLibraryRelease
axis_library_release_said(
	AxisLibraryRelease refusal,
	gboolean           upgrades_never
);

/* What @refusal says of a title's file, as the end of a sentence about it
 * ("its file is ..."): "kept by hand", "brought over, and Axis does not
 * upgrade it automatically", "in the library, and Axis never replaces a
 * file it has with another release (Settings, Better releases)".  %NULL for
 * %AXIS_LIBRARY_RELEASE_MAY.  Static. */
const gchar *
axis_library_release_words(AxisLibraryRelease refusal);

G_END_DECLS

#endif /* AXIS_LIBRARY_KEEP_H */
