## 1. The session against the real API

### How it ran

On 2026-11-30, with the owner's TheTVDB v4 key, which was never printed, logged or written into the repository. The key reached the client the way the daemon would take it: `AXIS_TVDB_KEY_FILE` named its file, `AxisConfig` read it, and `axis_settings_give()` gave it to an in-memory settings store (section 2).

The client was Axis's own. A throwaway program, kept in the build directory and deleted after, compiled `src/meta/axis-meta-tvdb.c` with its two calls to the layer (`axis_meta_fetch_get()`, `axis_meta_fetch_login()`) wrapped by a hook that kept each answer, and ran the provider's functions through the real metadata layer: its limiter (set to under one request a second, one at a time), its login, its token handling and its errors. The hook refused to keep an answer that held the key or the token; the login's answer was kept with its token replaced. curl was used only for what the client cannot show: the response headers and the bodies of the error answers. The User-Agent was Axis's own fixed one, which says nothing of the owner.

25 requests in all, at under one a second:

| What | Requests |
|---|---|
| Logins (one per run of the program, and one for curl) | 4 |
| The key test, `/v4/seasons/types` | 2 |
| A search by name | 1 |
| Series' extended records: one that ended, two still airing (one a long anime), one that does not exist | 4 |
| The aired order of three series: 2 pages, 3 pages and 1 page | 6 |
| A DVD order | 1 |
| The remote-id lookup by an IMDb identifier, and by a TMDb identifier | 2 |
| curl: a series that does not exist, the orders' list (headers), a token that is not good, a login with a made-up key | 4 |
| A login with a made-up key through the client | 1 |

No loop went over the catalogue: every series was named in advance.

### What each assumption came to

The numbers are those of `src/meta/axis-meta-tvdb-assumed.h`, which now says the same for each.

1. **The image host: confirmed.** Every image address in a record and a search is on `https://artworks.thetvdb.com`, under `/banners/` (three path forms occur: `posters/`, `series/<id>/posters/`, `v4/series/<id>/posters/`). An episode's image is a path on that host, not a full address; Axis reads none. A series with no poster names a placeholder, `/banners/images/missing/series.jpg`. **Fixed:** the placeholder is no poster (`AXIS_META_TVDB_MISSING_IMAGE`, tested in `/meta/tvdb/forms/image-refs` and `/meta/tvdb/recorded/search`).
2. **Thumbnails: wrong as written.** A search's result has `thumbnail`, the image's name with `_t` before its extension, or nothing. Axis never shows TheTVDB's artwork, so it asks for no thumbnail and nothing changes but the comment.
3. **Remote ids' source names: confirmed.** `IMDB` (type 2) and `TheMovieDB.com` (type 12), in a record's `remoteIds` and a search's `remote_ids`.
4. **The remote-id lookup by a TMDb id: answered.** It takes one, and answers every record that names that number: a film (`movie`) beside the series, because TMDb numbers films and series apart. Axis still asks only IMDb identifiers, since TMDb's own record names the series' TheTVDB identifier. The parser keeps only `series` entries, which the recording proves.
5. **The episodes of an order: confirmed, with a correction to the shape.** The language variant has the episodes in `data.episodes`, and the rest of `data` is the series' own record, not `data.series` as the documentation's example has it. The parser never read that member. A page holds 500 episodes; `links` has `prev`, `self`, `next` (a full address, or `null` on the last page), `total_items` and `page_size`. The longest series asked had three pages, far within the 20 pages Axis reads.
6. **Which orders a series has: confirmed.** The extended record's seasons each have `type.type`; the record also lists `seasonTypes` and names `defaultSeasonType`. A season of the record has no name.
7. **A series' state: confirmed for `Continuing` and `Ended`; `Upcoming` still assumed.** A continuing series' `lastAired` can be a date to come.
8. **Answers and errors: confirmed.** Every answer is an object with `status` `"success"` and `data`. A series that does not exist: 404, `{"status": "failure", "message": "NotFoundException: not found", "data": null}`. A refused key: 401 to the login, `{"status": "failure", "message": "InvalidAPIKey: apikey invalid", "data": null}`. A token that is not good: 401, `{"message": "Unauthorized"}`, a shape without `status`, which the layer never parses since it acts on the 401. A 403 and a 429 were not seen.
9. **Search results: confirmed.** `tvdb_id` is a string of digits; `translations` and `overviews` are objects keyed by three-letter language; `image_url` is a full address; `status` is a word there. Whether `offset` pages on is still assumed: the answer's `links.self` says `page=0` for `offset=0`.
10. **The rate: still assumed.** No answer carries a rate-limit header (200, 401 and 404 alike, through CloudFront). The token of an ordinary key states `hits_per_day` and `hits_per_month` of 100,000,000. The guess of four a second stays.
11. **Air dates: the form confirmed.** `aired` is `YYYY-MM-DD` on every episode of the four orders read. That TheTVDB and TMDb give the same day is still assumed: the session had no TMDb key.
12. **Titles in the language asked: confirmed for English.** A Japanese series' episodes have English titles in the `eng` variant.
13. **Running times in minutes: confirmed.**
14. **Indexers follow the aired order: still assumed.** It is no question for the API.
15. **Absolute numbers (added).** On every episode; unique and rising among seasons 1 and up on all three series. Most specials have 0, but a special can have a number of the series' sequence, which the regular episodes then skip: a few specials of each of two long series. Axis never counts a special's number (`axis-tv-absolute.c`), so a release numbered with it matches no episode. That is a limit, recorded in `openspec/project.md`.

