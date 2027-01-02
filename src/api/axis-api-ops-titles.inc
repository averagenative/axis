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
 * removed, narrowed or replaced.  Both are in the scope "add", which is
 * theirs alone: what they add is fetched to the administrator's disks.
 *
 * (add-title-search-api.)  Three reads for a client that is its own request
 * window: which kinds can be added now (list_request_kinds), a search by name
 * (search_titles) and one title, with a series' seasons (get_title); and
 * add_book and add_album, in the same scope "add", by the stored title that
 * the search gives.  Every add takes an optional "for": who the client asks
 * for, added to the actor wherever it is kept or told.
 */

#define TITLES_AREA "Titles"

/* The kinds a title can be of, in the order of list_request_kinds: an open
 * list, so that a kind a later Axis adds is a new word. */
static const gchar *const title_kind_words[] = { "movie", "series", "book", "album", NULL };

/* Where a title stands in the library, the least first (an open list). */
static const gchar *const title_state_words[] = {
	"absent", "closed", "declined", "requested", "wanted", "downloading", "partly_available", "available", NULL
};

/* Why a kind cannot be added now (an open list). */
static const gchar *const kind_reason_words[] = {
	"module-off", "requests-off", "needs-placement", "needs-provider-key", NULL
};

static const AxisApiMember request_kind_members[] = {
	{ "kind", AXIS_API_TYPE_WORD, 0, title_kind_words, TRUE, NULL, 0, "The kind of title." },
	{ "ready", AXIS_API_TYPE_BOOLEAN, 0, NULL, FALSE, NULL, 0, "An add of a title of this kind that Axis does not "
		"have would work now. A search works whenever the kind's module is on." },
	{ "reason", AXIS_API_TYPE_WORD, AXIS_API_NULLABLE, kind_reason_words, TRUE, NULL, 0, "Why not, when ready is "
		"false: module-off (the kind's module is switched off), requests-off (the Requests module is), "
		"needs-placement (no library folder and profile are set for the kind: Media, Requests, Defaults) or "
		"needs-provider-key (the details provider it is searched with has no key: Settings, Metadata)." },
	{ "searchable", AXIS_API_TYPE_BOOLEAN, 0, NULL, FALSE, NULL, 0, "search_titles answers for this kind now: its "
		"module is on and a details provider serves it." },
	{ "provider", AXIS_API_TYPE_STRING, AXIS_API_NULLABLE, NULL, FALSE, NULL, 0, "The details provider the kind is "
		"searched with (\"tmdb\", \"hardcover\", \"musicbrainz\"); null when none can answer." },
	{ "add", AXIS_API_TYPE_STRING, 0, NULL, FALSE, NULL, 0, "The operation that adds a title of this kind." },
	{ NULL }
};

static const AxisApiSchema request_kind_schema = {
	"RequestKind", "A kind of title, and whether one can be added now.", request_kind_members
};

static const AxisApiMember request_kinds_answer_members[] = {
	{ "kinds", AXIS_API_TYPE_ARRAY, 0, NULL, FALSE, &request_kind_schema, AXIS_API_TYPE_OBJECT, "Every kind, in the "
		"order movie, series, book, album." },
	{ NULL }
};

static const AxisApiSchema request_kinds_answer_schema = {
	"RequestKindsAnswer", "The kinds of title, and which can be added now.", request_kinds_answer_members
};

