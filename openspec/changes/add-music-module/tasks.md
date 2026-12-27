# Tasks: a Music module

The work is in fourteen stages (1a, 1b and 1c, then 2 to 14), placed in the order that the owner's decisions of 2026-12-24 set (`proposal.md`, "The order of the work"). Each stage ends in something the owner can use on their own system, and is merged alone when its four gates pass on GitHub. Every scenario in the spec deltas has a test, named below by its path and the scenario's name. Stages 1a to 7 are written as tasks a builder can take. Stages 8 to 14 are outlines: the revision that details each stage writes its tasks, its tests and its spec deltas before any code, and the owner sees that revision as a pull request of its own.

**The order of the work,** by section of this file, with the stages that someone who did not write them reviews before they are merged marked **(review)**:

| Order | Stage | Section | Review |
|---|---|---|---|
| 1 | 1a | 1 | **(review)**: a new fetch from the internet, with redirects. |
| 2 | 1b | 2 | |
| 3 | 1c | 3 | **(review)** of the tag helper's design before any code, and of each of its three pull requests. |
| 4 | 2 | 4 | |
| 5 | 3 | 5 | **(review)**: keeps a secret of another service. |
| 6 | 4 | 6 | **(review)** |
| 7 | 5 | 7 | |
| 8 | 6 | 8 | **(review)** of its design before any code, and of its code. |
| 9 | 7 | 9 | **(review)** of its design before any code, and of its code. |
| 10 | 8 | 10 | **(review)** |
| 11 | 9 | 11 | **(review)** |
| 12 | 10 | 12 | **(review)** |
| 13 | 11 | 13 | **(review)** |
| 14 | 12 | 14 | **(review)** of each of its two pull requests. |
| 15 | 13 | 15 | **(review)** of its design before any code, and of its code. |
| 16 | 14 | 16 | **(review)** of its design before any code, and of its code. |

Section 17, the adversarial check of the whole module, is not a stage: it is done before the release that carries Music, and again after stages 8 and 13.

The answers to "Decisions for the owner" (end of `design.md`) come first. Stage 1a needs questions 1 and 2; stage 1b needs question 3; stage 1c needs questions 7 and 8; stage 2 needs question 5; stage 6 needs questions 15 to 20, 22 and 23 before its third pull request and question 21 before its fourth; stage 7 needs questions 10 to 12 before its third pull request; stage 9 needs question 6; stage 10 needs question 4. Question 9 needs no answer before any stage. A stage whose question is not answered waits.

Size says who can build a slice: **simple** is a slice a cheaper agent can build from this file and `design.md`; **hard** needs one that reads the code around it closely.

Test programs: `tests/test-music.c` (the module, with a database), `tests/test-music-unit.c` (state, profiles, matching, the assignment and its distance, names, no database), `tests/test-web-music.c` (the pages), `tests/test-meta-musicbrainz.c` (the provider against a stand-in), `tests/test-music-import.c` (stage 1c, with made-up audio made by the tests), `tests/test-music-tag.c` (the helper under the sandbox), and the existing `tests/test-release.c`, `tests/test-probe-map.c`, `tests/test-indexer-newznab.c`, `tests/test-indexer-sites.c`, `tests/test-indexer-cardigann.c`, `tests/test-history-retention.c`, `tests/test-compat-notify.c` and `tests/test-web-compat.c`. Fuzz targets: `tests/fuzz/fuzz-meta-musicbrainz.c`, `tests/fuzz/fuzz-release-music.c` and `tests/fuzz/fuzz-music-tag.c`, with later stages adding theirs.

Every stage also does these, which are not repeated below:

- **Made-up values.** Every artist, album, track, release name, host, path and key in a test, a fixture, a fuzz seed, a commit message or a document is made up: artists such as Bo Sample, Ann Example and The Saltmere Lights, albums such as "Copperfen Nights", hosts under `example.org`, and paths such as `/music` and `/downloads`. A MusicBrainz id in a fixture is a UUID made for the tests. Audio in a test is made by the tests with `ffmpeg` (tones of the lengths a track list says), never taken from a real recording. Recorded answers of MusicBrainz keep their shape only, with every value replaced by a made-up one.
- **The other modules.** The tests of movies, TV, Books, import, acquire, indexers, downloads, identification, requests and plugins pass unchanged, except where a stage changes a shared word on purpose and says so in its commit.
- **The guide and the limits.** A page of the user guide for what the stage lets a person do, with what can go wrong and its **Verified** note, and the stage's known limits in `openspec/project.md` (a part "Music" under "Known limits"), in the same pull request.
- **The shared pages.** Every shared page that lists modules or media kinds is updated, as `docs/AGENTS-contributing.md` lists them, checked against the code: it says what Music does there, or that it does nothing there yet, in one plain sentence. The modules table in `docs/README.md` gains Music's row in stage 1a, which `make check-documents` then checks.
- **Migrations.** Made with `make new-migration`, committed with `data/schema-manifest.txt`; each new foreign key with its index.
- **Fuzz targets.** Every parser of outside input that the stage adds has a fuzz target with seeds of every form it reads.
- **Where to get it.** Every field that asks for a key, an account, an address or an approval of an outside service names where to get it and links straight to that page of the service, or writes out the steps when the service has no stable address for it (web-shell, "A page that asks for something of an outside service says where to get it"). Its test checks the link's address and that it carries nothing of the installation. A link's host is added to `NAMED_HOSTS` with the code that names it.
- **Rows of actions.** Everything that can be pressed in a row of actions is a button, of the three looks, with the destructive action last and set apart (the change `action-rows`).
- **Assumptions.** Each assumption of `design.md` that the stage depends on is checked when the stage starts, and what it came to is written into the stage's known limits or into the list's history in `design.md`.

## 0. Before stage 1a

- [x] 0.1 The owner's answers to questions 1, 2, 3, 7 and 8 of `design.md`, recorded at the end of `design.md` with their date. A question not answered keeps its default only once the owner says so. Answered on 2026-12-25: questions 1, 2, 7 and 8 with their defaults (the earliest official release is the reference; an artist's list ticks studio albums and EPs; the sandboxed TagLib helper, replaced by ffmpeg on the same day; ID3v2.3), and question 3 changed: the built-in profile "MP3 first" (MP3 V0 and MP3 320 preferred; FLAC, then FLAC 24-bit, after the wait), which new albums take, built in stage 1b with migration `music_search`; "Lossless" stays a choice, and converting at import (stage 7) stays as planned.
- [x] 0.2 The rows of "Where shared code assumes a film, a series or a book" (`design.md`) that are not marked "read" are read against the code, and the table is corrected in this change's first revision.

## 1. Stage 1a: the module, MusicBrainz, the Cover Art Archive and adding albums (hard)

Build:

- [x] 1.1 `AxisMetaKind` gains `album` (`src/meta/axis-meta-model.h`, where the comment says "Music adds its own later"); the provider's validation accepts a music provider (no `season`, no `find_by_external` by an outside scheme other than MusicBrainz's, a cover for `image_path`) and a music part of the provider table (an artist search, an artist, an artist's release groups, a release group search, a release group's releases with media and tracks, a release, a recording search); the branches on film, series or book in `src/meta/` answer for albums; the header's search gains a Music tab of artists and albums. First part done (the kind, the provider's validation and table part, the branches in `src/meta/`); the header's Music tab done with test 1.57 (`src/web/axis-web-search.c`): artists asked of MusicBrainz once a search, and only for an administrator's search that was sent, albums from the store (`axis_meta_music_find_stored_albums()`, `axis_meta_music_find_stored_artists()`); an album is found by its title on MusicBrainz on **Add music** (`design.md`, the departures of stage 1a).
- [x] 1.2 Migration `music_catalogue`: the kind `album` in the checks of `meta_title`, `meta_external_id` and `meta_search`; `meta_music_group`, `meta_music_artist`, `meta_music_credit`, `meta_music_release`, `meta_music_medium`, `meta_music_track`, `meta_music_recording`; `music_artist`, `music_artist_folder`, `music_album`, `music_event`; `music_profile` with "Lossless" and "MP3 for players". Done in two migrations: `music_catalogue` holds the kind's checks and the seven `meta_music_*` tables; `music_module` holds the module's five tables and the two profiles.
- [x] 1.3 `src/meta/axis-meta-musicbrainz.c`: the calls of `design.md` section 2, strict and bounded (4 MB, 4,000,000 bytes, an answer since task 1.74, at most 10 bytes a value of the JSON reader's 400,000, 1,000 bytes a string, UUIDs checked, an entry of another shape left out); browsing an artist's release groups page by page to the count the answer gives; the merged id; one queue at one request a second for the installation, a person's look-ups first; the User-Agent with `music.contact` or the project's repository address; `Retry-After` and a 503's back-off; a query cut to 200 bytes with the search syntax escaped. Its fuzz target `tests/fuzz/fuzz-meta-musicbrainz.c`, with seeds of each call's answer.
- [x] 1.4 The Cover Art Archive: the front of the reference release at 500 and 1200 pixels, or the group's front; its host in the provider's `image_hosts` and `archive.org` with its subdomains as the redirect hosts, at most `AXIS_HTTP_MAX_IMAGE_REDIRECTS` (two) redirects; JPEG or PNG of at most 4 MiB; served from the artwork cache. MusicBrainz's and the Cover Art Archive's hosts are added to `NAMED_HOSTS`.
- [x] 1.5 The reference release by the rules of `design.md` section 2 (question 1), and a release chosen by a person. The rule is `axis_meta_music_reference()`; a person's chosen release is kept on the album (`music_album.chosen_release_id`, `axis_music_choose_release()`) and counted against instead (`axis_album_counted_release()`).
- [x] 1.6 A scripted session against the real MusicBrainz and the Cover Art Archive, at one request a second with the project's contact, for the calls of section 2 and the points that assumptions A1 to A8 name; its answers kept as recordings of their shape only, every value replaced by a made-up one, in `tests/fixtures/musicbrainz/recorded/`, and what each of assumptions A1 to A8 came to in `src/meta/axis-meta-musicbrainz-assumed.h` and in `design.md`. Run twice, and stopped early both times by MusicBrainz's 503s from the load of the whole service: on 2026-12-24 at its first request, and on 2026-12-25 after 5 requests (a search of artists answered, a look-up refused three times). A1 and the shape of the search of artists are confirmed, A2 to A8 and A42 still assumed (`design.md`, "Assumptions to verify"). A third session, at stage 1c's start on 2026-12-25, at one request every 3 seconds, ran to its end (13 requests to musicbrainz.org, 4 to coverartarchive.org, 4 to archive.org's hosts): A2, A3, A4, A6, A7, A8 (but its rate limit) and A42 confirmed, with the shapes of calls 2 to 6, recorded in shape in `tests/fixtures/musicbrainz/recorded/` and read by `/meta/musicbrainz/parse/recorded-*`; A5 still assumed, no merged id being known to ask for.
- [x] 1.7 `src/modules/music/`: the module (off by default, after Books, depending on meta, indexers, downloads and quality), its settings (`music.contact`, `music.naming`, `music.default_profile`), add, edit and remove, the state worked out from facts, the switch "Get the missing songs" with its three labels, Add music, the album's page, the artist's page with its reviewed list (question 2), All, Artists, Wanted, History, Format profiles (read only until stage 1b), Music settings with the naming choice asked first, the dashboard part and the checklist item "A library folder for Music".
- [x] 1.8 Registration in `src/axisd/main.c`; Music in Media's second row after Books; Music's row in the modules table of `docs/README.md`.
- [x] 1.9 Attribution: an album's and an artist's page say that the details come from MusicBrainz, with a link to the entity, and that the cover comes from the Cover Art Archive; Music settings links to MusicBrainz's rules for its web service beside the contact.
- [x] 1.10 The guide page "Find and add music" (`docs/39-find-and-download-music.md`): Music settings and the naming choice, the Add page, an artist's list, what an album's page says, marked as not yet downloading. Known limits: no downloads yet; covers only of releases that have one.