The read facts held too: the login returns `data.token`, and the token is a JWT valid 30 days from its issue (Axis renews it after 25). Its payload carries the key and the PIN in clear, so it is as secret as the key, which is how Axis already treats it.

### The recordings

The recordings keep the shape of TheTVDB's answers only: the member names and their order, the nesting, the types, which members are null, empty or absent, the envelope and the paging members. Every value in them is made up, so that no answer of the session can be recognised: `tests/tools/make-tvdb-recordings.py` writes all fourteen files, deterministically, from four made-up series and a made-up film. Their dates are generated week by week from made-up first days (never real dates moved: one known date would give back the offset, and so every other date), and the long series that is paged has an invented season layout, long enough for three pages of 500, with a special that takes a number of the absolute sequence and a special that is a film. Genres, networks, statuses, air days and times are generic or made up. `make check-made-up` runs the generator with `--check`, so a file that is not exactly what it writes fails.

The real answers were never committed. A first set, made by an earlier `scrub-fixture.py --tvdb` and a hand post-pass that moved every date by one offset and kept the real counts and numbers, could be traced back to its series; it was replaced by the generated set before this change was merged. `scrub-fixture.py --tvdb` (`tests/tools/scrub_tvdb.py`) is now safe on its own for the next answer: it keeps the shape and TheTVDB's own vocabulary only, generates dates in their order, maps every id the same everywhere, keeps only the order of season and absolute numbers, makes up links, images and every string of a member it does not know (and lists those members), and has a self-test (`make check-made-up`) on a made-up answer with every kind of member. `make check-made-up` also refuses a TheTVDB identifier outside the made-up range in TheTVDB's own path forms (`/v4/series/N`, `/banners/episodes/N/`, `"series-N"`). The fourteen recordings and what each is are in `tests/fixtures/tvdb/README.md`.

## 2. Provider keys from the environment or a file

### Where a key may come from

The same names and rules as the other secrets (`axis-config.c`):

1. `AXIS_TMDB_KEY_FILE` or `AXIS_TVDB_KEY_FILE`: a file holding the key, white space around it removed.
2. `AXIS_TMDB_KEY` or `AXIS_TVDB_KEY`: the key itself.
3. `tmdb_key` or `tvdb_key` in the `[metadata]` group of the configuration file.
4. The Settings page, which keeps the key in the database.

TheTVDB's subscriber PIN, which only a user-supported key needs, comes the same ways with the same rules (`AXIS_TVDB_PIN_FILE`, `AXIS_TVDB_PIN`, `tvdb_pin`), and is given to the settings store as the keys are: the Settings page names what gives it with no field for it, the Movie and TV details page says "TheTVDB's PIN is given by ...", and a refused login says which of the key and the PIN to change where.

A variable and its `_FILE` form together stop the start, naming both. A secret's file must be text: one with a NUL byte (a value saved as UTF-16 without a byte-order mark would otherwise read as its first character) or with bytes that are not UTF-8 stops the start, naming the variable and the reason. This holds for every secret read from a file. The environment wins over the configuration file, as for every setting. The configuration checks only the form a header can carry (1 to 255 printable characters without a space), and the provider's own rule is applied when the key is given to the settings store: TMDb's short API key, which TMDb's rule refuses, stops the start with "AXIS_TMDB_KEY: the TMDb token it gives looks like TMDb's short "API Key", ...", naming the variable and never the value.