/* The members of a title found, which a title read has too. */
#define FOUND_TITLE_MEMBERS \
	{ "title_id", AXIS_API_TYPE_ID, 0, NULL, FALSE, NULL, 0, "The stored title's number: what get_title, add_book " \
		"and add_album take." }, \
	{ "kind", AXIS_API_TYPE_WORD, 0, title_kind_words, TRUE, NULL, 0, "Its kind." }, \
	{ "provider", AXIS_API_TYPE_STRING, 0, NULL, FALSE, NULL, 0, "The details provider its record is from." }, \
	{ "provider_id", AXIS_API_TYPE_STRING, 0, NULL, FALSE, NULL, 0, "Its number or name at that provider." }, \
	{ "tmdb_id", AXIS_API_TYPE_INTEGER, AXIS_API_NULLABLE, NULL, FALSE, NULL, 0, "A movie's or a series' TMDb " \
		"number: what add_movie and add_series take. Null for another kind." }, \
	{ "name", AXIS_API_TYPE_STRING, AXIS_API_UNTRUSTED, NULL, FALSE, NULL, 0, "Its title, as the provider gives it." }, \
	{ "year", AXIS_API_TYPE_INTEGER, AXIS_API_NULLABLE, NULL, FALSE, NULL, 0, "Its year, when one is known." }, \
	{ "overview", AXIS_API_TYPE_STRING, AXIS_API_UNTRUSTED, NULL, FALSE, NULL, 0, "What it is about, at most 300 " \
		"characters; empty when the provider says nothing." }, \
	{ "poster", AXIS_API_TYPE_STRING, AXIS_API_NULLABLE, NULL, FALSE, NULL, 0, "The address of a small poster or " \
		"cover at the provider's own image host (conventions: Posters), fetched without the token; null for none." }, \
	{ "state", AXIS_API_TYPE_WORD, 0, title_state_words, TRUE, NULL, 0, "Where it stands: absent (Axis does not " \
		"have it), closed (an administrator closed it to requests), declined or requested (a request of the portal " \
		"for it was declined, or waits for an administrator), wanted (Axis has it, without a file, and looks for it " \
		"unless a person stopped that on its page), downloading, partly_available or available." }, \
	{ "authors", AXIS_API_TYPE_STRING, AXIS_API_NULLABLE | AXIS_API_UNTRUSTED, NULL, FALSE, NULL, 0, "A book's " \
		"authors, as one text; null for another kind." }, \
	{ "artist", AXIS_API_TYPE_STRING, AXIS_API_NULLABLE | AXIS_API_UNTRUSTED, NULL, FALSE, NULL, 0, "An album's " \
		"artist credit; null for another kind." }, \
	{ "page", AXIS_API_TYPE_STRING, AXIS_API_NULLABLE, NULL, FALSE, NULL, 0, "Its page in Axis, when Axis has it." }

static const AxisApiMember found_title_members[] = {
	FOUND_TITLE_MEMBERS,
	{ NULL }
};

static const AxisApiSchema found_title_schema = {
	"FoundTitle", "A title, and where it stands in the library.", found_title_members
};

static const AxisApiMember title_search_answer_members[] = {
	{ "titles", AXIS_API_TYPE_ARRAY, 0, NULL, FALSE, &found_title_schema, AXIS_API_TYPE_OBJECT, "At most 20, in "
		"the provider's order. Titles marked as adult, or whose mark is not known, are left out." },
	{ "page", AXIS_API_TYPE_INTEGER, 0, NULL, FALSE, NULL, 0, "The page." },
	{ "more", AXIS_API_TYPE_BOOLEAN, 0, NULL, FALSE, NULL, 0, "There is another page." },
	{ "stale", AXIS_API_TYPE_BOOLEAN, 0, NULL, FALSE, NULL, 0, "The provider did not answer in time, or was not "
		"asked: the titles are what Axis found before, and may be none. That is no error: call again a few seconds "
		"later." },
	{ NULL }
};

static const AxisApiSchema title_search_answer_schema = {
	"TitleSearchAnswer", "A page of titles found.", title_search_answer_members
};

static const AxisApiMember title_season_members[] = {
	{ "number", AXIS_API_TYPE_INTEGER, 0, NULL, FALSE, NULL, 0, "The season's number, in the numbering the series "
		"follows in Axis; 0 is the specials." },
	{ "episodes", AXIS_API_TYPE_INTEGER, AXIS_API_NULLABLE, NULL, FALSE, NULL, 0, "How many episodes the record "
		"lists; null when it does not say." },
	{ "state", AXIS_API_TYPE_WORD, 0, title_state_words, TRUE, NULL, 0, "Where the season stands, in the words of the "
		"title's state." },
	{ NULL }
};

static const AxisApiSchema title_season_schema = {
	"TitleSeason", "A season of a series.", title_season_members
};

static const AxisApiMember title_read_members[] = {
	FOUND_TITLE_MEMBERS,
	{ "seasons", AXIS_API_TYPE_ARRAY, 0, NULL, FALSE, &title_season_schema, AXIS_API_TYPE_OBJECT, "A series' "
		"seasons, the specials first; empty for another kind, and for a series whose seasons the provider has not "
		"listed yet." },
	{ "latest_season", AXIS_API_TYPE_INTEGER, AXIS_API_NULLABLE, NULL, FALSE, NULL, 0, "A series' highest season "
		"number but the specials: what add_series takes to ask for the latest season alone. Null for another kind, "
		"or when it has none." },
	{ NULL }
};

