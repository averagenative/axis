/*
 * axis-api-ops-titles.inc - the table's entries for adding movies and
 * series (add-title-api), included by api/axis-api-ops.c
 * SPDX-License-Identifier: AGPL-3.0-or-later
 *
 * Two operations, for a service that takes and decides requests of its own
 * (Jellyseerr, Overseerr) and hands Axis what it approved: the title by its
 * TMDb number, and for a series the seasons.  Axis adds it as an approval of
 * one of its own requests places a title (requests/axis-requests.h,
 * axis_requests_add_decided()): the administrator's library folder and
 * quality profile for requested titles, searched for at once.  Nothing is
 * removed, narrowed or replaced, so both are in the scope "act".
 */

#define TITLES_AREA "Movies and series"

static const gchar *const added_kind_words[] = { "movie", "series", NULL };

static const AxisApiMember added_title_members[] = {
	{ "kind", AXIS_API_TYPE_WORD, 0, added_kind_words, FALSE, NULL, 0, "What was added." },
	{ "id", AXIS_API_TYPE_ID, 0, NULL, FALSE, NULL, 0, "The movie's or the series' number in Axis." },
	{ "title_id", AXIS_API_TYPE_ID, 0, NULL, FALSE, NULL, 0, "The stored title's number." },
	{ "tmdb_id", AXIS_API_TYPE_INTEGER, 0, NULL, FALSE, NULL, 0, "The TMDb number it was asked by." },
	{ "name", AXIS_API_TYPE_STRING, AXIS_API_UNTRUSTED, NULL, FALSE, NULL, 0, "Its title, as the details provider "
		"gives it." },
	{ "year", AXIS_API_TYPE_INTEGER, AXIS_API_NULLABLE, NULL, FALSE, NULL, 0, "Its year, when one is known." },
	{ "added", AXIS_API_TYPE_BOOLEAN, 0, NULL, FALSE, NULL, 0, "Axis added it now. False: Axis had it already, and "
		"kept its library folder and quality profile." },
	{ "seasons", AXIS_API_TYPE_ARRAY, 0, NULL, FALSE, NULL, AXIS_API_TYPE_INTEGER, "A series: the seasons now "
		"monitored and searched for because of this call (switched on, never off). A movie: empty." },
	{ "page", AXIS_API_TYPE_STRING, 0, NULL, FALSE, NULL, 0, "Its page in Axis." },
	{ NULL }
};

static const AxisApiSchema added_title_schema = {
	"AddedTitle", "A movie or a series that Axis now looks after.", added_title_members
};

static const AxisApiMember added_title_answer_members[] = {
	{ "title", AXIS_API_TYPE_OBJECT, 0, NULL, FALSE, &added_title_schema, 0, "The title." },
	{ NULL }
};

static const AxisApiSchema added_title_answer_schema = {
	"AddedTitleAnswer", "A movie or a series that Axis now looks after.", added_title_answer_members
};

static const AxisApiParam add_movie_params[] = {
	{ "tmdb_id", AXIS_API_IN_BODY, AXIS_API_TYPE_INTEGER, TRUE, 1, G_MAXINT32, NULL, 0, NULL, "The film's TMDb "
		"number, as themoviedb.org's address of it has it." },
	{ NULL }
};

static const AxisApiParam add_series_params[] = {
	{ "tmdb_id", AXIS_API_IN_BODY, AXIS_API_TYPE_INTEGER, TRUE, 1, G_MAXINT32, NULL, 0, NULL, "The series' TMDb "
		"number, as themoviedb.org's address of it has it." },
	{ "seasons", AXIS_API_IN_BODY, AXIS_API_TYPE_ARRAY, FALSE, 0, 100, NULL, AXIS_API_TYPE_INTEGER, NULL, "The "
		"season numbers to monitor and search for, each one the series' record has (0 is the specials). Left "
		"out: every season but the specials." },
	{ NULL }
};

static const AxisApiErrorUse add_title_errors[] = {
	{ 400, "invalid", "A season the series' record does not have." },
	{ 404, "not-found", "The details provider has no title of that kind with that number." },
	{ 409, "module-off", "The Movies or TV module is switched off." },
	{ 409, "needs-placement", "Axis does not have the title yet, and no library folder and quality profile are set "
		"for requested titles of its kind (Requests, Where approved titles go)." },
	{ 409, "refused", "The Movies or TV module refused to add it; the message says why." },
	{ 0, NULL, NULL }
};

#define AXIS_API_TITLE_OPS \
	{ \
		"add_movie", AXIS_API_POST, "/api/v1/movies", AXIS_API_SCOPE_ACT, TITLES_AREA, \
		"Add a movie by its TMDb number, and search for it.", \
		"For a service that takes and approves requests of its own, such as Jellyseerr: Axis adds the film as " \
		"an approval of one of its own requests does, with the library folder and quality profile set for " \
		"requested movies, monitored, and queues its search. A film Axis has already is left as it is: the call " \
		"answers with it, and added is false, so calling it again is safe.", \
		"adds a movie and searches for it", add_movie_params, 200, &added_title_answer_schema, add_title_errors, \
		"{\"tmdb_id\": 6001}", "/api/v1/movies", \
		"{\"title\": {\"kind\": \"movie\", \"id\": 412, \"title_id\": 9001, \"tmdb_id\": 6001, " \
		"\"name\": \"The Quiet Orchard\", \"year\": 2031, \"added\": true, \"seasons\": [], " \
		"\"page\": \"/films/412\"}}", \
		"Nothing: Axis searches, downloads and imports it by itself.", \
		axis_api_op_add_movie \
	}, \
	{ \
		"add_series", AXIS_API_POST, "/api/v1/series", AXIS_API_SCOPE_ACT, TITLES_AREA, \
		"Add a series, or seasons of one, by its TMDb number, and search for them.", \
		"For a service that takes and approves requests of its own, such as Jellyseerr: Axis adds the series " \
		"as an approval of one of its own requests does, with the library folder and quality profile set for " \
		"requested series and nothing monitored, then monitors the seasons given and queues their searches. " \
		"A series Axis has already keeps its folder, profile and monitoring: the seasons given are switched on, " \
		"never off. Calling it again is safe.", \
		"adds a series and searches for its seasons", add_series_params, 200, &added_title_answer_schema, \
		add_title_errors, \
		"{\"tmdb_id\": 7001, \"seasons\": [1, 2]}", "/api/v1/series", \
		"{\"title\": {\"kind\": \"series\", \"id\": 77, \"title_id\": 9002, \"tmdb_id\": 7001, " \
		"\"name\": \"Copperfen\", \"year\": 2029, \"added\": true, \"seasons\": [1, 2], " \
		"\"page\": \"/series/77\"}}", \
		"Nothing: Axis searches, downloads and imports the seasons by itself.", \
		axis_api_op_add_series \
	}