### Which wins: the deployment

A key the environment gives wins over one stored on the Settings page. The reasons:

- The deployment is where secrets are managed. An operator who keeps the key in a container secret rotates it there, and expects the next start to use it, whatever an administrator stored on the page months ago.
- It matches the rule Axis already has, where the environment wins over the configuration file.
- The other way would leave the variable silently unused whenever someone once saved a key on the page, and the page could not tell the operator why their secret did not work.

So the settings store gains a value given from outside the database (`axis_settings_give()`): checked as a write is, held in memory only, returned by the getters in place of the stored value. While it is given, a write of it is refused naming the variable, and the Settings page shows "Given by AXIS_TVDB_KEY_FILE, outside Axis, and used: it cannot be changed here. Change it there and restart Axis." with no field for it. A key stored before stays stored, unused, and can be removed; the page says it is not used. The configuration's copies are wiped once given.

The Movie and TV details page says "TheTVDB's key is given by AXIS_TVDB_KEY_FILE, outside Axis, and wins over one stored in Settings." A refusal of a given key says to give another there and restart. The metadata layer needs nothing else: it already reads the key from the settings store at each request, and its refusal is remembered by the key's fingerprint, so a new key after a restart is tried again.

### A file is read once

The existing secret files are read once, at start; so are these. A new key takes a restart, as a new database URL does. Watching the file would make the providers' keys the only secret that changes under a running daemon, with a token held for the old one.

### Never shown

The key passes through the configuration (wiped once given), the settings store (a secret: never formatted, logged or put in a message), and the metadata layer (unchanged: in the login's body or the request's header only). GLib's own messages about a configuration file quote the line or the value (a key pasted by hand that wrapped onto a second line, a value that is not UTF-8), so they are never passed on: the message names the file, the line, the group and the key and the reason only, and an unknown key or group is named only when it looks like a name. `/daemon/setup/provider-keys-given` starts the daemon at debug level with a made-up key in each form and a made-up PIN, reads the Settings and the Movie and TV details pages as an administrator, runs `axisd --check-database` with the same environment, and finds none of them in a page, the log or the check's output.

`axisd --check-database` uses no provider's key, so it neither reads their files nor checks them (`axis_config_ignore_provider_secrets()`): a key file it cannot read, as under `kubectl exec` as another user, does not stop the check.

### Tests stay off the network

A key given by the environment makes TMDb ready, and Discover's schedule is due at start, so a daemon a test starts with a key would ask TMDb for its lists. Every daemon the tests start is kept off the network (`tests/axis-test-offline.h`): its outbound connections are tied to an interface that does not exist, for every kind of traffic, so no connection leaves loopback and nothing is sent, while the stand-ins on loopback answer as ever. That does not stop a name being looked up first, so `/daemon/setup/provider-keys-given` also switches Discover's schedule off before it gives the keys, and checks that Discover asked nothing.

## 3. TheTVDB as a default source for new series

### What was built already

A series follows one numbering (`series.episode_source`). A series added with a source named (`AxisTvSpec.source`) takes that source's episodes from the start, after `check_source()` makes sure the metadata store holds them; migration from Sonarr and an anime series added by hand used it. Everything downstream (wanted episodes, searches, the numbers sent to indexers, release matching, naming, imports) reads the series' source. What was missing was a way to choose TheTVDB for an ordinary new series, and a fetch of TheTVDB's order when one is chosen.

### The setting

`tv.new_series_source`: "TMDb" (the default) or "TheTVDB's aired order". The numbering a new series takes by default (`axis_tv_new_source()`):

- TheTVDB's aired order when the setting says so and Axis has a TheTVDB key that TheTVDB has not refused;
- TMDb's otherwise. With the setting at TheTVDB and no key that works, the Add form says so ("The default for new series is TheTVDB's aired order, but Axis has no TheTVDB key that TheTVDB accepts, so this series follows TMDb.") and Needs attention has a notice (section 4).

The setting cannot refuse "TheTVDB" when no key works: a setting's check knows nothing of the providers, and refusing would make the order of setting the key and the default matter. Its help says when it applies instead.