static const AxisApiSchema title_read_schema = {
	"TitleRead", "A title, where it stands, and a series' seasons.", title_read_members
};

static const AxisApiMember title_read_answer_members[] = {
	{ "title", AXIS_API_TYPE_OBJECT, 0, NULL, FALSE, &title_read_schema, 0, "The title." },
	{ "stale", AXIS_API_TYPE_BOOLEAN, 0, NULL, FALSE, NULL, 0, "A series whose record is missing or old, and whose "
		"provider did not answer in time: its seasons and latest_season are what Axis read before, and may lack a new "
		"one. False for another kind." },
	{ NULL }
};

static const AxisApiSchema title_read_answer_schema = {
	"TitleReadAnswer", "One title.", title_read_answer_members
};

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
	{ "seasons", AXIS_API_TYPE_ARRAY, 0, NULL, FALSE, NULL, AXIS_API_TYPE_INTEGER, "A series: the seasons "
		"that this call switched on and searches for; empty when it changed nothing. A movie: empty." },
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

/* (add-title-search-api.)  Who the client asks for: it goes with the actor
 * wherever that goes (api/axis-api-titles.c, actor_of()). */
#define FOR_PARAM \
	{ "for", AXIS_API_IN_BODY, AXIS_API_TYPE_STRING, FALSE, 1, 100, NULL, 0, NULL, "(Since 1.3.) Who the title is " \
		"added for, such as the chat account of the person the client acts for: at most 100 characters, without " \
		"control characters or characters that change the direction of text. It is added to the actor (\"alice via " \
		"API (lattice) for @sam:matrix.example.com\") in the title's history and in who added it, as its page " \
		"shows, and goes with the actor to every plugin that takes title.added; for an album it is also kept as who " \
		"added the album's artist, when that is new, and written to Axis's log. The whole text is at most 200 bytes, " \
		"and a longer one is cut at the end of for, never in the token's name: for always keeps its first 88 " \
		"characters when they are ASCII, and at least its first 22 otherwise. It is not an account of Axis's." }

static const AxisApiParam add_movie_params[] = {
	{ "tmdb_id", AXIS_API_IN_BODY, AXIS_API_TYPE_INTEGER, TRUE, 1, G_MAXINT32, NULL, 0, NULL, "The film's TMDb "
		"number, as themoviedb.org's address of it has it." },
	FOR_PARAM,
	{ NULL }
};

static const AxisApiParam add_series_params[] = {
	{ "tmdb_id", AXIS_API_IN_BODY, AXIS_API_TYPE_INTEGER, TRUE, 1, G_MAXINT32, NULL, 0, NULL, "The series' TMDb "
		"number, as themoviedb.org's address of it has it." },
	{ "seasons", AXIS_API_IN_BODY, AXIS_API_TYPE_ARRAY, FALSE, 1, 100, NULL, AXIS_API_TYPE_INTEGER, NULL, "The "
		"season numbers to monitor and search for (0 is the specials), each one that the series has in the "
		"numbering it follows in Axis. Left out, for a series Axis does not have: every season but the specials. "
		"Left out, for a series Axis has: none, and nothing changes." },
	FOR_PARAM,
	{ NULL }
};

static const AxisApiParam add_stored_params[] = {
	{ "title_id", AXIS_API_IN_BODY, AXIS_API_TYPE_ID, TRUE, 0, 0, NULL, 0, NULL, "The stored title, as search_titles "
		"or get_title gives it." },
	FOR_PARAM,
	{ NULL }
};

static const AxisApiParam search_titles_params[] = {
	{ "kind", AXIS_API_IN_QUERY, AXIS_API_TYPE_WORD, TRUE, 0, 0, title_kind_words, 0, NULL, "The kind to look for: "
		"one a call." },
	{ "query", AXIS_API_IN_QUERY, AXIS_API_TYPE_STRING, TRUE, 1, 100, NULL, 0, NULL, "What to look for: a title, or "
		"for a book its author too, as on Axis's own search. It goes to the details provider and nowhere else." },
	{ "year", AXIS_API_IN_QUERY, AXIS_API_TYPE_INTEGER, FALSE, 1800, 2200, NULL, 0, NULL, "Only titles of that year, "
		"as far as the provider knows it." },
	{ "page", AXIS_API_IN_QUERY, AXIS_API_TYPE_INTEGER, FALSE, 1, 2, NULL, 0, NULL, "1 or 2; 1 unless given." },
	{ NULL }
};