Tests, `music`:

- [x] 1.20 `/music/module/off-by-default`: A fresh installation.
- [x] 1.21 `/music/module/switched-off-keeps`: Switched off with albums.
- [x] 1.22 `/web/music/naming-choices`: The choices.
- [x] 1.23 `/music/add/from-search`: Added from a search.
- [x] 1.24 `/music/add/twice`: Twice.
- [x] 1.25 `/music/add/chosen-release`: A chosen release (the count against the chosen release here; the match at import in 3.40).
- [x] 1.26 `/web/music/artist-reviewed-list`: The list.
- [x] 1.27 `/music/artist/no-later-albums`: No later albums by themselves.
- [x] 1.28 `/music/switch/added-whole`: Added whole (the switch and the state here; the search in 2.17).
- [x] 1.29 `/music/switch/off`: Switched off.
- [x] 1.30 `/music/state/not-out-yet`: Not out yet.

Tests, `metadata`:

- [x] 1.40 `/meta/musicbrainz/artist-release-groups`: An artist's release groups.
- [x] 1.41 `/meta/musicbrainz/group-releases`: A release group's releases.
- [x] 1.42 `/meta/musicbrainz/merged-id`: A merged id.
- [x] 1.43 `/meta/musicbrainz/burst`: A burst of look-ups.
- [x] 1.44 `/meta/musicbrainz/without-contact`: Without a contact.
- [x] 1.45 `/meta/musicbrainz/retry-after`: Asked to slow down.
- [x] 1.46 `/meta/musicbrainz/query-escaped`: Syntax in the words.
- [x] 1.47 `/meta/musicbrainz/other-shape`: An answer of another shape.
- [x] 1.48 `/meta/musicbrainz/too-large`: Too large.
- [x] 1.49 `/meta/musicbrainz/three-unreadable`: Three answers that cannot be read.
- [x] 1.50 `/meta/musicbrainz/reference-standard`: A standard and a deluxe edition.
- [x] 1.51 `/meta/musicbrainz/reference-not-video`: A release on video.
- [x] 1.52 `/meta/coverart/two-redirects`: A cover behind two redirects.
- [x] 1.53 `/meta/coverart/other-host`: A redirect to another host.
- [x] 1.54 `/meta/coverart/third-redirect`: A third redirect.
- [x] 1.55 `/meta/coverart/not-an-image`: Not an image.
- [x] 1.56 `/web/music/attribution`: An album's page.
- [x] 1.57 `/web/music/header-two-artists`: Two artists of one name. With it `/web/music/header-search-asks-once`: Typed, not sent; A viewer's search.

The first part of stage 1a ticks 1.40, 1.41, 1.44, 1.47 and 1.49 for the metadata layer (`tests/test-meta-musicbrainz.c`). The pages, Music settings and the notice that their scenarios also name came with the module in the second part, which tests them in `tests/test-web-music.c`: Music settings' recommendation of a contact and its link to MusicBrainz's rules in `/web/music/naming-choices`, and the notice of three answers that cannot be read, linking to Music settings, in `/web/music/unreadable-notice`.

Tests, `web-shell`:

- [x] 1.60 `/web/music/four-media-types`: Four media types.
- [x] 1.61 `/web/music/checklist-item`: A checklist item.
- [x] 1.62 `/web/music/album-actions`: An album's actions.

Review:

- [ ] 1.70 The review of stage 1a by someone who did not write it, as `design.md` "Independent review" says for 1a, with its findings fixed and tested before the merge.

Left from the review of the first part (pull request 189), for the second part:

