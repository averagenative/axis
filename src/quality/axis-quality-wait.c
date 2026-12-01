/*
 * axis-quality-wait.c - a profile's waits: how long a title waits before a
 * lower quality is accepted, when the next step is over, and the waits in
 * words
 * SPDX-License-Identifier: AGPL-3.0-or-later
 *
 * A profile gives each tier of its order a number of days (0: at once),
 * never fewer than the tier above it.  The days count from the start of the
 * title's wait, which the module gives.  A step is the run of tiers with the
 * same number of days; a step is over when that many days have passed.
 * Pure: the time is an input.
 */

#include "quality/axis-quality-private.h"

#include <string.h>

#define DAY_US G_GINT64_CONSTANT(86400000000)

void
axis_quality_waits_of(
	const AxisQualityProfile *profile,
	AxisQualityWaits         *waits
){
	guint n;
	guint i;

	g_return_if_fail(profile != NULL && waits != NULL);

	memset(waits, 0, sizeof(*waits));
	n = MIN(profile->n_allowed, AXIS_QUALITY_N_LADDER);
	waits->n_allowed = n;
	for (i = 0; i < n; i++) {
		waits->allowed[i] = profile->allowed[i];
		waits->tier[i] = MIN(profile->tier[i], AXIS_QUALITY_N_LADDER - 1);
	}
	for (i = 0; i < AXIS_QUALITY_N_LADDER; i++)
		waits->days[i] = CLAMP(profile->wait_days[i], 0, AXIS_QUALITY_MAX_WAIT_DAYS);
	waits->allow_unknown = profile->allow_unknown;
}

static guint
n_tiers(const AxisQualityWaits *waits)
{
	return waits->n_allowed == 0 ? 0 : waits->tier[waits->n_allowed - 1] + 1;
}

gboolean
axis_quality_waits_any(const AxisQualityWaits *waits)
{
	guint t;

	for (t = 0; waits != NULL && t < n_tiers(waits); t++) {
		if (waits->days[t] > 0)
			return TRUE;
	}
	return FALSE;
}

gint
axis_quality_waits_days(
	const AxisQualityWaits *waits,
	AxisQuality             quality
){
	guint i;

	if (waits == NULL || waits->n_allowed == 0)
		return 0;
	if (quality == AXIS_QUALITY_UNKNOWN)
		return waits->allow_unknown ? waits->days[n_tiers(waits) - 1] : 0;
	for (i = 0; i < waits->n_allowed; i++) {
		if (waits->allowed[i] == quality)
			return waits->days[waits->tier[i]];
	}
	return 0;
}

gint64
axis_quality_wait_lift(
	gint64 since_us,
	gint   days
){
	gint64 lift = since_us + (gint64)days * DAY_US;

	/* Up to the start of a UTC day (the epoch is a day's start). */
	return lift % DAY_US == 0 ? lift : lift - lift % DAY_US + DAY_US;
}

gint64
axis_quality_waits_next(
	const AxisQualityWaits *waits,
	gint64                  since_us,
	gint64                  now_us
){
	gint64 next = 0;
	guint t;

	if (waits == NULL || since_us <= 0)
		return 0;
	for (t = 0; t < n_tiers(waits); t++) {
		gint64 lift;

		if (waits->days[t] <= 0)
			continue;
		lift = axis_quality_wait_lift(since_us, waits->days[t]);
		if (lift > now_us && (next == 0 || lift < next))
			next = lift;
	}
	return next;
}

gchar *
axis_quality_day_text(gint64 us)
{
	g_autoptr(GDateTime) when = g_date_time_new_from_unix_utc(us / G_USEC_PER_SEC);

	return when != NULL ? g_date_time_format(when, "%Y-%m-%d") : g_strdup("an unknown day");
}

/* Whether a quality of the tiers [@first, @last] is of @klass. */
static gboolean
class_in(
	const AxisQualityWaits *waits,
	AxisQualityClass        klass,
	guint                   first,
	guint                   last
){
	guint i;

	for (i = 0; i < waits->n_allowed; i++) {
		if (waits->tier[i] >= first && waits->tier[i] <= last && axis_quality_class(waits->allowed[i]) == klass)
			return TRUE;
	}
	return FALSE;
}

gchar *
axis_quality_waits_words(
	const AxisQualityWaits *waits,
	guint                   first,
	guint                   last,
	gboolean                unknown
){
	g_autoptr(GPtrArray) words = g_ptr_array_new_with_free_func(g_free);
	guint tiers = n_tiers(waits);
	guint i;
	guint k;

	for (i = 0; i < waits->n_allowed; i++) {
		AxisQualityClass klass = axis_quality_class(waits->allowed[i]);
		gboolean alone;
		gboolean seen = FALSE;

		if (waits->tier[i] < first || waits->tier[i] > last)
			continue;
		/* A class none of the other tiers has is said as a class ("1080p");
		 * one shared with them, quality by quality ("WEB-DL 1080p"). */
		alone = (first == 0 || !class_in(waits, klass, 0, first - 1)) &&
			(last + 1 >= tiers || !class_in(waits, klass, last + 1, tiers - 1));
		if (alone) {
			for (k = 0; k < words->len && !seen; k++)
				seen = strcmp(g_ptr_array_index(words, k), axis_quality_class_label(klass)) == 0;
			if (!seen)
				g_ptr_array_add(words, g_strdup(axis_quality_class_label(klass)));
		} else {
			g_ptr_array_add(words, g_strdup(axis_quality_label(waits->allowed[i])));
		}
	}
	if (unknown)
		g_ptr_array_add(words, g_strdup("a release of unknown quality"));
	if (words->len == 0)
		return g_strdup("nothing");
	return axis_quality_join(words, " or ");
}

gchar *
axis_quality_waits_text(
	const AxisQualityWaits *waits,
	gint64                  since_us,
	gint64                  now_us
){
	g_autoptr(GString) later = g_string_new(NULL);
	g_autofree gchar *now_words = NULL;
	guint tiers;
	guint t;
	guint open = 0;	/* the tiers before it are accepted now */
	gboolean any_later = FALSE;

	if (waits == NULL || since_us <= 0 || !axis_quality_waits_any(waits))
		return NULL;
	tiers = n_tiers(waits);
	/* What waits no days is taken at once, whenever the wait started. */
	while (open < tiers && (waits->days[open] <= 0 || axis_quality_wait_lift(since_us, waits->days[open]) <= now_us))
		open++;
	if (open >= tiers)
		return NULL;
	/* Each later step: the run of tiers with the same days. */
	t = open;
	while (t < tiers) {
		guint end = t;
		g_autofree gchar *words = NULL;
		g_autofree gchar *day = NULL;

		while (end + 1 < tiers && waits->days[end + 1] == waits->days[t])
			end++;
		words = axis_quality_waits_words(waits, t, end, end + 1 == tiers && waits->allow_unknown);
		day = axis_quality_day_text(axis_quality_wait_lift(since_us, waits->days[t]));
		g_string_append_printf(later, "%s%s%s from %s", any_later ? ", " : "", words, any_later ? "" : " is accepted",
			day);
		any_later = TRUE;
		t = end + 1;
	}
	/* The first tier is taken at once, so something is accepted now. */
	now_words = open > 0 ? axis_quality_waits_words(waits, 0, open - 1, FALSE) : g_strdup("nothing");
	return g_strdup_printf("Waiting for %s: %s.", now_words, later->str);
}