static const AxisApiParam get_title_params[] = {
	{ "title_id", AXIS_API_IN_PATH, AXIS_API_TYPE_ID, TRUE, 0, 0, NULL, 0, NULL, "The stored title, as "
		"search_titles gives it." },
	{ NULL }
};

static const AxisApiErrorUse search_titles_errors[] = {
	{ 400, "invalid", "The query holds nothing to look for." },
	{ 409, "module-off", "The module of the kind is switched off." },
	{ 409, "needs-provider-key", "No details provider that serves the kind can answer: its key is not set (Settings, "
		"Metadata)." },
	{ 429, "books-limit", "The token's maker has used their share of look-ups of books: wait says for how long." },
	{ 429, "token-limit", "The token, or all tokens together, made as many title searches that ask the provider as "
		"fit in a minute (30 and 60), or the token its calls; the message says which, and wait for how long." },
	{ 0, NULL, NULL }
};

static const AxisApiErrorUse get_title_errors[] = {
	{ 404, "not-found", "No stored title has that number, or it is marked as adult, or its mark is not known." },
	{ 409, "module-off", "The module of its kind is switched off." },
	{ 0, NULL, NULL }
};

static const gchar *const added_book_kind_words[] = { "book", NULL };
static const gchar *const added_album_kind_words[] = { "album", NULL };

static const AxisApiMember added_book_members[] = {
	{ "kind", AXIS_API_TYPE_WORD, 0, added_book_kind_words, FALSE, NULL, 0, "What was added." },
	{ "id", AXIS_API_TYPE_ID, 0, NULL, FALSE, NULL, 0, "The book's number in Axis." },
	{ "title_id", AXIS_API_TYPE_ID, 0, NULL, FALSE, NULL, 0, "The stored title's number." },
	{ "name", AXIS_API_TYPE_STRING, AXIS_API_UNTRUSTED, NULL, FALSE, NULL, 0, "Its title, as the provider gives it." },
	{ "year", AXIS_API_TYPE_INTEGER, AXIS_API_NULLABLE, NULL, FALSE, NULL, 0, "Its year, when one is known." },
	{ "added", AXIS_API_TYPE_BOOLEAN, 0, NULL, FALSE, NULL, 0, "Axis added it now. False: Books had it already, and "
		"it was left as it is." },
	{ "page", AXIS_API_TYPE_STRING, 0, NULL, FALSE, NULL, 0, "Its page in Axis." },
	{ NULL }
};

static const AxisApiSchema added_book_schema = {
	"AddedBook", "A book that Axis now looks after.", added_book_members
};

static const AxisApiMember added_book_answer_members[] = {
	{ "book", AXIS_API_TYPE_OBJECT, 0, NULL, FALSE, &added_book_schema, 0, "The book." },
	{ NULL }
};

static const AxisApiSchema added_book_answer_schema = {
	"AddedBookAnswer", "A book that Axis now looks after.", added_book_answer_members
};

static const AxisApiMember added_album_members[] = {
	{ "kind", AXIS_API_TYPE_WORD, 0, added_album_kind_words, FALSE, NULL, 0, "What was added." },
	{ "id", AXIS_API_TYPE_ID, 0, NULL, FALSE, NULL, 0, "The album's number in Axis." },
	{ "title_id", AXIS_API_TYPE_ID, 0, NULL, FALSE, NULL, 0, "The stored title's number." },
	{ "name", AXIS_API_TYPE_STRING, AXIS_API_UNTRUSTED, NULL, FALSE, NULL, 0, "Its title, as the provider gives it." },
	{ "year", AXIS_API_TYPE_INTEGER, AXIS_API_NULLABLE, NULL, FALSE, NULL, 0, "Its year, when one is known." },
	{ "added", AXIS_API_TYPE_BOOLEAN, 0, NULL, FALSE, NULL, 0, "Axis added it now. False: Music had it already, and "
		"it was left as it is, Get this album on or off." },
	{ "page", AXIS_API_TYPE_STRING, 0, NULL, FALSE, NULL, 0, "Its page in Axis." },
	{ NULL }
};

static const AxisApiSchema added_album_schema = {
	"AddedAlbum", "An album that Axis now looks after.", added_album_members
};

static const AxisApiMember added_album_answer_members[] = {
	{ "album", AXIS_API_TYPE_OBJECT, 0, NULL, FALSE, &added_album_schema, 0, "The album." },
	{ NULL }
};