- [x] 1.71 Storing an album's releases holds the installation's title lock (`AXIS_META_TITLE_LOCK`) across every page in one transaction: a lock of the album alone, or a commit for each page, and a cap on the whole store's time.
- [x] 1.72 `same_credit()` in `src/meta/axis-meta-music-store.c` compares the credits' text, not their artists' ids: a track credited to another artist of the same name is taken for its release's credit.
- [x] 1.73 A person's look-ups of the music part (`person`) use the background's deadline of 60 seconds and do not go through the person's share of the provider.
- [x] 1.74 MusicBrainz's answers reach the JSON reader's cap (`AXIS_JSON_MAX_NODES`, 400,000 nodes) well before 8 MiB: the cap and the size limit agree, or the size limit is lowered to what the cap allows.
- [x] 1.75 `contact_of()` in `src/meta/axis-meta-fetch.c` takes only a contact with an "@" (`axis_meta_contact_valid()`), so a web address set as `music.contact`, which MusicBrainz accepts, is ignored and the project's address sent in its place.
- [x] 1.76 `load_releases()` in `src/meta/axis-meta-music-store.c` finds each medium's, track's and credit's release by a linear scan: a map by id, for an album of a thousand releases.
- [x] 1.77 An answer that names an artist by an id MusicBrainz merged away (a search's, while its index lags) makes that id the artist's again; the newer id is kept among its former ids since this review, but the artist's own id should stay the newer one. Fixed: such an answer, or a credit that names the old id, is the artist and changes nothing of it, its id, former ids and name included (`axis-meta-music-store.c`, `/meta/musicbrainz/former-id-stays-former`).

From the review of the second part (pull request 190), fixed in it:

- [x] 1.78 "Add these albums", and Add on Add music, add the albums at once in one transaction and answer: the job `music.releases` (on the metadata layer's queue, in MusicBrainz's background lane, three tries, one queued or running an album) fetches each album's releases afterwards. The album's page says "Getting its releases from MusicBrainz" in a part that htmx asks for every 3 seconds (`GET /music/albums/:id/fetching`), which has the page drawn again when the job ends; an administrator's visit to an album whose releases were never fetched queues the job, nobody's asks MusicBrainz itself. At most 500 albums a post. The module's stop cancels what its pages ask MusicBrainz before it waits for them (`/music/add/releases-in-background`, `/music/stop/prompt`).
- [x] 1.79 An album's title page (`/title/:id`) that a person who is not an administrator opens is what is stored: no provider is asked, and it does not count as viewed (`/web/music/viewer-title-stored`).
- [x] 1.80 A chosen release that MusicBrainz moved to another album (its row's `title_id` that album's) is as gone: the album needs attention, and its songs are not counted against it; a matched release or a reference that is another album's is not this one's either (`/music/release/chosen-moved`).
- [x] 1.81 One fetch of an album's releases at a time: a second, asked while one is under way, waits for it (until its cancellable or the stop) and takes its outcome, asking nothing; no lock of the database is held meanwhile (`/meta/musicbrainz/one-fetch-an-album`).
- [x] 1.82 A failed ask of MusicBrainz, for an artist's list or an album's releases, is remembered for five minutes (`AXIS_MUSIC_RETRY_WAIT_S`): an administrator's visit does not ask again before then, and the page has Try again (`POST /music/artists/:id/fetch`, `POST /music/albums/:id/fetch`) (`/web/music/retry-later`).
- [x] 1.83 Artists lists the artists as the albums' credits are now: an artist without an album in Music is not listed, and the first credited artist of one is, with or without a row; adding and removing albums bring the rows in step (`/web/music/artists-settled`).
- [x] 1.84 The assertion that the answer limit and the JSON reader's cap agree is written as bytes <= 10 x values, and the limit is 4 MB so that it holds.
- [x] 1.85 `POST /music/artists/:id/add` adds only albums whose credit names that artist, or none (`/web/music/artist-add-own-only`).
- [x] 1.86 The comment of the migration `music_module` names the locks its foreign keys take.
- [x] 1.87 The refusals: a viewer's post to each of Music's forms, an administrator's without the page's token, an address whose id is not one (404), a release of another album, and a viewer's visit to an album whose releases were never fetched, which asks and queues nothing (`/web/music/refusals`).

## 2. Stage 1b: music names, the music search and the grab (hard)

Build:

- [x] 2.1 `src/release/axis-release-music.c`: the music name reader of `design.md` section 5 (the scene and the tracker forms, artists, album, edition's note, year, format with bitrate, LAME quality, bit depth and sample rate, source, discs, marks of a kind, discography, image with a cue sheet, catalogue number, group), sharing the title key's folding, `axis_release_music_parse_for()` for a reading with the wanted artist; at most 512 bytes of valid UTF-8. Its fuzz target `tests/fuzz/fuzz-release-music.c`, with a seed of each row of the table in section 5. Built in the first part of stage 1b. The reader reads; the format that a profile places (the scene's rule of a name with no codec, by its category) is `axis_music_format_of()` in `src/modules/music/axis-music-format.c`, not the reader. A scene name's fields after the album that are not understood are joined with spaces, not " - ", so that no text is longer than the name.
- [x] 2.2 `src/modules/music/axis-music-words.c`: the rules of words for artists and titles (an article, "&" and "and", "feat.", Various Artists, an edition's note). Built in the first part of stage 1b. Folding is the release layer's, `axis_release_title_words()` beside the title key, which keeps the words apart; tested by tables in `tests/test-music-unit.c` (`/music/words/...`).
- [x] 2.3 `src/indexer/`: the query kind `music` with artist and album; `music-search` and `audio-search` and their `supportedParams` read from the capabilities; Migration `music_search` adds `music_categories` to each source (3000, 3010 and 3040 by default) and the tables `music_search`, `music_candidate`, `music_grab` and `music_blocklist`; Prowlarr's `music` type; the filter keeps music for an album's search and leaves it out of every other; a site definition whose only search mode is a music search is usable for music only. Assumptions A9 and A10 checked against the pages of Newznab, Torznab and Prowlarr. Built in stage 1b's second part: migration `music_search` (with `music_profile.new_albums` and the built-in profile "MP3 first", task 0.1); A9 and A10 checked against the Torznab 1.3 specification and the Servarr wiki on 2026-12-25 (the Newznab API page answered 404); Prowlarr's music type not tried against a running Prowlarr.
- [x] 2.4 The acquire owner of music (`axis-music-search.c`): `prepare` builds the music query, a compilation by its album alone; `judge` decides by the format profile and the matching rules of section 5; the owner's reader and matcher of names in place of the film reader; a MusicBrainz id stated by an indexer as a stated identifier; the schedule and its pacing; `music.protocol` with Usenet and torrent; a manual search with every verdict and a grab by force. Built (`src/modules/music/axis-music-search.c`), but for a MusicBrainz id stated by an indexer, which is not read: a release is matched by its name alone; the owner deferred it on 2026-12-25, not wanted now (`design.md`, departures of stage 1b's second part). Search now and Search by hand are on the album's row of actions once it has a Music folder; a finished download stays at its client and the album is To import until stage 1c.
- [x] 2.5 The format profiles of section 4 decide (question 3): order, accepted, preferred, the wait, a release that names no format, words never accepted, the size checks; the Format profiles page lets an administrator change the built-in profiles' wait and words. The decision on one release is `axis_music_judge()` (`src/modules/music/axis-music-judge.c`), built in the first part of stage 1b and called by the search with 2.4; a word refused is matched by folded words, whatever separates them in the name. The page changes the wait and the words (`POST /music/profiles/:id`, `/web/music/profiles-change`). What each format is kept as is read and shown; that a format can be kept as a conversion target needs the check of `music_profile.kept_as` widened, which migration `music_search` (2.3) does.
- [x] 2.6 Readiness: a Music folder and MusicBrainz in `axis-acquire-ready.c`. Music folder readiness existed; MusicBrainz is counted for albums.
- [x] 2.7 The guide page gains "Why Axis chose a release" for music, with each refusal's words. `docs/39-find-and-download-music.md`, "Search for an album and download it" and "Read why Axis chose a release".

Tests, `music`:

- [x] 2.10 `/music/profile/flac-before-mp3`: FLAC before MP3. The decision is tested in `tests/test-music-unit.c` (first part of stage 1b); the grab comes with 2.4.
- [x] 2.11 `/music/profile/lower-after-wait`: A lower format after the wait. The decision is tested in `tests/test-music-unit.c` (first part of stage 1b); the grab comes with 2.4.
- [x] 2.12 `/music/profile/size-check`: A size that does not fit the format. (The decision, in `tests/test-music-unit.c`.)
- [x] 2.13 `/music/profile/discography`: A discography. (The decision, in `tests/test-music-unit.c`.)
- [x] 2.14 `/music/match/other-album-same-artist`: Another album of the same artist.
- [x] 2.15 `/music/match/single`: A single in an album's search.
- [x] 2.16 `/music/match/remaster`: A remaster.
- [x] 2.17 `/music/schedule/pacing`: Pacing (and the search part of Added whole).
- [x] 2.18 `/music/schedule/twenty-searches`: Twenty searches.
- [x] 2.19 `/music/sources/usenet-first`: Usenet before torrents.
- [x] 2.20 `/music/sources/format-before-source`: A better format from a later source.
- [x] 2.21 `/music/profile/mp3-first` and `/music/profile/mp3-first-flac-after-wait`: MP3 first, and FLAC when it is all there is (the owner's decision of 2026-12-25, task 0.1): an MP3 V0 is grabbed before a FLAC, a FLAC is grabbed once the wait is over with nothing else, and an MP3 V0 found after it is not taken. The decision is tested in `tests/test-music-unit.c` (`/music/profile/mp3-first`).

Tests, `release-parsing`:

- [x] 2.30 `/release/music/scene`: A scene name.
- [x] 2.31 `/release/music/tracker`: A tracker name.
- [x] 2.32 `/release/music/two-discs`: Two discs.
- [x] 2.33 `/release/music/various-artists`: Various Artists.
- [x] 2.34 `/release/music/discography`: A discography.
- [x] 2.35 `/release/music/bitrate-alone`: A bitrate alone.
- [x] 2.36 `/release/music/too-long`: Too long.
- [x] 2.37 `/release/music/not-utf8`: Not UTF-8.
- [x] 2.38 `/release/music/table`: every row of the table in `design.md` section 5, read as the table says.

Tests, `indexers`:

- [x] 2.40 `/indexer/sites/music-left-out`: Music in a feed (the existing test, unchanged).
- [x] 2.41 `/indexer/sites/books-out-of-film-search` and `/indexer/sites/book-search-keeps-books`: Books in a film's search, and A book's search (Books' tests, unchanged).
- [x] 2.42 `/indexer/sites/album-search-keeps-music`: An album's search.
- [x] 2.43 `/indexer/newznab/music-search-offered`: A music search offered.
- [x] 2.44 `/indexer/newznab/audio-search-name`: The other name of the capability.
- [x] 2.45 `/indexer/newznab/no-music-search`: No music search.
- [x] 2.46 `/indexer/newznab/music-categories-unread`: Music categories that cannot be read.
- [x] 2.47 `/indexer/newznab/compilation`: A compilation.
- [x] 2.48 `/indexer/cardigann/music-only-definition`: a definition whose only search mode is a music search is asked for albums only.

Review of pull request 195, and the owner's decisions of 2026-12-25 on it:

- [x] 2.50 "MP3 first" waits 1 day (migration `music_search`; the owner: "wait 1 day for flac"); "Lossless" keeps 7. `/music/profile/mp3-first`, `/music/profile/mp3-first-flac-after-wait`.
- [x] 2.51 The wait starts with the album's first search that an indexer answered, not one skipped or ended in errors, and a change of profile clears it: `/music/wait/not-started-by-skip`, `/music/wait/not-started-by-errors`, `/music/wait/new-profile`.
- [x] 2.52 An album that needs attention has one notice on Needs attention (`music.unfound`, `music.chosen_release`), which names it and links to its page, and stands through its weekly searches; a grab is none: `/web/music/unfound-notice`, `/music/add/chosen-release`, `/music/release/chosen-moved`, and the catalogue's rows in `tests/test-web-attention-reason.c`.
- [x] 2.53 Remove's confirmation names a download sent or finished, which stays at its client and is no longer followed: `/web/music/remove-with-download`.
- [x] 2.54 An item filed as an audiobook or a music video is not music whatever its parent category says, for Newznab, Torznab and Prowlarr: `/indexer/request/music`, `/music/match/audiobook-under-parent`.
- [x] 2.55 A text query at a site definition says what its words are of, and a definition that covers none of it is not asked: `/indexer/cardigann/music-only-definition`, `/indexer/cardigann/words-by-what-they-are-of`.
- [x] 2.56 A name the music reader refuses is refused, by force too; so are a discography, an image with a cue sheet and a program: `/music/force/refused`.
- [x] 2.57 A failed download is blocklisted and the next best is taken; a blocked release is passed over; a grab by hand is refused while one is in flight: `/music/grab/failed-next-best`, `/music/grab/blocklisted-passed-over`, `/music/grab/by-hand-in-flight`.

## 3. Stage 1c: checking, tagging and filing an album (hard)

In three pull requests: the helper's design (3.1), the helper with TagLib in the image (3.2 to 3.4), and the import (3.5 to 3.12).

Build:

- [ ] 3.1 The design of `axis-music-tag` written in full in `design.md` section 8 before any code: its line format on standard input, its descriptors, its self-test, its exit codes and messages, what it writes for each format (questions 7 and 8), the daemon's checks of its result, and each step of a write with what a crash at that step leaves. Reviewed by someone who did not write it, with its findings answered in `design.md`, before task 3.2 starts. Assumptions A13 to A18 and A35 to A37 checked as far as reading can check them.
- [ ] 3.2 `clients/music-tag/`: the helper, linking TagLib's C binding, under the helpers' sandbox with the probe profile and the limits of the helper-sandbox delta; its self-test; TagLib in the image from Debian's package or a pinned submodule (A18); TagLib's licence texts and notice in the image, on Helper programs and in `COPYRIGHT`. Its fuzz target `tests/fuzz/fuzz-music-tag.c`, with seeds of MP3, FLAC, M4A, Ogg and Opus files made by the tests; `make check-music-tag-sanitizers`, as `make check-book-convert-sanitizers` is for the book converter; the build's check that `axisd` and `axis-worker` do not link TagLib.
- [x] 3.3 `src/probe/axis-probe-map.c`: the values of section 8 kept for audio files, under each format's names, within the bounds of the media-probe delta (A11 checked). Built: `AxisMediaInfo.music` (in memory, not stored), read from the recordings of `tests/fixtures/probe/record-music.sh` (five made-up tones) and seeded into `fuzz-probe-map`. A11: ffprobe shows no UFID frame, so an MP3's recording id is not read (`design.md` section 8).
- [ ] 3.4 The daemon's side of a write (`src/modules/music/axis-music-tag.c`): the copy in the volume's work area, the fields and the picture, the helper's run, the probe of its result, the check of the audio (the FLAC MD5, or a hash of the audio packets by a stream copy in the sandbox, A14 and A15), the gapless frame (A16), the rename into place through the volume write layer, the recycle folder for a replaced file, the tags' state; the job `music.tag-check`; the one notice when the helper cannot run.
- [ ] 3.5 The import's fourth kind of run (`src/import/`): the owner says which file kinds it takes (audio), its folder kind (Music), its names and its checks; a run takes many files; the places that filter on video or on one file ask the owner. Migration `music_import`: `music_file`, `music_hold`; `music` in the checks of `import_file.kind` and `import_file.role`; the registry of each module's tables. Built but for the registry (3.6): migration `20261225150140_music_import` with `music_file`, `music_album.folder`, the kind `audio`, the role `track` (not `music`) and `import_file.audio` (what the probe read of an audio file, for a run taken up again), and no `music_hold`, as a hold is the import's own block (`design.md` section 6, as built); the run of an album is `album_decide()` and `src/import/axis-import-album.c`.
- [ ] 3.6 The registry of each module's tables (`design.md` decision 17) for history's retention, the plugin triggers and the facts that notices read, with the rows of movies, TV, Books and Music; the statements for movies, TV and Books made from it give the same results, which their existing tests check; the plugin triggers on `music_grab` and `music_file`; the title kind `album` with its artist in the events, so that notices outside Axis tell of an album.
- [x] 3.7 `src/modules/music/axis-music-assign.c`: the cost of a file and a track, the Hungarian algorithm of Axis's own, within 200 files, 200 tracks and 50 candidates; the distance with the weights of section 6 and its grace. Built for one candidate at a time, with a file's number and title read from its name when its tags have none; narrowing to 50 candidates is the import owner's (3.8). Its readings of section 6 are written there.
- [ ] 3.8 The import owner of music (`axis-music-import.c`): the walk to three levels and 500 files without links or archives; the probe's checks; grouping with disc folders; the candidates, refreshed when older than 7 days; the decision (take, hold, refuse) with its reasons; only what the album lacks; the matched release recorded; a grab by hand for an album In library refused. Built but for the walk's bounds (the shared walk's, four levels and 200 files), the candidates' refresh when older than 7 days, and the grouping of a folder with two album tags or of two formats (refused as mixed formats); see `design.md` section 6, as built. After the review of pull request 199: the profile decides by depth and bit rate as at the grab, what a person set aside at the grab stays set aside, the album's folder with songs Axis did not file holds the import, and a run taken up again sees what it filed.
- [ ] 3.9 The hold and its question (`axis-music-ask.c`): the reasons `part`, `near`, `other_album` and `tags_say_other`; the answers "File these songs", "It is another album" and "Refuse this download", each with its confirmation that states the outcome; one notice for each hold, linking to it; a hold never blocks another import. Built in `axis-music-import.c` and the album's page but for `other_album` and "It is another album": the reasons `music_part`, `music_near`, `music_tags_say_other`, `music_far` and `music_folder_songs`; File these songs (its own confirmation, tied to the question it showed) and Refuse this download (the import's Delete this download, blocking the release, not offered once the download filed songs); Retry the import for a block that no answer lifts; the notice `music.held`.
- [x] 3.10 Names and folders (`axis-music-names.c`): the four naming choices, disc folders, the safe names of section 7, an artist's folder that exists, a name that is taken, `cover.jpg` when the folder has none. The names are built (the four choices, disc folders and the safe names, tested by `/music/names/choices`, `parts`, `safe` and `never-leave`); an artist's folder that exists, a name that is taken and `cover.jpg` come with the import (3.8), and are built (`cover.jpg` from the cover the album's page shows, tested by `/music/cover/*`). After the review of pull request 199, no name starts with a dot, a device name of Windows gets "_", and a name taken in other letters or another Unicode form is taken.
- [ ] 3.11 Tagging at import: every file filed from a download is tagged from MusicBrainz and the matched release through 3.4; files already in a library are not written.
- [ ] 3.12 Removing an album: Remove keeps the files; the second button of the danger kind moves them to the recycle folder, each with its confirmation.
- [x] 3.15 A grab that waits **To import** closes when its download is removed at the download client or its files are lost, and the album is searched again (review of pull request 195, finding 3): until then such an album stays To import. Built: the follow-up closes a completed grab whose download its client removed or lost before an import was opened (`/music/follow/download-removed`); one whose import was opened ends by the shared rule of files gone.
- [x] 3.16 The scheduler leaves out an album whose every song is in the library, as the owner's `load()` does (review of pull request 195, finding 7): in stage 1b no album has a song in a library, so its query does not ask; with `music_file` it must, with a test that an album whose every song is filed is not searched or grabbed. Built (`/music/schedule/leaves-whole`).
- [ ] 3.13 The test audio: a generator in `tests/tools/` that makes made-up albums as short tones with ffmpeg, in each format, with the tags a case needs, for the tests and the fuzz seeds. Built for the tests (`tests/tools/make-music-album.sh`: silence in FLAC, MP3, M4A, Ogg and Opus); the fuzz seeds come with the helper (3.2).
- [ ] 3.14 The guide page "Find and download music" (`docs/39-find-and-download-music.md`) replaces stage 1a's, with its **Verified** note: what a download goes through, what a held download asks, why a download is refused, how albums are named, what Axis writes into the tags it writes. Known limits: no image with a cue sheet; no archive; Fix tags not yet; a release of more than 200 tracks is held. Written for the import without tags (renamed from `docs/39-find-and-add-music.md`, with the shared pages); what Axis writes into tags comes with 3.11.

Tests, `music`:

- [x] 3.20 `/music/import/complete`: A complete album.
- [x] 3.21 `/music/import/other-edition`: Another edition.
- [x] 3.22 `/music/import/does-not-decode`: A file that does not decode.
- [x] 3.23 `/music/import/lossless-claim`: A lossless claim over a lossy stream.
- [x] 3.24 `/music/import/cue-image`: An image with a cue sheet.
- [x] 3.25 `/music/import/archive`: An archive.
- [x] 3.26 `/music/import/only-what-lacks`: An album with some songs. In `/music/hold/part`.
- [x] 3.27 `/music/import/every-song-already`: Every song already.
- [x] 3.28 `/music/hold/part`: Part of an album.
- [x] 3.29 `/music/hold/file-these`: File these songs. In `/music/hold/part`.
- [x] 3.30 `/music/hold/refuse`: Refuse this download.
- [ ] 3.31 `/music/hold/other-work-goes-on`: Other work goes on.
- [x] 3.32 `/music/names/one-disc`: One disc. In `/music/import/complete`.
- [x] 3.33 `/music/names/two-discs`: Two discs.
- [ ] 3.34 `/music/names/unsafe-characters`: Characters a file system refuses.
- [x] 3.35 `/music/names/taken`: A name that is taken.
- [x] 3.36 `/music/names/artist-folder`: An artist's folder that exists.
- [ ] 3.37 `/music/setup/naming-changed`: The choice changed.
- [x] 3.38 `/music/state/partly-quiet`: Partly in library is quiet. In `/music/hold/part`.
- [x] 3.39 `/music/state/in-library`: In library. In `/music/import/complete`.
- [x] 3.40 `/music/import/chosen-release-only`: A chosen release (an import matches only the chosen release).
- [ ] 3.41 `/web/music/remove-keeps-files`: Removing an album with files.
- [ ] 3.42 `/web/music/remove-and-files`: Removing an album and its files.
- [ ] 3.43 `/music/tags/downloaded`: A downloaded album is tagged.
- [ ] 3.44 `/music/tags/audio-changed`: A result whose audio changed.
- [ ] 3.45 `/music/tags/helper-cannot-run`: The helper cannot run.
- [ ] 3.46 `/music/tags/library-files-untouched`: Files already in a library.
- [x] 3.47 `/music/notices/held`: A held download.
- [ ] 3.48 `/music/notices/refused-none`: A refused download.
- [ ] 3.49 `/music/import/table`: the tables of made-up albums, each with its expected decision: a missing track, an extra track, two discs, a deluxe edition, a vinyl rip with long gaps, files numbered wrongly, two album tags in one folder, a FLAC folder beside an MP3 folder, tags that name another album, a live album of the same name.
- [x] 3.50 `/music/assign/distance`: the assignment and the distance against hand-worked cases, with the grace for CD and vinyl.
- [x] 3.51 The tests of the review of pull request 199: `/music/names/taken` (tried again, the name taken and then free), `/music/import/resumed-refusal`, `/music/import/set-aside`, `/music/import/set-aside-still-refuses`, `/music/import/profile-bitrate`, `/music/folder/with-songs`, `/music/folder/with-songs-unscanned`, `/music/folder/link-only`, `/music/folder/without-songs`, `/music/across/copied`, `/music/across/name-taken`, `/music/across/copy-fails` (a download on another disk than the Music folder), `/music/names/taken-folded`, `/music/cover/written`, `none`, `kept`, `kept-case`, `kept-folder` and `temp-left`, `/music/hold/grab-closed`, `/music/import/every-song-already` (the next download after it), and `/music/hold/refuse-and-remove-keep-library` (a refusal and a removal change no file of the library; the web page of 3.41 is still to come); `/music/notices/held` for Retry the import, File these songs beside them, a changed question and a download that filed songs; the safe names' rows in `/music/names/safe`.

Tests, `media-probe`:

- [x] 3.60 `/probe/map/track-numbers`: The numbers of a track.
- [x] 3.61 `/probe/map/musicbrainz-vorbis`: MusicBrainz ids in Vorbis comments.
- [x] 3.62 `/probe/map/value-bounds`: A value that breaks a bound.
- [x] 3.63 `/probe/map/id-not-uuid`: An id that is not a UUID.

Tests, `helper-sandbox`:

- [ ] 3.70 `/music-tag/sandbox/allowed`: What the helper may do.
- [ ] 3.71 The build's link check: Not linked into the daemon.
- [ ] 3.72 `/music-tag/hostile/loop`: A hostile file.
- [ ] 3.73 `make check-music-tag-sanitizers`: Under the sanitizers.
- [ ] 3.74 `/music-tag/write/each-format`: the helper writes and reads back each field of section 8, `MUSICBRAINZ_ALBUMID` among them, in MP3, FLAC, M4A, Ogg and Opus (A35), and keeps ReplayGain tags.

Tests, history and plugins:

- [ ] 3.80 `/history/retention/music`: music's events and grabs are kept and pruned as the other modules' are; the existing tests of retention pass unchanged.
- [ ] 3.81 `/plugins/triggers/music-grab-and-file`: a grab and a filed file of an album reach a plugin with the kind `album` and its artist.

Review:

- [ ] 3.90 The review of the helper's code (3.2 to 3.4) by someone who did not write it, as `design.md` "Independent review" says for 1c, before the import is built on it.
- [ ] 3.91 The review of the import (3.5 to 3.12), with a crash at each step of a write, a full disk, a file changed between its copy and its rename, a helper that writes garbage, names from MusicBrainz that try to leave the library folder, and every table of 3.49; its findings fixed and tested.

## 4. Stage 2: the player (simple)

Build:

- [x] 4.1 The album's page gives each track that has a file an `<audio controls preload="none">` with one `<source>` of the file's play address and its type from the probe; a track without a file shows its title, length and "Not in the library".
- [x] 4.2 A track of a format that most browsers are believed not to play (`design.md` section 9) says so on its row and offers its play link.
- [x] 4.3 "Play in another player": a POST with the form's token that answers an `.m3u` list of the album's play links in order, each expiring as a file's play link does, not cached.
- [ ] 4.4 One track after another: `hx-trigger="ended"` on each player, a route for the next track's player, and `autoplay` on it; the fallback (the next player appears, ready) where a browser does not start it. Tried in Chrome, Firefox and Safari, and the result for each written into the guide page (A20).
  - Built: the page of an album carries the players with `hx-trigger="ended"`, `/music/albums/:id/songs/:track/player` answers the next player with `autoplay`, and the guide page says what is believed and not tried. NOT done: the trial in Chrome, Firefox and Safari (the agent that built it had no browser): the guide's known limits say so, and A20 stays open until a person tries the album page in the three.
- [x] 4.5 The players share the preview's limit of streams at once; for administrators only (question 5). A21 and A41 checked: A21 by a test (several ranges get the whole file with 200); A41 is not checked in a browser (the content security policy is unchanged, and the file page already plays audio from Axis's own address).
- [x] 4.6 The guide page "Play music in Axis" (`docs/40-play-music-in-axis.md`): what plays in which browser, the outside player, and what happens when a track ends. Known limits: no transcoding; formats a browser cannot play; whether the next track starts by itself depends on the browser.

Tests, `music`:

- [x] 4.10 `/web/music/player/play`: Play an album.
- [x] 4.11 `/web/music/player/unplayable`: A format most browsers cannot play.
- [x] 4.12 `/web/music/player/m3u`: Play in another player.
- [x] 4.13 `/web/music/player/not-admin`: Not an administrator.

## 5. Stage 3: telling Navidrome (simple)

Build:

- [x] 5.1 `src/compat/axis-compat-navidrome.c`: a third kind of media server through the notify layer of `src/compat/axis-compat-notify.h`; `getMusicFolders` for its libraries; the path map; `startScan` with `target=<library id>:<folder>`; a form body where `formPost` is offered; the credential (an API key, or a user name and password for the token sign-in) as a secret setting; retries as for Plex and Jellyfin. Migration `music_navidrome`.
- [x] 5.2 The form on Media servers: the address, the credential with where to get it (Navidrome's page about it, its host added to `NAMED_HOSTS`), the recommendation of a user made for Axis, the libraries mapped to Music folders, "Test the connection".
- [x] 5.3 The music module records each folder it changes (filed, tagged, renamed, removed) for the notify layer.
- [x] 5.4 `make check-navidrome`: a real Navidrome in a container (pinned by digest) with made-up music, as `make check-jellyfin` does, not part of `make test`; it checks A22 to A26, and what writing MusicBrainz ids into a made-up album's files does to Navidrome's ids for it. Pinned to Navidrome 0.66.0 by tag and digest and run on 2026-12-26: it passed (`design.md` section 10, "As measured").
- [x] 5.5 The guide page "Listen on a phone through Navidrome" (`docs/41-listen-on-a-phone-through-navidrome.md`), and `docs/21-use-plex-or-jellyfin-beside-axis.md` and `docs/15-use-axis-from-a-phone.md` updated. Known limits: Navidrome gives no evidence of devices; what Navidrome does with ids that Axis writes.

Tests, `client-compatibility`:

- [x] 5.10 `/compat/navidrome/album-filed`: An album filed.
- [x] 5.11 `/compat/navidrome/merged`: Several changes to one folder.
- [x] 5.12 `/compat/navidrome/down`: Navidrome down.
- [x] 5.13 `/compat/navidrome/secret`: The credential is never shown.
- [x] 5.14 `/web/compat/navidrome-form`: The form.
- [x] 5.15 `/web/compat/navidrome-refused`: Testing the connection.
- [x] 5.16 The findings of the review, each with a test that fails without its fix (`design.md` section 10, "As measured" and "As built after the review"): `/compat/navidrome/burst`, `many`, `busy` and `busy-long` (a scan sent while one runs is dropped); `not-admin`, `not-admin-test` and `/web/compat/navidrome-not-admin` (a user who may not scan); `failing-since` and `/web/compat/navidrome-notice` (the notice measures from the first failure); `get-key` and `no-api-keys` (no key in an address); `choose-atomic` and `/web/compat/navidrome-form` (a refused choice changes nothing); `no-libraries` (an answer without libraries forgets nothing); `refused-folder`, `failed-folder` and `refused-in-a-row` (a folder refused fails alone); `budget` (a time budget per run); `old-version` and `not-navidrome` (no target to a server that would scan everything); and `secret`, `secret-password`, `secret-get` and `secret-get-password` searching every table, log line, job row and request line for the key, the password and each token.

Review:

- [x] 5.20 The review of stage 3 by someone who did not write it: the credential followed through every request, log line, page, notice and stored job; a server that answers slowly, wrongly or not at all. Done for pull request 205; its findings are fixed in 5.16.

## 6. Stage 4: the music already there, and the import folder (hard)

In two pull requests: recognition with Missing songs and Duplicates, then the import folder.

- [x] 6.1 The stage's spec deltas (`music`, `library-identification`, `import`) written from `design.md` section 11 before any code, with a scenario for each rule there.
- [x] 6.2 `src/modules/music/axis-music-identify.c`: the identification owner of the kind `album`: grouping, the order of evidence, sure, asked and not recognized; albums added with the switch off and `added_how` `on_disk`; artists and their folders; each file read once for each name, size, inode and modification time. Migration `music_identify`. Nothing is written to a file, which a test checks by the files' hashes and times.
- [x] 6.3 The job of recognition: albums with release ids first, its place kept across restarts, its progress on Music on disk, a person's searches first in MusicBrainz's queue.
- [x] 6.4 Music on disk (`/music/on-disk`): the progress, the albums that wait with their questions and their answers, the folders not recognized with "Search for its album"; one notice for each album that waits, grouped as the notice layer groups notices of one kind.
- [x] 6.5 Missing songs (`/music/missing`): the albums Partly in library that lack at most 3 songs by default, the filter, the switch on each row, "Get the missing songs" for the ticked albums with its confirmation.
- [x] 6.6 Duplicates: the module's hook lists two copies of one release group, with "Delete this copy" and its confirmation.
  - Built in `src/modules/music/axis-music-duplicates.c`: the Music section of Duplicates (each copy's folder, format, songs and size; no copy called better), "Delete this copy" with a confirmation that names the folder, the files, the unmatched files, the recycle folder and its period and the copy that stays, and "Keep both" (`music_copies_kept`); `design.md` section 11, "As built: the import folder and Duplicates".
  - Not in the first pull request of stage 4: a second copy is listed on Music on disk only, and nothing deletes it (`design.md` section 11, "As built").
- [ ] 6.7 The import folder for music (`src/import/axis-import-folder.c` and the watch): a Music folder of the kind import, its destination, its profile, whether it adds albums, "Tag what this folder brings in" off by default, "Clean up after filing"; settled, leased and moved as for books; checked as a download.
  - [x] A Music folder of the kind import, chosen when it is added and on its page, with its destination, its profile, whether it adds albums (on by default) and "Clean up after filing" (off by default), on the Import folder page (`/music/import-folder`).
  - [x] Settled, leased and moved as for books (the watch of `axis-import-watch.c`), checked and filed by an import of the kind `folder` of the shared pipeline (`axis_import_manual_on()`), recognized by section 11's rules; what is not sure waits on the page with its question and one notice (`music.import_folder`); an album complete already is not filed; the hostile names each wait with their reason (`src/modules/music/axis-music-import-folder.c`, `axis-music-web-import-folder.c`).
  - [x] "Clean up after filing": the small files that go with an album, once no audio file is left, into the recycle folder, and the folders left empty removed.
  - [ ] The tagging switch, after the tag writer merges.
- [x] 6.8 The guide pages "Recognize the music you already have" and "Put music into an import folder" (`docs/43-` and `docs/44-`: 40 is the player's page, 41 is kept for Navidrome, 42 is "Follow an artist"), and `docs/06-identify-movies-and-series-on-disk.md` updated. Known limits: the time recognition takes at MusicBrainz's pace; folders not recognized.
  - "Recognize the music you already have" (`docs/43-recognize-the-music-you-already-have.md`), `docs/06` and the known limits are done.
  - "Put music into an import folder" (`docs/44-put-music-into-an-import-folder.md`) with its known limits, linked from the guide's index, and two copies of an album on Duplicates in `docs/05`, are done; the tagging switch's part waits for it.
- [x] 6.9 Tests named by the stage's scenarios, among them `/music/identify/release-id`, `/music/identify/two-groups-asked`, `/music/identify/nothing-written`, `/music/identify/switch-off`, `/music/identify/restart`, `/web/music/missing-songs`, `/music/duplicates/two-copies`, `/music/import-folder/files-an-album`, `/music/import-folder/tags-untouched`, `/music/import-folder/album-complete-already` and `/music/import-folder/missing-songs-only`.
  - Done for recognition, Music on disk and Missing songs: `tests/test-music-identify.c` (`/music/identify/release-id`, `two-groups-asked`, `nothing-written`, `nothing-written-anywhere`, `switch-off`, `restart`, `partial-folders`, `single-or-album`, `named-by-nothing`, `editions`, `album-parts`, `deep-layout`, `answer-links-fitting`, `unopenable-file`, `one-folder-fails`, `musicbrainz-away`, `run-limits`, `release-id-not-fitting`, `changed-and-missed`, `various-artists` and the others), `/web/music/missing-songs`, `/web/music/on-disk`, `/music/import/recognized-folder` and `/music/folder/*` (`with-songs`, `with-every-song`, `recognized-deep`, `beside-deep`, `guard-likeness`).
  - Done for Duplicates and the import folder: `tests/test-music-import-folder.c` (`/music/duplicates/two-copies`, `keep-both`, `/music/import-folder/files-an-album`, `album-complete-already`, `waits-for-answer`, `missing-songs-only`, `tags-untouched`, `asks-before-a-persons-folder`, `clean-up`, `clean-up-leaves-other-files`, `no-folder-chosen`, `leave-it-there`, and one for each hostile name: `not-music`, `several-albums`, `loose-song`, `nested-folders`, `archive`, `still-being-written`, `symlink`, `control-characters`), `/web/music/import-folder` and `/web/music/duplicates`.
- [ ] 6.10 The review of stage 4 by someone who did not write it, as `design.md` "Independent review" says for 4.
  - The independent review of the first pull request (207) is answered: its findings and the rules that came of it are built, with the tests above; the review of the second pull request (Duplicates and the import folder) waits.
  - The second review of pull request 207 is answered (`design.md` section 11, "As built after the second review"): rules A to F and findings 1 to 10, with `/music/folder/stray-song`, `stray-song-another`, `stray-song-only`, `greatest-hits`, `two-folders`, `track-names`, `cannot-tell`, `renamed`, `symlinked`, `crash-then-scan`, `top-folder`, `missing-consent` and `missing-consent-new-folder`, the reworked `/music/folder/*` and `/music/names/taken*` tests, `/music/identify/folder/*` (named-and-stray, stray-only, most, two-named, another-name, top, mixed), `/music/identify/event-kinds`, the early stop and the file of mode 0000 in `/music/identify/nothing-written-anywhere`, `/music/assign/name-facts` for "Track NN", and `/music/notices/held` and `/web/music/missing-songs` for the answers, their confirmations and the notices. Each fix was broken once by hand and its test seen to fail.

Follow-ups of recognition that stage 6 needs, now that pull request 207 is merged (`design.md` section 13, "What this stage requires of recognition"; R6 and R7 are tasks 8.6 and 8.12):

- [ ] 6.11 R9, how recognition chose a folder's release, in a pull request of its own with a full review, before stage 6's second pull request: migration `music_release_how` (`music_disk_unit.release_how`: `release_id`, `only_fit` or `best_fit`; `music_disk_unit.release_fits`, at most `AXIS_MUSIC_ASSIGN_MAX_CANDIDATES`); recognition records both for each folder it matches; each `sure` folder with an empty `release_how` is weighed once more from what recognition stored, asking MusicBrainz only for a release it lacks, in the background lane, with no link and no matched release changed. `only_fit` and `release_fits` are decided by R9's strict test (`design.md` section 13, "A file within the grace of its track"): every file's stored length within `axis_music_grace_ms(AXIS_MUSIC_SOURCE_NONE)` of its track's, never a grace stretched for agreeing titles or numbers, and its title fitting, whatever recognition's own rule of a fit is on main or after branch `music-4-lengths-wording`; `release_id` is recorded whenever recognition took the release on the files' id, by whatever rule. Tests `/music/identify/release-how-id`, `/music/identify/release-how-only-fit` (the files' track total, disc total and year agree with the one release that fits strictly), `/music/identify/release-how-best-fit` (a made-up folder of 12 files tagged with an edition of 12 tracks, one file 4 s longer than that edition's track and within 3 s of an edition of 30's: on main, the folder `asked` with `release_other`, and after a person's answer matched to the edition of 30, `best_fit`; under `music-4-lengths-wording`'s rule, `release_id` to the edition of 12; in both, `release_fits` holds both editions: the edition of 30, which the files fit strictly, and the edition of 12, which their id names), `/music/identify/release-how-outlier` (one file 3:05 against its track's 4:10, its title fitting: never `only_fit`, and that release not in `release_fits`, whatever recognition's own rule took), `/music/identify/release-fits` and `/music/identify/release-how-filled-later` (the folder's album, link and release as they were).
- [ ] 6.12 R10, choosing a release matches the album's songs to it, in a pull request of its own with a full review, after task 6.11's and before stage 6's third pull request: "Choose the release" matches each song of the album again to the chosen release by recognition's assignment, a song that it puts on no track keeping its own, which the album's page names. Tests `/music/choose-release/matches-songs`, `/music/choose-release/song-on-no-track` and `/web/music/choose-release-unmatched`.

## 7. Stage 5: following an artist (simple)

- [x] 7.1 The stage's spec delta (`music`) written from `design.md` section 12 before any code.
- [x] 7.2 Migration `music_follow`: `music_follow` and `music_follow_skip` (a person's no to an album, by its MusicBrainz ids and for each artist credited on it, which outlives a follow), and the trigger that gives the follow and the refusals of an artist MusicBrainz merged into another to the one kept.
- [x] 7.3 Follow on an artist's page: the two modes, the album types (question 2), the profile and folder; "All albums" through the reviewed list.
- [x] 7.4 The job `music.refresh_follows`: daily, spread across the day, within `music.provider_share` (percent of MusicBrainz's 3,600 requests in an hour, counted in the database); new albums of the chosen types after the follow's date, from the list just read, with the switch on; never an album a person removed or left unticked, nor one album twice under two ids; a read that fails for its artist counts against that follow alone, and the run goes on.
- [x] 7.5 Stop following, and Stop following and remove its albums without files, each with its confirmation.
- [x] 7.6 The guide page "Follow an artist" (`docs/42-follow-an-artist.md`). Known limits: an album appears when MusicBrainz lists it; an old album first listed with only a recent release is taken for new; two albums with the same title, type and year are one; a read takes at most 2,000 albums; the follow's day is the date in UTC.
- [x] 7.7 Tests named by the stage's scenarios, among them `/music/follow/all-from-list`, `/music/follow/only-new`, `/music/follow/types`, `/music/follow/removed-not-again`, `/music/follow/one-album-two-ids`, `/music/follow/share-of-budget`, `/music/follow/three-failures`, `/music/follow/one-artist-fails`, `/music/follow/left-alone`, `/music/follow/stop-removes`, `/music/follow/stop-removes-refuses`, `/music/follow/stop-during-read` and `/music/follow/artist-merge`.

## 8. Stage 6: Fix tags, and names and folders (hard)

In five pull requests (`design.md` section 13, "The pull requests, and what each review tries"): the design; comparing tags, which reads only; writing, and undo; names and folders; replacing an album's files by hand. The stage depends on pull request 202's tag writer, with the changes R1 to R5, R11 and R12 of section 13, on recognition (pull request 207, merged) with the follow-ups R6 to R10 (R9 and R10 are tasks 6.11 and 6.12), and on main's volume layer and import with V1 to V6 and I1. The requirements of the third review of pull request 202, which that pull request adds to its own task list as 8.11 to 8.17, are folded in below: the compared read-back and the original kept (8.7), ownership and the preview of each removal (8.2 and 8.5), a release fact removed only when the file names another release (8.2 and 8.4), hard links (8.4 and 8.7), mode, owner, group, attributes and time (8.7, question 18), the count up front (8.5), ID3v1 and APEv2 (8.10, question 15), and the job that stops and goes on within a stated budget (8.8).

- [ ] 8.1 The stage's design written in full from `design.md` section 13, with its spec delta (`specs/music/spec.md`, the requirements from "Fix tags is off until an administrator switches it on" to "A person may replace an album's files with a download by hand"), and reviewed by someone who did not write it before any code.
  - Written on 2026-12-26 (branch `music-6-design`, pull request 210). Its first review (the same day) found 14 points; the rework answers each, as "Independent review" maps them, with leases and the change times measured on tmpfs and a journal of renames put back in reverse measured on tmpfs (made-up files).
  - Its second review, of "A run, and one file's write" and "Names and folders" (the same day, measured on tmpfs, from another user and mount namespace, on fuse2fs and on a case-folding tmpfs, made-up files), found 14 points and was ready after the listed changes; the changes of the same day answer each, as "Independent review" maps them. Questions 15 to 23 are open; 19 and 23 were restated.

Comparing tags (the second pull request; it writes no file; a full review, since its stored values are what the third writes and R2 and R4 change the writer that every import runs). Needs task 6.11:

- [ ] 8.2 In pull request 202's code, where it was merged without them: R1, a code for each refusal of the reader and the writer and for each failure of a proof and of a read-back; R2, the public enum of fields, the mask of fields kept (a kept field not owned even for a file of another release), and the option, which the import never sets, that removes a release fact only when the file's own release id names another release; R4, what a write would change, from the writer's own rule, reading only; R5, a song's fields for any `music_file` with a track. Tests `/music/tag/refusal-codes` (each refusal of section 8 gives its code), `/music/tag/proof-codes` (each failed proof and read-back, made by a test hook, gives its code), `/music/tag/keep-mask` (a kept field's frames byte for byte; "The release" kept in a file of another release), `/music/tag/removal-rule` (with the option, a label kept in a file with no release id and removed from a file that names another release), `/music/tag/import-unchanged` (the import writes, for every file of stage 1c's tests, the bytes it wrote before the change), `/music/tag/would-change` (what R4 lists, against what the writer writes into the same file; R4 opens nothing for writing) and `/music/tag/fields-from-database` (R5: a song of stage 1c's tests gets, from the database, the fields that the import gave it).
- [ ] 8.3 Migration `music_tags`: `music_tag_plan`, `music_tag_album`, `music_tag_file`, `music_tag_change`, `music_album.tags_keep` and `tags_skipped`, and the kinds of `music_event`. The settings `music.fix_tags` (off, with its confirmation), `music.fix_tags_keep`, `music.fix_tags_room_share` (50%, from 10% to 90%) and `music.fix_tags_tried`. Tests `/music/fix/off-by-default` and `/web/music/fix-tags-switch`.
- [ ] 8.4 The job `music.tags_compare` (on its own queue): each file read through a read guard with `O_NOATIME` where allowed; its identity, region sum, kind, version, ID3v1 and APEv2 marks and the APEv2 keys Axis owns, its SELinux label against its folder's, its disk's filesystem type and whether a lease is granted there (taken and given back at once); the album's release, whether it is certain and by which rule, and its candidates, the matched release always among them; each file's length and its track's, and whether it is an outlier by R9's strict test; the same value and changed in style only; the changes and stored fields, or the reason by its code; superseded plans; the scope of section 13, with R8's rule; a lease taken and given back at once on each file that Axis does not own, so that a file Axis cannot lease is counted before the run. Tests `/music/fix/scope-states` (R8: every state and kind that the schema's check of `music_disk_unit` allows, failing on one that the design does not name), `/music/fix/compare-writes-nothing` (bytes, size, inode and all three times as they were), `/music/fix/compare-other-owner` (read without `O_NOATIME`; only the access time may change), `/music/fix/scope-asked` (a folder `pending`, `asked` or `not_recognized`, and one that names two albums, left out), `/music/fix/scope-songs`, `/music/fix/hard-link-left`, `/music/fix/own-recycle-link` (a song whose second name is the recycle name of a Fix tags write in progress goes to the recovery), `/music/fix/read-only-left`, `/music/fix/owner-left`, `/music/fix/lease-left` (a file of another owner where Axis lacks `CAP_LEASE` in the host's namespace: left with "Axis cannot hold a lease on it", counted before the run), `/music/fix/filesystem-left` (a filesystem type outside the scope, by a test hook of `statfs()`), `/music/fix/integrity-left`, `/music/fix/import-running-left`, `/music/fix/formats-left`, `/music/fix/same-value`, `/music/fix/total-added`, `/music/fix/style-only`, `/music/fix/release-by-person`, `/music/fix/release-by-id`, `/music/fix/release-only-fit`, `/music/fix/release-best-fit` (the made-up folder tagged with the edition of 12 tracks, matched after a person's answer to the edition of 30 by `best_fit`: the release id, totals, date, label and album title kept; the group id and the titles and recording ids that both editions share written), `/music/fix/release-two-editions`, `/music/fix/release-not-recorded` (only the release group id and the original date), `/music/fix/release-one-candidate` (the matched release the only candidate: only the release group id and the original date), `/music/fix/outlier-kept` (a file 4 s from its track in a release that is certain, and a radio edit of 3:05 against a track of 4:10: their recording id, release track id, title and artist kept, the plan showing both lengths; on the album's plan, Keep unticked writes them; a plan of many albums never does), `/music/fix/outlier-length-unknown` (a file or a track with no length is an outlier), `/music/fix/chosen-release-not-matched` (left out until task 6.12) and `/music/fix/superseded-plans`.
- [ ] 8.5 The pages: the Tags card; an album's plan, with its head when the release is not certain, Keep as it is, Compare again, Skip this album and Write the files Axis can, and the Keep tick of each row kept because its file is an outlier; One album first, with They look right, and the bytes of originals held until the answer; a plan of many albums with its changes by group, Show 10 changes, the ticks and their defaults, batches of 100 albums, its room, share and time; the files left as they are, by reason. Tests `/web/music/tags-card`, `/web/music/tag-plan-preview` (every item removed or replaced is listed by its key), `/web/music/tag-plan-not-certain`, `/music/fix/preview-writes-nothing`, `/web/music/tag-plan-navidrome-ids`, `/web/music/tag-plan-old-tags` (with an APEv2 tag that holds a title), `/music/fix/keep-field`, `/music/fix/keep-release`, `/music/fix/skip-album`, `/web/music/tag-plan-left`, `/web/music/tag-plan-outlier` (the row's lengths and its Keep tick), `/web/music/tag-plan-one-album-first`, `/web/music/tag-plan-groups` (the counts, and the groups unticked by default), `/web/music/tag-plan-examples`, `/music/fix/unticked-group-kept` and `/web/music/tag-plan-batches`.

Writing, and undo (the third pull request; a full review). Needs task 6.12 and the answers to questions 15 to 20, 22 and 23:

- [ ] 8.6 R3, R11 and R12 in pull request 202's code; R6 in recognition's; V1 to V5 in main's volume layer; I1 in the import. Tests `/music/tag/source-sum`, `/music/tag/region-changed`, `/storage/write/temp-mode`, `/music/fix/stamp-kept` (a written folder is not looked at again by recognition), `/storage/write/retire-flush-result`, `/storage/write/unlink-recycled-beside`, `/storage/write/swap-back`, `/storage/write/exchange-recycled` (both inodes checked, exchanged back when either is not the one recorded), `/storage/lease/writer-waits` (a writer by another name waits; `F_GETLEASE` tells it; Axis's own link, exchange, unlink, `fchmod()`, `fchown()` and `fsetxattr()` keep the lease), `/storage/lease/nonblock` (an open with `O_NONBLOCK` is refused), `/storage/lease/not-owner` (and, where the test machine allows a user namespace, `not_owner` there for a file of another owner whatever the namespace's capabilities), `/storage/lease/cloexec` (a child spawned while a lease is held does not keep it), `/storage/lease/break-signal` (`F_SETSIG` set before `F_SETLEASE`; a break sends no `SIGIO`), `/storage/lease/disk` and `/import/music-fix-waits` (I1: an import of an album that a run writes waits, with its reason).
- [ ] 8.7 The job `music.tags_run`: the album's checks; the scan lock at the album's start, tried once, before any lease; the leases, looked at between step 2's pieces, with nothing that can wait done while one is held; `fix_step()` with steps 1 to 9 of section 13 and step 7's table, and step 8's last look; the boot id of each act; the change times noted and compared; exactly two names once linked; every flush's result checked; the temporary names of `AXIS_MUSIC_FIX_TEMP_BASE`, removed at the album's end after `syncfs()`, the database check's accounting of them and `openspec/project.md`'s sentence amended for them; the original's attributes, its owner last; the modification time as question 18 is answered; the record and the album's end; the proof after a reboot and the rule of damage. A test for each cell of section 13's crash tables, by a hook that stops the run or, for a power cut, records a step and leaves its act undone, with hooks of the boot id and of the new file's bytes for a disk that ignores flushes: `/music/fix/crash/nothing-made`, `ahead-all-lost`, `temp-unproven`, `before-temp-inode`, `proven-temp`, `during-attributes`, `ahead-link-lost`, `back-recycle-removed`, `linking`, `linked`, `ahead-exchange-lost`, `back-exchanged`, `give-up-recycle-first`, `exchanged`, `exchanged-original-changed`, `exchanged-new-changed`, `exchanged-both-changed`, `ahead-unlink-lost`, `back-before-exchange` (with `back` recorded after a change of mode, a `user.*` attribute or a third name: back, whatever the sums), `exchanged-damaged`, `read-error-stuck`, `recycle-lost-after-exchange`, `before-record`, `after-temp-removed`, `original-written-after-place`, `after-reboot-proven`, `damaged-after-temp-removed`, `recycle-removed-by-hand`, `recycle-lost-reordering`, `song-replaced-before-exchange`, `song-replaced-after-exchange`, `song-gone`, `foreign-temp`, `give-up-recycle-left`, `album-start`, `album-end` and `putting-back`. And `/music/fix/written` (the plan's tags, the original's audio bytes, owner, group, mode and attributes, the original in the recycle folder with H0), `/music/fix/rows-kept`, `/music/fix/stale-plan`, `/music/fix/stale-track`, `/music/fix/stale-path`, `/web/music/tag-plan-stale-form`, `/music/fix/stored-values`, `/music/fix/whole-album`, `/music/fix/write-what-can`, `/music/fix/never-owned`, `/music/fix/read-back-differs`, `/music/fix/changed-during-write`, `/music/fix/writer-before-exchange`, `/music/fix/writer-at-exchange` (the exchange back, and the writer's bytes in the original under the song's name), `/music/fix/back-by-change-time`, `/music/fix/back-by-names`, `/music/fix/writer-after-back` (a second writer after the look: the new file kept at its temporary name with its bytes, stuck), `/music/fix/writer-of-new-file`, `/music/fix/both-leases-broken`, `/music/fix/writer-after-last-look`, `/music/fix/scan-lock-album`, `/music/fix/lease-looked-during-write`, `/music/fix/truncated-by-reader` (an open for reading with `O_TRUNC` after a look is found by the change time), `/music/fix/attributes-order` (the owner set last, the mode and attributes read back after it), `/music/fix/kept-open-for-writing`, `/music/fix/editor-restores-time` (a change with its modification time put back is found by the change time), `/music/fix/third-hard-link`, `/music/fix/failed-flush`, `/music/fix/song-replaced-before-record`, `/music/fix/no-exchange`, `/music/fix/attributes-not-kept`, `/music/fix/selinux-label` (where the test machine has SELinux), `/music/fix/keep-date` (if question 18 adds it) and `/check/database/fix-temp-names`.
- [ ] 8.8 An album as the unit and its put-back; the room and its share, noted again at each Go on, with the new files that put-backs and undos keep counted in it; a run that never waits inside its job; Keep replaced files checked at each album; `original_until`, the three holds and the release pass `music.tags_release`, which finds the song through its `library_file`, proves both files after a reboot and runs whatever `music.fix_tags` says, as the recoveries do; the errors by kind and the disk left out after an error of the writer; the pace, Stop and Go on; the progress page; the notices `music.fix_run`, `music.fix_paused` and `music.fix_album`, each with its rows in `tests/test-web-attention-reason.c`. Tests `/music/fix/put-back-on-error`, `/music/fix/part-written`, `/music/fix/hours-finish-album`, `/music/fix/album-too-long-for-window`, `/music/fix/stop-finishes-album`, `/music/fix/switch-off-finishes-album`, `/music/fix/room-share-wait`, `/music/fix/room-wait-ends-job`, `/music/fix/lease-wait-ends-job`, `/music/fix/room-noted-at-go-on`, `/music/fix/room-paused-for-import`, `/music/fix/never-fits`, `/music/fix/retention-each-album`, `/music/fix/original-until`, `/music/fix/first-album-held` (its originals kept past their period until its answer), `/music/fix/part-written-held` (an album left part written keeps its originals until a person chooses), `/music/fix/repairs-while-off`, `/music/fix/release-pass`, `/music/fix/release-pass-temp-left`, `/music/fix/release-pass-names-changed`, `/music/fix/release-pass-after-reboot`, `/music/fix/release-pass-after-rename`, `/music/fix/release-pass-module-off`, `/music/fix/disk-error-skips-disk`, `/music/fix/writer-error-stops-run`, `/music/fix/disk-checked`, `/music/fix/stop-and-go-on`, `/music/fix/notice-once`, `/music/fix/notice-paused`, `/music/fix/notice-part-written` and `/web/music/tag-run-progress`.
- [ ] 8.9 Undo: byte for byte with leases on both files through `axis_volume_write_exchange_recycled()`, exchanged back when the song was opened during it; an album's undo all or nothing, and the files that can be; by the values as a new plan, with a field changed since kept by default; of an album and of a run, with its cost; the originals held while an undo works, from its confirmation, which holds again in its transaction those released and not yet removed; its look by inode and size, the times advisory; the order of undos; the undo's data and the album's removal; Fix tags' recovery of its own recycle rows, which takes both leases again and proves both files. Tests `/music/fix/undo-bytes`, `/music/fix/crash-undo-before-exchange`, `/music/fix/crash-undo-after-exchange`, `/music/fix/crash-undo-writer-waiting`, `/music/fix/undo-ahead-exchange-lost`, `/music/fix/undo-opened-during`, `/music/fix/undo-times-only`, `/music/fix/undo-takes-back-release` (originals released a minute before the confirmation and not yet removed are held again; when one was removed meanwhile, nothing is undone and the confirmation is shown again with the counts as they are), `/music/fix/undo-all-or-nothing`, `/music/fix/undo-files-that-can`, `/music/fix/undo-values`, `/music/fix/undo-values-later-edit`, `/music/fix/undo-changed-file`, `/music/fix/undo-run`, `/music/fix/undo-holds-originals`, `/music/fix/undo-later-run-first` and `/music/fix/album-removed`.
- [ ] 8.10 Old tags and versions, as the owner answers questions 15 to 17. Tests `/music/fix/old-tags-stay`, `/music/fix/no-version-converted`, `/music/fix/no-tag-gets-23` and `/music/fix/id3v22-left`.
- [ ] 8.11 The guide page "Fix your music's tags", linked from the docs index and the shared pages that list modules. Known limits: those of section 13.

Names and folders (the fourth pull request; a full review). Needs question 21's answer:

- [ ] 8.12 Migration `music_moves`: `music_move_plan` and `music_move_file`. R7 in recognition's code; V6 in the volume layer (`axis_volume_write_move_folder()`, and renames by `RENAME_NOREPLACE` only). The rename plan, its job and its pages, with the naming already there, only on the scope's filesystems; the journal written before the first move, with its folder rows, each file row naming its folder's and its identity (inode, size and modification time), and the folders the run makes; the two passes and the scan lock, tried once at the album's start; the folder, checked at every depth for another album's songs and for a `music_disk_unit`, lyrics files, emptied folders and the record; the put-back in reverse, a lookalike in case or Unicode form counting as taken, the folders the run made removed when empty, and its partial failure, whose moves are journalled, with its notice and the hourly try, which runs whatever `music.fix_tags` says; the crash table, each file row read in its folder where the folder's row says it now is; undo of a rename; the database check's accounting of the renames' temporary names, its offer to move a file back to the path the index records, and `openspec/project.md`'s sentence amended for them. Tests `/music/rename/plan`, `/music/rename/naming-already-there`, `/music/rename/taken`, `/music/rename/case-only` (on a test volume that folds case, `axis_volume_write_test_fold_case()`), `/music/rename/swapped-numbers`, `/music/rename/no-noreplace-left`, `/music/rename/filesystem-left`, `/music/rename/scan-lock`, `/music/rename/folder-with-other-songs`, `/music/rename/folder-unit-below`, `/music/rename/swapped-folders-left`, `/music/rename/sidecars`, `/music/rename/empty-folder`, `/music/rename/error-puts-back`, `/music/rename/put-back-swapped`, `/music/rename/put-back-cycle`, `/music/rename/put-back-name-taken`, `/music/rename/put-back-lookalike`, `/music/rename/made-folders-removed`, `/music/rename/stuck-temp-retried`, `/music/rename/stuck-temp-retried-while-off`, `/music/rename/between-disks-left`, `/music/rename/undo`, `/music/rename/unit-path-moved` (R7), `/music/rename/rows-kept`, `/music/rename/crash-journal`, `/music/rename/crash-first-pass`, `/music/rename/crash-second-pass`, `/music/rename/crash-moving-folder`, `/music/rename/crash-before-record`, `/music/rename/crash-after-folder-move`, `/music/rename/crash-ahead-move-lost`, `/music/rename/crash-putting-back`, `/music/rename/crash-partial-phase`, `/music/rename/crash-file-lost`, `/music/rename/inode-reused`, `/check/database/move-temp-names`, `/check/database/move-temp-back`, `/storage/write/move-folder` and `/storage/write/rename-noreplace-only`.
- [ ] 8.13 The order of a retag and a rename, and the media servers told once for each folder after each step. Tests `/music/rename/rescan-order`, `/music/rename/waits-for-tags`, `/music/fix/waits-for-rename` and `/music/rename/navidrome-told`.
- [ ] 8.14 The guide page gains "Rename albums to the naming choice", with what breaks (playlists by path, cue sheets).

Replacing an album's files (the fifth pull request; a full review):

- [ ] 8.15 "Replace this album's files with these" on the import's page of a grab by hand for an album that has every song (`design.md` section 13): the decision of the download as a whole album, the confirmation, and the import's upgrade path for each song. Tests `/web/music/replace-files`, `/music/replace/not-offered`, `/music/replace/never-automatic` and `/music/replace/rows-kept`.

Reviews and measurements:

- [ ] 8.16 The review of the code of the second to fifth pull requests by someone who did not write it, with what section 13's table of pull requests lists. Before the third is merged: A61, A67 and A68 (the counts, read only, on the owner's installation, by the second pull request's comparison), A62 and A72 (exchanges and leases on ext4, XFS and Btrfs, where the test machine has them), A63, A65 and A66 (an album split in Navidrome, old tags in players, and the modification time, on made-up albums in `make check-navidrome`). Before the fourth: A64 and A74 (a rename seen by Navidrome; the journal's put-back on each filesystem the tests have).

## 9. Stage 7: converting at import (hard)

In three pull requests: the design, audio conversion of an album in the conversion layer, then the profiles and the import.

- [x] 9.1 The known limit first: why the music Space saver converted no files in a large generated library (`openspec/project.md`, "Estimates and profiles"), found on made-up music and fixed or written down. Found on 2026-12-25 by running `/library/scale/queries` at 200,000 rows, and written down in `design.md` section 14: the made-up probes of `tests/axis-test-browser.c:44` carry `probe_version` 1, older than `AXIS_PROBE_VERSION` 2 (`src/probe/axis-probe-model.h:55`), so `index_reason()` (`src/transcode/axis-estimate-eligibility.c:278`) skips every one as `probe_stale`, for video too. With the version set (a change not kept), 3883 music files and 95843 video files count. At the default size, the album rule with the generator's faults by file would still leave about one album. The fix of the test's data is task 9.10.
- [ ] 9.2 The stage's design written in full from `design.md` section 14, with its spec deltas (`music`, `conversion-execution`), and reviewed by someone who did not write it before any code: the audio plan, an album as one job of several steps, the checks of each result, what a crash at each step leaves, and where the lossless files go. Written on 2026-12-25 (branch `music-7-design`), with the owner's decisions of 2026-12-25 and 2026-12-26. Reviewed on 2026-12-26: needs rework, 15 findings. Reworked on 2026-12-26, with every figure measured again in both ffmpeg versions (A47 to A60; "Independent review" maps each finding to its answer). The review of the rework is to come, and the owner's questions 13 and 14 are open.
- [ ] 9.3 The conversion layer (the stage's second pull request), from section 14:
  - The two plan forms, FLAC and M4A, with the video plan's head, `-protocol_whitelist fd`, one demuxer in `-format_whitelist` and the same forced by `-f`, and for an M4A `-ignore_editlist 1 -flags2 +skip_manual` and the trim. Tests `/conversion/audio/plan-flac`, `/conversion/audio/plan-m4a`, `/conversion/audio/plan-rate-lowered` (480001 samples at 96 kHz give 240001) and `/conversion/audio/plan-forced-format` (an M4A or a playlist given as FLAC opens nothing).
  - The grammar `axis_convert_audio_args_valid()` beside the video grammar: exactly the two forms; 512 bytes an argument; 160 arguments and 4096 bytes a song; UTF-8 values without control characters for `-metadata` only. Tests `/conversion/audio/grammar` (each way out of form refused, the whitelists and the forced format required, `flac` with the M4A options refused) and `/conversion/audio/grammar-tag-value` (a value with a line break, or too long, refuses the unit); the fuzz target `fuzz-audio-args`.
  - The gapless facts by ffprobe under the probe profile with the plan's input form: runs A and B for an M4A; `iTunSMPB` read strictly; the ALAC rule; P from 1024 to 4096 for AAC-LC; the bound by the matched track's length and the decision's grace. Tests `/conversion/audio/gapless-flac`, `/conversion/audio/gapless-alac`, `/conversion/audio/gapless-alac-edit-list`, `/conversion/audio/gapless-aac-matrix` (the ten files of section 14's table, made by the test from generated sound, each to its rule's outcome), `/conversion/audio/gapless-records-disagree`, `/conversion/audio/gapless-itunsmpb-parse` (hostile layouts), `/conversion/audio/gapless-priming-bounds` and `/conversion/audio/gapless-musicbrainz-bound` (a record that halves a song of 4 minutes; a track with no length).
  - The measurements M1 to M3 in `src/transcode/axis-audio-measure.c`, the same on the daemon and on a worker, as fixed commands that the description does not carry, with their reader of 64-bit floats and its bound of N + 8192 frames. Tests `/conversion/audio/measure-raw-count`, `/conversion/audio/measure-sums` (the sums of a made-up stream against sums the test computes) and `/conversion/audio/measure-bounded`.
  - The kind `convert.audio` with the protocol changes of section 14: its description and result, their bounds (200 songs, 960 KiB a description, 1 KiB a song's result), the heartbeat's songs done, and the header comment of `src/api/axis-worker-proto.h:87-93` corrected to "claim". Tests `/worker/audio/kind-not-claimed`, `/worker/audio/description-bounds`, `/worker/audio/result-bounds` and `/worker/proto/convert-audio-roundtrip`.
  - The worker: it claims the kind only when its ffmpeg lists `libmp3lame`; `encode_once()` takes each song's size limit and time limits (120 s plus twice the length to encode, 60 s plus the length to measure) and the attempt's deadline from the description; its fence removes every output of the job. Tests `/worker/audio/size-limit`, `/worker/audio/song-time-limit`, `/worker/audio/deadline`, `/worker/audio/lease-lost` (six outputs removed) and `/worker/audio/name-exists`.
  - The work area's names `audio-<unit>-<attempt>-<k>.tmp` in `axis_volume_write_work_name_valid()` and `convert.tidy`; test `/conversion/audio/work-names`.
- [ ] 9.4 The checks A1 to A13 of section 14 (`AXIS_AUDIO_CHECKS_VERSION` 1), measured on the worker or this server as `convert.checks_where` says and decided by the daemon, each with its test on sound that the test generates. A test asserts a check's outcome, never a figure of one ffmpeg version:
  - A1 `/conversion/audio/check-file-asked`, A2 `/conversion/audio/check-source-unchanged`, A3 `/conversion/audio/check-streams`, A4 `/conversion/audio/check-container`, A5 `/conversion/audio/check-decodes-whole`;
  - A6 `/conversion/audio/check-length`: every class of remainder (0, 1 to 46, 47 to 1151) at 32, 44.1 and 48 kHz and after resampling, E(N') and N' accepted, a result with no LAME frame refused;
  - A7 `/conversion/audio/check-tags` (against the source's tags and the album's rows; a wrong TRCK refused) and `/music/convert/tags-golden` (one made-up song against a list of frames written by hand);
  - A8 `/conversion/audio/check-cover`;
  - A9a `/conversion/audio/check-aligned` (a shift of one sample either way), A9b `/conversion/audio/check-matches` (another song, a swap of a wide song, a silent result), A9c `/conversion/audio/check-level` (1.5 dB either way; a silent channel), A9d `/conversion/audio/check-stereo` (dual mono and a swap with the side 15 and 25 dB below the mid), and `/conversion/audio/check-sound-good` (good encodes of tones, white and pink noise, a click, a song of 0.5 seconds and a quiet passage pass all four);
  - A10 `/conversion/audio/check-gapless-frame`, A11 `/conversion/audio/check-album`, A12 `/music/convert/check-still-wanted`;
  - A13 `/conversion/audio/check-records` (a short `iTunSMPB`, a priming too large, a FLAC that decodes short refused; the true records pass);
  - and the tags and the cover carried by ffmpeg, with the drop list, the rename table and Axis's fields of stage 1c in the same encode.
- [ ] 9.5 The profile's rules: **Kept as** MP3 V0 for FLAC and ALAC, **Convert M4A to MP3** with its confirmation, **Also keep the lossless files** with its folder (refused when it is, contains or lies inside another library folder, a download client's folder or an import folder; skipped by recognition), and copying a profile; no built-in profile converts as shipped. Migration `music_convert`. Tests `/music/convert/profile-rules`, `/music/convert/m4a-rule-confirm`, `/music/convert/lossless-folder-refused`, `/music/convert/lossless-folder-not-recognized` and `/music/convert/builtins-unchanged`.
- [ ] 9.6 The import converts before it files (the stage's third pull request):
  - `convert_go()`, `axis_import_convert_rows_load()` and `axis_import_convert_advance()` beside the DVD title's, with the unit's states of section 14; an album of mixed formats converted whole or not at all. Tests `/music/convert/mixed-depths` and `/music/convert/he-aac-among-lc`.
  - The unclaimed clock `unclaimed_since`, the wait for room of at most 24 hours, and the attempt's deadline. Tests `/music/convert/unclaimed-clock`, `/music/convert/unclaimed-after-worker-went`, `/music/convert/room-wait` and `/music/convert/attempt-deadline`.
  - A change of the profile during a conversion: the settings recorded at the plan, compared under `FOR SHARE` in the transaction that marks the unit `placing`, the album decided again on a change, and the album's page lines. Tests `/music/convert/profile-changed-before-placing`, `/music/convert/m4a-rule-off-before-placing` and `/music/convert/profile-changed-after-first-song`.
  - Placing: each converted song's own `import_file` row as a copy with `import_file.convert_song`, copied from its checked output by `axis_volume_write_copy_temp()`, on one disk or two. Tests `/music/convert/place-one-disk` and `/music/convert/place-two-disks`.
  - The branch of `recover()`: for a row with `convert_song`, `download_holds()` and the removal of a left temporary name look at the output (`output_holds()`), never at the download, and nothing is moved into the download. Its tests, one for each row of section 14's crash table: `/music/convert/crash-after-decide`, `/music/convert/crash-during-plan`, `/music/convert/crash-after-queue`, `/worker/audio/lease-lost` (9.3), `/music/convert/worker-lost-between-songs`, `/music/convert/report-lost-lease`, `/music/convert/crash-during-check`, `/music/convert/profile-changed-before-placing` (above), `/music/convert/crash-placing-flac-there`, `/music/convert/crash-placing-flac-gone`, `/music/convert/crash-placing-output-gone`, `/music/convert/crash-keeping-lossless` and `/music/convert/crash-before-finish`; and `/music/convert/output-changed-after-check` and `/music/convert/output-changed-during-placing`.
  - When pull request 202 is merged first, the branch sits beside its handling of written songs, and their tests run together.
  - On any failure before the first song is published, the whole album is filed as it came with a plain reason, never half converted (`/music/convert/failed-filed-as-came`); the notice when no worker can convert (`/music/convert/no-worker-notice`).
  - Only if the owner answers yes to question 13: a converted album's sources recycled for `import.recycle_retention` before the download's removal. Tests `/music/convert/sources-recycled` and `/music/convert/crash-recycling-sources`.
- [ ] 9.7 The guide page "Convert downloads to MP3", with the cost of AAC to MP3 in the words of section 14, linked from the docs index and from the shared pages that list modules. Known limits: those of section 14, the tail of up to 46 samples among them.
- [ ] 9.8 The scenarios' tests not named in 9.3 to 9.6: `/conversion/audio/album-as-unit`, `/music/convert/at-import`, `/music/convert/m4a-rule`, `/music/convert/cover-front`, `/music/convert/lossless-kept-apart`, `/music/convert/aac-never-kept`, `/music/convert/library-untouched` and `/music/convert/only-missing-songs`. None asserts a figure that depends on the ffmpeg version, and every test makes its sound with lavfi.
- [ ] 9.9 The review of the code by someone who did not write it, with an album half converted and a worker lost at each step of section 14's table, and a download's file removed at each step of the placing.
- [ ] 9.10 The scale test's made-up music (task 9.1): the probes at `AXIS_PROBE_VERSION`, the music root's faults placed by album folder, and a count above zero required of both Space saver profiles.
- [ ] 9.11 Before the stage's second pull request is merged: the thresholds of checks A9a to A9d and of A13 measured on real music and on M4A files from iTunes and other encoders (A53, A54), with leave from the owner for the files used and nothing of them committed. Each threshold that holds is written into section 14 as measured; one that does not moves, with the margins written down; a check whose threshold cannot be set is dropped, and section 14 says what it no longer catches.

## 10. Stage 8: Soulseek through slskd (hard, outline)

- [ ] 10.1 The revision that details the stage: read the slskd that the owner runs, with the owner's leave (its version, its key roles and its downloads folder); assumptions A27 to A29 and A39 checked; its tasks, tests and spec deltas (`music`, `downloaders`) written from `design.md` section 15.
- [ ] 10.2 The client kind `slskd` and its form with where to get its key; the source of the module's own; the protocol `soulseek` in `music.protocol`; the checks of files from strangers; its fuzz target `fuzz-download-slskd`.
- [ ] 10.3 The guide page "Get music from Soulseek", with sharing and slskd's own configuration.
- [ ] 10.4 The review of stage 8 by someone who did not write it.

## 11. Stage 9: single songs and missing songs (hard, outline)

- [ ] 11.1 The revision that details the stage from `design.md` section 16 (question 6), with its tasks, tests and spec delta.
- [ ] 11.2 A song wanted on its own (`music_song`), its album chosen by rank, filed into its album's folder; missing songs looked for one by one in the order of sources.
- [ ] 11.3 The guide page "Get single songs and missing songs".
- [ ] 11.4 The review of stage 9 by someone who did not write it.

## 12. Stage 10: YouTube for single songs (hard, outline)

- [ ] 12.1 The revision that details the stage from `design.md` section 17 (question 4), with its tasks, tests and spec deltas (`music`, `youtube`); assumptions A30 to A32 checked.
- [ ] 12.2 The search written by Axis from MusicBrainz's words only, the score and its limits, the audio-only fetch kept as served and labelled.
- [ ] 12.3 The guide page gains YouTube, with its risks and a link to YouTube's terms.
- [ ] 12.4 The review of stage 10 by someone who did not write it.

## 13. Stage 11: saving space in the library (simple, outline)

- [ ] 13.1 The revision that details the stage from `design.md` section 18, with its tasks, tests and spec deltas (`conversion-runs`, `music`).
- [ ] 13.2 Conversion runs of albums in a Music folder on the machinery of stage 7, the originals retired only after every check of the album passes.
- [ ] 13.3 `docs/08-see-what-converting-would-save.md` and `docs/10-convert-a-whole-library.md` gain music.
- [ ] 13.4 The review of stage 11 by someone who did not write it.

## 14. Stage 12: requests for music (simple, outline)

- [ ] 14.1 The revision that details the stage from `design.md` section 19, with its tasks, tests and spec deltas (`requests`, `portal`).
- [ ] 14.2 Requests in Axis's own pages; then the portal's Music tab and the portal API, in a second pull request.
- [ ] 14.3 `docs/20-let-other-people-ask-for-titles.md` gains music.
- [ ] 14.4 The review of each of its two pull requests by someone who did not write it.

## 15. Stage 13: listening outside the house (hard, outline)

- [ ] 15.1 The stage's design from `design.md` section 20, reviewed by someone who did not write it before any code.
- [ ] 15.2 "May listen to music"; a part of the portal API for a byte range of one file; the portal's player.
- [ ] 15.3 The guide page "Listen to music outside the house".
- [ ] 15.4 The review of the code by someone who did not write it.

## 16. Stage 14: the Subsonic API served by Axis (hard, outline)

- [ ] 16.1 The stage's design from `design.md` section 21, settling S1 to S6 with the owner, reviewed by someone who did not write it before any code; A33 and A34 checked.
- [ ] 16.2 API keys for each app on a person's account page (`music_api_key`); the first calls; originals only; its request parser fuzzed.
- [ ] 16.3 The guide page "Connect a phone app to Axis", with the apps tried.
- [ ] 16.4 The review of the code by someone who did not write it.

## 17. The adversarial check of the whole module (hard, before the release that carries Music, and again after stages 8 and 13)

Done by someone who wrote none of the code under attack, as Books' section 12 was. What is attacked:

- [ ] 17.1 A hostile audio file in every format a profile can take: a file made to crash, hang or exhaust the probe or the tag helper, tags made to break a path, to be refused by the database or to pass as another album, and a file whose stream contradicts its name.
- [ ] 17.2 A hostile answer of MusicBrainz, the Cover Art Archive, an indexer, a download client and (from stage 8) slskd: names made to become a path outside the library folder or the name of another album's file, text made to be read as markup in a page or a notice, an answer without end, and a redirect into the local network.
- [ ] 17.3 A person's files: every sequence that could replace, delete, move or orphan a file in a library or a download, with two imports of one album at once, the daemon stopped at each step between the check and the record of a file, a disk that fills, a library folder that goes away and comes back, and names that differ only by case or by Unicode form.
- [ ] 17.4 The pages and forms of the module: each state-changing form without its token, from an account that is not an administrator, with the id of a film, a series or a book where an album's is expected, and the module switched off between the page and the form.