### A series added by hand, by a request or from Discover

`axis_tv_add()` decides the numbering before its transaction (`numbering()`):

1. A numbering named by the Add form wins. "TMDb's" is the record provider's own; "TheTVDB's aired order" is TheTVDB's.
2. With none named, the default. A series whose files are on disk (identified) keeps the numbering they were read under, as an anime series does, whatever the default.
3. With TMDb's the default and the series marked as anime, TheTVDB's when it can be had, as before (`axis_tv_anime_source()`).

A series brought over from Sonarr or made from a YouTube video passes its own source and is untouched.

A numbering named as TheTVDB's follows the same rule as the default: a series whose files are on disk keeps the numbering they were read under, so a POST that names TheTVDB's for it (an Add form drawn before Identify linked the files, or a form made by hand) is refused, pointing at "Change the episode numbering", which shows how each file would map first.

When the numbering is TheTVDB's, its order is fetched now (when the store's is not fresh), and the series is added only if the store then holds TheTVDB's episodes for it. A whole order is a login and every page, one after another at the limiter's rate, so it has a wait of its own (`AXIS_TV_TVDB_ORDER_WAIT_MS`, 30 seconds), not the 4 seconds a page waits for one answer. Otherwise it is not added, with `AXIS_TV_ERROR_NO_ORDER` and the reason: no TheTVDB key that TheTVDB accepts; TMDb's record, which names the TheTVDB series, could not be read just now (a record not had in time is said as such, never as one that names nothing); TMDb names no TheTVDB series for it; TheTVDB did not give its episodes just now, with what the layer said ("did not answer within 30 s"); or TheTVDB lists no episode of it. What was not had in time is still fetched. Axis never takes TMDb's numbering in its place by itself: a series added under one numbering and found to be under another later is the mistake `check_source()` exists to prevent, and one slow answer must not settle a series' numbering for good.

On the Add form, that error answers a page "Not added" with the reason and two forms that add the same series with the same choices: "Try again", with the numbering as it was asked, and "Add it with TMDb's numbering". A request's approval adds nothing and records why, as for any failure of the add; the Requests page then offers the same two ways out beside the request ("Try again", and a second button of the same form, "Add it with TMDb's numbering", which posts `numbering=tmdb`; any other value is refused), and Needs attention counts it until it is added. A reason is told for this one by how it starts (`AXIS_TV_NO_ORDER_LEAD`). The quick add on a Discover card takes the default and answers the same page.

The series' history says "Numbered as TheTVDB's aired order numbers it." when it follows TheTVDB; TMDb's, as ever, is not said. The series is told to the metadata layer as followed at once (`axis_tv_note_followed()`), so TheTVDB's notice and its missing key's notice need no wait for the next scheduler run.

### The Add form

"Seasons and numbering": without a TheTVDB key that works, a line saying the series follows TMDb (and why, when the setting asks for TheTVDB). With one, a choice whose first entry is the default ("TheTVDB's aired order (the default for new series)" or "TMDb's (the default for new series)") and whose second is the other one "for this series only". The default posts an empty value, so that the anime rule (3 above) still applies when the person changed nothing. Any other value is refused.

## 4. Needs attention

The details providers' keys' notice (`keys_source`, `attention-missing-sources`) already covers TheTVDB while a series follows its numbering: "No TheTVDB key is set, and series follow TheTVDB's episode numbering: they are not refreshed until a key is set." A refused key has its own notice. What it did not cover is the series not yet added: with the setting at TheTVDB and no key that works, every new series follows TMDb. A TV source (`new_source_attention`) now says "New series are to follow TheTVDB's aired order, but Axis has no TheTVDB key that TheTVDB accepts: they follow TMDb until one is set." under "Worth a look", linking to Movie and TV details. It reads only memory.

## 5. What was not done

- Watching a key's file for a new key.
- Adding a series in two steps (added at once, its TheTVDB episodes by a job): a series is added under the numbering it keeps, so its order must be held first (`check_source()`). An approved request whose order was not had is not tried again by itself; a person selects "Try again".
- TheTVDB's other orders, changing a series' numbering by default, and identification under both sources (Later).
- Asking TheTVDB by a TMDb identifier when TMDb names no TheTVDB series: the lookup works (assumption 4), but such a series is rare and the page says what to do.