static const AxisApiSchema added_album_answer_schema = {
	"AddedAlbumAnswer", "An album that Axis now looks after.", added_album_answer_members
};

static const AxisApiErrorUse add_book_errors[] = {
	{ 404, "not-found", "No stored title has that number, or it is marked as adult, or its mark is not known." },
	{ 409, "not-a-book", "The stored title is not a book." },
	{ 409, "module-off", "The Requests module, or the Books module, is switched off; the message says which." },
	{ 409, "closed", "An administrator closed the book to requests." },
	{ 409, "looks-alike", "It looks like the same book as another that Books has, or that is asked for or closed to "
		"requests: id is that one's stored title. Only a person decides that, on Axis's pages. Nothing was added." },
	{ 409, "needs-placement", "Books does not have it, and no library folder and format profile are set for requested "
		"books (Media, Requests, Defaults)." },
	{ 409, "refused", "The Books module refused to add it; Axis's log says why." },
	{ 429, "daily-limit", "The token added as many titles, or started as many searches, as the settings under API "
		"allow in 24 hours, as for add_movie." },
	{ 0, NULL, NULL }
};

static const AxisApiErrorUse add_album_errors[] = {
	{ 404, "not-found", "No stored title has that number." },
	{ 409, "not-an-album", "The stored title is not an album." },
	{ 409, "module-off", "The Requests module, or the Music module, is switched off; the message says which." },
	{ 409, "needs-placement", "Music does not have it, and no Music folder and format profile are set for albums "
		"added through the API (Media, Requests, Defaults)." },
	{ 409, "refused", "The Music module refused to add it; Axis's log says why." },
	{ 429, "daily-limit", "The token added as many titles, or started as many searches, as the settings under API "
		"allow in 24 hours, as for add_movie." },
	{ 0, NULL, NULL }
};

static const AxisApiErrorUse add_title_errors[] = {
	{ 400, "invalid", "A season that the series does not have in the numbering it follows in Axis, also after Axis "
		"read its seasons again." },
	{ 404, "not-found", "The details provider has no title of that kind with that number." },
	{ 409, "module-off", "The Requests module, or the Movies or TV module, is switched off; the message says which." },
	{ 409, "closed", "An administrator closed the title to requests, whether Axis has it or not." },
	{ 409, "needs-placement", "Axis does not have the title yet, and no library folder and quality profile are set "
		"for requested titles of its kind (Media, Requests, Defaults)." },
	{ 409, "needs-provider-key", "No key is set for the details provider (Settings, Metadata)." },
	{ 409, "refused", "The Movies or TV module refused to add it; Axis's log says why." },
	{ 429, "daily-limit", "The token added as many titles, or started as many searches, as the settings under API "
		"allow in 24 hours. The message names the setting, and wait says when there is room. wait is null, and there is no "
		"Retry-After, when waiting does not help: the setting is 0, or the call alone asks for more than it allows." },
	{ 503, "busy", "The details provider, or TheTVDB for a series that follows its numbering, did not answer. Nothing "
		"was added: call again after wait seconds." },
	{ 0, NULL, NULL }
};

