/*
 * quiet-hours.c - nothing is grabbed or converted at certain hours
 * SPDX-License-Identifier: AGPL-3.0-or-later
 *
 * A time is a wall clock's in a time zone, so on the days the clock is put
 * forward or back the hours are as a person reads them.
 */

#include <stdio.h>
#include <string.h>

#include "axis-plugin.h"

/* "22:30" as minutes of the day, or -1. */
static gint
minutes_of(const gchar *text)
{
	guint hour = 0;
	guint minute = 0;
	gchar more = '\0';

	if (strlen(text) > 5 || sscanf(text, "%2u:%2u%c", &hour, &minute, &more) != 2 || hour > 23 || minute > 59)
		return -1;
	return (gint)(hour * 60 + minute);
}

static GTimeZone *
zone_of(const AxisPluginHost *host)
{
	g_autofree gchar *name = host->setting(host, "zone");
	GTimeZone *zone = *name != '\0' ? g_time_zone_new_identifier(name) : g_time_zone_new_local();

	return zone;
}

static gboolean
activate(
	const AxisPluginHost  *host,
	gchar                **reason
){
	g_autofree gchar *from = host->setting(host, "from");
	g_autofree gchar *to = host->setting(host, "to");
	g_autoptr(GTimeZone) zone = zone_of(host);

	if (minutes_of(from) < 0 || minutes_of(to) < 0) {
		host->reason(host, "A time is written as 22:30.");
		return FALSE;
	}
	if (zone == NULL) {
		host->reason(host, "The time zone is not one this system knows. Write it as Europe/London.");
		return FALSE;
	}
	return TRUE;
}

/* Seconds until the quiet hours end, 0 outside them.  @now is injected for
 * the tests by a setting of theirs. */
static guint
quiet_left(const AxisPluginHost *host)
{
	g_autofree gchar *from_text = host->setting(host, "from");
	g_autofree gchar *to_text = host->setting(host, "to");
	g_autofree gchar *days = host->setting(host, "days");
	gint from = minutes_of(from_text);
	gint to = minutes_of(to_text);
	gint64 fixed = host->setting_integer(host, "now");
	g_autoptr(GTimeZone) zone = zone_of(host);
	g_autoptr(GDateTime) now = NULL;
	gint minute;
	gint day;
	gint left = 0;
	gboolean in;

	if (zone == NULL)
		zone = g_time_zone_new_utc();
	if (fixed > 0) {
		g_autoptr(GDateTime) utc = g_date_time_new_from_unix_utc(fixed);

		now = g_date_time_to_timezone(utc, zone);
	} else {
		now = g_date_time_new_now(zone);
	}
	minute = g_date_time_get_hour(now) * 60 + g_date_time_get_minute(now);
	day = g_date_time_get_day_of_week(now);
	if (from == to)
		in = FALSE;
	else if (from < to)
		in = minute >= from && minute < to;
	else
		in = minute >= from || minute < to;
	/* The hours after midnight belong to the evening before. */
	if (in && from > to && minute < to)
		day = day == 1 ? 7 : day - 1;
	if (in && strcmp(days, "Monday to Friday") == 0)
		in = day <= 5;
	else if (in && strcmp(days, "Saturday and Sunday") == 0)
		in = day >= 6;
	if (in) {
		left = to - minute;
		if (left <= 0)
			left += 24 * 60;
		left = left * 60 - g_date_time_get_second(now);
	}
	return (guint)MAX(left, 0);
}

static AxisPluginVerdict
decide(
	const AxisPluginHost *host,
	const AxisPluginCall *call,
	AxisPluginAnswer     *answer
){
	gboolean grab = strcmp(call->name, "grab.before") == 0;
	guint left;

	if (!host->setting_boolean(host, grab ? "grabs" : "conversions"))
		return AXIS_PLUGIN_ABSTAIN;
	/* What a person asks for by hand is not kept waiting. */
	if (grab && strcmp(host->field(host, call, "manual"), "true") == 0)
		return AXIS_PLUGIN_ABSTAIN;
	left = quiet_left(host);
	if (left == 0)
		return AXIS_PLUGIN_ABSTAIN;
	host->answer_delay(answer, left);
	host->answer_reason(answer, "It is within the quiet hours.");
	return AXIS_PLUGIN_DELAY;
}

static const AxisPluginSetting settings[] = {
	{ "from", AXIS_PLUGIN_SETTING_TEXT, "Quiet from", "As 22:30. When it is later than the end, the hours go past midnight.",
	  "00:00", 0, 0, NULL },
	{ "to", AXIS_PLUGIN_SETTING_TEXT, "Quiet until", "The same as the start: never quiet.", "00:00", 0, 0, NULL },
	{ "days", AXIS_PLUGIN_SETTING_CHOICE, "Days", "The day the hours begin on.", "Every day", 0, 0,
	  "Every day|Monday to Friday|Saturday and Sunday" },
	{ "zone", AXIS_PLUGIN_SETTING_TEXT, "Time zone", "As Europe/London. Empty: the one Axis runs in.", "", 0, 0, NULL },
	{ "grabs", AXIS_PLUGIN_SETTING_BOOLEAN, "Hold back automatic grabs", "What you grab by hand is never held back.", "true", 0,
	  0, NULL },
	{ "conversions", AXIS_PLUGIN_SETTING_BOOLEAN, "Hold back conversions", "Those that are running go on.", "true", 0, 0, NULL },
	{ "now", AXIS_PLUGIN_SETTING_INTEGER, "Pretend it is (seconds since 1970)", "To try the hours out. 0: now.", "0", 0,
	  G_GINT64_CONSTANT(4102444800), NULL },
	{ NULL, 0, NULL, NULL, NULL, 0, 0, NULL }
};

static const gchar *const hooks[] = { "convert.before", "grab.before", NULL };

AXIS_PLUGIN_DEFINE({
	AXIS_PLUGIN_HEAD, "quiet-hours", "Quiet hours", "1.0", "AGPL-3.0-or-later",
	"Holds back automatic grabs and conversions at certain hours.",
	settings, NULL, hooks, NULL, NULL, 10, activate, NULL, NULL, decide, NULL, NULL, 0, 0, 0, NULL
});
