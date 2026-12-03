/*
 * axis-test-release.h - what a release name holds of a series
 * (axis_release_states()), in the words of the corpora's "holds" label
 * SPDX-License-Identifier: AGPL-3.0-or-later
 *
 * tests/test-release.c compares a line's "holds" with this, and
 * tests/tools/axis-release-audit.c prints it with --json, so that both say it
 * the same way:
 *
 *   "date 2024-03-29"           an air date
 *   "complete"                  "Complete" with no season: every season
 *   "season 2", "seasons 1-6"   whole seasons
 *   "episodes 2: 6,7,8"         episodes of one season, as read
 *   "absolute 1-12"             absolute numbers only (a run as its ends,
 *   "absolute 4,6"              others listed), and with a season stated:
 *   "absolute 15 with season 3"
 *   "nothing <code>"            nothing it can name, and why
 *                               ("nothing no_episode", "nothing cross_season",
 *                               "nothing partial_season", "nothing season_list")
 *
 * Header only (static inline): the audit tool is also built alone, from the
 * parser's sources and itself.
 */

#ifndef AXIS_TEST_RELEASE_H
#define AXIS_TEST_RELEASE_H

#include <glib.h>

#include "release/axis-release.h"

G_BEGIN_DECLS

/* @numbers as "a,b,c", or as "a-b" when @runs and they rise one by one. */
static inline void
axis_test_release_numbers(
	GString    *out,
	const gint *numbers,
	guint       n,
	gboolean    runs
){
	gboolean run = runs && n > 1;
	guint i;

	for (i = 1; run && i < n; i++)
		run = numbers[i] == numbers[i - 1] + 1;
	if (run) {
		g_string_append_printf(out, "%d-%d", numbers[0], numbers[n - 1]);
		return;
	}
	for (i = 0; i < n; i++)
		g_string_append_printf(out, "%s%d", i > 0 ? "," : "", numbers[i]);
}

/* What @release holds, in the words above. */
static inline gchar *
axis_test_release_holds(const AxisRelease *release)
{
	GString *out = g_string_new(NULL);
	AxisReleaseStates s;

	axis_release_states(release, &s);
	switch (s.kind) {
	case AXIS_RELEASE_HOLDS_DATE:
		g_string_append_printf(out, "date %s", s.date);
		break;
	case AXIS_RELEASE_HOLDS_COMPLETE:
		g_string_append(out, "complete");
		break;
	case AXIS_RELEASE_HOLDS_SEASONS:
		if (s.season_last > s.season_first)
			g_string_append_printf(out, "seasons %d-%d", s.season_first, s.season_last);
		else
			g_string_append_printf(out, "season %d", s.season_first);
		break;
	case AXIS_RELEASE_HOLDS_EPISODES:
		g_string_append_printf(out, "episodes %d: ", s.season_first);
		axis_test_release_numbers(out, s.episodes, s.n_episodes, FALSE);
		break;
	case AXIS_RELEASE_HOLDS_NOTHING:
	default:
		if (g_strcmp0(s.code, "absolute_only") == 0 && release != NULL) {
			g_string_append(out, "absolute ");
			axis_test_release_numbers(out, release->absolute, MIN(release->absolute_count,
				(guint)AXIS_RELEASE_MAX_NUMBERS), TRUE);
			if (s.with_season)
				g_string_append_printf(out, " with season %d", release->season_first);
		} else {
			g_string_append_printf(out, "nothing %s", s.code != NULL ? s.code : "(no code)");
		}
		break;
	}
	return g_string_free(out, FALSE);
}

G_END_DECLS

#endif /* AXIS_TEST_RELEASE_H */