#define AXIS_API_TITLE_OPS \
	{ \
		"add_movie", AXIS_API_POST, "/api/v1/movies", AXIS_API_SCOPE_ADD, TITLES_AREA, \
		"Add a movie by its TMDb number, and search for it.", \
		"For a service that takes and approves requests of its own, such as Jellyseerr: Axis adds the film as " \
		"an approval of one of its own requests does, with the library folder and quality profile set for " \
		"requested movies, monitored, and queues its search. A film Axis has already is left as it is: the call " \
		"answers with it, and added is false, so calling it again is safe. Each token may add only so many titles " \
		"in 24 hours (Settings, API).", \
		"adds a movie and searches for it", add_movie_params, 200, &added_title_answer_schema, add_title_errors, \
		"{\"tmdb_id\": 6001}", "/api/v1/movies", \
		"{\"title\": {\"kind\": \"movie\", \"id\": 412, \"title_id\": 9001, \"tmdb_id\": 6001, " \
		"\"name\": \"The Quiet Orchard\", \"year\": 2031, \"added\": true, \"seasons\": [], " \
		"\"page\": \"/films/412\"}}", \
		"Nothing: Axis searches, downloads and imports it by itself.", \
		axis_api_op_add_movie \
	}, \
	{ \
		"add_series", AXIS_API_POST, "/api/v1/series", AXIS_API_SCOPE_ADD, TITLES_AREA, \
		"Add a series, or seasons of one, by its TMDb number, and search for them.", \
		"For a service that takes and approves requests of its own, such as Jellyseerr: Axis adds the series " \
		"as an approval of one of its own requests does, with the library folder and quality profile set for " \
		"requested series, monitors the seasons given and queues a search for each. It does all of it or nothing. " \
		"A series Axis has already keeps its folder, profile and monitoring, and added is false: a season named " \
		"for the first time is switched on when it is off, and a season that an earlier call named is left as it " \
		"is, so calling it again is safe and never switches on what a person switched off. Each token may add only " \
		"so many titles, and start only so many searches, in 24 hours (Settings, API).", \
		"adds a series and searches for its seasons", add_series_params, 200, &added_title_answer_schema, \
		add_title_errors, \
		"{\"tmdb_id\": 7001, \"seasons\": [1, 2]}", "/api/v1/series", \
		"{\"title\": {\"kind\": \"series\", \"id\": 77, \"title_id\": 9002, \"tmdb_id\": 7001, " \
		"\"name\": \"Copperfen\", \"year\": 2029, \"added\": true, \"seasons\": [1, 2], " \
		"\"page\": \"/series/77\"}}", \
		"Nothing: Axis searches, downloads and imports the seasons by itself.", \
		axis_api_op_add_series \
	}, \
	{ \
		"list_request_kinds", AXIS_API_GET, "/api/v1/titles/kinds", AXIS_API_SCOPE_READ, TITLES_AREA, \
		"Say which kinds of title can be searched for and added now.", \
		"For a client that offers a window to ask for titles: one entry for each kind, movie, series, book and " \
		"album, in that order. Each says whether search_titles answers for it, whether an add of a title Axis does " \
		"not have would work now and, if not, why, the details provider it is searched with, and the operation " \
		"that adds it. Show a kind's tab only when it is searchable. No provider is asked.", \
		"reads", NULL, 200, &request_kinds_answer_schema, NULL, \
		"", "/api/v1/titles/kinds", \
		"{\"kinds\": [{\"kind\": \"movie\", \"ready\": true, \"reason\": null, \"searchable\": true, " \
		"\"provider\": \"tmdb\", \"add\": \"add_movie\"}, {\"kind\": \"series\", \"ready\": true, \"reason\": null, " \
		"\"searchable\": true, \"provider\": \"tmdb\", \"add\": \"add_series\"}, {\"kind\": \"book\", " \
		"\"ready\": false, \"reason\": \"needs-placement\", \"searchable\": true, \"provider\": \"hardcover\", " \
		"\"add\": \"add_book\"}, {\"kind\": \"album\", \"ready\": false, \"reason\": \"module-off\", " \
		"\"searchable\": false, \"provider\": null, \"add\": \"add_album\"}]}", \
		"search_titles, for a kind that is searchable.", \
		axis_api_op_list_request_kinds \
	}, \
	{ \
		"search_titles", AXIS_API_GET, "/api/v1/titles", AXIS_API_SCOPE_READ, TITLES_AREA, \
		"Search for titles of one kind by name, with where each stands in the library.", \
		"Asks the details provider of the kind, as Axis's own search does, and answers with at most 20 titles: " \
		"each with its stored number, for a movie or a series its TMDb number, its name, year, a short overview, " \
		"a poster address at the provider's image host and where it stands in the library. A search asked in the " \
		"last minutes is answered from what Axis keeps, and a provider that does not answer in time leaves what " \
		"Axis found before, marked stale. A search that asks the provider counts in a budget of a minute, 30 for a " \
		"token and 60 for all tokens together. A search of books is held to the share of look-ups of the token's " \
		"maker as well. An album is asked of MusicBrainz after everything else that Axis asks it. " \
		"Titles marked as adult, or whose mark is not known, are never in an answer.", \
		"reads; asks the details provider", search_titles_params, 200, &title_search_answer_schema, \
		search_titles_errors, \
		"kind=movie&query=quiet+orchard", "/api/v1/titles", \
		"{\"titles\": [{\"title_id\": 9001, \"kind\": \"movie\", \"provider\": \"tmdb\", \"provider_id\": \"6001\", " \
		"\"tmdb_id\": 6001, \"name\": \"The Quiet Orchard\", \"year\": 2031, \"overview\": \"A keeper of an old " \
		"orchard finds a door in the last tree.\", \"poster\": \"https://image.tmdb.org/t/p/w185/quiet.jpg\", " \
		"\"state\": \"absent\", \"authors\": null, \"artist\": null, \"page\": null}], \"page\": 1, \"more\": false, " \
		"\"stale\": false}", \
		"get_title for a series' seasons; add_movie, add_series, add_book or add_album to add one.", \
		axis_api_op_search_titles \
	}, \
	{ \
		"get_title", AXIS_API_GET, "/api/v1/titles/{title_id}", AXIS_API_SCOPE_READ, TITLES_AREA, \
		"Read one stored title, with a series' seasons.", \
		"The title that search_titles gave, as it gives it, and for a series its seasons, each with its number, " \
		"its episodes and where it stands, and the latest season but the specials. A series whose " \
		"record Axis does not hold yet, or holds from too long ago, is read from its provider first, as on its page; " \
		"stale says that the provider did not answer. Use latest_season to ask add_series for the latest season " \
		"alone.", \
		"reads; may ask the details provider", get_title_params, 200, &title_read_answer_schema, get_title_errors, \
		"", "/api/v1/titles/9002", \
		"{\"title\": {\"title_id\": 9002, \"kind\": \"series\", \"provider\": \"tmdb\", \"provider_id\": \"7001\", " \
		"\"tmdb_id\": 7001, \"name\": \"Copperfen\", \"year\": 2029, \"overview\": \"A fen town keeps its " \
		"secrets.\", \"poster\": null, \"state\": \"partly_available\", \"authors\": null, \"artist\": null, " \
		"\"page\": \"/series/77\", \"seasons\": [{\"number\": 1, \"episodes\": 8, \"state\": \"available\"}, " \
		"{\"number\": 2, \"episodes\": 8, \"state\": \"absent\"}], \"latest_season\": 2}, \"stale\": false}", \
		"add_series with seasons [latest_season], or the seasons chosen.", \
		axis_api_op_get_title \
	}, \
	{ \
		"add_book", AXIS_API_POST, "/api/v1/books", AXIS_API_SCOPE_ADD, TITLES_AREA, \
		"Add a book by its stored title, and search for it.", \
		"For a client that offers a window to ask for titles: Axis adds the book that search_titles found as an " \
		"approval of one of its own requests does, with the library folder and format profile set for requested " \
		"books, monitored, and queues its search. A book Books has already is left as it is, whether or not a " \
		"person stopped it, and added is false, so calling it again is safe. A book that looks like the same book " \
		"as another one is refused and names the other: a person decides that on Axis's pages. It counts one title " \
		"and one search against the token's ceilings (Settings, API).", \
		"adds a book and searches for it", add_stored_params, 200, &added_book_answer_schema, add_book_errors, \
		"{\"title_id\": 9003}", "/api/v1/books", \
		"{\"book\": {\"kind\": \"book\", \"id\": 31, \"title_id\": 9003, \"name\": \"Saltmere Tide\", " \
		"\"year\": 2030, \"added\": true, \"page\": \"/books/31\"}}", \
		"Nothing: Axis searches, downloads and imports it by itself.", \
		axis_api_op_add_book \
	}, \
	{ \
		"add_album", AXIS_API_POST, "/api/v1/albums", AXIS_API_SCOPE_ADD, TITLES_AREA, \
		"Add an album by its stored title, and get it.", \
		"For a client that offers a window to ask for titles: Axis adds the album that search_titles found to " \
		"Music, with the Music folder and format profile set for albums added through the API (Media, Requests, " \
		"Defaults) and Get this album on, so that Music searches for it. An album Music has already is left as it " \
		"is, and added is false, so calling it again is safe. It counts one title and one search against the " \
		"token's ceilings (Settings, API).", \
		"adds an album and searches for it", add_stored_params, 200, &added_album_answer_schema, add_album_errors, \
		"{\"title_id\": 9004}", "/api/v1/albums", \
		"{\"album\": {\"kind\": \"album\", \"id\": 12, \"title_id\": 9004, \"name\": \"Lanterns Over Copperfen\", " \
		"\"year\": 2028, \"added\": true, \"page\": \"/music/albums/12\"}}", \
		"Nothing: Music searches for it, downloads and imports it by itself.", \
		axis_api_op_add_album \
	}
