/*
 * axis-api-limits.h - what an API token may add and search for in 24 hours,
 * the module "API" that holds the two settings, and the title searches of a
 * minute
 * SPDX-License-Identifier: AGPL-3.0-or-later
 *
 * (add-title-api; add-automation-api, design.md section 9.)  A rolling 24
 * hours for each token, counted from its rows of api_token_use, so that a
 * restart does not reset it.  What a call is about to add is written to the
 * call's own row before the engine is called, with the token's row locked:
 * calls at once cannot pass a ceiling together, and one that the daemon did
 * not outlive is counted.  The row is corrected to what was added when the
 * call ends.  How many seasons a new series has, with none named, is known
 * once its numbering was read: the searches are counted then, before the
 * series is kept.
 *
 * (add-title-search-api; add-automation-api, design.md section 9.)  Title
 * searches that ask the details provider have a budget of a minute, for a
 * token and for all of them together, in memory (AxisApiSearches).
 */

#ifndef AXIS_API_LIMITS_H
#define AXIS_API_LIMITS_H

#include <glib.h>

#include "core/axis-module.h"
#include "core/axis-settings.h"
#include "db/axis-db-pool.h"

G_BEGIN_DECLS

#define AXIS_API_MODULE_ID              "api"
#define AXIS_API_SETTING_ADDS_A_DAY     "api.adds_a_day"
#define AXIS_API_SETTING_SEARCHES_A_DAY "api.searches_a_day"
#define AXIS_API_ADDS_A_DAY             100
#define AXIS_API_SEARCHES_A_DAY         400
/* The largest value of either setting. */
#define AXIS_API_A_DAY_MAX              10000

typedef enum
{
	AXIS_API_LIMIT_NONE,		/* there is room */
	AXIS_API_LIMIT_ADDS,
	AXIS_API_LIMIT_SEARCHES
} AxisApiLimit;

/**
 * AxisApiRoom:
 * @limit: the ceiling that has no room, or %AXIS_API_LIMIT_NONE
 * @most: that ceiling
 * @never: the call asks for more than the ceiling itself, so that waiting
 *   does not help
 * @wait_s: how long until enough of what is counted is 24 hours old (0 when
 *   @never)
 */
typedef struct
{
	AxisApiLimit limit;
	gint64       most;
	gboolean     never;
	gint64       wait_s;
} AxisApiRoom;

/**
 * axis_api_limits_take:
 * @settings: (nullable): where the two ceilings are set; %NULL: the defaults
 * @token_id: the token
 * @use_id: the call's own row of api_token_use, which is not counted
 * @titles: how many titles the call is about to add
 * @searches: how many searches it is about to start
 * @take: write them to the call's row when there is room
 * @room: (out): whether there is
 *
 * Blocks.  Returns: %FALSE for the database's error only
 */
gboolean
axis_api_limits_take(
	AxisDbPool    *pool,
	AxisSettings  *settings,
	gint64         token_id,
	gint64         use_id,
	guint          titles,
	guint          searches,
	gboolean       take,
	AxisApiRoom   *room,
	GError       **error
);

/* One sentence or two for a person, naming the setting. */
gchar *
axis_api_room_message(const AxisApiRoom *room);

/* In any 60 seconds: title searches that ask the provider, for one token and
 * for all of them together. */
#define AXIS_API_TOKEN_SEARCHES_A_MINUTE 30
#define AXIS_API_SEARCHES_A_MINUTE       60

/* The title searches of the last minute.  Not thread-safe: the API's main
 * loop alone uses it. */
typedef struct _AxisApiSearches AxisApiSearches;

AxisApiSearches *
axis_api_searches_new(void);

void
axis_api_searches_free(AxisApiSearches *self);

/**
 * axis_api_searches_take:
 * @now: monotonic
 * @all: (out): with no room, whether it is all tokens together that have none
 *
 * Counts one search of @token_id.
 *
 * Returns: 0, or how long until there is room for it (microseconds), and
 *   nothing is counted
 */
gint64
axis_api_searches_take(
	AxisApiSearches *self,
	gint64           token_id,
	gint64           now,
	gboolean        *all
);

/* The search of @token_id counted at @when asked no provider: it is not
 * counted. */
void
axis_api_searches_give_back(
	AxisApiSearches *self,
	gint64           token_id,
	gint64           when
);

/* The module "API": its two settings, on the Settings page. */
const AxisModuleInfo *
axis_api_get_module(void);

G_END_DECLS

#endif /* AXIS_API_LIMITS_H */
