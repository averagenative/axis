# Design: a Music module

## Context

What exists today, read from the code at `3cfa789` (1.1.0) and from the survey made for this change on 2026-12-24:

- **A module is a row of a static table.** `AxisModuleInfo` (`src/core/axis-module.h`) holds the id, the name, start and stop hooks, job handlers and schedules, routes, navigation entries, settings, flags (`AXIS_MODULE_DISABLED_BY_DEFAULT`) and the modules it depends on. `src/axisd/main.c` registers the shared layers, then movies, TV, Books and the rest. Books is the model for a fourth owner of the shared layers: its acquire, import and identification owners, its own tables, its own provider and its own reader of release names.
- **Axis already knows more about music than its roadmap says.** The survey found, and this design relies on:

| Part | Where | State |
|---|---|---|
| Library folders of the type Music | `AXIS_MEDIA_MUSIC` in `src/storage/axis-storage.h` | Built; scanned like any folder. |
| Audio file kinds | `src/library/axis-library-kind.c`: aac, aiff, alac, ape, dsf, dff, flac, m4a, mka, mp3, oga, ogg, opus, wav, wma, wv and more | Built. |
| Tags read by the probe | `src/probe/axis-probe-map.c`: the title, the artist, the album and the album artist, read without regard to case, container tags first; only whether track and disc numbers, `musicbrainz*` tags, ReplayGain or R128 tags and embedded art are present | Built. The values of numbers and identifiers are not kept. |
| An album's key | `album_key()` in `src/probe/axis-probe-job.c`: a hash of the library folder, the folder and the album tag | Built. |
| Audio facts | `AxisMediaInfo` in `src/probe/axis-probe-model.h`: codec, sample rate, bit depth, channels, lossless, bitrate | Built. |
| Album duplicates | `src/library/axis-analysis-refresh.c`; an album is a folder two levels inside a Music folder (`src/web/axis-web-analysis-pages.c`) | Built. |
| Music conversion profiles | `src/transcode/axis-profile-builtin.c`: Keep lossless (FLAC), Space saver (Opus 128 kbit/s, lossless sources only), Maximum compatibility (MP3, LAME V0) | The profiles exist. Audio conversion is not built (`openspec/project.md`, "Conversion"), and a known limit says that the music Space saver converted no files in a generated library. |
| Indexer categories | `src/indexer/def/axis-def.c`: 3000 Audio to 3060 Audio/Foreign | Named. Results in them are dropped from every search for a film or an episode, and a search for a book keeps only book categories. |
| A reader of names beside the film reader | `src/release/axis-release-book.c` | The shape to copy. |
| Metadata kinds | `AxisMetaKind` in `src/meta/axis-meta-model.h`: film, series, book; its comment says "Music adds its own later" | Waiting. |
| A provider's budget | `src/meta/axis-meta-limit.h`: a token bucket for each provider, a pause on 429 or on a 503 with Retry-After, a back-off after repeated failures | Built. |
| A contact in the User-Agent | `axis_meta_contact_valid()` and `axis_meta_contact_agent()` (`src/meta/axis-meta-provider.h`): 3 to 100 characters with an @, written as `Axis/<version> (<contact>)` | Built for Open Library. |
| Images behind an archive's redirects | `AxisMetaProviderInfo.image_hosts` and `AxisHttpConfig.redirect_hosts` (`src/core/axis-http.h`): a GET that carries no secret may follow at most `AXIS_HTTP_MAX_IMAGE_REDIRECTS` (2) redirects off its origin, each to HTTPS on a listed host; Open Library lists `archive.org` and its subdomains | Built for Open Library's covers. The Cover Art Archive needs the same, so it is reuse, not new code. |
| A module's own sources | `AxisAcquireOwnSources` in `src/acquire/axis-acquire.h`: sources beside the indexers, which may answer later, as IRC does | Built for Books. |
| yt-dlp | `src/youtube/`, in the helpers' sandbox; streams kept as served; playlists and channels refused (`openspec/specs/youtube/spec.md`) | Built for videos. |
| The import with owner hooks | `src/import/axis-import.h`, with a third kind of run for books (`axis-import-book.c`); the import folder in the shared layer (`axis-import-folder.c`, `axis-import-watch.c`) | Built. |
| Playing a file | `GET /library/file/:id/play` in `src/web/axis-web-preview.c`: an indexed video or audio file with byte ranges, for administrators, with an `<audio>` element for sound | Built. |
| Telling a media server | `src/compat/axis-compat-notify.h`: after an import, the one folder that changed is sent to each Plex and Jellyfin, merged and retried | Built for Plex and Jellyfin. |

So a Music module needs: the metadata kind `album` with its tables, a MusicBrainz provider, a reader of music names, format profiles, an import of many files, a tag writer, and in later stages new sources. The rest is reuse.

## Goals and non-goals

Goals:

- A person adds an album, or an artist's albums, and Axis finds the album, downloads it once, checks it, tags it and files it by the naming the person chose, without a second application.
- An album's state and every choice Axis makes for it are explained on its page, as a film's and a book's are.
- The music already in a library is recognized and added to Axis, so that it is not downloaded again, without a write to its files.
- A person who has single songs, or albums that lack a few songs, keeps them as they are, and chooses for each album whether Axis gets what it lacks.
- A library kept as MP3 is a first-class case: a lossless release fetched and converted at import is as plain as a release kept as it came (MP3 V0, section 14; Opus and FLAC at 16 bits are deferred).
- Shared code learns what an album is where it must, and the movies', series' and books' behaviour and tests stay as they are.
- Lidarr and Soularr can be retired (owner, 2026-12-24).

Non-goals: playlists and their sync; radio, "similar artists" and recommendations; monitoring flags and Lidarr's settings; upgrades; Lidarr's metadata server; AcoustID in this change; splitting an image with a cue sheet; converting from lossy to lossy by default; running slskd or its VPN; audiobooks; a media server of Axis's own beyond the player of stage 2, the portal's section of stage 13 and the API of stage 14.

## The owner's decisions

The proposal lists them with their dates. Where each is in this design:

| Date | Decision | Where |
|---|---|---|
| 2026-11-17 | Albums first, and single songs | Sections 1, 6 and 16 |
| 2026-11-17 | No playlist sync in this module | Non-goals |
| 2026-11-17 | MusicBrainz and the Cover Art Archive | Section 2 |
| 2026-11-17 | Format profiles: MP3 for players and FLAC both matter | Section 4 |
| 2026-11-17 | Sources in an order a person sets: Usenet, torrents, Soulseek through slskd, then YouTube | Sections 5, 15 and 17 |
| 2026-11-17 | Axis may rename, retag and move a music library | Sections 8 and 13 |
| 2026-12-24 | The collection on disk is recognized and added as entries; nothing is imported from Lidarr; no monitoring | Sections 1 and 11 |
| 2026-12-24 | Lidarr and Soularr can be retired | "Stages" |
| 2026-12-24 | A player in Axis's pages; later, listening through the portal | Sections 9 and 20 |
| 2026-12-24 | Phone apps: Navidrome first, then the Subsonic API served by Axis | Sections 10 and 21 |
| 2026-12-24 | The slskd the owner already runs is a source | Section 15 |
| 2026-12-24 | Retagging is off until a person switches it on; Axis tags what it downloads; Fix tags with a preview | Sections 8 and 13 |
| 2026-12-24 | Saving space through the existing conversion profiles, runs and workers | Sections 14 and 18 |
| 2026-12-24 | Following an artist, in the shape of following an author | Section 12 |
| 2026-12-24 | "Get the missing songs" for each album; partial albums are a quiet state | Sections 1, 6 and 16 |
| 2026-12-24 | A single song is filed in its album's folder | Section 16 |
| 2026-12-24 | 24-bit after 16-bit; profiles that convert a lossless release at import are first-class; that part of audio conversion comes before Soulseek | Sections 4 and 14 |
| 2026-12-24 | Built-in naming choices, picked at setup; no rename of a library without a plan | Section 7 |
| 2026-12-25 | MP3 V0 and MP3 320 preferred, so that nothing needs converting; a higher format only when that is all there is: the built-in profile "MP3 first", which new albums take | Section 4 |
| 2026-12-25 | "MP3 first" waits 1 day, not 7; an album that needs attention has one notice on Needs attention, "as long as it's not too noisy", and a grab is none; a MusicBrainz id that an indexer states is not wanted now | Sections 4, 5 and 23, "Decisions for the owner" |
| 2026-12-25 | Questions 1, 2, 7 and 8 answered with their defaults: the earliest official release is the reference, an artist's list ticks studio albums and EPs, tags are written by the sandboxed TagLib helper, as ID3v2.3 for MP3 (the writer replaced on the same day, below) | Sections 2, 3 and 8, "Decisions for the owner" |
| 2026-12-26 | Converting at import: MP3 V0 is the one target; a download in M4A is re-encoded to MP3 by the profile's rule "Convert M4A to MP3", which the owner's installation has on; a conversion runs only on a worker, sandboxed, an album is one job, and on any failure the whole album is filed as it came; nothing already in a library is converted by this stage. With the decision of 2026-12-25 that tags are written with ffmpeg, never TagLib, in pure C, as ID3v2.3 for MP3 | Sections 4 and 14, "Decisions for the owner" |

## Decisions

Each decision has its reason. The alternatives weighed are in the sections below.

| # | Decision | Reason |
|---|---|---|
| 1 | A module of its own, `src/modules/music/`, with its own tables, registered after Books, off by default. | The module rule of `openspec/project.md`: what is specific to a media type is in its module, and the core knows nothing of it. |
| 2 | The unit a person adds and Axis searches for is the album, a MusicBrainz release group. Its releases are evidence for matching, never followed or monitored. | A release group is one logical album; a release is one edition of it, "something you can buy". A person wants the album and rarely cares which edition. Lidarr's model is the same. |
| 3 | An album is a title of a new kind, `album`, in the metadata layer's store. Artists, releases, media, tracks and recordings are tables of the metadata layer, `meta_music_*`. What a person manages is in the module's own tables. | The store, its refresh within limits, its artwork, the header's search and the requests all work by title, as for books. The kind names what one title is, as `book` does. |
| 4 | MusicBrainz is the only provider, asked directly at one request a second, with a User-Agent that names Axis and a contact. The Cover Art Archive gives covers. | Owner, 2026-11-17. No server of a project between Axis and MusicBrainz, so no single point that can end the module, as Readarr's proxy ended Readarr. |
| 5 | An album's reference release, which pages and the wanted list show, is the earliest official release, then the one with the fewest tracks, then Digital Media before CD, then the region's country. At import any official release of the group may match, and the matched release is recorded. A person may choose a release; then only that one matches. | A deluxe or a regional edition must not be refused, and the standard edition is what a person means by "the album". Question 1. |
| 6 | There is no monitoring. An album is wanted while its switch "Get the missing songs" is on and it lacks songs. An album a person adds whole starts with it on; an album recognized on disk starts with it off. New albums come only through a follow that a person chose for an artist. | Owner, 2026-12-24 (decisions 1, 8 and 9). One switch for each album says in plain words what Axis will do. |
| 7 | "Partly in library" is a quiet state: an album with some of its songs, whose switch is off, needs nothing and makes no notice. | Owner, 2026-12-24 (decision 9). Single songs without their album are a normal part of a collection. |
| 8 | A format profile of the module's own: formats in order, each accepted or not, what each accepted format is kept as (as fetched, or converted at import from stage 7), a check of size for each minute, and a wait before a lower format is taken. No upgrades and no cutoff. | Axis never replaces a file by itself, so a cutoff would decide nothing; the wait gives a better format a chance before a lower one is taken for good. Owner, 2026-12-24 (decision 11). |
| 9 | A release name is read by a new reader for music names in `src/release/`, beside the film reader and the book reader, with its own fuzz target. | Music names are "Artist-Album-WEB-2019-GRP" and "Artist - Album (Year) [FLAC]". The film reader's words would misread them. |
| 10 | The import of an album is a run of many files to the tracks of one release, decided by an assignment of files to tracks and a weighted distance, with Lidarr's weights and limits (0.20 for the album, 0.40 for the worst track). A download that completes the album and fits closely is taken; one that brings only part of what the album lacks, or fits only nearly, is held with one question; one of another album is refused. | Lidarr solved this matching, and its numbers have years of use behind them. The hold is the narrow one the project agreed: only without a clean candidate, never blocking, one notice for each album. |
| 11 | A download for an album that already has some songs files only the songs it lacks. The others stay with the download and are never a second copy. | One copy of an album is the norm, and Axis never replaces a file by itself. |
| 12 | Axis reads tags through the probe that exists (ffprobe in the sandbox), with its map extended to keep values. It writes tags only in a helper of its own, `axis-music-tag`, in the helpers' sandbox, on a copy, which is checked and then renamed into place. | A writer of tags parses hostile files. The decision that outside parsers run as subprocesses and never inside the daemon holds. |
| 13 | Axis tags every album and song it downloads, from MusicBrainz, at import. It changes no tag of a file already in a library until an administrator switches Fix tags on, and then only by a plan that a person reviews, file by file. | Owner, 2026-12-24 (decision 6). |
| 14 | Names and folders follow a naming choice that a person picks when they set Music up, from built-in choices, with a folder for each disc of an album of several discs. A file already in a library is renamed only by a plan that a person reviews (stage 6). | Owner, 2026-12-24 (decision 12). |
| 15 | The player is the file handler that exists, an `<audio>` element for each track, and htmx's `ended` trigger to load the next one. No script of Axis's own. | The project has no frontend JavaScript of its own, and the handler already serves byte ranges with the volume guard. |
| 16 | A single song is filed in its album's folder, as a song of that album, by the album's naming. Its album is an album Axis has that holds it first, then the studio album, an EP, a single, a soundtrack, then compilations and the rest, the earliest within each (section 16, question 15). Wanting a song never turns its album's switch on, and a whole album is downloaded for one song only when the person allows it for that song (question 16). | Owner, 2026-12-24 (decision 10). A song then has one place, and an album that gains its other songs later is already in its folder. |
| 17 | Shared SQL that names each module's tables (history retention, plugin triggers, the facts that notices read) gets a registry of each module's tables in stage 1c, instead of a fourth branch. | The Books design foresaw it: a third branch was the cheap road for books, and a registry is the cheaper one for music after books. |
| 18 | A page that asks for a key, an account or an address of an outside service says where to get it, and links there or writes out the steps. | The rule of the project since the Books change (its decision 14). |
| 19 | The order of sources is an ordered list for music, `music.protocol`, of up to four kinds: Usenet, torrent, Soulseek and YouTube, in that order by default. It is a tie-break between releases that the profile ranks equal, as it is for books. | Owner, 2026-11-17. |
| 20 | YouTube gives single songs only in this module, kept as served, and labelled with what the probe reads of the stream. | YouTube's audio is lossy, and an album on YouTube Music is believed to be a playlist, which the downloader refuses. Question 4. |
| 21 | Navidrome is a third kind of media server in `src/compat/`, told to rescan after Axis changes music; it gives no evidence of devices. | Owner, 2026-12-24 (decision 4). Telling a server is what Axis does for Plex and Jellyfin. |
| 22 | Audio conversion at import (stage 7) and in the library (stage 11) converts an album as a unit, carries tags and cover over and compares them, and never converts lossy to lossy without a person's switch. At import it converts to MP3 V0 only, on a worker only, and an album whose conversion fails in any song is filed as it came (section 14). | `openspec/project.md`, "Audio conversion", and the owner's decisions of 2026-12-24 (7 and 11). |

## Architecture

The module joins the shared layers as Books does, through the owners' hooks:

- **Pages** (`src/modules/music/axis-music-web*.c`) for a person.
- **The module** (`src/modules/music/axis-music*.c`): artists, albums, songs, the state, format profiles, the search owner, the import owner, the identification owner, and later follows, Fix tags and sources.
- **Metadata** (`src/meta/`): the kind `album` and the MusicBrainz provider, with the Cover Art Archive for images.
- **Indexers** (`src/indexer/`): the music search, `t=music`, in the 3000 categories.
- **Release names** (`src/release/axis-release-music.c`): the music name reader.
- **Downloads** (`src/download/`): SABnzbd, Deluge and qBittorrent as today; slskd from stage 8.
- **Import** (`src/import/`): many files to many tracks, checked, tagged by `axis-music-tag`, converted from stage 7, and placed through the volume write layer.
- **Media servers** (`src/compat/`): Plex and Jellyfin as today, Navidrome from stage 3.

An album from the metadata store is searched at the indexers. Each release name is read by the music reader and decided by the album's format profile. The best is sent to a download client once and followed until it arrives. The import then probes, matches, tags and files it. The module's files are split as Books' are: store, state, search, follow, import, identify, ask, list and web.

## Where shared code assumes a film, a series or a book

Books made many of these places ask an owner's hooks. Each row below is what remains for an album, with the stage that changes it. Every change keeps the other modules' behaviour and their tests. Every row was read against the code at the start of stage 1a (task 0.2, 2026-12-24), and the table was corrected where the code said otherwise; "read" names where.

| Layer | What assumes another type | What music needs | Stage |
|---|---|---|---|
| Metadata | `AxisMetaKind` is film, series or book (read). `meta_title.kind`, `meta_external_id.kind` and `meta_search.kind` are checked `IN ('film', 'series', 'book')` (read, `20261215195804_books_catalogue.sql`). A provider offers the parts of one of the three kinds. An identifier's value is at most 24 letters and digits, which a MusicBrainz id is not (read, `meta_external_id_value` and `meta_id_claim_form`). The answer to a title's look-up must name the id asked for (read, `run_title()` in `src/meta/axis-meta-fetch.c`), which a merged id does not. The plugin hook `metadata.title` calls every kind but a series or a book `movie` (read). | The kind `album`; a provider table part for music (an artist search, an artist, an artist's release groups, a release group's releases with media and tracks, a release, a recording search); the tables `meta_music_*`; the checks widened, a UUID taken for the scheme `musicbrainz`; a merged answer taken; `album` for the hook. Done in the first part of 1a. | 1a |
| Header search, title page | The kinds film, series and book, and their tabs (read, `kind_values` and the tabs in `src/web/axis-web-search.c`; the Books tab only while Books is on). | A Music tab of artists and albums; an album's own page in the module. | 1a |
| Acquire | The owner's reader and matcher of names, its `judge` and its stated identifiers exist since Books (read, `src/acquire/axis-acquire.h`, `src/acquire/axis-acquire-ids.c`). The preferred kind of source is an ordered list for books only (read, `AXIS_BOOKS_SETTING_PROTOCOL`, `books.protocol`). | The music reader and matcher; a MusicBrainz release group id or release id as a stated identifier where an indexer gives one; `music.protocol` with four kinds from stage 8. | 1b, 8 |
| Indexers | Each source has `movie_categories`, `tv_categories` and `book_categories` (read, `src/indexer/axis-indexer.h`); the capabilities reader knows `book-search` and neither `music-search` nor `audio-search` (read, `src/indexer/axis-indexer-newznab-parse.c`); a Prowlarr source counts its film and series ids only (read, `indexer_source_indexer_form`); the filter of results is the asking module's since Books. | A music query with artist and album; `music-search` and `audio-search` read from the capabilities; `music_categories` on each source; Prowlarr's `music` type; the filter keeps the 3000 categories for music, without 3020 (audio video) and 3030 (audiobooks). | 1b |
| Release names | `AxisRelease` and the book reader have no artist, album, codec class or source of audio. `AxisRelease` has a codec and a bit depth, but of a film's picture, and its audio flags are a film's sound track (read, `src/release/axis-release.h`): music reads its own. | A music name reader beside the others, sharing the title key's folding. | 1b |
| Quality | The ladder is of video qualities (read, `src/quality/axis-quality.h`); books have their own format profiles (read, `AxisBookProfile` in `src/modules/books/axis-books.h`). | A format profile of the module's own, decided by the owner's `judge`; the Quality page untouched. | 1b |
| Import | A run is a film's, a series' or a book's; a book's run takes one file. `import_file.kind` and `import_file.role` are checked to the kinds of the three (read, `20261216154032_books_import.sql`). Duplicates know films, episodes and books. | A fourth kind of run that takes many files of the kind audio, groups them and assigns them to tracks; the probe's facts for each; `music` in the kind and role checks; names by the naming choice; duplicates of an album by release group. | 1c |
| Probe | The map keeps only whether numbers and identifiers are present (read). | The values: track and disc numbers with their totals, the MusicBrainz identifiers, the ISRC and the dates. | 1c |
| Library | An album is a folder two levels inside a Music folder (read, Analysis). | The module's own idea of an album, by release group, for Duplicates and identification; Analysis's rule kept for Analysis. | 4 |
| Identification | Owners are keyed by `AxisMetaKind` and added with `axis_identify_add_owner()` (read, `src/identify/axis-identify.h`); folders and file kinds are per owner since Books. | A music owner of the kind `album`: Music folders, audio files grouped into albums, evidence from tags and identifiers. | 4 |
| History, plugins, notices | History's retention has a statement for each module's events and grabs (read: `book_events_sql` in `src/jobs/axis-history.c`). Plugin triggers and the facts of grabs and imports name the three modules' tables (read, `src/plugin/axis-plugin-catalogue.c`). | A registry of each module's tables, read by these places, so that music is a row and not a fourth branch (decision 17). | 1c |
| Media servers | Plex and Jellyfin only (read, `src/compat/`). | Navidrome, told to rescan. | 3 |
| Downloads | Usenet, torrent, YouTube and direct (read, `download_protocol` in the schema). The IRC source of books is the Books module's own and is no download protocol (read). | slskd as a client kind, its protocol `soulseek`. | 8 |
| YouTube | One video's address, never a search, never a playlist (read, `openspec/specs/youtube/spec.md`). | An audio-only fetch kept as served, and a search written by Axis from MusicBrainz words only. | 10 |
| Conversion | Video conversion only; the music profiles exist and are not run (read). | An album as a unit: converted, checked and placed together. | 7, 11 |
| Requests and the portal | Kinds movie, series and book (read, `request_kind` in `20261223111735_books_requests.sql`; the decision reads titles of the kinds film, series and book, `src/requests/axis-requests-decide.c`). | The kind `album`. | 12 |

The places that will cost the most, most first:

1. **The import of many files.** A run that groups files, assigns them to tracks, holds an album with a question, files only what an album lacks, and tags each file on a copy. It writes into libraries, so it is in the review of stage 1c.
2. **The tag writer.** A new helper and a library of another project in the image, a check that the audio is unchanged, and a rename into place.
3. **The metadata kind.** Four checks, the provider's parts, and a catalogue of six tables.
4. **Audio conversion of an album as a unit**, which the conversion layer does not do yet (stage 7).
5. **The registry of module tables** for history, plugins and notices.

## 1. The data model

The catalogue is the metadata layer's and holds what MusicBrainz said. The managed tables are the module's, prefixed `music_`, and hold what a person asked for and what Axis did. The model is Lidarr's (artist, album as release group, release, medium, track, track file), which is MusicBrainz's own, with three changes: no monitored flag anywhere, one switch for each album instead, and a recording table so that a single song and the same song on two releases are one thing.

### The catalogue, in the metadata layer

| Table | Holds | Notes |
|---|---|---|
| `meta_title` of the kind `album` | One release group: its title, its first release date and how precise it is (day, month or year), its cover as the poster, when it was fetched. Its MusicBrainz id is in `meta_external_id` under the scheme `musicbrainz`. | The unit a person adds. |
| `meta_music_group` | For each such title: the primary type (Album, EP, Single, Broadcast, Other), the secondary types (Compilation, Soundtrack, Spokenword, Interview, Audiobook, Audio drama, Live, Remix, DJ-mix, Mixtape/Street, Demo, Field recording), the disambiguation, the reference release, when its releases were fetched, and whether that list was whole. | A studio album is the primary type Album with no secondary type. |
| `meta_music_artist` | One artist: the MusicBrainz id, the name, the sort name, the disambiguation, the type (person, group, orchestra, choir, character, other), the country, when it was fetched, when its release groups were fetched, and whether that list was whole. | Two artists of one name are common, so the disambiguation is always shown. |
| `meta_music_credit` | An artist credit of a release group, a release, a track or a recording, in order: the artist, the name as credited, and the phrase that joins it to the next ("feat. ", " & "). | "Bo Sample & The Placeholders" is one credit of two artists. |
| `meta_music_release` | One release of a group: the MusicBrainz id, the group, the title, the status (official, promotion, bootleg, pseudo-release, withdrawn, expunged, cancelled), the date and its precision, the country, the barcode, the label and the catalogue number, the number of media and of tracks, whether every medium is audio, when it was fetched. | Evidence: matched at import and identification, never followed. |
| `meta_music_medium` | A medium of a release: its position, its format (CD, Digital Media, 12" Vinyl and the like), its name, its number of tracks. | A medium of the format DVD, Blu-ray or VHS makes the release not audio only. |
| `meta_music_track` | A track of a medium: the MusicBrainz id of the release track, its position, its number as printed ("A1" on a record), its title, its length in milliseconds, its recording, its credit. | The unit a file is matched to. |
| `meta_music_recording` | One recording: the MusicBrainz id, the title, the length in milliseconds (MusicBrainz gives the median of its tracks), its ISRCs, when it was fetched. | One song on several releases is one recording. A trap of the tag formats: Vorbis comments call the recording's id `MUSICBRAINZ_TRACKID` (section 8). |

"Track" also names a part of a TV episode's file in the code (an audio track, a subtitle track), so every name of the music catalogue says "music".

Various Artists is a special artist of MusicBrainz, known by a fixed id that the code holds as a constant. An album credited to it is a compilation, and its album artist is "Various Artists".

### What a person manages

| Table | Holds |
|---|---|
| `music_artist` | An artist that has albums in Axis: the artist, who added it and when, and the format profile and Music folder that new albums of it take by default. |
| `music_artist_folder` | The folder of an artist in a Music library folder, when Axis filed into it or found it (stage 4): the library folder and the folder's name. A new album of the artist goes into this folder. |
| `music_album` | An album in Axis: the title (unique), the format profile, the Music library folder, the switch "Get the missing songs" (`get_missing`), the release a person chose (or none), the release it was matched to (or none), how it came (`by_hand`, `artist_list`, `follow`, `request`, `on_disk`, `import_folder`, `song`), the follow that added it, who added it and when, the search schedule (last, next, the interval that grows, the count), and since when it waits for a preferred format. |
| `music_file` | A file of one track: the album, the track of the release it was matched to, the library file (the file index's row), the format, the codec, whether it is lossless, its bit depth, sample rate and bitrate, its length, its SHA-256, the state of its tags (`pending`, `axis`, `own`), how it came (`import`, `identify`, `import_folder`, `by_hand`), the grab it came from (or none), and when it was filed. |
| `music_profile` | A format profile: its name, its formats in order with, for each, whether it is accepted, whether it is preferred and what it is kept as; the wait before a format that is not preferred is taken; whether a release that names no format is accepted; words that a name must not have. |
| `music_hold` | A download held with a question: the album, the import, the release it fits best, the tracks it brings, the tracks the album would still lack, the album's distance and the worst track's, why it is held (`part`, `near`, `other_album`, `tags_say_other`), when it was asked, and the answer (`take`, `refuse`, `choose`), by whom and when. One open hold for each import. |

The acquire layer works on tables that each owner keeps, of the shape of the movies', so the module has its own: `music_search`, `music_candidate`, `music_grab`, `music_blocklist` and `music_event`. Downloads, imports and their files are the shared tables, with the module named on each row.

Later stages add: `music_follow` (stage 5), `music_tag_plan` and `music_move_plan` (stage 6), `import_convert_unit`, `import_convert_song` and `music_kept_copy` (stage 7), `music_song` and `music_grab_song` with the catalogue's `meta_music_recording_group` (stage 9, a song a person wants apart from its album, the songs a grab was made for, and the groups that hold a recording; section 16), and slskd's searches and transfers (stage 8).

One file holds one track. A file of several tracks, such as an image with a cue sheet, is not taken in this change (section 6).

### "Wanted", without monitoring

Lidarr keeps a monitored flag on an artist, on each album and on each release, and "monitor new items" on an artist; a refresh can add and monitor albums that a person never asked for. This design has none of them. What Axis does for an album follows from one switch and the facts:

- An album is in Axis because a person added it, a follow that the person chose added it, a request was approved, or Axis found it on disk or in the import folder.
- **"Get the missing songs"** is the album's one switch. While it is on and the album lacks songs, the album is wanted: Axis searches for it on a schedule and takes what it lacks. While it is off, Axis searches nothing for it.
- An album added whole (by hand, from an artist's list, by a follow, by a request) starts with the switch on. An album found on disk or in the import folder starts with it off, so that recognizing a collection never starts a mass download (owner, 2026-12-24).
- Which songs the album has is counted against its release: the release a person chose, else the release its files were matched to, else the reference release. An album "has" a song when a track of that release has a file.
- An album whose every song has a file is **In library**. Axis never searches for it again by itself, whatever its format (no upgrades). A person can still search by hand and replace it.
- An album with some songs and the switch off is **Partly in library**: a normal, quiet state. It is no notice and needs nothing. Its page says "9 of 12 songs" and offers the switch.
- The **Missing songs** page (stage 4) lists the albums that lack only a few songs, with the switch on each row, so that a person turns it on for the ones they choose.
- An artist has no switch. Its page lists its albums with their states. New albums of an artist come only through a follow (stage 5), which a person chooses for each artist.
- From stage 9, a person can also want one song of an album, apart from its switch: Axis then searches for that song, and the album's switch stays as it was: with it off, for that song alone (section 16).

The button that turns the switch on reads "Get the missing songs" when the album has songs, and "Get this album" when it has none. The one that turns it off reads "Stop looking".

### States of an album

An album has one state, worked out from the facts as a film's is, never stored:

| State | When |
|---|---|
| Not out yet | Its first release date is in the future, to the precision MusicBrainz gives. It is not searched. A date of a year only is out from the 1st of January. |
| Wanted | The switch is on, the album lacks songs, nothing is in flight and nothing is held. With some songs filed, the page says "Wanted: 3 songs missing". |
| Searching | A search job is queued or running. |
| Downloading | A grab is in flight at a client. |
| To import | The download finished, and its import waits or runs. |
| Waiting for you | A download is held with a question (section 6). |
| In library | Every song of its release has a file. |
| Partly in library | Some songs have a file and the switch is off. |
| Needs attention | Something waits for a person that is not a question of a hold: nothing acceptable found after the searches the schedule allows, the release a person chose is no longer listed by MusicBrainz, or the library folder is gone. The album says why and links to what resolves it. |
| Not wanted | No song has a file and the switch is off. |

### Lidarr's model, and what Axis takes

| Lidarr's part | Axis | Why |
|---|---|---|
| Artist, album (release group), release, medium, track, track file | Taken | It is MusicBrainz's own model, and the import needs releases and media to match files. |
| Artist metadata apart from the artist | Taken, as Books does: the catalogue in the metadata layer, the managed rows in the module | |
| Monitored flags; "monitor new items" | Left out | Owner, 2026-12-24. One switch for each album, and an explicit follow. |
| "Any release is fine" for an album | Taken as the rule: a reference release for pages, any official release at import, the matched one recorded | A deluxe or regional edition is then not refused. |
| Metadata profiles | Simplified: the album types are chosen when a person adds an artist's albums or follows an artist, from a list they review | A profile object adds a page for little. |
| 37 qualities in 6 groups | Simplified into format profiles | Axis has no upgrades, so tiers that serve upgrades are not needed. |
| Size for each minute | Taken as a check only | Catches fakes, such as a "FLAC" album of 40 MB. |
| Upgrades, cutoff, release profiles, custom formats | Left out | No upgrades. |
| Lidarr's metadata server | Left out: MusicBrainz directly | Decided. |
| Import lists | Left out | Playlists are a later module. |
| AcoustID | Later | Question 9. |
| The import's limits of 0.20 and 0.40, no missing tracks | Taken, with a question instead of a manual import | The narrow hold. |
| A file of several tracks | Left out at first | Splitting an image is a conversion; rare in new releases. |

Lidarr is published under the GPL-3.0, and Axis is AGPL-3.0-or-later. This design takes lessons from Lidarr's model, its documents and its numbers, described in its own words; it ports no code.

## 2. MusicBrainz and the Cover Art Archive

### The rules Axis keeps

- **The root** is MusicBrainz's web service, `/ws/2/`, asked with `fmt=json`.
- **At most one request a second,** for the whole installation. Above about one a second from one address, MusicBrainz answers every request from it with 503 until the rate drops. Axis's limiter (`src/meta/axis-meta-limit.h`) holds one token a second with no burst for the provider, and every music job asks through it.
- **The User-Agent** is `Axis/<version> ( <contact> )`, which is the form MusicBrainz asks for: an application's name, its version and a contact, an address or a URL, in brackets. The contact is the setting `music.contact` when it is set (an address checked by `axis_meta_contact_valid()`, or a web address checked by `axis_meta_contact_web_valid()`, which a provider with `contact_web` takes, since task 1.75), and the project's repository address otherwise. The page that sets it recommends a contact of the person's own and links to MusicBrainz's page about its rate limit and the User-Agent, whose host is added to `NAMED_HOSTS` with the code.
- **No polling for changes.** Scheduled work (the refresh of artists and albums, and the refresh of follows from stage 5) is spread across the day.
- **No key** is needed or sent.
- **Errors.** A 503 with Retry-After pauses the provider for that long; a 503 without it backs off after the second in a row, as the limiter does for any provider. MusicBrainz's 503 carries Retry-After (A1, confirmed by task 1.6), and it also comes from the load of the whole service. A 404 for an id that Axis stored says the entity is gone or merged (below).

### The calls

1. **Find an artist.** `GET /ws/2/artist?query=artist:"<name>"&limit=10&fmt=json`. Each artist has a `score`, a disambiguation, a type and a country. The Add page shows the disambiguation always.
2. **An artist.** `GET /ws/2/artist/<mbid>?fmt=json`. A lookup's linked lists return at most 25 items, so the albums are browsed instead.
3. **An artist's albums.** `GET /ws/2/release-group?artist=<mbid>&limit=100&offset=<n>&fmt=json`, paged until the count of release groups that the answer gives (`release-group-count`, A3) is reached. Axis sorts them by `primary-type` and `secondary-types`. The types are not filtered in the request, so that the reviewed list can show singles and live albums unticked; a large discography costs a few more pages. That a browse with no type gives every primary and secondary type is assumption A2.
4. **The releases of an album.** `GET /ws/2/release?release-group=<rgid>&inc=recordings+media+artist-credits+labels&limit=100&offset=<n>&fmt=json`. A page holds at most 500 tracks in all, so the offset advances by the releases the page gave. Every status is read; only official releases are candidates (below). One release is looked up with `GET /ws/2/release/<mbid>?inc=recordings+artist-credits+release-groups+media+isrcs+labels&fmt=json` when a browse lacks something, such as a release id read from a file's tags.
5. **Find an album.** `GET /ws/2/release-group?query=releasegroup:"<album>" AND artist:"<name>"&limit=25&fmt=json`. Used by the Add page for "artist - album" and by identification (stage 4), which keeps only a group credited to an artist of the same name.
6. **A single song** (stage 9). `GET /ws/2/recording?query=recording:"<title>" AND artist:"<name>"&limit=25&fmt=json`, built in stage 1a without its releases, which stage 9 reads with their groups where the answer gives them (A61); then the releases that hold a recording, `GET /ws/2/release?recording=<mbid>&inc=release-groups+media&limit=100&offset=<n>&fmt=json`, at most 3 pages, whose groups are kept in `meta_music_recording_group`, at most 50 a recording (A62, section 16).

A query is MusicBrainz's search syntax. Axis writes it: the words a person typed are cut to 200 bytes, and each character that the syntax gives a meaning (`+ - & | ! ( ) { } [ ] ^ " ~ * ? : \ /`) is escaped before it is put between the quotes. A query can only change what the search finds.

### What a request costs

- Adding one album: one or two requests (the group, then its releases; more pages for a group of more than about 100 releases).
- An artist's reviewed list: one request for the artist and one for each page of 100 release groups.
- Adding twelve albums from the list: twelve requests for their releases, about twelve seconds, made after the answer. The post adds the albums at once and queues the job `music.releases` for each (on the metadata layer's queue, in the background lane, one queued or running an album), so that no page waits for MusicBrainz. An album's page shows "Getting its releases from MusicBrainz" and fills in when they come, by a part that htmx asks for every 3 seconds, which has the page drawn again once the job ended. Only an administrator's visit queues the job for an album whose releases were never fetched; a failed ask is not made again on a visit for five minutes, and Try again on the page makes it now.
- The refresh: each stored artist's release groups every 14 days, and each album's releases every 30 days, spread across the day. A refresh takes only its share of the second's token, so that a person's search is answered first.
- A person's search goes before scheduled work. With the queue of music lookups busy, a search waits at most a few seconds.
- Wanting one song (stage 9): one request for the song search, one to three for the groups that hold it when they are not stored, and the album's releases when Axis does not have the album (section 16).

### What is stored, and how it is read

- Everything a page shows is read from the store. A page never waits for MusicBrainz, except the Add page's search and the reviewed list, which say so while they wait.
- Answers are read strictly and within bounds: an answer of at most 4 MB, 4,000,000 bytes (an honest answer spends at least 15 bytes a value and never fewer than 10, so 4 MB stays within the JSON reader's 400,000 values, and the size is the limit an answer meets first; the largest page MusicBrainz sends is about a megabyte), a string of at most 1,000 bytes, an id that must be a UUID, a date of the forms `YYYY`, `YYYY-MM` and `YYYY-MM-DD`, a length that must be a whole number of milliseconds below a day. An entry of a list that is not of that shape is left out with its reason and its id, and the rest is used: the lesson of Books' reading of Hardcover (Books' design, "Reading Hardcover's answers"). A list with an entry left out is not whole, so a refresh marks nothing gone from it. An answer whose frame cannot be read fails, and the stored records stay as they were. Three such answers in a row are one notice, "MusicBrainz's answers cannot be read", linking to the Music details page.
- **Merges.** MusicBrainz merges duplicates. Asked for an id that was merged, it is believed to answer with the entity it was merged into, under that entity's id (assumption A5). Axis then keeps the new id beside the old one in `meta_external_id`, and the record stays one record. A 404 for a stored id leaves the record as it is, marks it "MusicBrainz no longer lists this", and, for an album whose chosen release is gone, makes the album need attention.
- **Attribution.** Every page that shows music details names MusicBrainz and, for a cover, the Cover Art Archive. MusicBrainz's core data is released under CC0 (believed, A6).

### Choosing the release of an album

A release group is one logical album, and every release belongs to exactly one group. Three rules are known: Lidarr takes the release with the most tracks; other tools take the earliest official release by date, then the fewest tracks, so that a deluxe edition's bonus tracks do not count; and MusicBrainz's own tagger ranks by ordered lists of preferred types, countries and formats.

This design takes:

1. **Candidates** are the official releases of the group whose media are all audio and which have no data tracks.
2. **The reference release,** shown on the album's page and used for "the songs this album has", is the earliest dated, then the one with the fewest tracks, then Digital Media before CD, then the country of the installation's region setting (`add-region-rule`). Question 1.
3. **At import,** any candidate may match. The matched release becomes the album's, and the page shows its tracks.
4. **A person may choose** a release on the album's page ("Choose the release"). Then only that release matches, and the album counts its songs against it.
5. A group with no official release (a bootleg, a broadcast) takes all its releases as candidates, and the page says so.

### The Cover Art Archive

- `GET /release-group/<rgid>/front-500` at the Cover Art Archive answers 307 to the image at the Internet Archive. `/release/<mbid>/front-1200` gives a release's front. `/release/<mbid>/` gives a JSON list of the release's images with their types and thumbnails of 250, 500 and 1200 pixels. A missing image is 404.
- A provider's images come only from the origin its table declares, and the archive's redirect is followed only to the hosts its `image_hosts` lists: `archive.org` and its subdomains, as Open Library's covers are (`src/meta/axis-meta-openlibrary.c`). At most two redirects, each to HTTPS, no secret sent, the address checked public where it is connected to. That two are enough is assumption A7.
- Pages use the group's front at 500 pixels, fetched once into the artwork cache and served by Axis from its own copy (`/art/<hash>`), JPEG or PNG only, at most 4 MiB. The import embeds the matched release's front at 1200 pixels, or the group's when the release has none (section 8).
- A group with no front is shown without a cover; it is no error and no notice.
- The archive's documents say both that no rate limit is in place and that a rate exceeded is 503 (A8). Axis fetches covers through the same limiter as MusicBrainz's answers, one a second, which is far below any limit.

### What Readarr's end teaches here

Readarr ended because its one source of details, a server of its project's, failed for months. MusicBrainz is a public database that Axis asks directly, with no server of the project's between them, and what Axis used is stored, so pages work while MusicBrainz is down. A change of MusicBrainz's answers can still break the reader; the reader fails closed, the stored records stay, and a notice says so.

## 3. Adding albums

**The Add page** (`/music/add`) searches by an artist's name, by an album's title, or by both ("Bo Sample - Copperfen Nights"). It also takes a MusicBrainz address or id of an artist, a release group or a release, the last added as its group. A result shows:

- for an artist: the name, the disambiguation, the type, the country, and whether Axis has albums of it;
- for an album: the title, the artist credit, the first year, the type, and whether Axis has it, with its state.

**One album.** "Add this album" adds it with a format profile and a Music library folder, with "Get the missing songs" on. An album whose first release is in the future is added as Not out yet. An album already in Axis is refused, and the form links to its page.

**An artist's albums.** The artist's page (`/music/artists/<id>`), reached from a result, lists the artist's release groups from MusicBrainz, grouped by type: Albums, EPs, Singles, Live, Compilations, Soundtracks, Remixes and DJ-mixes, Demos, Other. By default the studio albums and the EPs are ticked; every other group is listed unticked, with the reason beside it ("a live album", "a compilation"). An album that Axis has is shown with its state and is not ticked. A person ticks what they want and presses "Add these albums", with one profile and one Music folder for all. Question 2.

An album credited to the artist with others ("Bo Sample & The Placeholders") is listed under each credited artist (A4). A compilation of Various Artists on which the artist appears is not listed: MusicBrainz's browse by artist gives the groups the artist is credited on, and an appearance on one track does not credit the group.

**The artist** row is made when its first album is added, with that album's profile and folder as its defaults.

**Removing an album.** The confirmation page states the outcome: "Copperfen Nights is removed from Axis. Its 12 files stay in /music/Bo Sample/Copperfen Nights (2019)." A second button, of the danger kind and set apart, removes it and moves its files to the recycle folder, and its confirmation says so, with the two days after which the recycle folder deletes them. An artist whose last album is removed is removed too.

## 4. Format profiles

### The formats Axis tells apart

| Format | What it is | Lossless |
|---|---|---|
| FLAC | FLAC at 16 bits | Yes |
| FLAC 24-bit | FLAC at 24 bits, any sample rate | Yes |
| ALAC | Apple Lossless at 16 bits | Yes |
| ALAC 24-bit | Apple Lossless at 24 bits | Yes |
| WavPack, APE, WAV | Other lossless codecs | Yes |
| MP3 320 | MP3 at 320 kbit/s constant | No |
| MP3 V0 | MP3 of LAME's variable quality 0 (about 245 kbit/s) | No |
| MP3 V2 | MP3 of LAME's variable quality 2 (about 190 kbit/s) | No |
| MP3 256, MP3 192 | MP3 at those constant rates | No |
| AAC | AAC at 256 kbit/s or more | No |
| Opus, Vorbis | Opus and Ogg Vorbis | No |

A name can state less than a format. "Lossless" with no codec, "WEB" in the lossless category, and "FLAC" with no depth are read as such (section 5) and settled from the files at import. A bitrate alone (320, 256, 192) is MP3, as Lidarr reads it.

### A profile

A format profile holds:

- **Formats in order,** each accepted or not.
- **Preferred.** The leading formats are preferred. A release of an accepted format that is not preferred is taken only after the album has been searched for the profile's **wait** (in days) without a release of a preferred format. Axis never replaces a file by itself, so this wait is the one chance a better format gets.
- **Kept as.** For each accepted format, what is filed: "as fetched", or from stage 7 "MP3 V0" for a lossless format, converted at import (section 14). The other targets that the column allows ("MP3 320", "Opus 128", "FLAC 16-bit") are deferred. The one conversion from lossy to lossy is the profile's rule **Convert M4A to MP3**, behind a confirmation that states its cost (stage 7).
- **A release that names no format,** accepted or not. With it accepted, the category decides what it may be: 3010 is MP3 and 3040 is lossless.
- **Words never accepted** in a name, such as "karaoke".

Built in, in stage 1b, each keeping what is fetched:

- **MP3 first:** MP3 V0 and MP3 320 preferred, in that order; FLAC, FLAC 24-bit and MP3 V2 accepted after them, not preferred; a wait of 1 day (the owner set it on 2026-12-25: "wait 1 day for flac"). New albums take it (owner, 2026-12-25: "I prefer mp3 v0/320 now, so we don't have to convert. I want to prefer those when downloading but default to higher if needed if that's all that is available"). It is marked by `music_profile.new_albums` (migration `music_search`), which `music.default_profile` set to 0 resolves to.
- **Lossless:** FLAC, FLAC 24-bit, ALAC, ALAC 24-bit preferred, in that order; MP3 320 and MP3 V0 accepted after them, not preferred; a wait of 7 days. A choice; new albums took it until 2026-12-25.
- **MP3 for players:** MP3 320, MP3 V0, MP3 V2, all preferred; nothing else.

24-bit ranks after 16-bit for its size (owner, 2026-12-24). Stage 7 adds, to every profile, what each lossless format is kept as ("As fetched" or "MP3 V0"), the rule **Convert M4A to MP3**, **Also keep the lossless files**, and copying a profile (section 14). No built-in profile converts as shipped; the owner's installation sets "MP3 first" to convert (question 10). The outline's built-in profiles "Lossless source, kept as MP3", "Lossless source, kept as Opus" and "Lossless, kept as 16-bit FLAC", and keeping a 24-bit release as FLAC at 16 bits (owner, 2026-12-24), are deferred by the owner's decisions of 2026-12-25 and 2026-12-26 that the converted format is MP3 V0. A copy of "Lossless" with its formats kept as MP3 V0 does what the first of them would.

### Checks at search

A release is refused, with the rule named, when:

- its name states a format that the profile does not accept, or no format while the profile accepts none such;
- its size, over the reference release's length, gives fewer kilobits a second than its format allows (the floors: 300 for lossless, 280 for MP3 320, 180 for V0, 140 for V2, 150 for AAC; tuned by the tests) or more than three times the top of its format (a discography, or a video in the folder);
- its name says it is a discography, an image with a cue sheet, a bootleg of an album that is not one, or another kind than the album's (a single, an EP, a live album, a remix, a soundtrack; section 5);
- it holds a word the profile refuses; or it is on the album's blocklist.

The ranking of what is left: the format's place in the profile; then whether it states every medium of the album ("2CD" for an album of two discs); then the order of sources (`music.protocol`); then the most seeders for a torrent or the age for Usenet; then the newest. A plugin's judge may reorder releases of one format only, as for books.

No profile upgrades. An album In library is not searched again, whatever its format. An album with songs and the switch on is searched for what it lacks, and its import files only what it lacks (section 6).

## 5. Release names, the search and the order of sources

### The forms of music names

What the reader must read, from the scene's written rules, from Lidarr's parser and from how trackers and Usenet posts are named:

- **Scene MP3 (rules of 2021):** `Artist-Title-(CATALOGUE)-ADDITIONAL-YEAR-GROUP`. Underscores stand for spaces and hyphens separate fields. At most one source tag: CDS, CDM, CDEP, VLS, LP, VINYL, DVD, SACD, TAPE, WEB, FM, SAT, CABLE, DAB, SBD, AUD, LINE and others. BOOTLEG marks a bootleg, SINGLE a WEB release of one track, VA various artists, OST a soundtrack, 2CD two discs. Fixes are DIRFIX, PROPER and REPACK.
- **The bitrate of scene MP3** is not in the name. A source other than WEB is encoded with LAME at V0; WEB music is 320 kbit/s constant. So a scene MP3 with no bitrate in its name is V0 (a CD) or 320 (WEB).
- **Scene WEB FLAC (2023):** `Artist-Title-16BIT-WEB-FLAC-2023-GRP`. The bit depth is required and the rate allowed. Type tags include Single, EP, OST, Reissue, Remastered and Deluxe_Edition. A language may be an ISO 639-1 code.
- **Scene FLAC (2016):** `Artist-Title-SOURCE-FLAC-YEAR-GROUP`, with the sources CD, VINYL, DVD, DVDA, BLURAY and HDDVD, and no bit depth in the name.
- **Posts on trackers and on Usenet:** `Artist - Album (Year) [FLAC]`, with marks in brackets such as `[FLAC 24-96]`, `[MP3 320]`, `[V0]` and `{Deluxe Edition}`. Lidarr reads these shapes; how common each mark is was not measured.
- **A genre and source prefix:** `(Genre) [Source] Artist - Album - Year, ...`.
- **Discographies:** the word Discography or Discografia, with years or not.
- **Obfuscated Usenet names:** a name like a hash. Lidarr refuses it. Axis reads such a release by the indexer's attributes (`artist`, `album`) when it gives them, and otherwise not at all.

### What the reader reads

The music name reader (`src/release/axis-release-music.c`) reads, from a name of at most 512 bytes of valid UTF-8:

- the artists and the album title, in the dash forms, the underscore form and the dotted form;
- the year, or a date of a broadcast;
- the number of discs ("2CD");
- the codec (FLAC, ALAC, APE, WavPack, WAV, MP3, AAC, Opus, Vorbis, WMA), or "lossless" without one;
- the class of a lossy release: V0, V2, 320, 256, 192, 128;
- the bit depth and the rate: 16BIT, 24BIT, 24-44, 24-96, 24-192, 44KHZ, 96KHZ;
- the source: CD, CDS, CDM, CDEP, WEB, VINYL, LP, VLS, TAPE, DVD, DVDA, SACD, and the live sources FM, SAT, CABLE, DAB, SBD, AUD and LINE;
- the marks of a kind: Single, EP, OST, Live, Bootleg, VA, Remastered, Reissue, Deluxe Edition, Discography, Demo;
- a catalogue number, the group, a fix, a language;
- the mark of an image with a cue sheet ("image+cue", "img+cue").

It reports what it did not understand, as the film reader does, and never infers a format. Its rules:

- A name with Discography is never one album.
- "Lossless" with no codec is lossless of an unknown codec, settled from the files.
- "WEB" alone is MP3 320 only in the category 3010; in 3040 it is lossless of an unknown codec.
- A bitrate alone (320, 256, 192) is MP3.
- The category helps: 3010 is MP3 and 3040 is lossless.
- A hyphen inside an artist's name ("Kestrel-Example") in a scene name needs the reading that knows the wanted artist: `axis_release_music_parse_for()`, as the book reader's `axis_release_book_parse_for()`.
- A word that is also a mark may be part of a title. An album called "Live Wires" or "EP" is still an album: a mark counts only where it is not part of the album's title as MusicBrainz writes it.

### Made-up examples

The table test `/release/music/table` reads these and more. Every artist, album and group is made up.

| # | Name | Artist | Album | Year | Format | Source | Other |
|---|---|---|---|---|---|---|---|
| 1 | `The_Saltmere_Lights-Copperfen_Nights-2019-GRP` | The Saltmere Lights | Copperfen Nights | 2019 | MP3 V0 (scene rule; category 3010) | CD, implied | |
| 2 | `The_Saltmere_Lights-Copperfen_Nights-WEB-2019-GRP` | The Saltmere Lights | Copperfen Nights | 2019 | MP3 320 (scene rule) | WEB | |
| 3 | `The_Saltmere_Lights-Copperfen_Nights-(PLC042)-2CD-2019-GRP` | The Saltmere Lights | Copperfen Nights | 2019 | MP3 V0 | CD | catalogue PLC042; two discs |
| 4 | `The_Saltmere_Lights-Example_Light-SINGLE-WEB-2020-GRP` | The Saltmere Lights | Example Light | 2020 | MP3 320 | WEB | a single |
| 5 | `The_Saltmere_Lights-Example_Light-CDM-2020-GRP` | The Saltmere Lights | Example Light | 2020 | MP3 V0 | a maxi single | a single |
| 6 | `The_Saltmere_Lights-Copperfen_Nights-16BIT-WEB-FLAC-2019-GRP` | The Saltmere Lights | Copperfen Nights | 2019 | FLAC | WEB | |
| 7 | `The_Saltmere_Lights-Copperfen_Nights-REMASTERED-24BIT-96KHZ-WEB-FLAC-2024-GRP` | The Saltmere Lights | Copperfen Nights | 2024 | FLAC 24-bit, 96 kHz | WEB | remastered: another release of the group of 2019 |
| 8 | `The_Saltmere_Lights-Copperfen_Nights-VINYL-FLAC-2019-GRP` | The Saltmere Lights | Copperfen Nights | 2019 | FLAC, depth not stated | VINYL | |
| 9 | `The_Saltmere_Lights-Live_at_the_Example_Hall-BOOTLEG-AUD-2018-GRP` | The Saltmere Lights | Live at the Example Hall | 2018 | MP3 | an audience recording | a bootleg |
| 10 | `The_Saltmere_Lights-Live_on_Radio_Placeholder-FM-06-14-2018-GRP` | The Saltmere Lights | Live on Radio Placeholder | 2018-06-14 | MP3 | an FM broadcast | live |
| 11 | `VA-Sample_Harbour_Vol_3-2CD-2021-GRP` | Various Artists | Sample Harbour Vol 3 | 2021 | MP3 V0 | CD | a compilation of two discs |
| 12 | `Bo_Sample-Example_Score-OST-WEB-2022-GRP` | Bo Sample | Example Score | 2022 | MP3 320 | WEB | a soundtrack |
| 13 | `The Saltmere Lights - Copperfen Nights (2019) [FLAC]` | The Saltmere Lights | Copperfen Nights | 2019 | FLAC, depth unknown | unknown | |
| 14 | `The Saltmere Lights - Copperfen Nights (2019) [FLAC 24-96] {Deluxe Edition}` | The Saltmere Lights | Copperfen Nights | 2019 | FLAC 24-bit, 96 kHz | unknown | deluxe: more tracks than the reference release |
| 15 | `The Saltmere Lights - Copperfen Nights (2019) [MP3 V0]` | The Saltmere Lights | Copperfen Nights | 2019 | MP3 V0 | unknown | |
| 16 | `The Saltmere Lights - Copperfen Nights [2019] [320 kbps]` | The Saltmere Lights | Copperfen Nights | 2019 | MP3 320 (a bitrate alone) | unknown | |
| 17 | `The Saltmere Lights - Copperfen Nights (2019) [AAC 256]` | The Saltmere Lights | Copperfen Nights | 2019 | AAC | unknown | |
| 18 | `The Saltmere Lights - Discography (2009-2021) [FLAC]` | The Saltmere Lights | none | 2009 to 2021 | FLAC | unknown | a discography: many albums |
| 19 | `(Indie Rock) [CD] The Saltmere Lights - Copperfen Nights - 2019, FLAC (image+.cue), lossless` | The Saltmere Lights | Copperfen Nights | 2019 | FLAC, one image | CD | the genre ignored; an image with a cue sheet |
| 20 | `The.Saltmere.Lights.Copperfen.Nights.2019.FLAC-GRP` | The Saltmere Lights | Copperfen Nights | 2019 | FLAC | unknown | a dotted name |
| 21 | `The_Saltmere_Lights-Copperfen_Nights-DIRFIX-2019-GRP` | The Saltmere Lights | Copperfen Nights | 2019 | MP3 V0 | CD, implied | a fix of the folder's name; the same release as 1 |
| 22 | `Ann Example - Example Lanterns EP (2017) [MP3 320]` | Ann Example | Example Lanterns | 2017 | MP3 320 | unknown | an EP, read from the title's last word |
| 23 | `Kestrel-Example-Copperfen_Road-WEB-2016-GRP` | Kestrel-Example | Copperfen Road | 2016 | MP3 320 | WEB | needs the wanted artist to read the hyphen |

The reader has the fuzz target `tests/fuzz/fuzz-release-music.c`, with a seed of each form above.

### Words, titles and artists

One file of rules (`src/modules/music/axis-music-words.c`) decides when two titles or two artists are one. The name matcher uses it, and so do the import's title fit (section 6), identification (stage 4), and later the ranking of Soulseek's files and YouTube's videos. Its rules, each with a table test of made-up titles:

- **Folding:** fold to ASCII, lower case, drop apostrophes, read "&" as "and", and turn every run of what is not a letter or a digit into one space. "Harbor's Song" becomes "harbors song".
- **Cleaning a title:** drop a part in brackets that names a featured artist, a remaster, explicit or clean, a radio edit, a single or album version, a soundtrack or "from ...". Drop "(Bonus Track)". Drop a " - suffix" that is noise ("Remastered 2009", "Mono", "Radio Edit") unless it names another recording: live, acoustic, remix, instrumental, demo, unplugged or session. Drop a trailing "feat. ...". Keep a note that changes the recording: "(Extended Version)" stays.
- **The core title:** the cleaned title without any part in brackets. These are the words a file name must hold.
- **Two titles are one** when their folded, cleaned forms are equal; or when they have the same number of words, where each censoring mark (`*`, `%`, `#`, `@`) stands for one letter and a word ending in "in" equals the same word ending in "ing". "Example Light (Live Bonus Track)" is not "Example Light". "Sin" is not "Sing".
- **Two artists are one** when the first credited artist (before a comma; "Ann Example & The Placeholders" stays whole) is contained in the other, either way, or when the two credits share a name once split on ",", "&", "x", "and", "with", "vs" and "feat". "Ann Example & Bo Sample" matches "Bo Sample & Ann Example". "Ann Example" does not match "Ann Sample". A duo "Example & Sample" does not match "Tom Sample".

### The music search at the indexers

- **What the indexers offer.** Newznab documents a music search, `t=music`, with `artist`, `album`, `label`, `track`, `year` and `genre`. Torznab 1.3 and Prowlarr's definitions write the capability as `music-search`, and revisions of the Newznab and Torznab pages write `audio-search` (A9); Axis reads both, as it reads `book-search`. The standard categories are 3000 Audio, 3010 MP3, 3020 Video, 3030 Audiobook, 3040 Lossless, 3050 Other and 3060 Foreign (the names of the last two, A10). Torznab's attributes for music include `artist` and `album`.
- **The search.** Each enabled indexer is asked with `t=music`, `artist` and `album` when its capabilities list a music search that takes both, and otherwise with `t=search` and the words "artist album". A compilation of Various Artists is asked by its album's title alone. Prowlarr is asked with its `music` type. Site definitions are asked in the categories they map to 3000.
- **The categories.** Each source gets `music_categories`: the children of 3000 that its capabilities list, without 3020 and 3030, or 3000, 3010 and 3040 when its capabilities cannot be read.
- **What is kept.** A search for music keeps a result whose category maps to those categories, and leaves out every other result whose category is known. Every search for a film, an episode or a book still leaves music out. A site definition whose only search mode is a music search is usable for music only.

### Matching a release to an album

A release is a match only when:

1. its artist fits the album's credit by the rules above, read with the wanted artist where a hyphen is in doubt; and
2. its album title fits the album's title, or the title of one of its releases, by the rules above, once an edition's note ("Deluxe Edition", "Remastered") is cleaned off; and
3. its marks of a kind agree with the group's types: a single's marks (SINGLE, CDS, CDM, CDEP) fit a group of the primary type Single only, EP an EP, OST a soundtrack, Live and the live sources a live album, BOOTLEG a group with no official release, VA a compilation of Various Artists; and
4. no other album of the artist that the store holds fits as well. "Copperfen Nights" and "Copperfen Nights Live" are told apart by the whole title only.

A year in the name is no reason to refuse, except a year before the group's first release: a remaster or a reissue carries a later year. Each refusal names its rule, and no percentage decides. A manual search lists every release with its verdict, and a person can grab one by force.

### The order of sources

`music.protocol` is an ordered list of the kinds of source: Usenet, torrent, Soulseek and YouTube, in that order by default (owner, 2026-11-17). It is a tie-break between releases that the profile ranks equal, never a reason to take a lower format. Until stage 8 only the first two exist. Soulseek (stage 8) is asked after the indexers, in the same search, when they found no release of a preferred format; YouTube (stage 10) only for a single song that no other source has. From stage 9, an album's search also asks for songs one by one, as their single and EP groups (section 16).

### Pacing

Wanted albums are searched on a schedule (`music.searches_per_run`, 5, every 15 minutes, as for books), least recently searched first, with the time between searches of one album growing from 6 hours to 7 days while nothing acceptable is found. An album searched 20 times without an acceptable release needs attention and is searched weekly from then on. A new album is searched within the next run, never at the moment it is added. MusicBrainz is not asked by a search.

## 6. The import of an album

The import gets a fourth kind of run beside films, series and books: an album, many files to the tracks of one release. The music import owner (`src/modules/music/axis-music-import.c`) says which files it takes (the kind audio), its folder kind (Music), its names (section 7) and its checks, as the books owner does.

### What the album lacks

Let **L** be the songs the album lacks: the tracks of its release (chosen, matched or reference, section 1) that have no file. For an album that has nothing, L is every track. The import's aim is to file L, and nothing that the album has already. From stage 9, L is the album's missing songs while its switch is on, and in any case the songs a person wanted of it that have no file; a grab made for songs is decided song by song (section 16).

### The order of evidence

1. **The files.** The download's folder is walked to three levels and at most 500 files. Audio files are taken by their extension and confirmed by the probe, which already runs in the helpers' sandbox. What is not audio (`.nfo`, `.sfv`, `.m3u`, `.log`, `.cue`, `.txt`, images) is not filed and stays with the download, except that a front cover is kept as evidence. An archive is never unpacked: a download whose audio is in an archive is refused with that reason. A file is refused when it does not decode, when its codec contradicts its extension, or when it claims to be lossless (`.flac`, `.ape`, `.wv`) over a lossy stream.
2. **The group.** One folder is one album. Subfolders named for discs (CD1 and CD2, Disc 1 and Disc 2, and the like, read by one bounded rule) are joined. A folder whose files carry two album tags, each on a quarter or more of its tracks, or two release ids, is not one album. A folder of two formats of one album (a FLAC folder and an MP3 folder) gives the format the profile ranks first, and the other stays with the download. A folder of mixed formats otherwise is refused. One long file with a cue sheet is refused as an image, with a message that Axis does not split images.
3. **The candidates.** The candidate releases of the group (section 2), from the store, fetched again first when they are older than 7 days (one or two requests). A release id in the files' tags that is a release of the group puts that release first. A release id or a release group id of another group is strong evidence of another album.
4. **The assignment.** For each candidate, a cost for each pair of a file and a track, from the length, the title fit (section 5), the track and disc numbers (from the tags, else from the file's name), the recording id, and the artist; solved by the Hungarian algorithm (an implementation of Axis's own, in `src/modules/music/axis-music-assign.c`). At most 200 files and 200 tracks; a larger release is held with "too many tracks for Axis to match by itself". At most 50 candidates; a group with more is narrowed first to the releases whose number of tracks is within two of the files' and whose number of media is the folder's.
5. **The distance.** The weighted penalties over the weights, from 0 to 1, with Lidarr's weights: recording id 10, release id 5, artist 3, album 3, track title 3, number of tracks 2, track length 2, track artist 2, number of media 1, year 1, track index 1, unmatched tracks 0.9, missing tracks 0.6, country 0.5, label 0.5. A track's length costs nothing within the grace and the whole penalty at 40 seconds. The grace is 3 seconds a track for CD and WEB sources and for a source that is not stated, and 10 seconds for vinyl and live sources.

Built in stage 1c (task 3.7, `src/modules/music/axis-music-assign.c`), with these readings of the rules above:

- What a file or its folder does not say costs nothing, so a file with no recording id is not held to have another, and the weight of that evidence is left out of the sum. A track's title is the exception: it is always weighed, and a file with no title of its own, in its tags or its name, costs its whole penalty.
- "Number of tracks 2" is read as Lidarr reads it: each matched track's own distance weighs 2 in the album's.
- Country and label weigh nothing yet: the probe keeps neither (task 3.3 keeps the values of section 8).
- A track index fits when the file's number is the track's position on its medium (on its disc, when the file states one), or its position on the release when the file states no disc.
- Two titles are 0 apart when they are one title by the rules of section 5, and otherwise their edit distance over the longer's length, of their folded forms cut to 64 bytes. Two credits are compared likewise by their keys. One candidate of the largest case, 200 files and 200 tracks, takes about a tenth of a second in a debug build with the sanitizers; 50 such candidates were not timed.

### The decision

The best candidate is the one of lowest distance. Then:

- **Take** when every song of L has one file from the download; no audio file of the download is left over, except files of songs the album has already; the worst track of L is within the grace and fits by title; the album's distance is below 0.20 and the worst track's below 0.40. The songs of L are filed; the files of songs the album has stay with the download and are never a second copy.
- **Hold and ask**, with one question, when the best candidate passes every other rule and no other candidate comes close, but:
  - the download brings some of L and not all (`part`): this holds also for an album with nothing, so that a download of 9 of 12 songs is never filed by itself (owner, 2026-12-24);
  - one or two tracks fit by length and not by title, or by title and not by length, within twice the grace (`near`);
  - the files fit another album of the same artist better, such as a live album or a deluxe edition that MusicBrainz keeps as a group of its own (`other_album`);
  - the tags name another album while the lengths fit (`tags_say_other`).
- **Refuse**, with the reason on the album's page and in its history, the release on the blocklist, and the next search free to go on: another artist; files that map to nothing; lengths far off (an album's distance of 0.40 or more); a release of another group that is clearly another album; a file that does not decode; mixed formats; an archive; an image with a cue sheet; a format the profile does not accept, as the files are and whatever the name said; a lossless claim over a lossy stream. A refusal is no notice: it counts toward the album's 20 searches.

A known limit: a FLAC file made from an MP3 decodes as lossless and is not found out. Finding it needs an analysis of the spectrum, which is out of scope.

### The question of a hold

The album's state is Waiting for you, and one notice ("Waiting for you") names the album and links to the hold on the album's page. The hold shows what the download brings and what fits, track by track; what the album would still lack; the distance and the worst track; and why it is held, in one sentence ("This download has 9 of the album's 12 songs."). Its buttons:

- **File these songs.** The songs that fit are filed as songs of the album. The album becomes Partly in library, or stays Wanted when its switch is on, and its next searches look for what it still lacks. The confirmation states it: "9 songs of Copperfen Nights are filed. Axis keeps looking for the other 3." or "Axis does not look for the other 3: Get the missing songs is off for this album."
- **It is another album.** Offered only for `other_album` and `tags_say_other`, with the album that fits; the files are filed as that album when Axis has it, and the hold says so when it does not, with a link to add it.
- **Refuse this download.** The release goes on the blocklist, and the next search goes on. The confirmation says whether the download's files at the client are removed with it (they are, as for any refused import, unless `import.torrents_after` keeps a torrent).

A hold never blocks. Other imports run, the album's searches go on, and when another release is filed for the songs the hold would bring, the hold is closed with "another download was filed for these songs". The download stays at its client until the hold is answered.

### The record

The import records the matched release, the file of each track and the evidence with its scores, bounded, so that the album's page says why: "Matched to the release of 2019 on CD (12 tracks): every track within 2 seconds; distance 0.03."

### Partly in library, and downloads after it

An album that has songs already takes from a download only the songs it lacks, as above. Its release stays the one its songs were matched to. A download of another release of the group is assigned to that release's tracks, and each song that L lacks is found among them by its recording id, or by its title and length when the ids are missing. So a missing song can come from a deluxe edition into an album of the standard edition, as the same song.

A download for an album that has every song can only come from a person's grab by hand. Its import is blocked with "Copperfen Nights has every song already", as a book's second download is. Replacing an album's files by hand is left to a later task (stage 6, "Replace this album's files").

### As built in stage 1c, without tags

The import of an album was built before the tag helper (tasks 3.5, 3.8 to 3.10, 3.15 and 3.16), with these readings and departures:

- **The run.** An owner with `album_decide()` gets the run of an album (`src/import/axis-import-album.c`): its audio files (by extension, the kind `audio`) are probed in the probe's sandbox, the owner is shown every file with its probe, and it answers take (a unit for each file it files, with the album's folders and the file's name), hold, refuse or block. What the probe read of each audio file is kept with the file's row (`import_file.audio`), so that a run taken up again decides on the download as it was. The files are placed by the placing of a series' episodes, which never replaces a file and is safe at a crash; the role of a filed file is `track`. The run keeps the shared walk's bounds, four levels and 200 files, not three and 500.
- **A hold is the import's own block**, not a `music_hold` row: its code is `music_part`, `music_near`, `music_tags_say_other` or `music_far`, overridable (and, since stage 4, `music_folder_songs`, `music_folder_either` and `music_folder_own`, which are answered otherwise: section 11, "As built after the second review"), so that File these songs is the import's Import anyway with the code in its overrides (`axis_music_file_held()`) and Refuse this download is the import's Delete this download with the release blocked, on the confirmation page Imports has. File these songs is tied to the question that its page showed: the page posts a token of the import's reason and words (`axis_import_question_token()`), and a post whose question is not the import's any more, looked at under the import's lock, files nothing and shows the page again with the question as it is (`axis_import_act_on_question()`). The album's page shows the hold's sentence, and the import's page its files with their reasons; the track-by-track view of the design is that page. A block that no answer lifts (`music_too_many`, `music_no_release`, `music_no_match`) offers Retry the import, for when what it says is put right, and Refuse this download; it offers no choice that would do nothing. Refuse this download is not offered when files of the download are in the library already, as its release would then be blocked and its download deleted after it filed songs. "It is another album" and `other_album` are not built. While a hold waits, the grab stays open, so that the album's own searches wait for the answer; other albums' imports and searches go on. One notice of the album (`music.held`) links to its question, and the shared notice of blocked imports leaves music out.
- **A refusal** ends the import dismissed with the reason `refused`, filing nothing, and its words say what follows: the acquisition layer's follow-up (`handle_refused()`) closes the grab as not imported, puts the release on the album's blocklist with the reason `refused` and the import's words, removes the download from its client with its files, and searches again. A refusal makes no notice. The run refuses only a download none of whose files is in the library (its row's update checks it), and the follow-up, for any module, neither blocks the release nor removes the download of an import that filed files: it closes the grab and says why. A download that brings none of the songs the album lacks is refused; one for an album that has every song ends dismissed with the reason `nothing_wanted`, its grab closed, the download left with its client and its release not blocked, so that nothing waits for it and the album's next import is not kept waiting behind it.
- **What a person set aside at the grab** (Grab it anyway, or a release grabbed by hand: the grab's `set_aside`) stays set aside at the import. The format profile is not asked; a download whose files are far off the album, or that tags name another album without its lengths fitting, is held (`music_far`, `music_tags_say_other`) rather than refused; one that matches no release at all is blocked (`music_no_match`) with Retry the import and Refuse this download; one that brings none of the songs the album lacks ends as nothing wanted. What nobody can set aside is still refused: a file that does not decode, a lossless claim over a lossy stream, mixed formats, an archive, an image with a cue sheet, tags of another artist; and too many files is still a block.
- **An import that nothing waits for any more.** Each run of the follow-up closes, dismissed with the reason `grab_closed` and words that say so, a blocked import of music whose download's grabs are all closed, unless a file of it is half placed or a job runs it: a closed grab means no person is asked any more and no search waits, and the import would otherwise keep the album's later imports waiting behind it.
- **The candidates** are the group's releases as the store has them, not fetched again when older than 7 days. The profile's formats are compared as exactly as at the grab: a lossless file by its family and its depth (FLAC at 16 bits is "FLAC", at more "FLAC 24-bit"; a depth the probe does not give is either), and a lossy one by its family and the album's bit rate, each file's weighted by its length, against the least floor of section 4 of the profile's formats of that family (`axis_music_format_rates()`: MP3 V2 from 140 kbit/s); a bit rate the probe does not give is taken, as a name that states none is at the search. A folder of two formats is refused as mixed formats, and two album tags in one folder are not told apart yet (task 3.49).
- **Names and folders.** The artist's folder is the one recorded for the artist in that Music folder (`music_artist_folder`), else a folder at the top of the Music folder of the artist's name in any case that the index has seen, else the safe name of the credit; the album's folder, once filed, is kept in `music_album.folder`, and later songs of the album go there whatever the naming choice says by then. When the album's folder exists in the library already and holds audio files that are not the album's own songs (no `music_file` row of the album), a person's own copy, the import is held and nothing is filed into it without the person's yes (stage 4 reworked this hold: section 11, "As built after the second review"); a name that is taken stays as it is even then. An empty folder, or one with no audio file, is filed into; an artist's folder that exists is used as before. Recognising the collection is stage 4's: until then this is the guard. It looks twice: the owner asks the index (what a scan has seen, at any depth), and the run, before it files anything, reads the album's folder and each folder in it on disk itself (below the root without following a link, a link in it not followed, regular files of an audio extension counted, at most 4,000 names read; one it cannot read whole holds the import too), the album's own songs known by their inodes, so that a Music folder added and not scanned yet is guarded as well. A song's name is also taken when the folder has a name that differs from it only in case or in Unicode's form (NFD against NFC), so that a folder never shows two names that look the same. `cover.jpg` is the cover the album's page shows (the group's front from the Cover Art Archive), written only when it is a JPEG the artwork store has and the folder has no cover of its own (`cover`, `folder`, `front` or `albumart`, `.jpg`, `.jpeg` or `.png`, in any case); its temporary name is the import's own, so that one an earlier run left at a crash is removed before it is written again.
- **A run taken up again.** In the move mode of Usenet, files that an earlier run moved into the library are not probed again: their rows are rebuilt as audio with what the probe read of them (`import_file.audio`), so the owner decides on the whole download as it was, and the songs filed count as filed. A run taken up again that the owner would refuse, or that brings nothing more, ends partly imported (`partial`, `partly_imported`) when songs of it are in the library: its grab is closed as imported, the release is not blocked and the download stays with its client; with a file of it left half placed by a run that died it is blocked with the reason `refused`, or `half_placed` when it brings nothing more, its grab left open so that the album's notice links to it, for a person to retry or dismiss; one that filed nothing is blocked with the reason `refused` for a person to look at, or ends as nothing wanted.
- **Not built:** the registry of module tables (task 3.6), so music's events and grabs are not yet in history's retention or the plugin triggers; the second button of Remove (task 3.12); tags (3.11).

## 7. Names and folders

### The naming choices

When an administrator switches Music on, the Music settings page asks first how albums are named, with one of the built-in choices selected and an example of each written out with made-up names (owner, 2026-12-24):

| Choice | Example |
|---|---|
| Artist/Album (Year)/NN - Title | `Bo Sample/Copperfen Nights (2019)/03 - Example Light.flac` |
| Artist/Artist -Year- Album/NN - Title | `Bo Sample/Bo Sample -2019- Copperfen Nights/03 - Example Light.flac` |
| Artist/Year - Album/NN - Title | `Bo Sample/2019 - Copperfen Nights/03 - Example Light.flac` |
| Artist/Album/NN - Title | `Bo Sample/Copperfen Nights/03 - Example Light.flac` |

The first is selected until a person picks another. The choice is the setting `music.naming`. It applies to what Axis files from then on; a file already in a library is renamed only by the plan of stage 6, at a person's word.

### How each part is written

- **Artist** is the album's credit as MusicBrainz writes it ("Bo Sample & The Placeholders"), or "Various Artists" for a compilation.
- **Year** is the year of the group's first release, the album's original year, never the matched release's. An album with no date drops the year and its marks ("Bo Sample/Copperfen Nights/"). In the second choice the artist and the album are then joined by " - " ("Bo Sample/Bo Sample - Copperfen Nights/"), the reading of stage 1c (task 3.10).
- **Discs.** An album of several media has a folder for each disc inside its folder: `Disc 1`, `Disc 2`. A medium's own name is not used.
- **NN** is the track's position on its medium, two digits, or three on a medium of 100 tracks or more.
- **Title** is the track's title as MusicBrainz writes it.
- **The extension** is the file's own, in lower case.

### Safe names

MusicBrainz is edited by anyone, so its text is untrusted. Every part is made a safe name for the file systems that a library may be on, FAT32 and exFAT included:

- The characters `< > : " / \ | ? *` and control characters become a space (a colon becomes " -"), and runs of spaces become one.
- Leading and trailing dots and spaces are trimmed, so that no name is hidden. A part that is left empty, or made only of dots, is "Untitled".
- A part whose name before its first dot is one that Windows keeps for a device (CON, PRN, AUX, NUL, COM0 to COM9, LPT0 to LPT9, in any case) gets "_" after that name.
- A part is at most 180 bytes, cut at a character's boundary, the extension kept.
- The text is in Unicode's composed form (NFC).
- Bidirectional controls are removed.

### Where an album goes

- An artist that has a folder in the library folder already (`music_artist_folder`, from Axis's own filing or from stage 4) gets its new albums in that folder, whatever the choice writes for an artist. A library whose artist folders are named otherwise keeps them.
- An album that has songs already gets its missing songs in the folder of its songs, named by the choice inside that folder.
- A name that is taken is never written over. The import of that song is refused with "A file of that name is there already", and the album's page shows both paths. A name is taken too by one that differs from it only in case or in Unicode's form. (As built in stage 1c: the song is tried again later, as any file that could not be placed, and the import's page names the file that is there.)
- `cover.jpg` is written in the album's folder from the matched release's front when the folder has none. A `cover.jpg` that is there is never replaced. (As built in stage 1c: from the group's front that the album's page shows, section 6.)

The writes go through the volume write layer: the work area of the volume, a check, and a rename into place, never over a name.

## 8. Tags

Tags are written with ffmpeg, never TagLib, in pure C, and MP3 tags are ID3v2.3 (the owner's decision of 2026-12-25). A song converted at import is tagged in its encode (section 14).

### The formats

- **ID3v2 (MP3):** TIT2 title, TPE1 artist, TALB album, TPE2 album artist (by convention), TRCK "4/9", TPOS "1/2", TDRC (version 2.4) or TYER and TDAT (2.3), APIC a picture of the type 3 (front cover), TXXX user text, TSRC the ISRC. Version 2.4 allows UTF-8 and stores frame sizes as synchsafe integers; 2.3 has ISO-8859-1 and UCS-2.
- **Vorbis comments (FLAC, Ogg Vorbis, Opus):** `NAME=value`; the names are ASCII without regard to case, the values UTF-8, and a name may repeat. A picture in Ogg is `METADATA_BLOCK_PICTURE`, a FLAC picture block in base64; FLAC has its own PICTURE block.
- **MP4 atoms (M4A):** `(c)nam`, `(c)ART`, `(c)alb`, `(c)day` (the atoms whose first byte is 0xA9), `aART`, `trkn`, `disk`, `cpil`, and other names as `----:com.apple.iTunes:<name>`.

MusicBrainz's names, as its own tagger writes them:

| Field | ID3v2 | Vorbis | MP4 |
|---|---|---|---|
| Release id | TXXX:MusicBrainz Album Id | MUSICBRAINZ_ALBUMID | iTunes: MusicBrainz Album Id |
| Release group id | TXXX:MusicBrainz Release Group Id | MUSICBRAINZ_RELEASEGROUPID | iTunes: MusicBrainz Release Group Id |
| Artist id | TXXX:MusicBrainz Artist Id | MUSICBRAINZ_ARTISTID | iTunes: MusicBrainz Artist Id |
| Album artist id | TXXX:MusicBrainz Album Artist Id | MUSICBRAINZ_ALBUMARTISTID | iTunes: MusicBrainz Album Artist Id |
| Recording id | UFID of MusicBrainz | MUSICBRAINZ_TRACKID | iTunes: MusicBrainz Track Id |
| Release track id | TXXX:MusicBrainz Release Track Id | MUSICBRAINZ_RELEASETRACKID | iTunes: MusicBrainz Release Track Id |
| Release type, status | TXXX:MusicBrainz Album Type, Album Status | RELEASETYPE, RELEASESTATUS | iTunes: the same names |
| Media, barcode, catalogue | TMED, TXXX:BARCODE, TXXX:CATALOGNUMBER | MEDIA, BARCODE, CATALOGNUMBER | iTunes: MEDIA, BARCODE, CATALOGNUMBER |
| ISRC, compilation | TSRC, TCMP | ISRC, COMPILATION | iTunes: ISRC; `cpil` |
| Totals | TRCK and TPOS "n/total" | TRACKTOTAL and TOTALTRACKS, DISCTOTAL and TOTALDISCS | `trkn`, `disk` |

The trap: in Vorbis comments, `MUSICBRAINZ_TRACKID` is the recording's id, not the release track's.

### Reading

Tags are read through ffprobe, as now. The probe's map (`src/probe/axis-probe-map.c`) is extended to keep values, not only their presence: the track and disc numbers with their totals (read from "4/9" or from separate totals), the ids of the release, the release group, the recording, the artist, the album artist and the release track, each checked as a UUID, the ISRC (twelve letters and digits), the date and the original date. The names already match without regard to case. Every value keeps the probe's bound on a tag's length.

Checked at stage 1c's start with ffmpeg 9.0.3 (A11), on tones that `tests/fixtures/probe/record-music.sh` makes: ffprobe names an ID3 TXXX frame by its description alone ("MusicBrainz Album Id"), and keeps TSRC as "TSRC"; it gives a Vorbis comment's TRACKNUMBER as "track", DISCNUMBER as "disc" and ALBUMARTIST as "album_artist", and other names as they are written; an Opus file's comments are on its stream, not its container. It does not show an ID3 UFID frame at all, and MusicBrainz's tagger writes an MP3's recording id only there, so the recording id of an MP3 is not read, and its matching rests on the rest of the evidence (section 6). The map still reads the forms "TXXX:" and "----:com.apple.iTunes:" before a name, which ffprobe may give; ffmpeg cannot write an MP4 freeform atom, so that form is tested from text alone.

### What Axis writes

Axis writes the fields it owns, from MusicBrainz and the matched release:

- **Identity:** the MusicBrainz ids of the release, the release group, the recording, the release track, the artists and the album artists. With them, every later match is exact.
- **Artists:** the track artist is the track's artist credit, the names with their joining phrases ("feat."). The album artist is the release's credit, or "Various Artists" with the compilation flag. Vorbis comments also carry each name in `ARTISTS` and `ALBUMARTISTS`; ID3v2.3 has no repeated values, so names are joined with "; ". Sort names (`artistsort`, `albumartistsort`) come too. The album artist is written by the artist's own name in MusicBrainz, so that one artist's albums land in one folder, and the track artist as credited (open question 3).
- **Numbers:** the track number on its disc with the total of that disc, and the disc number with the total of discs.
- **Titles and dates:** the track titles of the release; `date`, the release's date, and `originaldate`, the group's first release. ID3v2.3 keeps only the original year.
- **Release facts:** the release type and status, the media, the barcode, the catalogue number and the label, the ISRC.
- **The cover:** below.

It keeps every other tag as it is: genre, comments, ratings, ReplayGain and lyrics among them. Axis never clears a file's tags as a whole.

- **MP3:** ID3v2.3 with UTF-16 text, which every hardware player is believed to read (A12). MusicBrainz's own tagger writes ID3v2.4 by default and offers 2.3 for players that have trouble with 2.4. An ID3v1 tag is removed when Axis writes, since it would contradict the new tag. Question 8.
- **FLAC, Ogg Vorbis and Opus:** Vorbis comments, with both forms of the totals.
- **M4A:** MP4 atoms.
- **Various Artists:** the album artist "Various Artists" and the compilation flag.
- **The cover:** the matched release's own front first, and the group's front only when the release has none, since a group's front is not always the cover of that release. At 1200 pixels at most and 2 MB at most (the scene rules cap an embedded picture at 2 MB), as a JPEG, embedded as the front cover. It replaces a front cover that the download had only when it is not smaller; other pictures stay.
- **Values from MusicBrainz are untrusted:** each is valid UTF-8, without control characters, and at most 1,000 bytes; a picture is checked as a JPEG or a PNG of at most 2 MB and 4,000 pixels a side before it is given to the writer.

### Writing safely

A tag is written by a helper of Axis's own, `axis-music-tag` (`clients/music-tag/`), never inside `axisd` or `axis-worker`:

1. The file to tag is a copy in the volume's work area, on the same file system as its destination. For a download, it is the work file the import makes anyway; for a file in a library (stage 6), a copy made for the purpose.
2. The helper runs in the helpers' sandbox under the probe profile: no network, no file opened by name for writing, the copy given as a descriptor to read, one descriptor to write the result into (`.axis-tag-<file id>-<token>` in the work area), the fields on its standard input in a bounded line format (at most 64 KiB), and the picture as a third descriptor (at most 2 MB). Limits: 60 seconds, 512 MiB of memory, and an output at most 8 MiB larger than its input.
3. Inside, the helper reads the copy into a memory stream, writes the fields through TagLib's property interface and the picture through its complex properties, and writes the stream's bytes to its output (A13).
4. The daemon probes the result: the same codec, channels, sample rate and duration to the sample. Then it checks that the audio is unchanged: for FLAC, the MD5 of the decoded audio that the STREAMINFO block holds is the same before and after (A14); for the others, a hash of the audio packets, read by a stream copy with ffmpeg in the sandbox, is the same (A15). For MP3, the frame that holds the encoder's delay and padding is still there, so that gapless playback holds (A16).
5. The result is flushed, then renamed to its place in one step through the volume write layer: to its new name in the library for a download; over the file for a file in a library, whose original goes to the recycle folder for two days, as any replaced file does.
6. The file's tags are `axis`, and the album's history records what was written.

When the helper cannot run at all (it is missing, it cannot load TagLib, its self-test fails), every write of tags waits: a download's files are filed as they came, with their tags `pending`, and one notice for administrators names the helper and links to Helper programs, as Books' converter does. No file is marked as one that cannot be tagged. When the helper fails on one file, or a check after it fails, a download's file is filed as it came, with its tags `pending` and the reason on the album's page, and a library's file is left as it is. A file whose tags are `pending` is tagged by the next run of the job `music.tag-check`, once a day, and after a new version of the helper.

### The library, and its licence

| Library | Formats | Licence | Fit |
|---|---|---|---|
| TagLib 2.x, with its C binding `tag_c.h` | MP3 (ID3v1 and v2), FLAC, Ogg Vorbis, Opus, MP4, APE, WavPack, WAV, AIFF, DSF, DFF, ASF and more | LGPL-2.1 or MPL-1.1 | A property interface for any key, complex properties for pictures, memory streams. Written in C++ (A17). |
| libFLAC | FLAC only | Xiph's licence, BSD-like, for the library | Uses padding to avoid rewriting a file. One format. |
| FFmpeg, the program | All | LGPL-2.1 or later by default | In the image already. Writing tags is a remux into a new file, with a risk of losing frames or the gapless frame (A16). |
| mutagen | All | GPL; Python | Not for C. |

**Recommended: TagLib, in the helper.** The precedent is libmobi in `axis-book-convert` (Books stage 2c): another project's parser of hostile files, kept out of the daemon by the sandbox, linked only by a helper of Axis's own, fuzzed by Axis. The project takes TagLib under the LGPL-2.1, links it as a shared library by the helper alone, ships its licence texts and notice in the image, shows its notice on Helper programs, names it in `COPYRIGHT`, and keeps the source of the version in the image available as Books does for libmobi. That an LGPL-2.1 library can be linked by a helper of an AGPL-3.0-or-later program in this way is the project's reading, by analogy with libmobi, and not a legal opinion; the owner confirms it before an image with TagLib is published. Whether the image takes TagLib from Debian's packages or from a pinned submodule is read when stage 1c starts (A18). Question 7 asks the owner to choose the library.

**The alternative** is an `ffmpeg` remux: no new library, but less control over the frames it writes, and the check that nothing else changed is needed either way.

The helper's design is written as its own section of this document before any code, and reviewed by someone who did not write it (task 3.1).

## 9. The player (stage 2)

### What Axis has

- `GET /library/file/:id/play` serves an indexed audio or video file with byte ranges: 200 with every byte, or 206 with the range asked, `Accept-Ranges`, the file's content type, `Cache-Control: no-store` and `X-Content-Type-Options: nosniff` (`openspec/specs/file-preview/spec.md`, `src/web/axis-web-preview.c`). It reads through the volume guard, for administrators.
- A file's page has a Play card with an `<audio>` element for sound, and says from the probe's record when most browsers probably cannot play the file.
- `POST /library/file/:id/play-link` makes an expiring link for an outside player.

### An album's tracks

An album's page lists its release's tracks. Each track that has a file gets its own player:

- `<audio controls preload="none">` with one `<source>` whose `src` is the file's play address and whose `type` names the format (`audio/flac`, `audio/mpeg`, `audio/ogg; codecs=opus`). `preload="none"` keeps a page of twenty tracks from loading twenty files.
- The content inside the element, which only a browser without audio shows, says so and offers the track's play link.
- A track without a file shows its title and length and "Not in the library".

### What browsers play

What the browsers' documents and their tables of support say, believed and not tried by the project (A19):

| Format | Chrome | Edge | Firefox | Safari on macOS | Safari on iOS |
|---|---|---|---|---|---|
| MP3 | Yes | Yes | Yes | Yes | Yes |
| AAC in M4A | Yes | Yes | Yes, through the system | Yes | Yes |
| ALAC in M4A | No | No | No | Yes | Not stated |
| FLAC | Yes | Yes | Yes | Yes | The two tables disagree |
| Opus in Ogg | Yes | Yes | Yes | From 18.4 | From 18.4 |
| Vorbis in Ogg | Yes | Yes | Yes | From 18.4 | From 18.4 |
| WMA, APE, WavPack, DSD | No | No | No | No | No |

The daemon never encodes in its own process, so a live transcode is not an option. A track of a format that most browsers are believed not to play (APE, WavPack, WMA, DSD everywhere; ALAC outside Safari) says so in words on its row, and offers its play link for an outside player. The album offers **Play in another player**: a `POST` that makes an `.m3u` list of the album's play links, in order, for VLC or any player that reads one. The links expire as a file's play link does. A short preview copy made by a worker, as a conversion's trial is played today (`/conversions/:id/play`), is a possible later step, not part of this change.

### One track after another

Each track's player carries `hx-trigger="ended"`, `hx-get` of the next track's player and an `hx-swap` that puts it in place with `autoplay`. When a track ends, htmx asks for the next track's player and swaps it in. This is htmx, which the pages already load; there is no script of Axis's own. Two points are not confirmed and are tried in Chrome, Firefox and Safari before the stage is merged (A20):

1. whether htmx hears `ended`, an event that does not bubble, when the trigger is on the element itself; and
2. whether an element swapped in after the person pressed Play on another may start by itself. The browsers allow sound once a person has interacted with the site, and also name "created during page load" among the conditions for `autoplay`.

If either fails, the next track's player appears, ready, and the person presses Play. The page says which happens in the browser it was tried in, and the guide page says so for each browser.

### As built (stage 2)

- The player code is `src/modules/music/axis-music-player.c`; the pieces that look at a file (what the probe holds, the type of the format, the note for a format a browser cannot play, the link's address) are in `src/web/axis-web-preview-pages.c` (`axis_web_preview_audio_*`, `axis_web_preview_play_address()`), so that Music writes no second stream route and no second limit of streams: a player's `src` is the file handler's `/library/file/:id/play`.
- A song's file is matched to a track of the counted release by `music_file.track_id`, else by the recording's MusicBrainz id. The probe's record is used when it has read the file, else the file's name and the codec that the import stored.
- An ALAC song keeps its player, with the note that only Safari plays it; APE, WavPack, WMA and DSD get no player and the button **Make a link for a media player**.
- Each player has the id `player-<track>`. One with a song after it that has a player carries `hx-trigger="ended"`, `hx-get` of `/music/albums/:id/songs/:track/player`, `hx-target` of the next one's id and `hx-swap="outerHTML"`; the route answers the next player alone with `autoplay`.
- **Play in another player** is `POST /music/albums/:id/play-list`: an `.m3u` of absolute addresses of the links (`#EXTINF` with the length and "artist - title"), `no-store`, an attachment, audited. The links end after `AXIS_WEB_PREVIEW_LINK_S` (4 hours) and with a restart.
- Players are for administrators: a person who is not one sees "In the library" for a song, with no player, no list and no address of a file. Nothing is tried in a browser (A20 stays open).

### Who may play, and the load

- Administrators, as the file preview is today. A household member may play once the switch that lets a person read books, or one of its own, covers music (question 5).
- The players share the preview's limit of streams at once. A page loads no audio until Play is pressed.
- The answer is the preview's: the type of the format, never sniffed; ranges of one span (whether the handler answers a request of several spans, which browsers are believed not to make, is A21); the content security policy as it is, since the preview already plays audio from Axis's own address.

## 10. Telling Navidrome (stage 3)

### Why Navidrome

The owner decided on 2026-12-24 that Axis speaks the Subsonic API itself (stage 14), and that it also supports Navidrome, first. Navidrome is a music server under the GPL-3.0 that speaks the Subsonic API with the OpenSubsonic extensions, reads MusicBrainz ids from tags, never writes to the files, and watches its folders, with a wait of 5 seconds by default (measured, A22; see "As measured" below). Many phone apps speak to it. A household that runs Navidrome beside Axis can listen on a phone from the day Axis files its first album.

### What Axis does

Navidrome is a third kind of media server in `src/compat/`, beside Plex and Jellyfin, through the same server-neutral notify layer (`src/compat/axis-compat-notify.h`). It gives no evidence of devices: only the rescan.

- **The connection:** an address (with a base path, as for any client), and the credential of a Navidrome administrator: an API key, when Navidrome offers OpenSubsonic's API key extension, which needs no user name; otherwise a user name and a password for Subsonic's token sign-in, in which each request carries the MD5 of the password and a salt that Axis picks (A23). The key or the password is a secret setting, kept and shown as any secret setting is.
- **The libraries:** Axis asks Navidrome for its music folders (`getMusicFolders`), and the form asks, for each Music library folder of Axis's, which Navidrome library holds it and where Navidrome sees it, through the path map of the notify layer.
- **The request:** after Axis files, tags, renames, converts or removes music, the folder that changed is recorded and, once it is quiet, sent as `startScan` with `target=<library id>:<folder>` for that folder, which Navidrome is believed to take for an administrator (A24). It is sent as a POST with a form body where Navidrome offers OpenSubsonic's `formPost` extension, so that the credential is not in an address; otherwise, for a user name and a password only, as a GET with Subsonic's token and salt, whose address is never logged and is blanked in every message, and never with an API key (A25; see "As measured"). Events for one folder merge, and a failed request is tried again as for Plex and Jellyfin.
- **Order with Axis's own writes:** Navidrome's guide asks that tags and moves not be changed in one step: retag, rescan, then move and rescan. The plans of stage 6 send a rescan after each step.
- **Navidrome's ids:** Navidrome builds an album's id from `musicbrainz_albumid` when a file has one. Writing ids into files that had none may change its ids for those albums, and with them stars and play counts (an inference, A26). Stage 3's live test checks it on a made-up album, and stage 6's plan says so, before a run, to a person whose Music folders a Navidrome serves.

### Where to get it, and the check

- The form says where a Navidrome administrator makes an API key, or that a user name and password of an administrator are needed, links to Navidrome's page about it (its host added to `NAMED_HOSTS` with the code), and recommends a Navidrome user made for Axis.
- "Test the connection" asks `getOpenSubsonicExtensions` (which version, which extensions), then `ping`, then whether the user is an administrator (`getUser`, after `tokenInfo` for a key), then `getMusicFolders`, and says what came back in one sentence: the libraries and the version, or what to change.
- A check outside the gates, `make check-navidrome`, runs a real Navidrome in a container with made-up music, as `make check-jellyfin` does for Jellyfin.

### As built

Where the build differs from the text above, or fixes what it left open:

- **No base path.** The address is an origin (`http://host:port`), as for Plex and Jellyfin: the origin parser takes no path. A Navidrome behind a path is not supported.
- **Which credential.** A user name in `compat.navidrome_user` means the token sign-in with the password in `compat.navidrome_token`; no user name means that setting is an API key. The test of the connection reads `getOpenSubsonicExtensions` (which takes no credential) first, and with a key and no `apiKeyAuthentication` it says so and sends nothing that would only be refused.
- **The libraries** are read by the test of the connection and kept in `navidrome_library` (id and name). Navidrome gives no folders for them, so the form asks for each Music root the library (`navidrome_root`) and where Navidrome sees the root, which is a path map entry of the `navidrome` kind. A library that is no longer listed is dropped with its choices at the next test. Migration `20261226040003_music_navidrome.sql`.
- **Routing.** A kind marked `music_only` (Navidrome) is recorded and sent only for a folder inside a Music root; Plex and Jellyfin are recorded for every folder, as before. The poll, the history import and the verdicts skip it, and the Player compatibility pages have no Navidrome card. Its failures raise the existing `compat.failing` notice, which links to the Media servers step, where its row is.
- **The request** is `AXIS_HTTP_SUBSONIC_METHOD` to one of six fixed paths (`ping`, `getMusicFolders`, `startScan`, `getScanStatus`, `getUser`, `tokenInfo`), a pinned request of `src/core/axis-http.c` as the rescan and the sign-in are, with fixed fields in a fixed order (`target` up to `AXIS_HTTP_SUBSONIC_MAX_TARGETS`, 50, times; `username` for `getUser` alone). After the first failure to reach the server, the rest of the batch is marked "Not tried" and costs no request, so a down server costs one deadline.
- **Recording** is by `axis_compat_notify_record`. An album filed, restored or renamed already reaches it through the import code; tagging, renaming of music and removal of files are not on main yet, and each calls it where it changes a folder.

### As measured (review of pull request 205)

Measured on 2026-12-26 against `docker.io/deluan/navidrome:0.66.0@sha256:3df0fca81d2b81d3ccff31ab654dff091f87925aaf88ff1724fc4a6baed2e04f` (the image index; its linux/amd64 manifest is `sha256:a8be146ef3f85378c6fa7797b0f86f2d426d4c5d38c67fb3e239dde95346994d`; `serverVersion` "0.66.0 (759695ae)"), run rootless on 127.0.0.1 with music made by ffmpeg's lavfi sources, and for the target form also against `docker.io/deluan/navidrome:0.58.0@sha256:2ae037d464de9f802d047165a13b1c9dc2bdbb14920a317ae4aef1233adc0a3c` ("0.58.0 (9dbe0c18)"), with Navidrome's source of v0.66.0 read beside it. `make check-navidrome` runs the 0.66.0 image and asserts the points marked "checked".

- **A22, the watcher.** With the defaults, the log says "Watcher started for library", `WatcherWait` is 5 s, and an album written into the folder was listed 5.2 s later with no request. With `ND_SCANNER_WATCHERWAIT=0` the debug log says "Folder watcher is DISABLED". The scheduled scan is off by default ("Periodic scan is DISABLED"; the setting is `ND_SCANNER_SCHEDULE`, not the `ND_SCANSCHEDULE` that the first `up.sh` set). Checked: with the watcher off, two albums added are not listed after 8 s.
- **A23, the credential.** 0.66.0 lists the extensions `transcodeOffset`, `formPost`, `songLyrics`, `indexBasedQueue`, `transcoding`, `playbackReport`, `topSongsByArtistId` and `apiKeyAuthentication`; 0.58.0 lists `transcodeOffset`, `formPost` and `songLyrics`. An API key (made through Navidrome's own API as a player's key, `nds_` and 22 letters and digits) signs in alone, as `apiKey`; `tokenInfo` names its user. Subsonic's token sign-in (`u`, `t`, `s`) works. Checked, both.
- **A24, the target.** `startScan` takes `target=<library id>:<path>`, the path relative to the library's folder (`1:Artist/Album (2001)`) or absolute as Navidrome sees it (`1:/music/Artist/Album (2001)`, which Axis sends); each scans that folder alone (`scanType` "quick-selective"). The value is split at its first colon, so a colon in a folder's name is taken, and so are "+" and "&". A path that does not exist, or one written as absolute from the library's folder (`1:/Artist/...`), is answered "ok" and scans nothing (the log says "Target folder does not exist"). `target` may come several times in one request, and each folder is scanned. An unknown library is error 70, "Library with ID 9 not found", and it refuses the whole request, good targets with it; a target without a colon is error 0. Checked: the folder told of is listed, and an album added beside it is not.
- **Finding 9, the version.** Navidrome reads `target` from v0.59.0 (its source). 0.58.0 answers "ok" to a `startScan` with a target, logs "Triggering manual scan", and scans every library: an album that was not named appeared. Axis tells the two apart by `getOpenSubsonicExtensions`, which takes no credential: its answer has `type` "navidrome" and `serverVersion`. Axis asks nothing with the credential of a server that does not say it is Navidrome, or whose version is not 0.59.0 or later (`axis_compat_navidrome_version_ok`), and says which version it needs.
- **Finding 1, a scan during a scan.** Three `startScan` calls 20 ms apart were each answered "ok" with `scanning: true`; only the first album was scanned, and the log says "Scanner already running, ignoring request" and "Error scanning: already scanning". `startScan` answers once the scan shows as started (it waits up to 3 s). So Axis sends the folders of a run in one request (up to 50 targets), and before each request asks `getScanStatus` until no scan runs: up to 10 s for a scan that ran when the run began (`navidrome_busy_wait_ms`), then within the run's budget. A folder that could not be sent because a scan ran is not tried and waits a minute (`AXIS_COMPAT_NOTIFY_DEFERRED`). A folder is Sent only when the request that named it was taken. A small race stays: a scan that Navidrome's own watcher or a person starts between the answer of `getScanStatus` and the `startScan` drops Axis's request, as it did before the fix, and Axis does not see it.
- **A user who is not an administrator.** `startScan` is error 50, "User is not authorized for the given operation" (0.66.0 routes it through `adminOnly`); `getScanStatus` and `getMusicFolders` are allowed; `getUser` of the user's own name answers `adminRole` false (true for an administrator). So the test of the connection asks `getUser` (with a key, of the user that `tokenInfo` names) and fails, saying to turn on the user's administrator switch; and error 50 at a scan is the server's failure, not one folder's. Checked: the test fails so for such a user.
- **A25, the form.** `formPost` is offered by 0.58.0 and 0.66.0. Navidrome logs the address of each request with its query, with `t`, `s`, `p` and `apiKey` written as "[REDACTED]" by default; a POST logs the path only. A reverse proxy in front of it redacts nothing. So Axis sends an API key only in a form's body: with no `formPost` it sends no key at all, and says so (the test of the connection and the job, the same guard). Without `formPost`, a user name and a password go as GETs with Subsonic's token and salt in the query, as Subsonic defines them; the password itself never. Every Navidrome from 0.59.0 measured offers `formPost`, so the GET is for a server that would have to remove it. Checked: every request with a credential was a POST, and no request line holds the key, the password or a token.
- **A26, ids.** A `MUSICBRAINZ_ALBUMID` written into the files of an album that had none, and a scan of its folder, gave the album a new id, and the old id answers "Album not found"; the album's star, its rating and its play count moved to the new id (the log says "Refreshed album annotations"). A song's id and its star and play count did not change. So the inference of A26 that stars and play counts are lost is false for 0.66.0; a client that keeps an album's id (a phone app's cache, a playlist by id) still sees it change. Checked: a new id, the old one gone, the star and the rating on the new one.
- **The libraries** are listed as an array of objects whose `id` is a number (`{"id":1,"name":"Music Library"}`), an array even for one library. An "ok" without that array (missing, an object, empty, or without a usable id) is "Navidrome answered without its libraries", and the libraries and choices kept stay.

### As built after the review

- **Failures.** A folder that Navidrome refuses (an error other than of the credential or of a user who may not scan, or an HTTP error for that request) fails alone: a request of several folders that is refused is sent again a folder at a time, which counts no try. Three folders refused in a row stop the run, and the server counts as failing. Rows are taken by their tries first (`ORDER BY attempts, id`, for every kind), so a folder that keeps failing goes behind the others.
- **The budget.** A run gives Navidrome at most 2 minutes (`navidrome_budget_ms`); the folders it did not reach wait for a later run without a try counted, so a slow Navidrome cannot hold the queue `compat`, which the poll and the history share, for longer.
- **The notice.** Navidrome is never polled, so `compat_state.failing_since` (in the same migration) keeps the first failure of the current run of failures, and `compat.failing` measures from it, with the wait of `AXIS_ATTENTION_SERVER_WAIT_S`, and says the tries that failed. Plex and Jellyfin keep their measure, from the last poll that worked.
- **A choice of a library** is checked whole before anything is written, and then written in one transaction: a refused form changes nothing.

### Notices

The notice of a media server that refuses its credential or does not answer is the notify layer's, as for Plex and Jellyfin, and links to the server's row on the Media servers page.

## 11. The music already there, and the import folder (stage 4)

### What recognition does

Axis reads the probed files of each Music library folder that Axis keeps and recognizes their albums, as Books stage 3 recognizes books (owner, 2026-12-24). It adds the artists, albums and songs it is sure of to Axis as entries, and it writes nothing to the files: no tag, no name, no cover, no folder. An unsure album is held with one question.

The identification owner of the kind `album` (`src/modules/music/axis-music-identify.c`) groups and reads:

1. **Grouping.** The files of one folder are one album, with disc subfolders joined, as at import. Loose audio files in an artist's folder or at the library folder's top are each a song on their own.
2. **A release id** in the tags, shared by the album's files: the release is looked up (one request) and the files assigned to its tracks.
3. **A release group id** in the tags: its releases are the candidates.
4. **The artist and album tags:** MusicBrainz's search of release groups by album and artist, keeping only a group credited to an artist of the same name by the rules of section 5; its releases are the candidates.
5. **The folders' names,** read by the music name reader: `Artist/Album (Year)`, `Artist - Album`, and the forms of section 7.
6. **A loose song:** its recording id in the tags, then its artist and title tags searched as a recording; its album is chosen as a single song's is (section 16).

### When Axis is sure, and when it asks

- **Sure:** one group fits, and the files assign to the tracks of one of its releases with an album's distance below 0.20 and no track above 0.40. A file already in a library is judged against these limits only, as Lidarr judges one: missing tracks are no fault here. The album is added with what it has: In library when every song of the release has a file, otherwise Partly in library. Its switch "Get the missing songs" is off (owner, 2026-12-24).
- **Asked, narrowly:** two groups fit alike (a studio album and its deluxe group); the tags name one album and the lengths fit another; one or two tracks fit by length and not by title. The album waits on the Music on disk page with its question. Each is one notice, "Waiting for you", that names the album's folder and links to its row; notices of this kind are grouped as the notice layer groups notices of one kind.
- **Not recognized:** nothing fits, or MusicBrainz knows nothing of it. The folder is listed as not recognized, with what was read, and no notice. A person can search for its album by hand and link it.

### What is added

- `music_artist` for each artist, and `music_artist_folder` for the folder the albums are in, so that later albums go there.
- `music_album`, with `added_how` `on_disk`, the switch off, the library folder it is in, and the default format profile (`music.default_profile`) for any song fetched later.
- `music_file` for each file, its tags `own` and how it came `identify`.

A file is read once for each name, size and inode, as Books reads its files, and read again when it changes.

### The cost, and the order

MusicBrainz is asked at one request a second. A folder with release ids costs one or two requests; one without costs a search and the releases of each candidate, about three to five. A library of 2,000 albums with release ids is recognized in about an hour; one without ids may take several. The run is a job that keeps its place, shows its progress on the Music on disk page, reads albums with release ids first, gives a person's searches the first token of each second, and starts over where it was after a restart.

### Missing songs

The **Missing songs** page (`/music/missing`) lists the albums that are Partly in library and lack only a few songs (at most 3 by default; a filter offers 1, 2, 3, 5 or any; open question 2), with the songs each lacks, its switch, and a box on each row. **Get the missing songs** for the ticked albums turns their switches on. Its confirmation states the outcome: "Axis looks for the 7 missing songs of these 3 albums. Nothing that is there now changes." Nothing on the page is on by default.

### Duplicates, and what is not downloaded again

- Two copies of one album (two folders of the same release group, or two formats) are listed on Duplicates through the module's duplicates hook, with both paths, their formats and sizes. Nothing is removed without a person's word; Delete this copy moves a copy to the recycle folder, and its confirmation says so.
- An album recognized In library is never searched. A request for it is Available. A follow (stage 5) that lists it adds nothing.
- Lidarr's folders are read as any folder. Lidarr's database and settings are never opened (owner, 2026-12-24).

### The import folder

The import folder of the shared layer (Books stage 3) takes music:

- A Music folder may be of the kind import, with its destination (a Music folder that Axis keeps), its format profile, and whether it adds albums that Axis does not have (on by default).
- A file or a folder put there is taken once it has settled, as for books: two looks two minutes apart, its change time two minutes old, and a read lease where the file system grants one.
- Its files are grouped and recognized as above, and checked as a download is (section 6): a file that does not decode, a lossless claim over a lossy stream or an image with a cue sheet waits with its reason.
- A sure album is moved into the destination by the naming choice. Putting files there is the person's permission to move them, not to retag them: their tags are not changed unless the folder's switch **Tag what this folder brings in** is on, which is off by default (owner, 2026-12-24, decision 6).
- An album that Axis has complete: the files wait, listed, with "Axis has this album". An album that Axis has in part: the songs it lacks are filed into its folder, and the others wait as copies.
- An unsure album waits with its question, one notice each, linking to its row on the Import folder page. A partial album is not unsure here: the person brought what they have.
- "Clean up after filing" moves what is left beside a filed album (`.nfo`, `.m3u`, `.sfv`, `.log`, `.cue`) to the recycle folder, and removes folders left empty, as for books.

### As built: recognition (stage 4, its first pull request)

Decided while building it, the conservative way where this section was open:

- **The Music module's own job and tables, not the shared Identify layer.** The shared layer works on units of one file or folder, paces newest first, and shows them on **Identify**; an album is a folder with its disc folders, is paced release ids first, and is shown on **Music on disk** (`/music/on-disk`). `AXIS_IDENTIFY_ROOTS` stays movies, TV and books. The promises are the same: read through a read guard, nothing written to the library, each file read once for each name, size, inode and modification time. Migration `20261226100000_music_identify`: `music_disk_unit` (one row a folder: its stamp, what its files said, its state and why, its candidates, a person's answer or search, its tries in a row and the last problem, and since when the index lost it), `music_disk_file` (what the probe read of each file, at its size, inode and modification time, or why it could not be opened) and `music_disk_root` (the scan each library folder was grouped after). The migration rebuilds the check of `music_event.kind` from the kinds the check has, plus those in use, plus `identified`, so that a kind another branch's migration added before it (stage 5's `followed` and `unfollowed`) is kept; and `music_artist_folder.folder` takes a path of names (`Rock/Bo Sample`).
- **The job** `music.identify` runs on the metadata queue, every minute, at most 30 seconds and 25 folders a run; after each folder, when another job waits on that queue, the run ends (`report.yielded`) and the next run goes on, so a person's job waits at most for one folder. It asks MusicBrainz in the background lane only, except for a folder a person answered or searched for. A run groups each library folder whose last complete scan is newer than its grouping, reads files for at most 20 seconds (the folders a person asked about first), then matches: a person's folders first, then those whose files carry a release id, then the others only once every folder was read, and a folder that has failed after those that have not. No look-up is started once the run's time is up. (A look-up in the background lane can still wait up to a minute for MusicBrainz's budget past that time: the lane's own bound.)
- **A folder that fails waits; nothing blocks the line.** A file that cannot be opened (a permission, `EIO`) is recorded in `music_disk_file.problem`, and its folder waits `AXIS_MUSIC_IDENTIFY_RETRY_S` (10 minutes), twice as long after each further try, at most a day, with the problem shown on Music on disk; after `AXIS_MUSIC_IDENTIFY_ATTEMPTS` (5) tries it is matched with the files that were read, and its reason names the others. A disk that is away is no try of the folder's: it waits, uncounted. A look-up MusicBrainz does not answer (5xx, a timeout, an answer that cannot be read, or a 4xx, which `axis-meta` does not tell apart) leaves the folder waiting the same way, after the others; after 5 tries in a row, and only in a run in which MusicBrainz answered for another folder, it is not recognized (`lookup_failed`) with the problem, and a person may search for its album. MusicBrainz asking Axis to wait, a key or share that is not there, or the run cancelled stops the run without counting. Two folders in a row that MusicBrainz does not answer for end the run: it is away, and no folder is given up on while it is.
- **Grouping.** A folder named `CD1`, `Disc 2` or `Disk 02` under an album folder is that album's (the import's rule), and so is a folder of bonus songs (`Bonus`, `Bonus Tracks`, `Bonus Disc`, `Extras`, `Extra Tracks`). An album tag that ends in a disc (`Copperfen Nights (Disc 1)`, `[CD2]`) is read as the album and that disc. A folder of another name inside an album folder is an album folder of its own, and does not make the album around it songs on their own: the audio files of a folder are songs on their own only when a folder below it holds more audio files than it, or one is named after it (an artist's folder with an album folder inside it), and at the top. Songs on their own are not recognized, make no notice and are not read. A folder of more than 200 audio files is not recognized and not read. A folder whose stamp (its files' ids, sizes, inodes and modification times) changed is looked at again, except one a person called none of these. A folder the index lost is deleted only when no person answered it; one a person answered (and one called none of these) is kept, out of the lists and the counts, for 30 days, and is itself again when it is back.
- **Loose songs are not recognized** (item 6 of "What recognition does" is not built): a folder of singles or mixes stays as it is, quietly. A folder whose files name two albums or two releases, each by a quarter of its files or more, is not recognized and costs no request.
- **Weighing a group** uses the files present only (`AxisMusicFolderFacts.present_only`): a track without a file is no fault, so one or two songs of an album fit it as well as twelve. "Track 3 of 12" is evidence: a release whose track count (or the count of the medium a matched file is on) is the files' total fits it (`AxisMusicAssignment.total_fits`). Of a group's releases the best is the one with the fewest files that are no track, then the fewest that fit only in part, then the one the total fits, then the nearest (by more than 0.005), then the reference release, the earliest, and the one of the fewest tracks: 13 files of a deluxe edition of 15 are the deluxe edition, 12 files that fit both are the standard edition.
- **Sure** is a clean fit and a name: every file a track of the best release by title and length (no track fitting by length only or by title only), distance below 0.20, no track at 0.40 or more; and something beyond the tracks names the group: an id of its (release, release group or recording) in the tags, album and artist tags that agree (one value each, said by at least half the files) and name its title and artist, the folders' names, or a person's search. Of two groups that are each sure, the one whose track count the files' totals fit is taken, else the one their track numbers fit, else the one their ids name; else a person is asked (`two_groups`): an album and the single of its title track with that song alone and no total. A clean fit that nothing names is asked about (`near`, "It may be ..."). **Asked** too: the tags' group id is another than the group the tracks fit (`tags_other`); one or two tracks that fit in part, or one or two files that are no track, when the files that fit well are at least twice those (`near`, `extra`); a person's search whose albums do not fit well (`searched`). **A release id the files do not fit cleanly** is not trusted: its group's other releases and the groups the tags and the names find are weighed with no release id, and what fits is asked about (`release_other`). A tag search keeps at most three groups whose credit is the same artist and whose title is the same; artist names are compared whole ("Sample" is not "Bo Sample"), and Various Artists in any spelling ("VA") names a compilation.
- **Linking** is one transaction that checks the folder is as it was read. A new album gets the switch off, `on_disk`, the default profile, the library folder, `matched_release_id` (the release its songs are counted against) and its own folder: the folder's path, at any depth. The artist is added, and the artist's folder is recorded (a path, `Rock/Bo Sample`) only when the folder the album is in is named after the artist, never a genre's or a letter's. An album Axis manages already keeps its switch, profile and chosen release; its folder is set when it has none, and its counted release only while it has no file. Each file that is a track of the release (its recording id, its title, or its length near) becomes a song (`music_file`, tags `own`, came `identify`) unless the album has a file of that recording already; a folder none of whose files is linked for that reason is a second copy (`second_copy`). A person's "It is X" links only the files that fit and names the others in the folder's reason, so the album's songs stay true. One `identified` event; no search, grab or job of the album is queued.
- **Answers** are written by the page and acted on by the job: `It is X` (only one of the folder's candidates), `It is none of these` (final, kept across scans), and `Search for its album` (not for songs on their own or a folder of too many files). A folder a person linked keeps the link.
- **The notice** `music.on_disk` is one for each folder that waits, naming it and linking to `/music/on-disk?unit=<id>`; more than five make one that counts them and links to the list, which stays one until three or fewer wait, so that it does not turn back into many as a person answers. The reasons the notice ended (`axis-web-attention-reason.c`) tell apart an answer, a second copy, and a folder the scan missed.
- **What the import asks before it files** (requirement 7): besides the album's own folder by its name (`load_unknown()`, its artist's folder at any depth), `load_recognized()` holds an album's import ("File these songs beside them") when a folder of its Music folder that recognition has not linked, that a person did not call none of these and that the index has, holds audio files that no album has, and the folder waits with the album among its answers, its tags name the album's release group, or its tags or its names give both the album's title and its artist, whole names. The hold says which folder and which songs it skips: "File these songs beside them puts 10 songs of the download into that folder, and skips the 2 it has already (...)", and that is what is done: the songs go into that folder wherever it is (`album_artist` may be a path of names, which `axis-import-run.c` checks name by name and walks), and a track the folder has a file of (by what recognition read of it, else its name) is not filed. When the folder has every song of the download, the import is held all the same, saying so, so that the album is not looked for again and again. An album recognized for sure is in Music, so adding it again is refused with the album. (The second review reworked this item: its later downloads ask before they file among the person's songs, below.)
- **Missing songs** (`/music/missing`) lists any album with some songs that lacks at most 3 (filter 1, 2, 3, 5 or any), with its state and its switch; the ticked albums' "Get the missing songs" goes to a confirmation that names each, and then turns on the switches that are off. Anyone logged in sees the list; only an administrator ticks. (Reworked after the second review, below.)
- **Not in this pull request:** Duplicates and "Delete this copy" (task 6.6), and the import folder (6.7). A second copy is listed on Music on disk only, and nothing deletes it. Two folders whose names are not disc names are grouped as two albums even when their tags say Disc 1 and Disc 2 (grouping is before reading); each is recognized as the album. A second folder of an album does not change the album's counted release.

### As built after the second review (pull request 207)

The second review found that what a recognized folder is used for was too trusting: a download could be filed among a person's songs without a question, into the wrong folder, or as second copies. Filing a download's songs into a folder that holds a person's own files is the one place stage 4 writes among a person's music, so it is built once, as follows, and replaces the item "What the import asks before it files" above where they differ.

- **Rule A: never without the person's yes.** The import (`album_decide()` in `axis-music-import.c`) reads the person's folders of the album (`load_person_dirs()`: the sure units of the album, its recorded folder, the folder Axis would file it into in any letters, and the units recognition did not link whose answers, tags or names give the album, as `load_recognized()` did) and weighs every one (`person_dir_weigh()`). When the folder Axis would file into is the person's, or a folder holds songs of the person's that no album has, or files Axis cannot tell, or the album has no folder of its own while the person has songs of it, the import asks (`Plan.ask`) and files nothing. The only yes that counts is the hold's answer for that download, `music_beside` (album, download, how, the question's token), written by `axis_music_file_held()` with `how` `beside` or `own` and kept until the import finishes; or "Get the missing songs" confirmed on a page that named the album's folders (`music_album.missing_folders`, `missing_by`, `missing_at`, written by `axis_music_missing_consent()` against the token of the folders the page showed), and only while the recorded folder is the first of them, Axis would file there, no folder holds songs that no album has or files it cannot tell, and every folder of the person's is one the page named (`plan_consented()`). An answer whose question has changed (the token is of the code and the text, `axis_import_held_token()`) holds again with "Your folders changed since you answered, so Axis asks again."
- **The question and its answers.** `folder_question()` names every folder of the person's and what each holds ("2 of its songs", "1 file Axis cannot tell", "songs of other albums"), the songs it skips, those it holds back, those it files, and what each answer does, where; it is built the same way each time, so that an answer holds while the question is the same, and kept below 1,900 characters by naming at most 30, then 10, then 3 songs in each list and at most 8 folders. Its codes: `music_folder_songs` (File these songs beside them only, when the folder Axis would file into is the person's), `music_folder_either` (both), `music_folder_own` (File the album in its own folder only), `music_folder_has` (nothing to file: every song the download brings is one the person has or may have; no answer files), and `music_folder_doubt` (no folder beyond doubt and the album's own folder is the person's, or more than 8 folders; no answer files). "Beside" is offered only for the recorded folder, the folder Axis would file into, the one folder named for the album, or the one that holds most of its songs (two at least, more than half of the person's songs of it and of its own files), and never for a folder at the top of the Music folder, or one with songs of other albums or named for another album of the artist. "Own" is offered when the folder Axis would file into is not the person's. The hold card offers the answers as buttons, the first filled and the second outlined, each to a confirmation built from the answer (`file_held_done()` with `how`), so that "into the folder of yours" and "into the album's own folder, which it makes" cannot disagree; a `how` the question does not offer is refused.
- **Rule B: the album's folder only beyond doubt.** Recognition chooses the album's folder again after each link (`choose_album_folder()`): a folder an import filed into stays; else the one sure folder named for the album (two so named are a doubt); else the one holding most of its songs as above; never one with a file tagged as another album's (`music_disk_unit.others`), one at the top of the Music folder, or one named for another album of the artist that the catalogue has. Otherwise the album has no folder, and its import asks. A stray song is linked all the same. A folder named for an album the catalogue does not know is not seen as such (a limit): the import still asks before it files there.
- **Rule C: skipping by every song the person has.** Every folder read is weighed against the matched release; a file is the person's song by its recording id, its title, its length, or (in a folder of this album's songs only, untagged, with no title in its name) its number, as "Track 03" and "track03" now give (`axis_music_name_facts()`). A file that cannot be told is listed and holds back every track it could be: its number, the tracks within twice the grace of its length, or all of them when neither is known; the default yes never files a held-back track.
- **Rule D: every sentence true.** A folder that holds audio Axis has not read (the unscanned path) holds the import with `music_folder_unread`, which no answer lifts and which files nothing; once a scan has read the files, Retry the import asks again with them (`test_folder_with_songs_unscanned` now asserts that). The notices of `music_folder_has` and `music_folder_unread` say "have, or may have" and "has not read, cannot be read, or is not as Axis last saw it".
- **Rule E: the folder the person agreed to.** A unit filed beside (`AxisImportUnit.album_beside`) is placed by opening the folder as it is, below the root and on its device without following a link (`open_below()`); only a disc folder in it may be made. Before it files, the run reads the target folder and every person folder (`album_folders_hold()`), its own known by the inodes of the album's songs, the person's files the owner read (`AxisImportTarget.album_person_inodes`) and what this import placed; it holds again with `music_folder_unread` when the folder is absent, holds none of the songs counted, cannot be read whole, or any person folder is absent or holds an audio file that was not counted. No `cover.jpg` is written among a person's songs.
- **Rule F.** A file that this import of the album placed (an `import_file` of an import of the album whose `dest_inode` and path are the file's) is counted as the album's, never the person's, also after a crash and a scan before the import is recorded (`load_dir_files()`).
- **Finding 9.** The rebuild of `music_event_kind` reads each quoted literal of the check whole, a quote written twice included, and writes it again as it is; `test_event_kinds` runs the migration's block on a check with odd kinds and asserts that the check takes every kind the code writes.
- **Get the missing songs** names, for each album, where its songs go ("into your folder ..., beside your songs there", "into its folder ...", or "Axis asks you before it files them") and which it skips, and posts a token of each album's folders; a token that is not the folders' any more shows the confirmation again and changes nothing.

## 12. Following an artist (stage 5)

The owner decided on 2026-12-24 that following is wanted, in the shape of following an author in Books, and that what is rejected is Lidarr's monitoring flags and settings, not following.

- **Follow** on an artist's page opens a form: **All albums, from a list I review** or **Only new albums**; the album types to take (by default studio albums and EPs, as in section 3; question 2); and the format profile and Music folder for what it adds. A follow is a person's choice for each artist, off until chosen.
- **All albums** first shows the artist's reviewed list (section 3), with the types ticked as the follow says, the albums Axis has shown with their states, and adds what the person leaves ticked. After that it behaves as "only new albums".
- **Only new albums** adds nothing at once. It adds a release group of a chosen type whose first release is after the follow's date, when the refresh finds it.
- **The refresh** (`music.refresh_follows`, daily) reads each followed artist's release groups again, spread across the day, and takes at most `music.provider_share` (half by default) of MusicBrainz's requests in any hour, so that a person's searches and recognition go on.
- An album that the follow adds has its switch on, and is Not out yet when MusicBrainz lists it before its date.
- An album that a person said no to (removed from Axis, or left unticked on the reviewed list) is never added by a follow (`music_follow_skip`).
- **Stop following** keeps the albums the follow added. A second button, **Stop following and remove its albums without files**, also removes the albums it added that have no file, and its confirmation lists them; no file is touched by either.
- An album added by a follow is history and an event for plugins, not a notice. A follow whose refresh failed three times in a row is one notice, linking to the artist's page.

Table: `music_follow` (the artist, the mode, the album types, since when, the profile and folder, who followed, the last refresh and its failures) and `music_follow_skip`.

**As built (stage 5).** The decisions that the text above leaves open:

- **The pages.** The artist's page has a card, **Follow this artist**, which opens `/music/artists/<id>/follow`: the mode, the types (a bit set over the groups of an artist's page, 3 by default), the profile and the folder. "All albums" answers the review of the artist's stored albums, as a page of the same address; the list sent back follows. **Stop following** and **Stop following and remove its albums without files** each open a confirmation (`/stop`, `/stop-and-remove`). None of these pages asks MusicBrainz, and none of the posts: the refresh job reads the follow.
- **The refresh.** `music.refresh_follows` runs every hour on the maintenance queue and reads a day's share of the follows (the 24th, at least one), the one read least recently first, where a read of its own that failed counts as its turn (`greatest(read_at, failed_at)`); a follow whose last read failed is tried again after 6 hours. It adds from the list that the read just returned (the ids the fetch gives back), never from the stored albums. A release group is added when its type is taken (an unknown secondary type is kept as `unknown`, among the others), its first release date is after the follow's day (the date in UTC, as Axis has no time-zone setting; a date that is only a month or a year counts from its first day, so a date that might be before the day is not added, and is weighed again at the next read; no date is never after it), Axis does not manage it, and it is not refused (below).
- **The share.** `music.provider_share` is a number of percent (50 by default) of MusicBrainz's 3,600 requests in an hour. A read is given what is left of it (`axis_meta_music_fetch_artist_albums_within()`: at most so many requests, then `AXIS_META_ERROR_SHARE`, having stored nothing). What the follows sent in the last hour is the sum of `music_follow.tried_requests` of those tried in it, kept in the database, so that a restart does not let the job ask more. The share counts the reads of artists' lists only: the jobs that fetch the releases of the albums that a follow adds are the module's ordinary ones, in the metadata queue, as for any album.
- **Failures.** A read that fails for its artist counts against its follow, which goes to the back of the line, and the run goes on: a 404, another 4xx but 401, 403 and 429 (`AxisMetaMusicRead.status`), an answer that cannot be read, the store. A 5xx or a time-out counts once the next follow's read gets an answer; when it is the last read of a run it counts too, as nothing tells it from MusicBrainz's failure. So that one more read can tell, a run reads up to two follows past its share while such a failure waits. The reads of two follows in a row failing that way, a 429 or a 503 with Retry-After, MusicBrainz held back after its failures, paused or off, end the run and count against none of them (their turns stay taken). The share used up and a stop count against no follow. The failures in a row date from the first (`failing_since`), which is the notice's "newest", so a dismissed notice stays dismissed while they go on. The notice names the artist and links to the card on its page.
- **Refusals.** A person's no to an album is a row of `music_follow_skip` for each artist credited on it and each MusicBrainz id its record holds (a merge of two records leaves the kept one with the ids of both), with its title key (`axis_release_title_key()`), type group and year. Removing an album, however it was added, and leaving an album unticked on the reviewed list of a follow of all albums (the form sends back every album it offered) record it (`axis_music_refuse_on()`). It belongs to the artist and the album, not to a follow: it outlives Stop following, and a follow made again keeps to it. No follow adds an album refused by one of its ids, for whatever artist, nor one with the title key, group and year (or no year) of an album refused for the follow's artist, which holds back a group that MusicBrainz made of the same album under a new id. Nor does it add one with the key, group and year of an album Axis manages of the artist, or of one it added before in the same read: two groups of one album are added once. The reviewed list shows a refused album unticked, with why; ticking it there, or adding it from the artist's page, adds it.
- **Two artists that are one.** When MusicBrainz merged a stored artist into another stored one, `axis_meta_music_store_artist()` names the old id among the kept row's former ids before it deletes the other row, and a trigger (`music_follow_artist_merge`) gives the kept artist the follow and the refusals of the one that goes: the follow moves when the kept artist has none; otherwise the kept follow stays and takes the albums the other added.
- **Stop following and remove** removes, of the albums its confirmation listed by name (the post carries their ids), each that is still one the follow added with no `music_file` and no open grab, through the same path as a person's removal (so each is refused). It locks the follow's row and then each listed album's row before it weighs them, so that a file or a download that comes meanwhile waits for it and the album is not lost. The answer lists by name each listed album that stayed, and why; an album the follow added after the page was opened is not removed. It writes no file and deletes none.
- **Not built.** The event for plugins when a follow adds an album (Music has no plugin events yet): the album's History is the record. A button to read a follow at once. A follow's day in a time zone of the installation's (Axis has none).
- **Known limits.** An old album that MusicBrainz first lists with only a recent release has that date as its first release, and a follow adds it. Two different albums of one artist with the same title, type and year are taken as one. A read takes at most `AXIS_META_MUSIC_MAX_GROUPS` (2,000) of an artist's release groups, in MusicBrainz's order.

## 13. Fix tags, and names and folders (stage 6)

This stage writes into files that Axis did not make, so its design is written in full and reviewed before any code. What it holds, from the survey:

### What fixing means

Fixing makes a file's tags say what MusicBrainz says of the release the file was matched to: the fields of section 8. Left alone by default: genre, comments, ratings, ReplayGain and lyrics; Axis never clears a file's tags. Cleaned only as a choice: ID3 tags inside FLAC files, and APEv2 tags in MP3 files.

Fix tags is off until an administrator switches it on (`music.fix_tags`, owner, 2026-12-24). While it is off, an album's page still shows where its files' tags differ from MusicBrainz, in its **Tags** card, and writes nothing.

### Seeing a change before it is written

- **An album's plan** lists each file with rows of the field, the value now and the value after. A changed row is marked in words as well as in colour; unchanged rows are folded. A cover shows the two pictures with their sizes. The head says what will happen: "12 files; 7 fields change; a cover is added."
- Its buttons: **Write these tags**, **Skip this album**, and, for a field, **Keep as it is**, which adds that field to the album's list of tags to keep.
- **A plan for many albums** (an artist's, or a library folder's albums whose tags differ) lists each album with its counts, opens to the album's plan, and runs as a job, album by album, stopping an album at its first error.
- When a Navidrome serves the folder and the plan writes MusicBrainz ids into files that had none, the plan says that Navidrome may give those albums new ids, and their stars and play counts with them (section 10), and recommends one album first.

### Undo

Neither MusicBrainz's tagger nor beets documents an undo. Axis keeps its own:

1. **Byte for byte, for two days.** The file before the write is in the recycle folder, as any replaced file is. Undo renames it back, after checking by its SHA-256 that the file in place is still the one Axis wrote.
2. **By the values, for as long as the record is kept.** Before a write, Axis stores each field it changes with its old value, and the hash of an embedded picture it replaces. After two days, Undo writes the old values back through the same helper, as a new plan that the person sees first. An old picture is kept only while it is in the recycle folder.
3. **A whole run.** Undo of a run undoes each album of it. A file changed since Axis wrote it is not undone, and is listed.
4. **Renames and moves.** The plan records the old paths. Undo moves a file back when its old place is free.

### Names and folders

A **rename plan** brings an album, an artist or a library folder to the naming choice (section 7): each file with its path now and its path after, reviewed by a person, then run as renames within a volume, or as copy, verify and rename steps between volumes. Nothing is renamed otherwise (owner, 2026-12-24). A name that is taken is never written over. Media servers are told after each step: a retag and its rescan, then a move and its rescan.

### Replacing an album's files

The import of a person's grab by hand for an album that has every song is blocked (section 6). This stage gives that import's page **Replace this album's files with these**, a button of the danger kind, set apart, whose confirmation states the outcome: the album's 12 files go to the recycle folder for two days, and the 12 of the download are filed and tagged.

Tables: `music_tag_plan` and `music_tag_change` (a plan, its files, each field's old and new value), `music_move_plan` (each file's old and new path), and the kinds of `music_event` that record them.

## 14. Converting at import (stage 7)

The owner's decisions that this section carries, newest last:

- 2026-12-24: a profile that fetches a lossless release and keeps it as MP3 is first-class, and the part of audio conversion it needs comes directly after the tags stage and before Soulseek.
- 2026-12-25: "MP3 first" prefers MP3 V0 and MP3 320 so that nothing needs converting, and takes lossless only when that is all there is. When a conversion happens, the converted format is MP3 V0. Tags are written with ffmpeg, never TagLib, in pure C, and MP3 tags are ID3v2.3.
- 2026-12-26: a download in M4A is re-encoded to MP3 at import, in place of being filed as it came. It is a rule of the profile, **Convert M4A to MP3**, and the owner's installation has it on.
- With them: a conversion never runs in the daemon's process. It runs on this server's own worker or on a conversion worker, sandboxed, and its result is checked before it replaces anything. An album is one job. A failure of one song leaves the whole album filed as it came, with a plain reason, never half converted. A file that fails a check is never filed in place of its source. This stage converts only downloads being imported; it converts nothing that is already in a library (saving space there is stage 11).

This text replaces the outline that stood here. The outline's other targets (MP3 320, Opus at 128 kbit/s, FLAC at 16 bits), its switch "Convert lossy releases too", its "Converting failed" state with **Try again** and its tags by the TagLib helper are not part of this stage. The targets are deferred: `music_profile.kept_as` accepts their words already (migration `music_search`), and the Format profiles page does not offer them.

The section was reworked on 2026-12-26 after its review found that it could file a song cut short, and would fail about four albums in ten for a quirk of ffmpeg's MP3 muxer ("Independent review" lists each finding and where it is answered). Two rules come from the rework and hold throughout: no record that a file states about itself is trusted alone, and every check compares the result with the source as decoded, never with a number that only the plan holds. Every figure below was measured again for the rework, on generated sound only, with ffmpeg 7.1.6 (`7.1.6-0+deb13u1`, the Axis image 1.1.0) and 9.0.3 (this machine's); the scripts and their outputs stay outside the repository.

### What exists, and what is not built

Read on main at 6926743 (2026-12-25), and again at 6b264a5 (2026-12-26) for the rework:

- **The conversion layer converts video only.** The plan builder refuses an audio profile with `AXIS_CONVERT_REFUSE_NOT_VIDEO` (`src/transcode/axis-convert-plan.c:760-762` and `1214-1218`). The gates say "It is an audio profile; Axis does not convert audio files yet." (`src/transcode/axis-conversion-gates.c:490-492`), and a run says "it is an audio profile." (`src/transcode/axis-conversion-run.c:640-642`).
- **The argument grammar** `axis_convert_args_valid()` (`src/transcode/axis-convert-check.c`) takes the video encoders and `copy`, `aac`, `libvorbis`, `mov_text` and `srt` (lines 77-81), Matroska or MP4 only (464-465), `-ac 2` only (435-436), maps of the form `0:N` (378-381), and the output last (339, 466-467). It requires the head `-nostdin -hide_banner -loglevel error -nostats -progress pipe:1`, the input `-protocol_whitelist fd -format_whitelist <the probe's list> -fd 3 -i fd:`, and the output `-protocol_whitelist fd -fd 4 fd:` (331-339, 366-373). Every argument is of the alphabet of letters, digits and `:=+-_.,/()` (`alphabet_ok()`, line 27), so no tag value passes it. It has no MP3 muxer, no `libmp3lame`, no `-af`, no `-q:a` and no `-metadata`.
- **Other ffmpeg runs open the file the same way, with a list of formats and no forced format:** the video plan (`src/transcode/axis-convert-plan.c:1022-1030`, with `axis_probe_format_whitelist()`), the video checks' measurements (`add_input()`, `src/transcode/axis-verify-measure.c:66-94`, the original on descriptor 3 and the converted file on 4), and stage 1c's tag writer (`add_input()` of `src/modules/music/axis-music-tag.c` on the branch `music-1c-tags`, with the list `mp3,flac,ogg,mov`).
- **The ten checks of a converted file** (`axis_conversion_check_label()`, `src/transcode/axis-conversion.c:45-62`, `AXIS_CONVERSION_CHECKS_VERSION` 3) are those of a video file in a library: the picture's properties, its similarity, the saving.
- **The worker protocol** is version 4 (`src/api/axis-worker-proto.h:68`), whose readers take only their own version and refuse a member they do not know (lines 36-38). Its kinds are `worker.capabilities`, `estimate.sample.remote`, `convert.encode`, `convert.verify` and `disc.assemble`, on the queue `remote`. A worker states the kinds it takes in each claim (`AxisWorkerClaim.kinds`, lines 338-359), not in its register; the header comment at lines 87-93, which says "in its register", is wrong, and the stage's second pull request corrects it. `disc.assemble` was added without a new version, because a worker that does not claim a kind is never given one and a daemon that does not know a kind drops it from a claim. The bounds that a new kind meets: one argument of 1 to 512 bytes of UTF-8 without a control character (`AXIS_CONVERT_MAX_ARG_BYTES`, `convert_arg_valid()` in `src/api/axis-worker-proto.c:1638-1649`), at most 2048 arguments (`AXIS_CONVERT_MAX_ARGS`), a claim's answer of at most 1 MiB (`AXIS_WORKER_MAX_RESPONSE_BYTES`), a worker's request, and so its result, of at most 256 KiB (`AXIS_WORKER_MAX_REQUEST_BYTES`), at most 16 kinds (`AXIS_WORKER_MAX_KINDS`), and a time limit from 60 seconds to one week.
- **The worker's encode** (`encode_once()`, `clients/worker/axis-worker-work.c:615-637`) runs ffmpeg under the sandbox profile `AXIS_SANDBOX_CONVERT` (`src/probe/axis-sandbox.h:79-82`) with the source as descriptor 3 and the output as descriptor 4, and limits the output to the source's size: a larger output is "not smaller". A converted MP3 can be larger than its AAC source, so that limit does not fit.
- **The measured capabilities** are the six video encoders; `aac`, `mov_text` and `subrip` come from `ffmpeg -encoders` alone. No audio encoder is measured. `libmp3lame` appears only in the arguments of a sample (`src/transcode/axis-sample-args.c:114-123`).
- **The import** never waits inside its run: it sets itself `waiting` with a time to look again, and the end of the job it waits for queues it again (the DVD title of `dvd-disc-folders`, `src/import/axis-import-disc.c`, which looks again every 10 minutes, `WAIT_S`). It places only a file that its walk found (`axis_import_open_found()`, `src/import/axis-import-run.c:2126`): the DVD title gets in by being put into the download. Pull request 202 (stage 1c, not merged) adds a second way in: a song written anew with its tags, placed as a copy (`axis_volume_write_written_temp()`, rows of mode `copy` and `move_copy`).
- **The import's recovery keys on the download's file.** `recover()` (`src/import/axis-import-run.c:1558-1824`) settles every placing that a crash interrupted from the row's record: `settle_moved()` (1227) moves a temporary file back to its download name through `open_source_of(run, p->path)`, and `source_still_there()` (1275), `source_holds()` (1331) and `download_holds()` (1380) take the download's path and inode.
- **The DVD title's give-up** of a job that no worker claims tests `queued_at`, the time the job was first queued, against 30 minutes (`give_up_unclaimed()`, `src/import/axis-import-disc.c:1396-1449`), and its room check is `f_bavail x f_frsize` against the output's bytes and a twentieth more (around line 1730).
- **The built-in profiles** of the conversion layer (`src/transcode/axis-profile-builtin.c:55-80`): Keep lossless (FLAC), Space saver for music (Opus at 128 kbit/s, lossless sources only), Maximum compatibility for music (MP3, LAME V0) and Audiobooks. They are profiles of a library folder, for runs. This stage does not use them: what an import converts to is set by the album's format profile (section 4).

### What is converted

| Source in the download | Converted to MP3 V0 when | Lossless source | The original after the import |
|---|---|---|---|
| FLAC, FLAC 24-bit | the format's **Kept as** is MP3 V0 | Yes | Goes with the download, or kept by **Also keep the lossless files** |
| ALAC, ALAC 24-bit, in M4A | **Convert M4A to MP3** is on, or the format's **Kept as** is MP3 V0 | Yes | Goes with the download, or kept by **Also keep the lossless files** |
| AAC-LC in M4A | **Convert M4A to MP3** is on | No: lossy to lossy | Goes with the download; never kept |
| Everything else: MP3, Opus, Vorbis, WavPack, APE, WAV, HE-AAC, AAC outside M4A | Never in this stage | | Filed as it came |

"Goes with the download" is the import's rule for every download today (`axis_import_client_removals()`, `src/import/axis-import-cleanup.c:1546-1600`). Whether a converted album's sources go to the recycle folder for two days first is question 13 of the owner's decisions ("When the sources go", below).

- **The target, MP3 V0:** `libmp3lame` at `-q:a 0`, MPEG-1 Layer III, ID3v2.3, no ID3v1. A 16-bit source reaches the encoder as `s16p` and a 24-bit source as `s32p`, also when its rate is lowered (measured in both versions, A60). No dither is added: MP3 has no bit depth.
- **Rates:** 32, 44.1 and 48 kHz are kept; 88.2 and 176.4 kHz become 44.1 kHz; 96 and 192 kHz become 48 kHz. Another rate (22.05 kHz, 384 kHz) is a reason to file the album as it came.
- **Channels:** one or two. More is a reason to file the album as it came.
- **"M4A"** is a file the probe reads as the MP4 family (`mov,mp4,m4a,3gp,3g2,mj2`) with one audio stream of `aac` or `alac`. An AAC stream whose profile is not LC (HE-AAC, HE-AACv2) is never converted: its decoder's delay differs and was not measured.
- **Only downloads.** The rule applies to the import of a grab, from a search or by hand. It never applies to a file already in a library, to the import folder of stage 4, to an album that recognition added, or to a person's replacing of an album's files (stage 6).
- **An album of mixed formats is converted whole or not at all.** The album's decision refuses an album whose songs are of different families before a unit exists (`src/modules/music/axis-music-import.c:1146-1150`), so FLAC with one MP3, or ALAC with AAC, never reaches a conversion. Within one family, the format that the decision named for the album decides for every song: `profile_takes()` names an album by its largest depth (`axis-music-import.c:1003-1060`), so an album of 16-bit and 24-bit FLAC is "FLAC 24-bit", and the **Kept as** of FLAC 24-bit applies to its 16-bit songs too. A song that cannot be converted refuses the whole unit before anything is queued, and the album is filed as it came with a reason that names the song: one HE-AAC song among AAC-LC songs (both are of the AAC family, so the decision lets them through), or one song at an unusual rate or with more than two channels.

### The rules of a profile

A format profile (section 4) gains three settings:

- **Kept as,** for each accepted format: "As fetched" or "MP3 V0". MP3 V0 is offered for FLAC, FLAC 24-bit, ALAC and ALAC 24-bit only. The column `music_profile.kept_as` exists (migration `music_search`); its check also allows "MP3 320", "Opus 128" and "FLAC 16-bit", which the page does not offer, and an import that reads one of them files the album as it came with "Axis converts to MP3 V0 only".
- **Convert M4A to MP3** (`music_profile.convert_m4a`): every M4A of a download is re-encoded to MP3 V0. It changes nothing at the search: a profile that does not take AAC still refuses an AAC release by its name, and an M4A album comes in through a profile that takes AAC or ALAC, or through a person's grab by hand that set the profile aside. Switching it on asks for a confirmation that states the cost for AAC (the guide's text, below).
- **Also keep the lossless files** (`music_profile.keep_lossless_root`): a Music folder set aside for lossless copies, or none. When it names one, the lossless originals of a converted album are filed there too, under the same naming choice, as a second copy recorded as kept on purpose (`music_kept_copy`), never listed on Duplicates. An AAC original is never kept. The folder:
  - is refused when it is, contains or lies inside any other library folder of any module (the main Music folder among them), a download client's folder, or an import folder; the page names the folder it overlaps. A folder that already holds files is accepted, and its files are left alone;
  - is skipped by recognition (stage 4), so its albums are never added as albums of their own, and is never the folder an import files an album into;
  - is not given to Navidrome by stage 3, and the guide says to keep it out of Navidrome's folders, or each album shows twice.

The built-in profiles ship with every format kept as fetched and the rule off, since lossy to lossy is never a default (`openspec/project.md`, "Audio conversion"), and an upgrade must not start converting what it filed as it came before. The Format profiles page changes these settings of a built-in profile as it changes its wait, and copies a profile. The owner's installation has, by the owner's own setting after the stage is deployed: "MP3 first" with FLAC and FLAC 24-bit kept as MP3 V0, **Convert M4A to MP3** on, and no folder for lossless files ("Decisions for the owner", question 10).

### When a profile changes during a conversion

A person may change the album's profile, or switch the profile's rules, while a unit converts. **The settings at the time of placing win**, because they are the person's last word and the source is still in the download to be filed as it came. Nothing is filed under a rule that was switched off without the album's page saying so.

- **What is recorded.** The plan records the settings that decided it: the album's profile, the format the decision named, that format's **Kept as**, **Convert M4A to MP3**, and **Also keep the lossless files** with its folder.
- **Before the first song is published.** The transaction that marks the unit `placing` reads the album's row and its profile's row with `FOR SHARE` and compares them with the record (check A12). The lock makes a save of the profile wait for that transaction, and a save that committed first is seen by it. When any recorded setting differs, the unit fails with "The format profile changed during the conversion", its outputs are removed, and the import decides the album again under the new settings in the same run: filed as it came when they convert nothing, planned again when they convert otherwise (for example, a folder for lossless copies set meanwhile). The album's page says so in one line: "Filed as FLAC: the profile "MP3 first" stopped keeping FLAC as MP3 V0 during the conversion."
- **After the first song is published.** A change does not stop the placing: every song placed is a checked result, and a half-filed album is worse than either whole one. The album's page states the rules it was converted under and the change: "Converted to MP3 V0 under "MP3 first" as it was at 14:02. Its Kept as for FLAC changed at 14:05." A setting changed back before the placing, or a setting that does not bear on the result (the wait, the refused words), changes nothing.
- **The confirmation.** The Format profiles page's confirmation of a change to these settings says how many imports convert under the profile now, and that an import already placing its songs finishes under the old settings.

### The guide page, outlined

"Convert downloads to MP3", linked from the docs index and from the Music pages of the guide:

1. What Axis converts, and when: only downloads being imported; MP3 V0; the table above in words.
2. Keep lossless downloads as MP3: set **Kept as** to MP3 V0 for FLAC and ALAC in a profile.
3. Convert M4A to MP3. The text, as it stands on the confirmation too:

   > Axis re-encodes every M4A download to MP3 V0 before it files it. It keeps the M4A only when the M4A holds Apple Lossless (ALAC) and **Also keep the lossless files** names a folder.
   >
   > For Apple Lossless (ALAC) in M4A, this is like converting FLAC: the MP3 is made from the full-quality original.
   >
   > For AAC in M4A, this converts one lossy format into another. AAC has already thrown away part of the sound, and the MP3 encoder throws away another part, by different rules. The two losses add up, and they can't be undone. Many listeners hear no difference between AAC at 256 kbit/s and its MP3 V0, but some hear it on cymbals, applause, and similar sounds. The MP3 can also be larger than the M4A.
   >
   > This is your choice. Axis leaves it off. Turn it on when you want every album in MP3, for example for a player that can't play M4A.

4. Keep the lossless originals: **Also keep the lossless files** and its folder, which can't be the Music folder or inside another library folder; keep that folder out of what Navidrome reads, or Navidrome shows each album twice.
5. What is carried over: the tags and the front cover. The gaps between songs stay as the source had them, except that about one song in 25 ends with up to 1 millisecond of the encoder's near silence (Known limits).
6. When a conversion fails: the whole album is filed as it came, and the album's page says why. Nothing is retried by hand in this stage, so an album filed as it came stays in its format until stage 11 converts albums already in a library.
7. When you change a profile while an album converts: the settings at the time of placing win, and the album's page says what happened.
8. Where conversions run: this server's own worker, or a worker of yours; what happens when none can.
9. What happens to the download's files after a conversion (question 13 of the owner's decisions).
10. Known limits: listed below.

### An album is one job

- **The unit** is the songs that this import files for one album, as the album's decision chose them (section 6): 1 to 200 songs (`AXIS_MUSIC_ASSIGN_MAX_TRACKS`). A song the album has already is not converted, since it is not filed.
- **The job** is of a new kind, `convert.audio`, on the queue `remote`, with `max_attempts` 3 and the key `convert.audio:<unit>`. One claim converts every song of the unit, one after another, each into its own output, and one report gives them all.
- **Who runs it:** this server's own worker, which claims the kind (it leaves out only `disc.assemble`), or a worker of a person that registered the download's volume and claims the kind. `axisd` never runs it itself: there is no "on this server, by itself" path, as the DVD title has (`import.disc`). A worker claims the kind only when its ffmpeg lists `libmp3lame` among its encoders.
- **The choice of a worker** is that of the DVD title (`able_workers()`, `src/import/axis-import-disc.c:789-813`), with the kind `convert.audio`, and this server's own worker counts unless it is off (`convert.on_this_server` off, or `convert.checks_where` set to `worker_only`). A worker of a person is preferred by the existing deferral of 30 seconds.
- **No worker that can:** when none is registered, connected and able at the time of queueing, the album is filed as it came with "No worker can convert to MP3: <why>", and one notice for administrators says so (below).
- **Unclaimed for 30 minutes:** a queued unit is given up only after 30 minutes in which it waited with no able worker connected. The clock is the unit's own, `unclaimed_since`: a look of the import (every 10 minutes) that finds the job queued and no able worker sets it if it is empty; a look that finds an able worker, or the job claimed, empties it. The first look at least 30 minutes after `unclaimed_since` gives up, so between 30 and 40 minutes after the last able worker went. A job that went back to the queue (a lost worker, a lost lease) starts the clock at the first look that finds no able worker, never at its first queueing. This differs from the DVD title's `give_up_unclaimed()`, which tests `queued_at`; the DVD title keeps its rule.
- **The work area:** `.axis-work` at the top of the download's volume, made by the daemon with mode 0700 before the job is queued. Each output is `audio-<unit>-<attempt>-<k>.tmp`, where k is the song's place in the unit. `axis_volume_write_work_name_valid()` and the leftovers' accounting of `convert.tidy` learn this form.
- **Each song's size limit** replaces the source's size for this kind: 320 kbit/s over the song's length N / rate (the highest standard rate of MPEG-1 Layer III; LAME at V0 never writes free format, A57), plus the picture's bytes, plus 64 KiB for the tags and the gapless frame. N is bounded first by the length of the song's track in MusicBrainz (Gapless playback, below), so a stated length of hundreds of hours never reaches a limit. An output that reaches it ends with SIGXFSZ, and the song fails as "larger than an MP3 of its length can be".
- **Room, with a bounded wait:** before the job is queued, the volume's free space must hold the sum of the songs' size limits and a twentieth more, as for the DVD title. Without it the import waits and looks again every 10 minutes, for at most 24 hours from the first look that found too little (`room_short_since`); then the album is filed as it came with "Not enough free space on <disk> to convert: 2.1 GB needed, 0.4 GB free". The placing's own room (below) is the import's rule for a copy.
- **Each song's time limits,** a floor and a factor of the song's length: the encode, 120 seconds plus twice the length; the measurements, when the worker makes them, 60 seconds plus the length. ffmpeg past its limit is killed, and the attempt fails with "Song 4 took longer than its limit". The measured speed is about 90 to 115 times real time on one core (A56): a song of 4 minutes encodes in about 2.5 seconds and has 600, so the limit is a ceiling for a hung ffmpeg, not a guess at a slow machine.
- **Each attempt's deadline:** the sum of its songs' limits and 5 minutes, from its claim, recorded on the unit. The import's look ends an attempt past its deadline as a lost lease ends one: the attempt fails and its outputs are removed. For 12 songs of 4 minutes, the deadline is 3 hours and 5 minutes, against about 30 seconds of work.
- **Attempts:** a lost worker, a lost lease, a killed ffmpeg, a deadline passed or an error of ffmpeg ends the attempt, and the next attempt converts every song again under new names. After the third, the album is filed as it came with the last attempt's reason. A check that fails is not tried again: the same bytes give the same result.

### The plan of one song

The daemon makes each song's plan from the source's probe and its gapless facts; the worker runs it as given, after checking it against the same grammar. There are two forms, one for each format, measured in both versions with a FLAC and an M4A of 145530 samples, each with a PNG cover and made-up tags: both give an MP3 that decodes to exactly 145530 samples, with the frames TIT2, TPE1, TSSE, TXXX "MusicBrainz Album Id" and APIC of type 3.

A FLAC:

```
ffmpeg -nostdin -hide_banner -loglevel error -nostats -progress pipe:1
       -protocol_whitelist fd -format_whitelist flac -f flac -fd 3 -i fd:
       -map 0:a:0 [-map 0:v:K]
       [-ar 44100 | -ar 48000]
       -c:a libmp3lame -q:a 0
       [-c:v copy -metadata:s:v:0 "comment=Cover (front)"]
       -map_metadata 0 [-metadata NAME=] ... [-metadata NAME=VALUE] ...
       -id3v2_version 3 -write_id3v1 0
       -f mp3 -protocol_whitelist fd -fd 4 fd:
```

An M4A, of ALAC or AAC-LC:

```
ffmpeg -nostdin -hide_banner -loglevel error -nostats -progress pipe:1
       -ignore_editlist 1 -flags2 +skip_manual
       -protocol_whitelist fd -format_whitelist mov -f mov -fd 3 -i fd:
       -map 0:a:0 [-map 0:v:K]
       -af atrim=start_sample=P:end_sample=E,asetpts=PTS-STARTPTS
       [-ar 44100 | -ar 48000]
       -c:a libmp3lame -q:a 0
       [-c:v copy -metadata:s:v:0 "comment=Cover (front)"]
       -map_metadata 0 [-metadata NAME=] ... [-metadata NAME=VALUE] ...
       -id3v2_version 3 -write_id3v1 0
       -f mp3 -protocol_whitelist fd -fd 4 fd:
```

- **The head and the descriptors** are the video plan's, word for word, so that the worker runs both through the same `encode_once()`.
- **One demuxer, forced.** The video plan and the tag writer pass a list of formats and let ffmpeg probe among them. An audio plan knows its one format from the import's probe, so it names that format alone in `-format_whitelist` and forces it with `-f`: the encode reads the file as the probe read it, and nothing the file names can be opened (`-protocol_whitelist fd`). Measured in both versions: a FLAC opens under `-f flac`, also with an ID3v2 tag before it; an M4A given as FLAC, a FLAC given as MP4 ("moov atom not found") and an HLS playlist named `.flac` given as FLAC each end ffmpeg with exit status 183; an M4A forced as `mov` with the whitelist `flac` ends with "Format not on whitelist", exit status 234 (A59).
- **`-ignore_editlist 1 -flags2 +skip_manual`** are given for every M4A and never for FLAC (the first is the MP4 demuxer's option: with a FLAC input, ffmpeg ends with "Option ignore_editlist not found", exit status 8; A51). Together they make both versions decode every sample that the stream holds, whatever its edit list and wherever its `iTunSMPB` sits (Gapless playback, below). Without `+skip_manual`, ffmpeg applies an `iTunSMPB` that sits before `covr` even with `-ignore_editlist 1`, and the trim cuts the priming twice (the review's finding 4).
- **The trim** is given for every M4A, from P to E = P + N; for ALAC, P is 0. A FLAC has no trim: its N is checked against what it decodes to (check A13).
- `-map 0:v:K` is given when the probe found a picture stream with `attached_pic`: the one whose comment is "Cover (front)", else the first. A video stream that is not an attached picture is a reason to file the album as it came.
- The picture's comment "Cover (front)" makes the APIC frame's type 3, the front cover. Without it, a cover copied from an M4A or from a FLAC that ffmpeg wrote lands as type 0, "Other" (A50).
- `-metadata NAME=` with an empty value removes a tag that `-map_metadata 0` carried (A49).
- Descriptor 4 is a file in the work area, so it is seekable, and ffmpeg's MP3 muxer goes back to write the Xing and LAME frame at the end (an MP3 written to a pipe has no frame and decodes to 147456 samples from 145530, which checks A6 and A10 catch).

**The audio grammar,** `axis_convert_audio_args_valid()`, sits beside the video grammar and is not a widening of it. It takes exactly the two forms above, in that order, and nothing else:

- the head, the input and the output as written, with the same word, `flac` or `mov`, in `-format_whitelist` and in `-f`;
- `-ignore_editlist 1 -flags2 +skip_manual` and the trim exactly when the word is `mov`, and never otherwise; decimals for P, E and K, with P at most 4096 and P < E;
- a rate of 44100 or 48000;
- names of `-metadata` from the drop list and the rename table only with an empty value, and from the rename table and stage 1c's table of Axis's fields only with a value;
- each argument at most 512 bytes (`AXIS_CONVERT_MAX_ARG_BYTES`), so that a `-metadata` pair carries a value of at most 512 bytes less its name and the `=`; a value is UTF-8 without control characters, and every other argument is of the video grammar's alphabet;
- at most 160 arguments and 4096 bytes of arguments for one song.

Only a renamed tag and Axis's own fields are passed by argument. Every other tag, a lyric with its line breaks among them, is carried by `-map_metadata 0` from the file itself. A value that must be passed by argument and does not fit (too long, or with a line break) refuses the unit, and the album is filed as it came with "A tag of song 4 is too long to carry". The daemon checks the grammar when it makes the plan, and the worker checks it again before it runs ffmpeg.

### Gapless playback

A song's gapless facts are its first sample of music, P, and its number of samples of music, N. No record that a file states is trusted alone. Each is bounded twice: at the plan, by the length of the track that the album's decision matched in MusicBrainz; and after the encode, by the count of samples that the source really decodes to, T, before any result can pass.

**Read at the plan,** by a sandboxed `ffprobe` under the probe profile, with the plan's whitelists and forced format and the descriptor only. For an M4A it runs twice:

- run A, as ffmpeg reads the file by default: the stream's codec, profile, sample rate, channels, time base and `duration_ts`; the first packet's `pts` and its "Skip Samples" side data; and the format tag `iTunSMPB`;
- run B, with `-ignore_editlist 1`: the same of the stream and of its first packet.

Measured in both versions on ten M4A files made from one AAC of P 1024 and N 145530 (147456 samples held, 902 of padding), with its edit list kept or hidden, and an `iTunSMPB` atom before `covr`, after it or absent: a file with an edit list shows in run A the first `pts` -1024 and `duration_ts` 145530, and in run B `pts` 0 and `duration_ts` 146554; a file without one shows the same in both runs. Run A's skip of 1024 samples is there also for a file whose `iTunSMPB` ffmpeg applied (an `iTunSMPB` before `covr`, or with no cover), so the skip alone cannot tell the two records apart; the difference between the runs can. ffprobe's answers were the same in both versions.

The rules, by format:

- **FLAC:** N is `duration_ts` at the time base 1/rate (the total samples of STREAMINFO), and P is 0. A FLAC whose STREAMINFO states no length is filed as it came (ffprobe shows `duration_ts` as N/A in both versions).
- **ALAC in M4A,** a rule of its own: P is 0 and N is `duration_ts`, since ALAC has no priming. An ALAC whose run A and run B differ (it has an edit list), or that has an `iTunSMPB`, is filed as it came. Measured: an ALAC that ffmpeg wrote, with a cover and without, shows `pts` 0, no skip, no `iTunSMPB` and `duration_ts` 145530 in both runs, and decodes to 145530 samples in both versions. No ALAC with either record was measured, so none is converted.
- **AAC-LC in M4A:**
  - An edit list is there when run A and run B differ in the first `pts` or in `duration_ts`. Its P is minus run A's first `pts`, and its N is run A's `duration_ts`.
  - `iTunSMPB` is read strictly: a space, then fields of 8, 8, 8 and 16 hexadecimal digits separated by single spaces, then any number of fields of 8 digits. The second field is P, the third the padding and the fourth N. Any other layout is no record.
  - Both present: they must give the same P and N. Otherwise the album is filed as it came, with "The song's two records of where its music starts and ends disagree".
  - One present: it is used, within the bounds below.
  - Neither: the album is filed as it came, with "The song does not say where its music starts and ends, so converting it would add silence between songs".
  - P must be from 1024 (the decoder's own delay of an AAC-LC frame) to 4096; otherwise the album is filed as it came (A54).
  - A time base other than 1/rate is filed as it came.
- **For every format, the bound by MusicBrainz:** the matched track's length must be known, and N / rate must be within the album decision's grace of it: 3 seconds for a CD, a digital release or one that states no medium; 10 seconds for vinyl and live recordings (`AXIS_MUSIC_GRACE_MS` and `AXIS_MUSIC_GRACE_LONG_MS`, `src/modules/music/axis-music-assign.h`). A song outside it, or whose track has no length in MusicBrainz, is filed as it came (question 14 of the owner's decisions). Why this tolerance and not a tighter one: the decision has already accepted these files within it; MusicBrainz's length of a track comes from one release of the recording and can differ from another release's by a second or two (an edit, a longer fade), so a tighter bound would file good albums as they came. This bound is for gross errors: a record that halves a song of 4 minutes, a STREAMINFO of hundreds of hours. The bound by T, below, is for small ones.

**Bound after the encode,** by check A13, from the measurement M1 (below) of the source decoded raw (an M4A with `-ignore_editlist 1 -flags2 +skip_manual`) to its count of samples T:

- FLAC and ALAC: T = N exactly.
- AAC-LC: P + N is at most T, and the padding that the records imply, T - P - N, is below 2048 samples (two AAC frames).
- AAC-LC: the samples that the trim drops are quiet. The RMS of the first P samples, and the RMS of the last T - P - N, each pooled over the channels, is at least 15 dB below the RMS of as many samples next to it that are kept, or below -60 dBFS.

So a result can be shorter than its source's raw decode by at most P + (T - P - N), fewer than 4096 + 2048 samples, and only by samples that are quiet. A result shorter than that never passes.

Measured for the quiet rule in 9.0.3, on two AAC files of P 1024, N 145530 and T 147456 (a hard start, at full level from its first sample; and music-like material), with the true records and with wrong ones:

| Records given | Hard start: start, end (dB below the kept) | Music-like: start, end |
|---|---|---|
| True (P 1024, N 145530) | 47.3, 64.3 | 26.0, 58.5 |
| P 1024 samples too large | 2.5, 64.3 | 3.7, 58.5 |
| P 512 samples too large | 5.1, 64.3 | 5.7, 58.5 |
| N 530 samples too small | 47.3, 4.4 | 26.0, 4.0 |
| N 1000 samples too small | 47.3, 2.8 | 26.0, 2.5 |
| N halved (72765) | 47.3, 0.0 | 26.0, 0.0 |

The rule's reach, by arithmetic: k samples of loud music dropped with 902 of padding put the dropped RMS about 10 log10((k + 902) / k) dB below the kept, under 15 dB for k of 30 or more. So the rule catches a cut of 30 samples (0.7 ms) of loud music at the end, and misses a smaller one. A P too small cannot drop music; it keeps up to 1024 samples of the encoder's near silence at the start, and the lower bound on P is what refuses it. The bounds (P from 1024 to 4096, padding below 2048, 15 dB, -60 dBFS) are assumed until files from iTunes and other encoders are measured (A54).

**The review's example of a truncating record** (finding 1): an AAC-LC in M4A with no edit list, whose `iTunSMPB` says P 1024 and N 72765 for a song that holds 145530 samples of music (147456 in all), matched to a made-up MusicBrainz track of 3.300 seconds at 44.1 kHz.

- At the plan, the bound by MusicBrainz passes: 72765 / 44100 is 1.650 seconds, 1.650 from the track, within the grace of 3 seconds for so short a song.
- After the encode, check A13 fails twice: T - P - N is 73667, not below 2048, and the dropped end is 0.0 dB below the kept samples, not 15. The album is filed as it came, with "Song 1 says its music ends long before its file does", and its M4A is filed with it.
- A song of 4 minutes with a record that halves it fails earlier, at the plan: 120 seconds from its track.

**Why an explicit trim of the raw stream.** Whether ffmpeg applies a record depends on the version, on the record and on where the record sits among the tags. Counts in 9.0.3 / 7.1.6, for one AAC of P 1024, N 145530 and 147456 samples held:

| The file | Plain decode | With `-ignore_editlist 1 -flags2 +skip_manual` | What the plan does |
|---|---|---|---|
| `iTunSMPB` only, no cover | 144628 / 146432 | 147456 / 147456 | Trims 1024 to 146554: 145530 / 145530 |
| `iTunSMPB` only, before `covr` | 144628 / 146432 | 147456 / 147456 | 145530 / 145530 |
| `iTunSMPB` only, after `covr` | 146554 / 147456 | 147456 / 147456 | 145530 / 145530 |
| Edit list and `iTunSMPB` before `covr` | 145530 / 146432 | 147456 / 147456 | 145530 / 145530 |
| Edit list and `iTunSMPB` after `covr` | 145530 / 146432 | 147456 / 147456 | 145530 / 145530 |
| Edit list only, with a cover | 145530 / 146432 | 147456 / 147456 | 145530 / 145530 |
| Edit list only, no cover | 145530 / 146432 | 147456 / 147456 | 145530 / 145530 |
| No record | 146554 / 147456 | 147456 / 147456 | Files the album as it came |
| `iTunSMPB` of N 72765 (P 1024, padding 73667) | 71863 / 146432 | 147456 / 147456 | Check A13 fails |
| Edit list of N 145530 and `iTunSMPB` of N 144000 | 143098 / 146432 | 147456 / 147456 | Files the album as it came |

- The raw decode is the same in every row and in both versions, so the plan's trim gives exactly N whatever the file. A trim given by hand to the last three files gave 145530 too.
- The plan's result lines up with its source: check A9's comparison of the MP3 with the source decoded raw and trimmed gives E(0) of -37.5 and -39.5 dB, E(-1) and E(+1) of -17.6 and -18.3 dB, and a level difference of 0.00 dB.
- In one row the plain decode differs from the review's table, made from other files: the review found 145530 in 9.0.3 for an `iTunSMPB` before `covr`. The plan never uses a plain decode.

**What the MP3 holds, and the count it decodes to.** LAME writes its delay (576) and its padding into the Xing and LAME frame, and ffmpeg's decoder skips the delay and the decoder's own 529 samples and discards the padding. ffmpeg's MP3 muxer writes as padding the last packet's discard plus 529, and a packet discards at most one frame (1152 samples), so the padding written is at most 1681. For a song of N' samples, with r = N' mod 1152, the true padding is 1728 - r when r is 1 or more, and 576 when r is 0 (read from the LAME frames: r 1 wrote 1681 for a true 1727, r 46 wrote 1681 for 1682, r 47 wrote 1681, which is true). So for r from 1 to 46 the padding written is short, and the MP3 decodes to more samples than N':

`E(N') = N'` when `N' mod 1152` is 0 or at least 47; otherwise `E(N') = N' - (N' mod 1152) + 47`.

The extra samples are the end of the encoder's flush: at most 46 (about 1 ms at 44.1 kHz). In a measured song with a hard end, their peak was -38.2 dBFS against -0.9 dBFS in the frame before them.

Measured, with no exception to the formula:

| What | Lengths | Versions | Result |
|---|---|---|---|
| Every remainder at 32, 44.1 and 48 kHz | N = 46080 + r for r from 0 to 1151 | Both: 6912 encodes | 46 lengths in each 1152 decode long, each to E(N); every other length decodes to N |
| Songs of 4 minutes | N = 10368000 + r, r in 0, 1, 46, 47 and 600 | 9.0.3 | As the formula |
| Very short songs | N of 1, 10, 46, 500, 1151, 1152, 1153 and 2305, among others from 1 to 2305 | Both | As the formula (1, 10 and 46 decode to 47; 1153 to 1199; 2305 to 2351) |
| 96 to 48 kHz | Every remainder of N', from an even and an odd N | Both: 4608 encodes | As the formula on N' |
| 88.2 to 44.1, 176.4 to 44.1 and 192 to 48 kHz | Remainders of N' from 0 to 60, 570 to 580 and 1140 to 1151, each with every remainder of N modulo the ratio of rates | Both | As the formula on N' |
| One version's files decoded by the other | 16 files of each | Both | The same counts |

**The count after resampling** is N' = floor(N x out / in + 1/2), rounded half up; in integers, (2 x N x out + in) div (2 x in). For example, 480001 samples at 96 kHz give 240001 at 48 kHz. Then the formula above applies to N'.

**Which way the quirk is met.** The review offered two ways: (a) check A6 expects what ffmpeg writes, or (b) Axis corrects the 12-bit padding field of the LAME frame and its CRC after the encode. Axis takes (a). Check A6 accepts E(N') and also N', so that an ffmpeg that writes the true padding passes too, and no test asserts a figure of one version. Way (b) would make Axis write bytes into the audio, with a check of its own, to remove 1 ms of near silence from one song in 25. The tail is a known limit, and the guide says so.

The checks count samples by decoding, never by ffprobe's duration, which differs between the versions for the same file (3.343673 s in 7.1.6 and 3.300000 s in 9.0.3 for 145530 samples, A47). A player that reads the LAME frame, as most do, plays the songs without a gap, but for that tail.

### Tags and the cover

- **Carried by ffmpeg:** `-map_metadata 0` carries every tag of the source. The plan then:
  - removes a fixed drop list: `major_brand`, `minor_version`, `compatible_brands` (the MP4 container's, which ffmpeg otherwise writes as TXXX frames), `iTunSMPB` and `iTunNORM` (which describe the M4A's own encoding and would be wrong in the MP3), `encoder`, and `gapless_playback` (ffmpeg's name of iTunes's gapless flag, which it otherwise carries into the MP3; measured);
  - renames a Vorbis comment's name to the name an MP3 carries, by stage 1c's table (`MUSICBRAINZ_ALBUMID` to "MusicBrainz Album Id", and the like): without it, a FLAC's `MUSICBRAINZ_ALBUMID` is written as `TXXX:MUSICBRAINZ_ALBUMID`, which ffprobe reads back but players that look for "MusicBrainz Album Id" do not (measured);
  - and writes Axis's own fields over them, when tags at import are on (stage 1c), from the same table and values as stage 1c's tag writer. A converted song is not written again by the tag writer: the encode is its one write.
- **What ffmpeg writes,** measured in both versions on made-up tags: TIT2, TPE1, TPE2, TALB, TCOM, TCON, TYER, TRCK, TPOS, TSSE, APIC of type 3, and TXXX for the rest: ReplayGain, the MusicBrainz ids, the comment (not COMM), the lyrics (a TXXX named USLT, not a USLT frame), the compilation flag (not TCMP) and the sort names (not TSOP). ffprobe reads each one back under the source's name and value. `DATE=2019-05-03` becomes TYER and TDAT and reads back the same, and TRACKTOTAL becomes TXXX (the review's measurement). Players that read COMM, USLT, TCMP or TSOP do not find them: a known limit, the same as stage 1c's.
- **ReplayGain** is carried as the source's. A good result's level is within 0.05 dB of its source's on generated sound (check A9c), and its loudness is assumed to be within 0.1 dB on real music (A55).
- **The cover:** one picture, copied without re-encoding. A source with more pictures keeps only the front cover, or the first, and the album's line says so. The picture's bytes are compared by the SHA-256 of its packet as ffprobe reads it (`-show_data_hash sha256`): equal for an M4A's and a FLAC's cover and their MP3s, in both versions (measured).
- **The comparison** (check A7) is made against the source, not against a set that the plan built, so that a fault of the plan's table cannot pass:
  - every tag that ffprobe reads from the source and that is not on the drop list is in the result, under its own name or under the name the rename table gives, with the same value, unless one of Axis's fields of that name replaced it;
  - every tag of the result is one of those, one of Axis's fields, or `encoder` (TSSE, which ffmpeg's muxer writes even when the plan removes it; measured);
  - Axis's fields are compared with the album's rows in the database (the release, the track's title, its artists and its MusicBrainz ids), read again by the check, not with the plan's arguments;
  - the track and disc numbers (TRCK and TPOS) are compared on their own with the album's decision: the song's position and the medium's track count, its medium and the release's medium count;
  - names compare without case, as ffmpeg's do, and values byte for byte.

  A test (`/music/convert/tags-golden`) converts one made-up song with a fixed set of tags and compares the result's frames with a list of expected frames written by hand, not made by the code.

### The checks of a result

The audio checks have their own version, `AXIS_AUDIO_CHECKS_VERSION` 1, recorded with each song's result. Each check compares the result with the source as decoded, or with the album's decision and its rows; none compares it with a number that only the plan holds. The daemon decides every check. A3, A4, A7, A8 and A10 are read by the daemon's own sandboxed ffprobe and its own reads. The measurements M1 to M3 are made where `convert.checks_where` says: on this server by the check job (`server`, the default), or by the worker in the same job (`worker` and `worker_only`), whose measurements the daemon binds to the source and the output by their identities and SHA-256, as for video. A measurement that could not be made fails its check. The album passes only when every song passes every check.

**The measurements** are fixed commands in shared code (`src/transcode/axis-audio-measure.c`, the same on the daemon and on a worker, as `axis-verify-measure.c` is for video). The description says only whether to make them, with each song's format, P, N and planned rate; it carries no argument of theirs.

- **M1, the source decoded raw:** the plan's input form (`-ignore_editlist 1 -flags2 +skip_manual` for an M4A), the first audio stream, written as 64-bit floats (`-f f64le`) to standard output. Axis's own code reads the stream as frames of 1 or 2 doubles, a layout with nothing to parse, and counts T and the four sums of check A13. It stops reading past N + 8192 frames.
- **M2, the result decoded:** the MP3 input form (`-protocol_whitelist fd -format_whitelist mp3 -f mp3`, the result given by its descriptor) with `-xerror`, to 64-bit floats. It gives the decode's errors and R, the count of samples (A5, A6).
- **M3, the comparison:** one ffmpeg run with the source on descriptor 3 (the plan's input form, its trim and its rate) and the result on descriptor 4 (the MP3 input form), each made 64-bit floats in its own channels, each through two 2-pole low-passes at 12 kHz (`lowpass=f=12000:p=2` twice), merged into one stream (`amerge`) and read as above, with one frame of history. Over the M = min(N', R) frames that both have, it gives for each channel c the sum of the squares of the source's samples s and of the result's r, and the sums of the squares of s[n] - r[n + k] for k = -1, 0 and +1; and for two channels, the same sums of the side, (L - R) / 2, and the source's sum of the squares of the mid, (L + R) / 2.

From M3, for each channel: S and R are the RMS levels of the source and of the result in dBFS; the level is R - S; E(k) is the sum of the squares of s[n] - r[n + k] over the sum of the squares of s, in dB. For two channels: the side's depth is the source's mid over its side, in dB; the side's E(0) is the sum of the squares of the source's side less the result's, over the sum of the squares of the source's side, in dB. A channel at or above -90 dBFS is "audible" below.

**Why four checks of the sound and not one.** No single threshold of E(0) separates the good results from the bad on the measured material: a good MP3 V0 of white noise has E(0) of -14.5 dB (-13.2 dB at 32 kHz), while the right song made 1.5 dB quieter has -16.0 dB and the right song shifted by one sample has -23.1 dB. So A9 is four checks, each of which catches its own faults. Both sides are low-passed at 12 kHz because V0 keeps the band below it at every rate (measured at 32 kHz: white noise comes out 1.7 dB weaker above 13 kHz and 8.7 dB weaker above 15 kHz), and the detail above it is where a good encode differs most.

| Check | It passes when | A bad result it catches | One it would miss |
|---|---|---|---|
| A1. The file asked for | The output has the planned name in the work area, one link, and the size and SHA-256 that the report gave; the daemon reads the whole file (a song is small, so `convert.confirm_whole_file` does not apply). | A worker that reports another job's file, or a file replaced in the work area after the report. | A worker that writes a wrong file under the right name and reports its true SHA-256: the checks after A1 are for that. |
| A2. The source unchanged | The source in the download has the inode, size, times and digest of samples that the plan read. | A download still being written by its client. | A change of bytes that the samples do not cover, with the size and times put back. |
| A3. The streams | One audio stream of `mp3`, MPEG-1 Layer III, at the planned rate and with the source's number of channels; at most one more stream, an attached picture, only when planned; nothing else. | An encode at the wrong rate, a stereo song made mono, a picture lost. | A stereo song whose two channels are the same: A9c and A9d. |
| A4. The container | The file starts with an ID3v2.3 header, and its last 128 bytes are not an ID3v1 tag. | A newer ffmpeg that writes ID3v2.4 by default, or an ID3v1 tag. | A frame inside the tag written in an ID3v2.4 form, which ffprobe reads either way. |
| A5. Decodes whole | M2 reads every packet with no error. | A song cut short inside a frame, a damaged frame. | A song that decodes cleanly to the wrong sound: A6 and A9. |
| A6. The length | R is E(N') or N', where N' is N, or N rounded half up to the new rate. | A missing gapless frame (1105 samples and the padding more), the padding of an AAC left in, a song cut short, a resampled count off. | A song shifted by a wrong P, which keeps the count: A9a and A13. |
| A7. The tags | The comparison of the section above, against the source's tags and the album's rows. | A tag dropped or cut short by another ffmpeg, a container's tag carried as TXXX, a wrong track number, a rename that the table got wrong. | A tag written as a frame that players do not read (TXXX for COMM): a known limit, by design. |
| A8. The cover | The picture's SHA-256 is the source's, and its comment is "Cover (front)". | A cover re-encoded, dropped, or written as type 0. | A second picture of the source, which is not carried, by design. |
| A9a. Aligned | For each audible channel, E(0) is below E(-1) and below E(+1). | A wrong P, a shift of one sample or more, another song. | A shift of less than one sample at the output's rate, which a resampled song can have. |
| A9b. Matches | For each audible channel, E(0) is at most -10 dB. | Channels swapped when they differ, another song, a silent result, one channel inverted. | The right song a little changed (A9c, A9d); a short fault in a long song (a dropout of 1 second in 4 minutes puts E(0) near -24 dB, by arithmetic); a loss of quality, such as V6 in place of V0. |
| A9c. Level | For each audible channel, the level is within 0.5 dB; a channel quieter than -90 dBFS passes when the result's is below -80 dBFS. | A gain change of 1.5 dB, a dual-mono mix of a wide song, a silent result. | A gain change of 0.5 dB or less. |
| A9d. Stereo | For two channels, one of them audible, whose source's side is at most 30 dB below its mid: the side's E(0) is at most -3 dB. | Dual mono (side E(0) 0.0 dB), channels swapped (+6.0 dB), one channel inverted (+3 dB or more). | Dual mono or a swap of a song whose side is more than 30 dB below its mid. |
| A10. The gapless frame | ffprobe shows the result's first packet skipping samples and its last packet discarding some. | A muxer that wrote no LAME frame, for example to a descriptor that cannot seek. | A frame with the wrong delay that a decoder honours to the right count: A6 holds the count, A9a the alignment. |
| A11. The album | One result for each song of the unit, each song's checks passed, the unit's songs those of the decision. | A report with a song missing or twice. | Nothing within the unit; a song the decision left out is not the unit's. |
| A12. Still wanted | In the transaction that marks the unit `placing`: the import is still open and waits for this unit and attempt, and the album, its release, its profile and the profile's recorded settings are those of the plan ("When a profile changes during a conversion"). | A download dismissed, assigned elsewhere or deleted during the encode; a person's change of Kept as, of Convert M4A to MP3, of the folder for lossless copies, or of the album's profile. | A change of a setting that does not bear on the result, such as the wait, by design. |
| A13. The source's records | At the plan: N / rate within the grace of the matched track's length, and P within its bounds. After M1: for FLAC and ALAC, T = N; for AAC-LC, P + N at most T, T - P - N below 2048, and the dropped samples quiet (Gapless playback). | A truncating `iTunSMPB` or edit list (the review's finding 1), a FLAC cut short, a STREAMINFO that lies, a wrong P. | A cut of fewer than about 30 samples of loud music at a song's end; a record that drops only quiet samples, which loses nothing. |

**Good results,** the plan's encode, both sides low-passed at 12 kHz. The encodes of 7.1.6 gave the same figures to 0.1 dB as those of 9.0.3 in all 120 rows compared (the good results and the faults below), so one figure stands for both. Two figures are the two channels; one figure is both. Material of 5 seconds at 44.1 kHz unless said:

| Material | Source level (dBFS) | E(0) | E(-1) and E(+1) | Level | Side's depth | Side's E(0) |
|---|---|---|---|---|---|---|
| Tones, a different chord in each channel | -7.9, -8.1 | -71.2, -72.6 | -21.2, -20.0 | 0.00 | 0.0 | -71.8 |
| White noise | -14.5 | -14.5, -14.6 | -1.9 | 0.01 | 0.0 | -14.6 |
| White noise at 32 kHz | -14.2 | -13.2, -13.3 | +1.0 | 0.03 | 0.0 | -13.2 |
| Pink noise | -20.8, -20.6 | -21.8, -22.0 | -9.6, -9.8 | 0.00 | 0.0 | -21.9 |
| Pink noise at 32 kHz | -20.8, -20.6 | -19.7, -19.9 | -6.3, -6.5 | 0.02 | 0.0 | -19.8 |
| Pink noise 60 dB down | -80.8, -80.6 | -21.7, -21.9 | -9.5, -9.7 | 0.00 | 0.0 | -21.8 |
| Silence with a click (both channels) | -45.0 | -55.9 | -11.0 | 0.00 | Mono | |
| Music-like (a melody, a bass, noise bursts, a different mix in each channel) | -13.6, -13.7 | -36.7, -37.0 | -23.1, -22.5 | 0.00 | 7.9 | -31.3 |
| The same, 0.5 seconds (a very short song) | -13.5, -13.1 | -34.4, -37.3 | -22.8, -23.1 | 0.00 | 7.1 | -30.9 |
| The same, 40 dB down (a quiet passage) | -53.6, -53.7 | -36.3, -36.4 | -23.1, -22.5 | 0.00 | 7.9 | -30.8 |
| The same at 32 kHz | -13.6, -13.7 | -33.0, -34.9 | -20.4, -19.9 | 0.00 | 7.9 | -28.4 |
| The same at 96 kHz, made 48 kHz | -13.6, -13.7 | -39.0, -39.7 | -26.2, -25.3 | 0.00 | 7.9 | -33.8 |
| Near mono, side 6 dB below the mid | -21.7 | -22.1 | -9.7 | 0.00 | 6.2 | -18.1 |
| Near mono, side 15 dB below | -22.5 | -22.9 | -9.8 | 0.01 | 15.2 | -11.7 |
| Near mono, side 25 dB below | -22.6 | -24.4 | -9.8 | 0.00 | 25.2 | -7.9 |
| Near mono, side 35 dB below | -22.6 | -24.9 | -9.8 | 0.01 | 35.2 | -5.6 (A9d does not apply) |
| One channel, decoded as two equal ones | -14.3 | -40.2 | -24.9 | 0.00 | Mono | |
| The music-like left channel, the right one silent | -13.6, silent | -36.7, silent | -23.1 | 0.00 | | The silent channel stays exactly silent |
| Pink noise 70 and 80 dB down | -90.5, -101.0 | Not audible: the level bound only | | | | |

Margins of the good results: A9a, at least 12.2 dB between E(0) and the nearer of E(-1) and E(+1) (pink noise); A9b, at least 3.2 dB (white noise at 32 kHz); A9c, at most 0.03 dB of level, against 0.5; A9d, at most -7.9 dB (side 25 dB below), against -3.

**Bad results,** made by changing the encode, on the same material and in both versions. "Music-like" unless said:

| Fault | E(0) | E(-1), E(+1) | Level | Side's E(0) | Checks that fail |
|---|---|---|---|---|---|
| One sample early | -23.1, -22.5 | -36.7 and -18.6 | 0.00 | -17.6 | A9a |
| One sample late | -23.1, -22.5 | -18.6 and -36.7 | 0.00 | | A9a |
| Two samples early | -18.6, -17.8 | -23.1 and -17.0 | 0.00 | | A9a |
| 1105 samples early (as far as the decoder's delay) | +3.3, +2.9 | +3.4 and +3.3 | -0.01 | | A9a, A9b |
| Tones, one sample early | -21.2, -20.0 | -71.9 and -15.2 | 0.00 | | A9a alone |
| Channels swapped | -2.6, -2.5 | -2.6 | -0.07, +0.07 | +6.0 | A9a, A9b, A9d |
| Channels swapped, side 15 dB below | -9.2 | -6.7 | -0.01, +0.02 | +6.0 | A9b, A9d |
| Channels swapped, side 25 dB below | -18.2 | -9.4 | 0.00 | +6.0 | A9d alone |
| Dual mono (both channels the mix) | -8.6, -8.5 | -8.5, -8.4 | -0.69, -0.62 | 0.0 | A9b, A9c, A9d |
| Dual mono, side 15 dB below | -14.9 | -8.9 | -0.13 | 0.0 | A9d alone |
| Dual mono of white noise | -2.9 | -0.9 | -3.00 | 0.0 | A9b, A9c, A9d |
| Right channel inverted | -36.7, +6.0 | -23.1, +6.0 | 0.00 | +8.5 | A9a, A9b, A9d |
| 1.5 dB quieter | -16.0 | -15.2 | -1.50 | -15.9 | A9c alone |
| 1.5 dB louder | -14.5 | -13.7 | +1.50 | -14.4 | A9c alone |
| 1.5 dB quieter, white noise | -12.6 | -2.5 | -1.49 | | A9c alone |
| Silent | 0.0 | 0.0 | Silent | 0.0 | A9a, A9b, A9c, A9d |
| Another song (a different generator) | -4.2 | -4.0 | -0.04, +0.06 | +1.4 | A9a, A9b |
| Another song, at 32 kHz | +3.0 | +3.0 | -0.03 | +3.0 | A9a, A9b, A9d |
| Encoded at V6 | -25.8 | -21.6 | +0.03 | -20.3 | None: a loss of quality is not a fault these checks look for |
| One sample early at 96 kHz, made 48 kHz (half a sample there) | -31.4, -30.7 | -31.4 and -23.3 | 0.00 | | A9a, by a margin below 0.1 dB: not a reliable catch |

Swaps and dual mono of material with identical channels (the click, one channel decoded as two) change nothing and pass, as they should. On the channels quieter than -90 dBFS (pink noise 70 and 80 dB down) every fault but a louder result passes: only the level bound applies there.

The checks and their thresholds are measured on generated material only, and are to be confirmed on real music before the stage is built (A53). If real music gives a good result outside a threshold, the threshold moves, not the rule; a check whose threshold cannot be set from real music is dropped, and the design says what it no longer catches.

### Each step, what a crash leaves, and what the next run does

The import's rows record each step before it is taken, as for the DVD title. The tables are the import layer's (`import_convert_unit` and `import_convert_song`, below), so that the conversion layer knows nothing of music. The functions marked "new" are written by task 9.6, beside `disc_go()` and `axis_import_disc_advance()`, which they follow; each row has its test (task 9.8).

| Step | What is recorded first | A crash leaves | The next run: what recovers it, keyed on what |
|---|---|---|---|
| 1. Decide | The album's decision takes the download (section 6), and the unit and its songs are inserted with state `wanted`, in the import's transaction. | Before the commit: nothing. After: a unit `wanted`. | Before: the run decides again, as every run starts with its walk and decision. After: `convert_go()` (new) loads the unit by the import's id (`axis_import_convert_rows_load()`, new, as `axis_import_disc_rows_load()`) and plans it. Test `/music/convert/crash-after-decide`. |
| 2. Read the facts and plan | Each song's facts, plan, size and time limits; the unit `planned`, or `refused` with its reason. Read only. | A unit `wanted` with some songs planned. | `convert_go()`, keyed on the state `wanted`, reads and plans every song again; nothing was written. Test `/music/convert/crash-during-plan`. |
| 3. Room and queue | The room checked (or `room_short_since` set and the import `waiting`); the work area made (`axis_volume_write_work_create()`); the job queued and the unit `queued` with its attempt, output names and `queued_at`, in one transaction; the import `waiting`. | Before the commit: a work area, no job. After: a job. | Before: `convert_go()`, keyed on `planned`, queues it. After: the import waits for the job; at each look, `axis_import_convert_advance()` (new) reads the job's state by the unit's `job_id` (`job_state()`, as the DVD title does) and applies the unclaimed clock, the wait for room and the attempt's deadline. Tests `/music/convert/crash-after-queue`, `/music/convert/unclaimed-clock`, `/music/convert/room-wait`. |
| 4. Encode, on the worker | The worker writes each output under its name; its heartbeat says how many songs are done. | Some outputs of this attempt, the last one partial. | The job's lease: a lease not renewed ends (`sweep_sql`, `src/jobs/axis-job-lifecycle.c:197`, keyed on the job row's `lease_expires_at`), and the job is claimed again with a new attempt and new names. A worker that lives learns that its lease is lost, stops ffmpeg and removes every output of the job (its fence, changed by task 9.3 to remove every name of the description, not only `axis_worker_work_drop_output()`'s one). The outputs of a worker that died stay: `axis_import_convert_advance()` removes those of every attempt before the current one by their recorded names, each only when the name is a file in the work area, and `convert.tidy` removes any left after its grace. Tests `/worker/audio/lease-lost`, `/music/convert/worker-lost-between-songs`. |
| 5. Report | The outputs' sizes, SHA-256 and measurements recorded on the songs, the unit `checking`, and the check job `convert.audio.check` queued (queue `convert`, 3 attempts), in one transaction. | Before the commit: a worker that retries its report, or a lease that ends as in step 4. After: a check job. | Before: the job queue's rule, keyed on the job id and the holder's lease: a report from a holder whose lease was lost is discarded, and the unit's recorded attempt must match. After: the check runs. Test `/music/convert/report-lost-lease`. |
| 6. Check, in the daemon | Each song's checks and the checks version; the unit `checked`, or `failed` with the song and the check and its outputs removed; the import queued again; in one transaction. | A check half done (it writes nothing to the files). | The check job runs again (the job queue's retry, keyed on the job row). After its third failure, the unit is `failed` with "The results could not be checked", and the album is filed as it came. Test `/music/convert/crash-during-check`. |
| 7. Begin placing | In one transaction: check A12, with the album's and the profile's rows read `FOR SHARE`; every output checked again (one link, the size, inode and times of the check); the unit `placing`. | Nothing between: the transaction commits or not. | `convert_go()`, keyed on `checked`, does it again; keyed on `placing`, goes on to step 8. Test `/music/convert/profile-changed-before-placing`. |
| 8. Place each song | For each song, the import's own record before anything is written (`place_one()`): the song's own `import_file` row with its destination, its temporary name, the folder's inode, the mode `copy` whatever the run's mode, and the new `import_file.convert_song`. Then a copy from the output, opened by its recorded name and inode in the work area (`axis_volume_write_copy_temp()`, which reads the copy back and checks it against the output's checked SHA-256, so the row's checksum is set and it is verified), then the publish. | One song between its steps, as any copied file of an import. | `recover()` (`src/import/axis-import-run.c:1558`), with a branch that task 9.6 adds: for a row whose `convert_song` is set, `download_holds()` and the removal of a left temporary name (`last_ok`) look at the output in the work area (`output_holds()`, new: its recorded name, inode and size), never at the download. Such a row is a copy, so `settle_moved()` is never reached, and nothing is ever put into the download. Then: a temporary copy left while the output holds is removed and the song copied again (`axis_volume_write_unlink_temp()`, `forget_step()`); with the output gone, a verified copy is published (`publish_forward()`), and an unverified one is kept (`kept_temp()`, the import stops for a person, and nothing is lost); a published song is recorded so; a folder that cannot be opened stops the import (`lost_track()`) only when the output does not hold. Main keys all of these on the download's file (`source_still_there(p->path, p->source_inode)`), which is wrong for a converted song: with the FLAC gone, an unverified copy would be kept forever, although the output is still there. Tests `/music/convert/crash-placing-flac-gone`, `/music/convert/crash-placing-output-gone`, `/music/convert/crash-placing-flac-there`. |
| 9. Keep the lossless files | When the profile names a folder: after every MP3 is published, the originals are placed there by the run's own mode, from rows of their own (`music_kept_copy` records them). | As any file of an import. | `recover()` as it is: these rows key on the download's file, as every placing does. Test `/music/convert/crash-keeping-lossless`. |
| 10. Recycle the sources (only if the owner agrees: question 13) | Each source's `import_recycle` row, `moving` then `kept`, before its move into the download volume's recycle folder. | A row `moving` with its file in one of its two places. | `recover_recycled()` (`src/import/axis-import-run.c:4705`) as it is, keyed on the `import_recycle` rows. Test `/music/convert/crash-recycling-sources`. |
| 11. Finish | Each `music_file` with what it was converted from and its song; the outputs removed by their recorded names, each only when its inode is the recorded one; the unit `placed`. | Outputs left in the work area. | `convert_go()`, keyed on `placing` with every song published, removes them and marks the unit `placed`; `convert.tidy` counts them as the open import's until then. Test `/music/convert/crash-before-finish`. |

**A failure at any step before 8** (a refusal at the plan, no worker, a wait for room that ran out, three attempts, a failed check, a profile changed) records the unit `failed` with a plain reason, removes its outputs, and the import files the album's songs as they came, in the same run, as if no conversion had been planned. The album's line says, for example, "Filed as FLAC: converting to MP3 V0 failed: song 4 did not decode to its length". No song of the album is filed converted. Every output is checked again at step 7, so an output changed after its check fails the unit before anything is filed.

**Once the first song is published,** no song of the album is filed as it came. A placing that waits for room or a lost disk waits as any import waits. An output that changes or goes before its own copy blocks the import as a half-placed import is blocked (`half_placed`), and its retry converts again what the album still lacks, from the download's files. Every song placed is a checked result.

**The placing's room:** a converted song is always a copy, as pull request 202's written songs are, so the import's room check for a copy across disks applies to the outputs' sizes (as PR 202's `tag_room()` does for written songs).

**Relation to pull request 202.** Its written songs and this stage's converted songs are both copy rows of files that the walk did not find as they are placed. They differ in where their bytes come from: a written song's from the download's file, read again; a converted song's from the output in the work area. So a written song's row keeps the download's recovery, and a converted song's row gets the branch above. When PR 202 is merged first, the branch is added beside its handling of written songs, not in place of it.

**Stopping:** dismissing the import, assigning it elsewhere or deleting the download cancels the job and removes the outputs, as for the DVD title (`axis_import_disc_stop()`, `src/import/axis-import-disc.c:2520`). A stop after the first song is published stops as a half-placed import does.

### When the sources go: the recycle folder or not

Today a download's files go with the download once its import is `imported`: Axis removes SABnzbd's folder, and a torrent is removed with its files (`axis_import_client_removals()`). For an album filed as it came, that is right: its files are in the library. For a converted album, the sources are the only full-quality copy, and they are removed at once.

- **For the recycle folder for two days:** a conversion is the one step of an import that keeps less than it was given; for AAC it cannot be undone at all. The checks are measured on generated sound only, so a fault they miss on real music is possible in the first months. With the sources in the recycle folder, a person who hears a fault puts the original back from there, without a new search and download. The mechanism exists: the Books import folder recycles the files it cleans up through `import_recycle` rows, deleted by `import.cleanup` after `import.recycle_retention` (two days by default), and `openspec/project.md` keeps every replaced file two days.
- **Against:** the project is "not a seedbox", keeps one copy of a title, and prefers a new download to a kept original. A converted album's sources would take room on the download's disk for two days.
- **The cost,** for a 45-minute album: about 290 MB of 16-bit FLAC at 44.1 kHz, about 950 MB of 24-bit FLAC at 96 kHz, about 1.9 GB at 192 kHz, and about 85 MB of AAC at 256 kbit/s. At 10 converted albums a day, the recycle folder holds about 20 albums: about 6 GB of 16-bit FLAC, or 19 GB of 24-bit FLAC at 96 kHz.
- **The recommendation:** yes. Move a converted album's sources into the download volume's recycle folder through `import_recycle` rows, for `import.recycle_retention`, before the download's removal; not when `import.torrents_after` is `seed`, since a seeding torrent's files stay where they are anyway. The cost is bounded and small next to a library, it uses a mechanism that exists, and it removes the one irreversible loss of this stage for two days. This is the owner's decision (question 13); until the owner answers, the design keeps today's rule, and step 10 of the table is not built.

### Changes to the worker protocol

The protocol stays at version 4. Each change below is new members inside a new kind, which a worker that does not claim the kind is never sent, and which a daemon that does not know the kind never hands out, the precedent of `disc.assemble`:

1. **The kind `convert.audio`** (`AXIS_WORKER_KIND_AUDIO`), on the queue `remote`, is added to both parsers' lists of kinds, and to the kinds that this server's own worker claims. With it the list has six of the 16 kinds that `AXIS_WORKER_MAX_KINDS` allows.
2. **Its description,** in the claim's answer: the unit, the volume, the attempt's deadline, whether to measure (from `convert.checks_where`), and for each song its source (the path, size, times, inode and digest of samples, as `convert.encode` gives them), its output name, its arguments, its size limit and its time limits, and when measuring, its format word, P, N and planned rate. Bounds:
   - at most 200 songs;
   - for one song, at most 160 arguments and 4096 bytes of arguments, each argument at most 512 bytes (`AXIS_CONVERT_MAX_ARG_BYTES`);
   - for the whole description as written, at most 960 KiB, which the daemon measures before it queues the job, under the claim answer's 1 MiB (`AXIS_WORKER_MAX_RESPONSE_BYTES`) with room for the answer's other members. A unit over any bound is filed as it came, with "The album has too many songs, or names too long, to convert in one job". A song of a usual album takes about 3 KiB (47 fixed arguments, about 25 for tags, a path of 200 bytes), so 200 such songs take about 600 KiB.
3. **Its result,** in complete: for each song its output name, size and SHA-256, and when asked its measurements (M1's T and four sums; M2's count of errors, at most 100, and R; M3's sums for each channel and the side's). Each number is an integer below 2^53 or a finite double, at most 1 KiB for a song, so 200 songs take at most 200 KiB, under the daemon's bound of a worker's request, 256 KiB (`AXIS_WORKER_MAX_REQUEST_BYTES`). Or the song that failed and why, in at most 1000 bytes, which fails the job.
4. **Its progress,** in the heartbeat: the songs done of the unit, in the members that video's progress uses already ("5 of 12 songs").
5. **The worker's own changes,** not the protocol's: it claims the kind only when its ffmpeg lists `libmp3lame`; `encode_once()` takes the size limit and the time limit from the description in place of the source's size and the video's limit; it checks the attempt's deadline itself too; and its fence removes every output of the job, not only the one that `axis_worker_work_drop_output()` knows from a conversion's result (`clients/worker/axis-worker-work.c:1575-1576`).
6. **The header comment** at `src/api/axis-worker-proto.h:87-93` is corrected to say "claim", not "register".

Nothing changes in register, the capabilities or the error answers, and the claim gains only a word in its list of kinds. A worker of an older release keeps working: it does not claim the kind and is never given one. A daemon of an older release drops the word from a newer worker's claim, since it filters a claim's kinds by its registry (`src/api/axis-worker-api.c`).

### The record

Migration `music_convert` (the stage's third pull request):

- `import_convert_unit`: the import, the album's owner (`music`), the target (`MP3 V0`), the state (`wanted`, `planned`, `queued`, `checking`, `checked`, `placing`, `placed`, `failed`, `refused`), the job, where it ran and on which worker, the attempt and its deadline, `queued_at`, `unclaimed_since`, `room_short_since`, the volume, the reason, the checks version, the settings recorded at the plan (the profile, the format the decision named, its Kept as, `convert_m4a`, `keep_lossless_root`), and the times.
- `import_convert_song`: the unit, the source's `import_file` row, the source's identity and digest of samples, the facts (P, N, the rate, the channels, and the records they came from), the matched track's length, the plan's arguments, the size and time limits, the output's name, inode, size and SHA-256, T, R, the measurements, and each check's outcome.
- `import_file.convert_song`: on a converted song's own row, its row of `import_convert_song`, which `recover()` reads.
- `music_profile.convert_m4a` and `music_profile.keep_lossless_root`.
- `music_file.converted_from` (the format the download had, such as "FLAC" or "AAC") and `music_file.convert_song` (its row of `import_convert_song`).
- `music_kept_copy`: a lossless original kept by **Also keep the lossless files**, with its library file and the `music_file` it was converted into.

### Pages and notices

- **Format profiles:** for each format, **Kept as**; the switch **Convert M4A to MP3**, whose confirmation states the cost for AAC in the guide's words and which originals are not kept; **Also keep the lossless files** with its folder, refused with the folder it overlaps when it overlaps one; **Copy this profile**. A change of these settings says how many imports convert under the profile now.
- **An import's page,** while it converts: "Converting 12 songs to MP3 V0 on This server: 5 done", with the existing **Dismiss this import** and its confirmation, which says that the conversion stops and its files are removed. While it waits for room: "Waiting for 2.1 GB of free space on <disk> to convert, until 14:05 tomorrow".
- **An album's page:** each song's format says "MP3 V0, converted from FLAC"; an album filed as it came says why, in one line; an album converted under settings changed during its placing says so, in one line.
- **Notices:** one, for administrators, when no worker can convert at import ("No worker can convert downloads to MP3"), naming the cause (this server's own worker off, no worker with `libmp3lame`, no worker that registered the download's disk) and linking to the Workers page; it ends when a worker can. An album filed as it came is not a notice: it is in the library and playable, and its page says why.

### Known limits

- The MP3 of an AAC has the losses of both encoders, and the M4A is not kept.
- About one song in 25 (46 lengths in 1152) ends with up to 46 samples, about 1 ms, of the encoder's near silence, since ffmpeg's MP3 muxer writes a padding of at most 1681.
- The checks of the sound miss: a loss of quality; a gain change of 0.5 dB or less; a swap or a dual-mono mix of a song whose side is more than 30 dB below its mid; a fault in a channel quieter than -90 dBFS; a shift of less than one sample of a resampled song; a short fault inside a long song. Their thresholds come from generated material and are to be confirmed on real music (A53).
- A cut of fewer than about 30 samples of loud music at the end of an AAC song passes check A13.
- A song whose MusicBrainz track has no length is filed as it came.
- Comments, lyrics, the compilation flag and the sort names are written as TXXX frames, which some players do not read (A49).
- Only one picture is carried.
- HE-AAC, AAC outside M4A, ALAC with an edit list or `iTunSMPB`, more than two channels and unusual rates are filed as they came, and one such song files its whole album as it came.
- An M4A that states neither an edit list nor `iTunSMPB`, or whose priming is outside 1024 to 4096 samples, is filed as it came.
- An album filed as it came is not converted later by this stage, and nothing is retried by hand: a false failure stays until stage 11.
- A conversion takes a worker's time: about 30 seconds of one core for an album of 45 minutes on this machine (A56).

### What came before it: why the music Space saver converted no files

Found on 2026-12-25 (task 9.1) on made-up generated music, by building and running the scale test `tests/scale/test-library-scale.c` (`/library/scale/queries`) with `AXIS_SCALE_ROWS=200000`:

- **The cause:** the generator of made-up files writes every probe with `probe_version` 1 (`tests/axis-test-browser.c:44`, the literal `1` after the error's `CASE`), while the current probe is version 2 (`AXIS_PROBE_VERSION`, `src/probe/axis-probe-model.h:55`). `index_reason()` (`src/transcode/axis-estimate-eligibility.c:278`) takes a probe older than `AXIS_PROBE_VERSION` as stale, so every generated file that has a probe is skipped as `probe_stale` before any rule of audio is read. The scale test's `UPDATE media_info` (`tests/scale/test-library-scale.c:540-555`) sets the audio facts and leaves the version alone. The run printed "Space saver would convert 0 files, Music space saver 0", with 7118 audio files skipped as `probe_stale`, 1414 as `pinned`, 771 as `not_probed` and 594 as `probe_failed`. The video Space saver converted none for the same reason (341697 `probe_stale`). It is a fault of the test's made-up data, not of the estimator: a probe that Axis writes carries the current version.
- **Shown by a change kept out of this pull request:** with `probe_version = 2` added to that `UPDATE`, the same run printed "Space saver would convert 95843 files, Music space saver 3883".
- **A second factor, at the default size:** an album counts only when every one of its files is eligible (`axis_estimate_evaluate()`, `src/transcode/axis-estimate-eligibility.c:620-699`), and the generator spreads its faults by file (1 in 7 pinned, 1 in 11 not probed, 1 in 13 failed), so about 72% of files are eligible. In the variant above, 3235 audio files were skipped as `album`. At the default of 2,000,000 rows the Music root holds 100,000 audio files in 4,000 folders of 25, and 0.72^25 is about 0.0003: about one album in the whole library, computed and not run. The test's fix needs both: the current version, and faults placed by album.
- **The fix, not made here:** set the version from `AXIS_PROBE_VERSION` in the generator, place the music root's faults by folder, and have the scale test require a count above zero for both profiles. It belongs to a pull request of tests (task 9.1 records it); this one changes documents only.

## 15. Soulseek through slskd (stage 8)

An outline; the revision that details stage 8 writes it in full, after reading the slskd that the owner runs (its version, its key roles and its downloads folder), with the owner's leave. The owner decided on 2026-12-24 that the slskd they already run is a source: Axis talks to an slskd and never runs, configures or shares through one.

### slskd's API

| Purpose | Call | Notes |
|---|---|---|
| Sign in | The header `X-API-Key` | A read takes any role; a write needs read-write or administrator; each key is limited to ranges of addresses. |
| Status | `GET /api/v0/application` | Tells any key whether slskd is connected and logged in to Soulseek. |
| Search | `POST /api/v0/searches` with `id`, `searchText`, `searchTimeout`, `responseLimit`, `fileLimit`, `filterResponses`, `minimumResponseFileCount` | 429 while another search is being posted. |
| A search's state | `GET /api/v0/searches/{id}` | `isComplete`, `responseCount`, `fileCount`. |
| Its answers | `GET /api/v0/searches/{id}/responses` | For each peer: `username`, `hasFreeUploadSlot`, `uploadSpeed`, `queueLength`, `files[]` (`filename`, `size`, `bitRate`, `bitDepth`, `sampleRate`, `length`, `extension`), `lockedFiles`. |
| End a search | `DELETE /api/v0/searches/{id}` | 204. |
| A peer's folder | `POST /api/v0/users/{username}/directory` with `directory` | Every file of one folder. |
| Queue files | `POST /api/v0/transfers/downloads/batches` with `id`, `searchId`, `username`, `files[]` and a destination | The older call for each user is marked obsolete. |
| Transfers | `GET /api/v0/transfers/downloads/{username}` | `directories[].files[]` with `id`, `state`, `bytesTransferred`, `percentComplete`, `averageSpeed`. |
| A place in a queue | `GET /api/v0/transfers/downloads/{username}/{id}/position` | |
| Cancel and remove | `DELETE /api/v0/transfers/downloads/{username}/{id}?remove=true` | |

A transfer's state is a set of flags: Requested, Queued, Initializing, InProgress, Completed (with one of Succeeded, Cancelled, TimedOut, Errored), Rejected, Aborted, Locally and Remotely. The API is version 0.

### What is known to go wrong

- slskd can run without being logged in to Soulseek; a search then fails with "must be connected". Axis waits a minute and asks the status again.
- One search may be posted at a time. Axis waits 5 seconds between searches and follows one at a time.
- A search can stay incomplete. Axis gives up after 120 seconds and reads what came.
- slskd keeps every search, so Axis deletes each one it read, a failed one too.
- A transfer can vanish from the list. After 60 seconds Axis takes the next candidate.
- A transfer can wait long in a peer's queue. Axis cancels it after 15 minutes by default.
- The speed is not always given; Axis works it out from the bytes.
- Finished files are believed to land in `<downloads>/<the remote parent folder>/<file>`, with a suffix before the extension for a name already taken (A27).
- Other programs may share one slskd, so Axis moves a finished file out at once, through its import.
- Sharing is slskd's own configuration. slskd throttles peers that share nothing, and the network may ban accounts that share nothing (A28). The guide page says so.

### What a release is

- A release is one person's folder that holds the album: the user name and the remote folder's path, with its audio files. Its name in history and on the blocklist is `<user>:<remote folder>`.
- A search's answer may not list the whole folder (A29), so Axis asks for the folder of the best three candidates before it ranks them, to count their tracks: one request to a peer each.
- Its format comes from its files: all FLAC, or all MP3 of one class. A folder of mixed formats is refused.
- Ranking: the profile's format order first; then completeness against any official release of the group; then the fit of the lengths; then the peer (a free slot, the queue, the speed); one candidate for each peer.
- The fetch is the folder's audio files and its cover as one batch, and the import starts when all have completed. A failed file is asked for once more; then the next candidate is tried. Two peers are not mixed in one fetch.

### In Axis

- **A download client of the kind `slskd`,** beside SABnzbd: an address, a key as a secret setting, and slskd's downloads folder through a path map. Where to get it: slskd's page on its API keys, with the steps (the key's role, read-write, and its range of addresses).
- **A source of the module's own** (`AxisAcquireOwnSources`) that searches through slskd and answers later, as IRC does for books. Its queries are built from the album's words, most specific first: the first artist's words and the album's core title; then the album alone when it has two words or more. A query without a word of two letters or more is dropped, since Soulseek refuses it.
- **The protocol `soulseek`** joins `music.protocol`. Soulseek is asked in a search after the indexers, when they found no release of a preferred format.
- **Outbound:** Axis talks to slskd only, as to any download client. The Soulseek network is slskd's, and so is any VPN around it.
- **Files from strangers:** every name, folder and user name in slskd's answers is untrusted text: bounded, cleaned of control characters and bidirectional controls, and never used as a path. Axis computes where a finished file must be from its own record and the path map, and takes it only when it is inside slskd's downloads folder, is a regular file and not a link, and has the size slskd reported. Only audio files and a cover image are taken. Then the import checks them as any download (section 6), and the tag helper tags them.

## 16. Single songs and missing songs (stage 9)

Written in full on 2026-12-26 from the outline, before any code, within the owner's decisions below. It builds on stage 1c's import (section 6) and on stage 4's recognition and its filing beside a person's copy (pull request 207, section 11, "As built: recognition"), which is not merged as this is written: "What it takes from stage 4" says what it uses and what breaks if that pull request changes. Its review comes before any code (task 11.1).

### What the owner decided

- "I often just have individual songs and don't want the whole album." A person can say: I want this one song.
- A song is filed in its album's folder, named as the album's tracks are (`Bo Sample/Copperfen Nights (2019)/05 - Harbour Clerk.mp3`), never in a folder of singles (2026-12-24). Its album is then Partly in library, which is a normal finished state: it makes no notice, it is not counted as missing songs unless a person asks, and its other songs are never fetched by themselves.
- Each album keeps its one switch, "Get the missing songs": off for an album that came for a song or was recognized on disk; on, Axis fetches the tracks the album lacks.
- Formats: MP3 V0 or MP3 320 preferred, lossless only when that is all there is, as the profile decides for albums. No file is ever upgraded by itself.
- Notices are not noisy: one for each thing that needs a person, none for a grab or a file.
- Sources: indexers (Usenet and torrents) offer albums and some singles, and rarely a track alone; Soulseek (stage 8) offers single files; YouTube is stage 10. Stage 9 must be useful with indexers alone, and better with Soulseek.

### Words

- **A wanted song** is a recording that a person asked for, as a song of one album that Axis manages: a row of `music_song`.
- **A missing song** is a track of an album's counted release (section 1) that has no file, of an album whose switch is on.
- **L**, what an album lacks (section 6), becomes: the album's missing songs when its switch is on, and in any case its wanted songs that have no file. With the switch off and no wanted song, L is empty and nothing is searched for the album, as today.
- **A song's groups** are the release groups that hold its recording, as MusicBrainz lists them: its album, its single, an EP, compilations, a soundtrack, a live album.
- **A grab for songs** is a grab made for named songs of an album (`music_grab_song`), decided at import song by song. Every other grab is an album's grab, decided as in stage 1c.

### What each source can do

| Source | What it offers for a song | What stage 9 asks of it |
|---|---|---|
| Usenet and torrent indexers | Albums; singles and EPs as releases of their own ("Bo Sample - Harbour Clerk (Single) (2019) [MP3 320]", `Bo_Sample-Harbour_Clerk-SINGLE-WEB-2019-GRP`); a track alone rarely (A63). | A song is asked as its single and EP groups, and as its whole album only when the person allows it. Newznab's `track` parameter is not used. |
| Soulseek through slskd (stage 8) | Single files of a peer's folder, with their length and bitrate before the download. | A song is asked as a file ("Requirements on stage 8"). |
| YouTube (stage 10) | One video's audio, lossy, kept as served. | Last, for a song that no other source gave ("Requirements on stage 10"). |

With indexers alone, a song that came out as a single is found as that single, and an album track that never did is found only as its whole album, when the person allows it. Soulseek finds most of the rest.

### The data model

Migration `music_songs`, made after every migration in `data/migration-order.txt` (after `20261226040914_music_identify.sql` once pull request 207 is merged). Each new foreign key has its index.

| Table | Holds |
|---|---|
| `music_song` | A wanted song: the album (deleted with it); the recording's MusicBrainz id (a UUID) and its row in `meta_music_recording` once stored; the title, credit and length that MusicBrainz gave when it was asked for, shown while the album's releases are fetched, cleaned and bounded as T1 says; `whole_album`, whether its whole album may be downloaded for it, off by default; who asked, when, and how (`search`, `album_page`, `hold`); `asked_at`, when it was last asked by song; `searches_unfound`, the searches that asked for it, by song or as its whole album, and found nothing acceptable for it; `given_up_at`; `filed_at`. Unique by recording: a song is wanted for one album at a time. |
| `meta_music_recording_group` | In the metadata layer, what MusicBrainz said of a recording's groups: for each recording and group, the group's MusicBrainz id, title, primary and secondary types, first release date and its precision, its first artist's MusicBrainz id, whether it has an official release whose media are all audio, and when it was read. At most 300 releases read and 50 groups kept for each recording (A62). |
| `music_grab_song` | The songs a grab was made for: the grab (deleted with it) and a recording. `music_grab.for_songs` (false by default) marks a grab for songs, so that one whose songs were all unwanted later is still known as one. |

The migration also adds the kinds `song_wanted`, `song_unwanted`, `song_not_found` and `song_looked_again` to `music_event`, rebuilding its check from the kinds it has and those in use, as stage 4's migration does. `music_album.added_how` already allows `song`. C names for wanted songs say "wanted" (`AxisMusicWantedSong`), since `AxisMusicSong` is the player's song of an album.

Why a table and not a mark on a track: a song is wanted before its album's releases are stored, its recording may be on a release that is not the album's counted release (a bonus track), and the switch stays the one switch for the rest of the album. No table of singles is added, and no second kind of album.

### A wanted song's state

Worked out from the facts, as an album's is, never stored; the first that holds, in this order:

| State | When |
|---|---|
| In library | The album has a present file of its recording. |
| Waiting for you | A grab for it is held with a question. |
| To import | A grab for it finished downloading. |
| Downloading | A grab for it is in flight. |
| Not found | It was given up: searched 20 times without anything acceptable (`given_up_at`). |
| Waiting for its album | Its album's releases are not fetched yet, or the album has no Music folder. |
| Searching | Its album's search is queued or running. |
| Wanted | Otherwise. |

"Grabbed" is Downloading and To import; "given up" is Not found, which says it in a person's words.

A filed song is done. It is not searched for again by itself, even when its file goes later: a person who deletes a song is taken not to want it. Get this song asks for it again.

### An album with wanted songs

- **Its switch is not touched.** Wanting a song, filing it or stopping wanting it never turns "Get the missing songs" on or off. "Stop looking" keeps the wanted songs wanted, and its page says so: "Axis still looks for the 1 song you asked for: Harbour Clerk." With the switch on, every missing song is in L; the wanted songs stay rows, and turning the switch off again leaves them as they were.
- **Its state.** An album whose switch is off and which has a wanted song with no file that is not Not found is **Wanted**, with the songs named: "Axis looks for the song you asked for, Harbour Clerk. It does not look for the album's other 11 songs: Get the missing songs is off." A grab for it is Downloading, To import or Waiting for you as for any album. Once its wanted songs are filed or Not found, it is Partly in library (Not wanted with no file), quietly: no notice, and Wanted no longer lists it.
- **A whole release and a bonus song.** An album with a file for every song of its counted release and a wanted song that release does not hold (a bonus track of another edition) is Wanted until that song is filed or Not found. `axis_album_derive()` and the scheduler's skip (`AXIS_MUSIC_WHOLE_SQL`) read the wanted songs.
- **The Missing songs page** (stage 4) leaves out an album added for a song (`added_how` `song`) whose only files are of wanted songs, unless its filter **Also albums I asked for one song of** is ticked, which it is not by default. Such an album lacks most of its songs, and the person asked for one.
- **Its page** is in "The pages", below.

### Finding a song, and wanting it

**From the header's search.** The Music tab keeps its rule: MusicBrainz is asked at most once for a sent search, for artists. For an administrator it gains one link, **Find the song "Harbour Clerk"**, to Add music's song search with the words. The header's search does not search tracks; a song is found on Add music or on its album's page (a known limit).

**On Add music.** A third kind of search beside artist and album, **Song**, with a title and, optionally, an artist ("Harbour Clerk", "Bo Sample"). It asks MusicBrainz's recording search once a sent search (call 6) and lists each recording: its title, credit, length and disambiguation ("live, 2021-05-01", "radio edit"), and the albums its answer names with their type and year (A61), or how many releases hold it where the answer names none. A recording Axis has a file of says so and links to its album. Each result has the button **Get this song**, which opens the page below.

**From an album's page.** Each track without a file of an album whose switch is off has the button **Get this song**, which opens the same page with that album chosen.

**From an artist's page.** The link **Find a song of Bo Sample** opens Add music's song search with the artist filled in.

**The page Get this song** (`/music/songs/get?recording=<mbid>`, with `&album=<id>` from an album's page; for administrators). It reads the song's groups from `meta_music_recording_group`, read from MusicBrainz first when they are older than 7 days or were never read (call 6, one to three requests: the page waits and says so, as an artist's reviewed list does). It shows:

- the song: its title, credit, length and disambiguation;
- the albums that hold it, in the order of the rank below, each with its type, year and credit, and whether Axis has it and in what state; the first is chosen, and a person may choose another;
- for each album that has a file of the song already: "Copperfen Nights has this song already", linked; and when the song is wanted for another album: "You asked for this song for Copperfen Nights", linked, and no button;
- for an album Axis does not have, its format profile and Music folder, by default the artist's, else the defaults;
- the box **If only the whole album can be found, download it and file this song**, not ticked, with its size limit and its cost in words: "A whole album is downloaded for this one song, and its other songs are not filed. A torrent from a private tracker counts the whole album against your ratio, and Axis removes it after filing the song unless torrents are kept seeding.";
- the button **Get this song**, the page's one filled button.

Its post, in one transaction, with the album's row locked when Axis has it: the album is added when Axis does not have it, with `added_how` `song`, its switch off, the profile and the folder, and its releases' job queued (section 2); the `music_song` row; one `song_wanted` event. Nothing is searched at that moment: the album is searched within the next run, as a new album is. The post reads the song's groups from the store again and refuses an album that is not one of them, nor an album Axis has that holds the recording, so that no form can want a song for any album. Wanting a song is no notice.

**Which album: the rank.** Of the song's groups, those with an official release whose media are all audio are offered, or all of them when none has one (a bootleg, as section 2 says for an album). In order:

1. An album Axis manages that holds the recording: one with files first, then the earliest. A song of an album the person has in part goes into that album.
2. The groups credited to the recording's first artist, by type: a studio album (the primary type Album with no secondary type); an EP; a single; a soundtrack; then every other type (compilation, live, remix, DJ-mix, demo and the rest). A compilation of Various Artists is always in the last class.
3. Within a class, the earliest first release date, the owner's rule of the reference release (question 1), with a group without a date last; then the group's MusicBrainz id, so that the order is stable.

So a song that came out as a single in March and on its album in May goes into the album. The reference rule alone, the earliest official release of any kind, would put most songs into their single's own folder, against the owner's decision of 2026-12-24. Question 15.

A recording is one version of a song. A live recording, a remix or a radio edit is a recording of its own, which the search lists with its disambiguation, and whose groups are the live album or the remix single. The person chooses the recording on Add music; on an album's page it is the track's.

**What MusicBrainz costs.** The song search: one request a sent search. Get this song: at most three when the groups are not stored, none when they are; and for an album Axis does not have, its releases (one or two, in the background). The refresh of albums (section 2) reads the groups of each song wanted and not filed every 30 days, within its share. A search never asks MusicBrainz.

### Stopping wanting a song, and looking again

- **Stop wanting this song**, on the song's row of its album's page and on Wanted, for administrators, opens a confirmation that states the outcome: "Axis stops looking for Harbour Clerk. Nothing in the library changes." With a grab for it in flight: "A download for it, Harbour Clerk (Single) [MP3 320], is in flight. When it finishes, Axis files nothing of it and removes it from its client." With its import filing files: "A download for it is being filed now: the song may be in the library when that ends." Confirmed, the row is deleted under the album's lock (`FOR NO KEY UPDATE`, the lock the import's linking takes) with one `song_unwanted` event.
- **A grab for songs none of which is wanted any more** is decided with L as it is then. When the download brings nothing of L, the import ends dismissed with the reason `nothing_wanted`, its grab is closed, and the follow-up removes the download from its client with its files without blocking the release: the person changed their mind, and the release was not at fault.
- **Look again**, on a Not found song, for administrators: sets its searches to 0, clears `given_up_at`, writes `song_looked_again`, and queues its album's search as Search now does. It changes nothing in the library or at a client, so it has no confirmation.

### Where a song is looked for

A song is looked for within its album's search, which stays one job of one album (`music.search:<album>`): the acquire layer locks the album, keeps one open grab for each album (`music_grab_one_open`), and paces the album's row. The search's asks (`axis_acquire_want_add_ask()`) are:

1. **The album's own** (stage 1b), when its switch is on, or when a wanted song that lacks a file has `whole_album`.
2. **Songs asked by song**, at most `music.songs_per_search` (3) a search: the wanted songs that lack a file and are not Not found, the least recently asked first; then, for an album whose switch is on, that has at least one song and lacks at most 3, its missing songs, from its second search on. Each is asked as its single and EP groups credited to its first artist, at most 2, the earliest first, by the music search with the group's title as the album; a song with no such group is asked once, with its core title as the album.

A search asks each indexer at most 7 times: once for the album and twice for each of 3 songs. The indexer layer's limits of each indexer (its daily limit, its rest) hold as for any search.

**Matching a release to a song.** Section 5's rules with the song's group in place of the album: the release's artist fits the recording's credit; its album title fits the title of one of the song's groups that were asked, or the song's core title for a song asked by its title; its marks of a kind agree with that group's types (SINGLE, CDS, CDM and CDEP with a single, EP with an EP); and no album of the artist that the store holds fits it as well. So "Bo Sample - Copperfen Nights (2019) [MP3 V0]", with no mark of a kind, is the album Copperfen Nights and not the single of its title track. A release that fits the album is a candidate for a song only when the song has `whole_album` or the switch is on.

**The size of a song's release.** The profile's check of size (section 4) is made over the recording's length for its floor, so that a release smaller than the song at its format's lowest rate is refused as a fake. A release taken as a single or an EP is refused above the size of 30 minutes at its format's top, "larger than a single", so that an album named as a single is not downloaded for one song. A whole album for a song is refused above `music.whole_album_max_mb`, 300 MB by default, with that reason: an album of MP3 and most albums of 16-bit FLAC fit; 24-bit FLAC and box sets do not.

**Ranking.** The profile first, as for albums: its formats in order, then its wait. Then the release that brings the most songs of L, and then the fewest that are not in L: for one wanted song a single comes before its whole album, and for an album that lacks two songs, the album comes before a single of one of them. Then the order of sources (`music.protocol`), then the smaller size. The profile's wait counts from the album's first answered search, as today.

**What a grab is for.** The claim writes `music_grab_song` in its transaction (`claimed()`): for a release matched to a song's group, that song; for a whole album taken for songs, each wanted song that lacks a file. Such a grab has `for_songs` set. A release taken for the album's switch is an album's grab, as in stage 1c. A grab by hand of a release that the matcher took for a song's single is for that song; any other grab by hand is an album's grab with the profile set aside, as today.

**After a song is filed** while its album lacks other songs of L, the album's next search is due at once (`finished()` sets `next_search_at`), so that three songs of one album on three singles come one after another, not days apart.

### Downloading a whole album for one song

What it costs:

- **Bandwidth.** An album of MP3 V0 is about 10 times its song; of FLAC, about 30 times one song in MP3.
- **The ratio on private trackers.** A torrent counts every byte against the person's ratio, and many private trackers require seeding for some days after a download. Axis removes a torrent after its import by default (`import.torrents_after` remove), so a whole album for one song costs ten times the ratio of the song, and may count as a download that was not seeded. Usenet costs bandwidth only.
- **Disk while it downloads.** The whole album is on the download disk until its import ends; the library takes the song alone.
- **Not a seedbox; re-download over keep** (`openspec/project.md`). Axis keeps one copy and no download after its import. Keeping the other songs "in case" would be keeping, and filing them would be fetching the rest of the album by itself, which the owner ruled out.

The rule:

- **Only when the person says so, for each song**: the box on Get this song, not ticked by default, also changeable on the song's row of its album's page. Not a rule of the profile: the cost is worth it for one song and not for another, and the person who asks knows which. Question 16.
- **Up to a size**: `music.whole_album_max_mb`, 300 MB by default, set on Music settings.
- **After a single**: a single of an acceptable format ranks before the album (above).
- **The other songs are never filed.** They stay with the download, which is removed after its import as any download is, and the import's record names them: "Left with the download: 11 songs of Copperfen Nights that you did not ask for."
- **A torrent that must seed.** With `import.torrents_after` seed, the torrent stays at its client seeding the whole album, and the library gets the song as a hard link or a copy (the import's rule for seeding): the whole album stays on the download disk for as long as the client seeds it. Axis never reads that download again: turning the switch on later looks for the other songs anew. The line under the box says so when torrents are kept seeding.

### Missing songs of an album that is partly in library

- **Against which release.** The counted release (section 1): the one a person chose, else the one the album's files were matched to (by stage 1c's import or stage 4's recognition), else the reference release. A missing song is a track of it with no file of its recording.
- **A song never moves the counted release.** Today `finished()` sets `matched_release_id` to the release of each import. From this stage on, it sets it only when the album had no present file before this import, and only to a release of the album's own group. A song from a single never makes the single's release the album's, and a whole album of another edition downloaded for a song does not change what the album counts. Recognition's linking keeps the same rule (pull request 207: "its counted release only while it has no file").
- **A wanted song the counted release does not hold** (a bonus track of the deluxe edition, wanted from Add music) is filed by the numbering of a release of the album's group that holds it (below). The album's page lists it after the counted release's tracks, "Also in the library: 13 - Ledger Light (on the deluxe edition of 2020)", and it is not counted in "9 of 12 songs".
- **An edition no source offers.** Files matched to a regional edition with a song of its own lack that song, and a download of the standard edition brings nothing of it: refused as today, and counted toward the album's searches. Asking by song gives that song its chance as a single, and on Soulseek. The reason of Needs attention for such an album names the song and its edition, and says that Choose the release counts the album against another edition.
- **Mixed formats.** An album whose files are of several formats, as a person's collection may be, takes its missing songs in any format its profile accepts, as any album does.
- **Another format** (question 6): yes, by the profile. A missing song may come in any format the album's profile accepts, ranked by the profile, and never replaces a present file: `link_file()` refuses a second present copy of a recording, and nothing upgrades. The album's page marks the formats when they differ: "11 songs in FLAC, 1 in MP3 320". The alternative, only the format of the album's other songs, would leave albums incomplete when their format is no longer offered.

### The import of a grab for songs

A grab for songs is decided song by song in `album_decide()`, with an album's checks of files and a matching of its own:

1. **The files.** As section 6: a file that does not decode, a codec that contradicts its extension, a lossless claim over a lossy stream, an archive, an image with a cue sheet and mixed formats are refused; the profile is asked (`profile_takes()`) unless the grab set it aside; tags of another artist are refused.
2. **The candidates and the assignment.** The album's group's releases, the counted release first, assigned with the files present only (`present_only`, from pull request 207): a song or two fit the album as well as twelve, and a file that is no track of the album (a single's B-side, its radio edit, its instrumental) is no fault. Such a file stays with the download.
3. **Each song of L that the download brings** is the file assigned to its track: by its recording id in the tags, or by its title fitting the track's by section 5's rules and its length within the grace of the track's (3 seconds, 10 for vinyl and live sources), with the recording's length as evidence.
4. **Tags that name the song's group are expected.** A single's files name the single as their album and carry its release ids, so the hold `music_tags_say_other` is not made when the tags name one of the song's groups or the album; tags of another group still hold it.

The decision:

- **Take** each song of L that has a clean file: those the grab was for, and any other song of L the download brings (a missing song of an album whose switch is on, another wanted song). No hold for a part: "a download of 9 of 12 songs is never filed by itself" is the rule of an album's grab, and a grab for songs brings what it was for. A song the grab was for that the download does not bring stays wanted, and the search counts for it.
- **Hold and ask**, with one question and the album's one notice `music.held`, which names the album and the song and links to the hold, when a song the grab was for has no clean file but has:
  - a file whose title fits and whose length is off by more than the grace (`music_song_length`): "This download has Harbour Clerk at 3:30, where the album's song is 4:05: perhaps a radio edit or the single's version." Section 5's cleaning drops "(Radio Edit)" and "(Single Version)" from a title, so this is how such a version shows;
  - a file whose length fits and whose title does not, the release having matched the album or the song's group by its name (`music_song_near`): "This download's song "Harbor Clerk" fits Harbour Clerk by its length, not by its title."
- **Refuse**, with the release blocked, the search going on and no notice, when the download brings no file of a song it was for, or only a file of another recording: one whose recording id is another's, or whose title names a version that the wanted title does not (live, acoustic, remix, instrumental, demo, unplugged, session, extended, karaoke, cover). A live or remix recording is a recording of its own in MusicBrainz, which a person can want itself; filed as the studio track, it would make the album's page and its tags say what it is not. Question 18.

The hold's buttons are stage 1c's, tied to the question its page showed by the import's question token: **File this version** for `music_song_length`, or **File these songs** for `music_song_near`, then **Refuse this download**. A version a person filed is filed as the album's track, and its row on the album's page marks its length: "3:30, 35 seconds shorter than the album's".

**Songs that nobody asked for.** Tracks of the album outside L that a download brings (the other 11 songs of a whole album, a second song of the album on a single) are never filed by themselves. Question 19.

- With no hold, they stay with the download, and the import's record names them, with what gets them: Get the missing songs, or Get this song on a track.
- On a hold that is made anyway, the hold lists them, each with a box, not ticked, under **Also file these songs it brings**. A ticked song becomes a wanted song (`music_song`, asked `hold`) and is filed with the rest when the hold's answer is pressed, in one post. Each ticked id is checked under the import's lock: it must be a track of the album that the decision found among the download's files, and the question token must still be the import's.
- No hold is made for them alone: a notice for each download that brings other songs would be a notice for each grab.

### Filing

From stage 1c and pull request 207:

- **The album's folder.** `music_album.folder` when the album has one, at any depth (207). Else a folder of its Music folder that recognition read and did not link and that names the album (207's `load_recognized()`), which holds the import with "File these songs beside them" and the songs it skips. Else the album's own folder by its name in its artist's folder (stage 1c's `load_unknown()`, at any depth from 207), held likewise when it holds songs that Axis did not file. Else a new folder by the naming choice, in the artist's folder (`music_artist_folder`, a path from 207) or a new one (section 7).
- **Beside a person's copy.** The hold `music_folder_songs`, its answer and its count of the songs skipped because the folder has them (`person_skips()`, by recording id, by title, or by a length near) are 207's. When the folder has the very song the grab is for, the hold says so and offers **Stop wanting this song**, which ends the import as nothing wanted, and **Refuse this download**: filing beside would file nothing, and the song would be looked for again. Linking that folder on Music on disk makes its song the album's.
- **Never over a name, never a second copy.** A name that is taken, also by one that differs only in case or in Unicode's form, is never written over: the song is tried again later, and the import's page names the file that is there (section 7, as built). `link_file()` refuses a second present copy of one recording for the album, under the album's lock.
- **The numbering.** The track's position on its medium (section 7), of the release that numbers the song: the counted release when it holds the recording; else the release the download was matched to, when it is of the album's group and holds it; else the earliest official release of the group that holds it, with the fewest tracks. A release of several media puts the song in its disc's folder, as an album's tracks are; a bonus song of a two-disc edition may then sit in `Disc 2` beside an album filed as one disc (a known limit). The title is the track's as MusicBrainz writes it, made safe (section 7).
- **Tags.** A song is tagged as a song of its album by the tag writer of stage 1c once it is merged (pull request 202): the album's title, the album artist, the numbering release's ids and track number, and the recording's id. Until it is merged, nothing is tagged, as no album is today (tags `pending`), and the stage's second pull request, which files songs from singles, waits for it: a single's files name the single as their album, so a media server would show them as an album of their own inside the album's folder (A64).
- **The cover.** `cover.jpg` is written only when the folder has none, as for an album; a single's cover is never written.
- **Navidrome** (stage 3) is told once for each import, as for an album: a scan of the album's folder, not one for each song.
- **The record.** The import's record names each song filed and the release it came from ("from Harbour Clerk (Single) [MP3 320]"), and `music_file.grab_id` keeps the grab, so the page of an album whose songs came from several downloads says which came from which.

### Bounds

| Bound | Value | Why |
|---|---|---|
| Songs asked by song in one search | 3 (`music.songs_per_search`) | At most 7 asks of each indexer for a search. |
| Groups asked for one song | 2: its earliest single and EP groups | Most songs have one single. |
| Searches of one run | `music.searches_per_run` (5 every 15 minutes), shared by every album that is due, by its switch, by its wanted songs or as an album a follow added, the least recently searched first | One budget: an album due for a song is one album more. |
| Searches before a song is given up | 20 (`music.song_searches_before_giving_up`) that asked for it, by song or as its whole album, and found nothing acceptable for it | An album's number before Needs attention. A song alone on its album is asked at 0, 6, 18, 42 and 90 hours, after about 8 days, and weekly from then: given up after about 15 weeks. |
| A song given up | Not searched by the schedule; no notice; Not found on Wanted and on its album's page, with Look again | Songs are many, and a song that no indexer has as a single is never found there: weekly searches of each would spend the indexers' limits for nothing. Question 17. |
| A new kind of source | When slskd (stage 8) or YouTube (stage 10) is first switched on, each Not found song is Wanted again with 3 searches left | A new source can find what the indexers did not have. |
| Missing songs with the switch on | Never given up: the album's rule (Needs attention after 20 searches, weekly from then) | As stage 1b. |
| A whole album for a song | 300 MB (`music.whole_album_max_mb`) | Above. |
| A song's release taken as a single | At most 30 minutes at its format's top | An album named as a single. |
| MusicBrainz for a song's groups | At most 3 requests (300 releases), 50 groups kept | A song on hundreds of compilations (A62). |
| Wanted songs | No limit of their own: each one is paced with its album | |

**A person retries** with Look again on a Not found song, with Search now (the album's search with every song in it, as a person's search), or with Search by hand, which lists the releases of every ask with their verdicts and lets a person grab one, by force when its verdict refuses it.

### Each step, what a crash leaves, and what the next run does

| Step | What a crash leaves | What the next run does |
|---|---|---|
| 1. Get this song's post | Before its commit, nothing; after it, the song, its album and the album's releases job, all or none. | The releases job runs; the album is searched in the next run. |
| 2. Reading a song's groups (the page) | The groups of an earlier read, or none, each with when it was read. | The page reads them again when it is opened; the post refuses an album that is not among the stored groups. |
| 3. The search | The search's rows and the songs' counts, written in one transaction by the acquire layer and the module's `candidates_stored()`: all or none. | The queue runs the job again, as any search job; a song's count rises once for each stored search. |
| 4. The claim | `music_grab` with `for_songs` and its `music_grab_song` rows, in the claim's transaction. | As any grab (stage 1b): the acquire layer's follow-up sends a grab not sent, or fails it. |
| 5. The download and the start of its import | As stage 1c. | As stage 1c. |
| 6. The decision | Nothing: `album_decide()` writes nothing. | The run decides again, on the files as the probe read them (`import_file.audio`). |
| 7. Placing a song | A song placed under its name, or a temporary name in the volume's work area. | Stage 1c's run taken up again: a placed song is rebuilt from its row and counted as filed; a temporary name is removed. |
| 8. Linking (`link_file()`, `finished()`) | Under the album's lock, in one transaction: the `music_file`, `filed_at`, the counted release's rule and the next search. | Taken up again with step 7. |
| 9. Stop wanting this song | The row deleted or not, under the album's lock. A song whose import was past step 6 may be filed all the same, as its confirmation said. | Nothing; a grab for songs none of which is wanted is ended at its import (above). |
| 10. A hold's answer with songs ticked | The new `music_song` rows and the import's overrides in one transaction, under the import's lock, with the question token checked. | The import runs with the overrides. |
| 11. Look again | One update and its event. | The album's search is queued. |
| 12. Telling Navidrome | After the commit, as stage 3: a failure is its own notice there. | Nothing. |

The tag writer's steps are those of pull request 202. Converting at import (stage 7) converts the songs of a grab for songs as it converts an album's, as one unit.

### Untrusted input

- **A person's words** in the song search: cut to 200 bytes and escaped, as T2 says.
- **MusicBrainz's titles** (a recording's, a group's, a track's) are anyone's edits: read within T1's bounds, with control and bidirectional characters dropped, and escaped on every page and notice, so a title `<b>Harbour</b>` shows as that text. In a path the safe-name rules of section 7 hold: "Up/Down" is written "Up Down", ".." is "Untitled", "AUX" is "AUX_", a title of 400 bytes is cut to 180, and no name leaves the album's folder; the volume write layer refuses a path outside the library folder.
- **The forms.** Get this song, Stop wanting this song, Look again and a hold's ticked songs are an administrator's, with the form's token. A recording id must be a UUID; the album chosen must be one of the recording's stored groups, or an album Axis has that holds it, read again at the post; a ticked song must be one the decision found in the download, checked under the import's lock.
- **Release names and files** of singles are an indexer's and a download's, met as T4 and T5.

T15 to T17 of section 24 are this stage's.

### The pages

- **Add music**: the search kind **Song**, as above.
- **Get this song** (`/music/songs/get`): as above.
- **An album's page.** The state's line names the wanted songs. The Tracks card gives each track's row, after its file: for a track that has no file, of an album whose switch is off, **Get this song**; for a wanted song, its state, and **Look again** when it is Not found, then **Stop wanting this song**, outlined as a warning, last. After the release's tracks, the wanted songs it does not hold, and the album's files of songs it does not hold ("Also in the library"). The formats' line when they differ, and a filed version's length when it differs from the track's. The box of the whole album on each wanted song's row, changed by its own small form. No button of the card is filled.
- **Wanted** (`/music/wanted`): the card **Songs you asked for**, each with its album, its state and why, and the same buttons; a filter of Not found.
- **Missing songs** (`/music/missing`): the filter **Also albums I asked for one song of**.
- **Music settings**: **Largest album to download for one song** (`music.whole_album_max_mb`).
- **History**: song wanted, song no longer wanted, song not found, looked for again, and each song filed with its download.

### Tests and stand-ins

The stand-ins: the stand-in MusicBrainz (`tests/axis-test-musicbrainz.h`), with new hand-made fixtures over its made-up albums: a recording search whose recordings name their releases and groups, and a browse of releases by recording in two pages, for "Harbour Clerk" on the album Copperfen Nights (B1) and its deluxe edition (C2), on the single Harbour Clerk (B6), on the compilation Ledger Songs 2015-2020 (B5), and a live recording on Live at the Example Hall (B4); the stand-in Newznab indexer (`tests/axis-test-newznab.h`) answering with single and album names; the stand-in download clients (`tests/axis-test-download.h`, `tests/axis-test-qbittorrent.h`); the stand-in Navidrome (`tests/axis-test-navidrome.h`); made-up audio from `tests/tools/make-music-album.sh` (tones of a track list's lengths, with the tags a test sets); and from stage 8, its stand-in slskd. Each scenario's test is named in tasks 11.2 to 11.11.

### What it takes from stage 4, and what breaks if that changes

Pull request 207 is not merged as this is written. Stage 9 uses:

| From pull request 207 | Used for | If it changes |
|---|---|---|
| `music_album.folder` at any depth; `music_artist_folder.folder` as a path of names | A song goes into its album's folder wherever recognition found it | A song of a recognized album would go into a new folder beside the person's: two folders for one album. |
| `load_recognized()` and `load_unknown()`; the hold `music_folder_songs` with its count of the songs skipped; `person_skips()` | Filing beside a person's copy, and knowing that the copy has the song | A song the folder has would be filed beside it as a second copy, or held with no reason given. |
| `AxisMusicFolderFacts.present_only` | A grab for songs weighed by its files only | Stage 9 adds the same weighing of its own. |
| Linking sets the counted release "only while it has no file" | The same rule in `finished()` | Recognition and the import would count one album against different releases. |
| `/music/missing` | Its filter of albums added for a song | The filter moves with the page. |
| The check of `music_event.kind` rebuilt from the kinds in use | Stage 9's migration rebuilds it the same way | A kind added by another branch could be lost. |
| `added_how` `on_disk` with the switch off | The albums songs are most often wanted for | Nothing in stage 9 changes. |

If 207 is not merged when stage 9's first pull request starts, that pull request waits for it, since it files into the folders 207 recognizes.

### Requirements on stage 8 (Soulseek)

What stage 9 needs of slskd's source, for stage 8's revision to design:

- **R8.1** A search for one song, by its first artist's words and its core title, whose candidates are single files: the peer, the folder, the file's name, size, bitrate and length, each bounded and cleaned as T11 says.
- **R8.2** A fetch of named files of one peer's folder, not only the whole folder: one file for a song, or an album's missing songs from a peer whose folder has the album. Its name in history and on the blocklist is `<user>:<remote path of the file>`, and blocking one file blocks no other file of its folder.
- **R8.3** A file's length as slskd reports it, kept with its candidate, so that a song is ranked by its length within the grace before anything is downloaded; a file with no length ranks after those whose length fits.
- **R8.4** A file's format from its extension and bitrate at the search and from its probe at import; the rule of mixed formats applies to a fetch of several files.
- **R8.5** Asked in the same search after the indexers, when they found nothing acceptable for the song, answering later as IRC does for books, within stage 8's pace (one search at a time, 5 seconds apart), and counted as an ask of the song's.
- **R8.6** A download of one file imported as a grab for songs, after stage 8's checks of files from strangers (a regular file inside slskd's folder, of the size it reported).

### Requirements on stage 10 (YouTube)

- **R10.1** YouTube is asked only for a song asked by song, wanted or missing, after the indexers, and Soulseek when it is on, found nothing acceptable for it in 3 searches, and only when the album's profile takes YouTube (question 4).
- **R10.2** A candidate carries its video's length; stage 9's grace and holds apply, and stage 10's wider second pass labels the difference.
- **R10.3** The file is kept as served and marked on the album's page ("1 song from YouTube, Opus 160 kbit/s"). It is never replaced by itself later; a person replaces it by hand (stage 6).
- **R10.4** Its query is written from MusicBrainz's words only (T12); a person's words never reach yt-dlp.
- **R10.5** A grab from YouTube is a grab for one song.

### Pull requests and their reviews

1. **Wanting a song.** The migration; MusicBrainz's recording search with its releases and the browse of a recording's releases, with their fixtures and A61 and A62; Add music's song search and the header's link; Get this song and the rank; the album's page, Wanted, Missing songs and Music settings; the states; Stop wanting this song, giving up, Look again and a new kind of source; the album's ask for a song with `whole_album`, its size limit and the ranking; the grab for songs and its import song by song, with its holds and refusals, from releases of the album's own group (a whole album, another edition); songs nobody asked for; filing into the album's folder and beside a person's copy, the numbering, the counted release's rule, the next search and Navidrome. Until the second pull request, a song is looked for only as its whole album, and a wanted song whose box is not ticked says so: "Axis can get this song only with its whole album, which you have not allowed." Needs questions 6 and 15 to 19, and pull request 207 merged. Its review, by someone who did not write it, before it is merged: a song filed into a folder that holds other files, names that are taken (also by case and Unicode's form), a crash at each step of the table, the forms with hostile ids, and titles with markup and path separators.
2. **Songs from singles.** The song's groups as the matcher's targets, the asks by song and their bounds (also an album's missing songs, with its switch on), the size of a single, a single ranked before a whole album, tags that name a song's group, and each song tagged as its album's. Needs the tag writer (pull request 202) merged; when it is merged before the first pull request starts, the two may be one. Its review, by someone who did not write it: a single's files filed under another album's name; a version of another length, a live version, a single whose B-side is a track of the album, tags of a third album, and an album named as a single.
3. **Soulseek for songs** comes with stage 8's source, or after it as a pull request of its own, under stage 8's review (files from strangers), with R8.1 to R8.6.

### Known limits, for `openspec/project.md` with the stage

- With indexers alone, a song that never came out as a single is found only as its whole album, and only when the person allows it.
- The header's search does not find songs.
- The songs of one album come one download at a time.
- A bonus song of a two-disc edition may sit in `Disc 2` beside an album filed as one disc.
- A song filed and later deleted is not fetched again by itself.
- A wanted song that is not found is given up quietly, after about 15 weeks for a song alone on its album.
- A download that brings other songs of the album files them only when a person ticks them on a hold that was made anyway.

## 17. YouTube for single songs (stage 10)

An outline; its revision writes it in full.

- **What it gives.** YouTube's audio is lossy. `bestaudio` takes the best audio-only format, and yt-dlp ranks Opus above AAC. The usual formats are believed to be Opus at about 160 kbit/s and AAC at 128 kbit/s (A30). A format with dynamic range compression ("-drc") is avoided. Axis keeps the stream as served and states what the probe reads: "YouTube, Opus 160 kbit/s", never "MP3 320". An audio-only fetch keeps the YouTube spec's rule: no option that re-encodes, no `-x` conversion (A31).
- **Songs only.** A YouTube Music album is believed to be a playlist (A32), and the downloader refuses playlists. In this module YouTube gives single songs only (question 4).
- **Finding the track.** Search YouTube Music's songs first, then YouTube's own search with `ytsearchN:`. Score: 60 more for an "Artist - Topic" channel, 20 when the artist is named, 15 for "official audio", 5 less for a music video, 1 less for each extra word, 2 less for each second of difference in length. Require the length within twice the grace or 6 seconds, every word of the core title in the video's title, and none of the words live, cover, karaoke, instrumental, remix, sped up, slowed, nightcore, 8d, reverb, bass boosted, loop, reaction, tutorial, lesson, piano, acoustic, mashup, lyrics, clip and trailer, unless the wanted title has the word. A second pass allows 20 seconds or 15 percent when the artist is named, and labels the file with the difference. Three candidates are kept.
- **The search is new to the YouTube spec,** which passes yt-dlp only an address that Axis writes from a video's id. Axis writes `ytsearch10:<words>` from MusicBrainz's words only, folded to letters, digits and spaces, after `--`. This needs its review.
- **Risks.** Without a proof-of-origin token, formats are skipped or answer 403, and an address can be blocked; YouTube can limit a session for up to an hour, and 429 is a block of the address. yt-dlp's stable release is about monthly and prone to breakage outside it, so music raises the cost of a stale yt-dlp in the image. Downloading from YouTube is against YouTube's terms; the source is off by default, as the downloader is, and its page links to the terms. Axis's yt-dlp reads no cookies, so an upload that needs an age check fails.
- **Profiles.** A profile of MP3 only does not take YouTube unless its switch "Convert YouTube audio to MP3" is on, which is lossy to lossy and says so (question 4).

## 18. Saving space in the library (stage 11)

An outline; its revision writes it in full, on the machinery of stage 7.

- The albums already in a Music folder are converted through conversion runs, with the music profiles (Keep lossless, Space saver, Maximum compatibility), their estimates and trials, on the server's worker or a conversion worker, an album as a unit.
- The originals are retired only after every check of the album passes, and go to the recycle folder as any original does.
- The tags Axis wrote and the MusicBrainz ids are carried over and checked, so that the album stays matched; the album's `music_file` rows take the new format; media servers are told after each album.
- An album converted by Axis is recorded as such. It then no longer meets a lossless profile, and Axis does not search for another copy: no upgrades.
- Nothing lossy is converted to lossy by default.

## 19. Requests for music (stage 12)

An outline, in the shape of Books stage 7:

- A request is for one album: a title of the kind `album`. It never names a release, a format or a file. An artist's page shows each album with its own Request.
- One open request for each album; a second person follows it.
- The states are the album's, worked out when a request is read. An album In library is Available; Partly in library is Available in part, and its request turns its switch on.
- In two pull requests: the requests and Axis's own pages, then the portal's Music tab and the portal API, with the portal's rules for a new kind.
- Requests for a single song are not part of it (open question 4).

## 20. Listening outside the house (stage 13)

An outline; the stage starts with a design of its own, reviewed before any code, since it streams a household's library to the internet.

- A music section in the request portal, for the people an administrator allows by a switch of its own ("May listen to music"), off by default.
- The portal holds no media and no database connection (`openspec/project.md`, "The request portal"). So a track is streamed from the daemon through a new part of the portal API: a byte range of one file at a time, for a signed-in person allowed to listen, with the daemon's volume guard and the portal's limits of requests for each person.
- The first version plays files as they are; a browser that cannot play a format says so, as in Axis's own player.
- What the design must settle: which roles; how a stream is limited for each person and each day; what a stolen session could take; how the portal answers ranges; and whether a lossy copy for mobile data is made on a worker ahead of time.

## 21. The Subsonic API, served by Axis (stage 14)

The owner decided on 2026-12-24 that Axis speaks the Subsonic API, with the OpenSubsonic extensions, itself, after the Navidrome stage. The stage starts with a design of its own, reviewed before any code. What is known, and the decisions inside that stage with the default its design takes:

### The protocol

- **Subsonic.** A client signs in with `u` and either `p` (the password, plain or hex, "for testing purposes" since API 1.13.0) or `t` and `s`, where `t` is the MD5 of the password and a salt that the client picks; `v`, `c` and `f` (`xml` or `json`) complete a request. To check `t`, a server must know the password itself.
- **OpenSubsonic** extends Subsonic. Its API key extension passes `apiKey=<key>` without `u`; keys do not expire, a user can see and revoke them, and it recommends that servers drop the token and salt. Other extensions include `formPost`, `transcodeOffset` and `songLyrics`.
- **The calls a client uses, by purpose:** to connect, `ping`, `getLicense` and `getOpenSubsonicExtensions` (open to all); to browse, `getMusicFolders`, `getArtists`, `getArtist`, `getAlbum`, `getSong` and `getAlbumList2` (the calls by tags; `getIndexes` browses by folders); to search, `search3`; to listen, `stream`, `download` (the original, never transcoded) and `scrobble`; covers, `getCoverArt`; a person's own state, `star` and `getPlaylists`.
- **`stream`** takes `id`, `maxBitRate`, `format` (`raw` for the original) and `estimateContentLength`. A server transcodes when `format` or `maxBitRate` asks for it.
- **Apps.** Symfonium (Android), substreamer (iOS and Android), Amperfy (iOS and macOS), play:Sub (iPhone and iPad), Ultrasonic and Tempo (Android) speak Subsonic or OpenSubsonic; which of them take an API key was not checked (A33).

### The decisions inside the stage

| # | Point | The default its design takes | Why |
|---|---|---|---|
| S1 | How an app signs in | OpenSubsonic API keys only. A person makes a key for each app on their account page, sees when each was last used, and revokes it. A key is stored as a hash. No password and no token sign-in. | Axis keeps argon2id hashes of passwords (`src/web/axis-password.c`), so a token sign-in would need passwords kept in a form that can be read back. A key for each app can be revoked alone. |
| S2 | What an app that knows only token sign-in does | It cannot connect, and the guide page lists the apps tried with keys. | The alternative is a separate app password for each app, kept so that it can be read back, which S1 avoids. |
| S3 | Transcoding | None in the first version: originals only. A request with `format` or `maxBitRate` gets the original, with its true `Content-Type` (A45). | The daemon never encodes in its own process. A lossy copy made ahead of time on a worker is a later step. |
| S4 | The first calls | Connect, browse by tags, search, `stream`, `download` and `getCoverArt`. Then `scrobble`, `star` and play counts. Playlists last, if ever, since playlists are a module of their own. | What a phone needs to play a library. |
| S5 | Where it is served | By the daemon on the home network first. From outside the house only through the portal, after stage 13's design and its review. | The portal is the only program of Axis's that faces the internet. |
| S6 | Who may | A person with "May listen to music" (stage 13's switch). | One switch for listening, wherever it is. |

Its size is believed to be 3,000 to 5,000 lines of C with tests and a fuzz target for the request parser, in four or five pull requests (a guess from the size of similar code, A34).

## 22. Pages

Named plainly, under Media, Music. Every row of actions follows the rule of the change `action-rows`: everything that can be pressed is a button, of three looks, the destructive action last and set apart, labels that are verbs and never cut.

| Page | Address | What it shows |
|---|---|---|
| All | `/music` | Every album in Axis, with its cover, artist, year, type and state; filters for state, artist and type; the three views of the other lists. |
| Artists | `/music/artists` | The artists in Axis, with how many albums each has and in what states, and from stage 5 whether it is followed. |
| Wanted | `/music/wanted` | The albums that are wanted, wait for a person or need attention, each with why; from stage 9, the card Songs you asked for, with each song's state. |
| Missing songs | `/music/missing` | Stage 4: the albums that lack only a few songs, with their switch; from stage 9, the filter Also albums I asked for one song of. |
| History | `/music/history` | What Axis did for music: added, searched, grabbed, held, filed, tagged, refused. |
| An album | `/music/albums/<id>` | The cover, the artist, the year and type, the state and why; the release (reference, matched or chosen) with Choose the release; the tracks, with their files and, from stage 2, their players, and from stage 9 Get this song, a wanted song's state, Look again and Stop wanting this song on a track's row; "Get the missing songs" or "Get this album", or "Stop looking"; a hold's question; the last search's releases with their verdicts; Search now and Search by hand; **Album settings** (profile, folder); from stage 6 the Tags card; Remove. |
| An artist | `/music/artists/<id>` | The artist's albums from MusicBrainz by type, ticked as section 3 says, with Add these albums; from stage 5, the card Follow this artist, or Followed with Stop following. |
| Add music | `/music/add` | Search by artist, album or both, or a MusicBrainz address, and from stage 9 by song; also reached from the header's search, whose results get a Music tab of artists (asked of MusicBrainz) and stored albums, and link here. |
| Get this song | `/music/songs/get` | Stage 9, for administrators: the albums that hold a song's recording, ranked, the box that allows its whole album, and Get this song (section 16). |
| Format profiles | `/music/profiles` | The format profiles, for administrators; from stage 7 each format's **Kept as**, **Convert M4A to MP3**, **Also keep the lossless files**, and copies. |
| Music settings | `/music/settings` | For administrators: the naming choice, the default format profile, the contact for MusicBrainz with where to read its rules, and MusicBrainz's card: the last answer read, the last that could not be read and why, and the queue of lookups. |
| Music on disk | `/music/on-disk` | Stage 4, for administrators: the recognition's progress, the albums that wait with their questions, and the folders not recognized. |
| Import folder | `/music/import-folder` | Stage 4, for administrators: each import folder's files that wait, with the reason and what can be done. |
| Tag plans | `/music/tags` | Stage 6, for administrators: the plans of tags and of names, their runs, and Undo. |

Media's second row names Music after Books. Music's third row lists, in order: All, Artists, Wanted, Missing songs (from stage 4), History, and for administrators Format profiles, Music settings, Music on disk, Import folder (while one exists) and Tag plans (from stage 6).

## 23. Notices

Each names its one album, folder, source or helper, and links to the page where it is acted on:

- A download held with a question, "Waiting for you": the hold on the album's page.
- An album that needs attention (nothing acceptable after its searches, a chosen release no longer listed, its library folder gone): the album's page.
- MusicBrainz's answers that cannot be read, three in a row, "Worth a look": Music settings.
- The tag helper that cannot run, for administrators, one notice: Helper programs.
- Stage 3: a Navidrome that refuses its credential or does not answer: its row on Media servers, as for Plex and Jellyfin.
- Stage 4: an album on disk that waits, "Waiting for you", grouped with its kind: its row on Music on disk; a file in the import folder that waits: its row on Import folder.
- Stage 5: a follow whose refresh failed three times in a row: the artist's page.
- Stage 7: no worker can convert downloads to MP3, for administrators, one notice: the Workers page. An album filed as it came after a conversion failed is not a notice; its page says why (section 14).
- Stage 8: slskd not reached, or not logged in to Soulseek, for an hour while something waits for it: its row on Download clients.
- Stage 9: a download for a song held with a question is the album's `music.held`, which names the song and links to the hold. No new kind: a wanted song, a song filed and a song given up are no notices (question 17).

Not notices: an album Partly in library, a refused download, an album added by a follow, the recognition's progress, and from stage 9 a song wanted, filed or not found. Each of them is in History, and the ones that plugins can carry are events.

## 24. Security: what is untrusted, and how each is met

Every place where Axis reads hostile files or fetches from the internet, with the stage that brings it:

| # | Where | What is untrusted | How it is met | Stage |
|---|---|---|---|---|
| T1 | MusicBrainz's answers | JSON from the internet, of a database anyone may edit | The bounded JSON reader; at most 4 MB an answer, 1,000 bytes a string, UUIDs checked, dates and lengths checked; valid UTF-8; control and bidirectional characters left out of what is kept; every value escaped on pages; an entry of another shape left out; fuzz target `fuzz-meta-musicbrainz`. | 1a |
| T2 | The search query | A person's words | Cut to 200 bytes; every character of the search syntax escaped; it can only change what the search finds. | 1a |
| T3 | Covers | An image from the internet, behind redirects | Only from the Cover Art Archive's origin; redirects followed only to `archive.org` and its subdomains, over HTTPS, at most two, the address checked public, nothing secret sent; JPEG or PNG only, at most 4 MiB, its size read from its header; served from Axis's copy with `nosniff`. | 1a |
| T4 | Release names and indexers' attributes | Text from indexers | At most 512 bytes of valid UTF-8; read as text, never as a path; fuzz target `fuzz-release-music`. | 1b |
| T5 | Downloaded audio files | Files from strangers | Probed by ffprobe in the helpers' sandbox, as today; the daemon reads its JSON within bounds; no parser of audio in the daemon; archives never unpacked; cue sheets not read; at most 3 levels and 500 files walked, links not followed; a download's file names never used for the library's names. | 1c |
| T6 | Writing tags | A parser of hostile files, from another project | TagLib only in `axis-music-tag`, in the sandbox under the probe profile, with descriptors only and limits of time, memory and output; its result probed and its audio compared before it is used; placed only through the volume write layer; its self-test before any result is trusted; fuzz target `fuzz-music-tag`, run under the sanitizers. | 1c |
| T7 | Names from MusicBrainz in paths | Text anyone may edit | The safe-name rules of section 7; no part `.` or `..`; bounded lengths; the volume write layer refuses a path outside the library folder. | 1c |
| T8 | The player's lists | Expiring links | Made by a POST with the form's token; each link expires as a file's play link does; the list is not cached. | 2 |
| T9 | Navidrome's credential | A secret of another service | A secret setting; sent only to the server's own address; in a form body where Navidrome offers it, otherwise in an address that is never logged and is blanked in every message; the media servers' outbound binding. | 3 |
| T10 | The import folder | Files a person put there, possibly from anywhere | As for books: settled, leased, moved by name and SHA-256, and a crash at each step recovered; then checked as a download. | 4 |
| T11 | slskd's answers | Names, folders and user names from strangers | Bounded and cleaned text, never a path; Axis computes each file's place, takes regular files inside slskd's folder only, of the size reported, audio and a cover only; the key in a header only; fuzz target `fuzz-download-slskd`. | 8 |
| T12 | The YouTube search | MusicBrainz's words given to yt-dlp | Folded to letters, digits and spaces, after `--`; yt-dlp's sandbox and its bounded output as today. | 10 |
| T13 | The portal's stream and the Subsonic API | Requests from the internet or from apps | Their own designs and reviews; API keys stored as hashes; the request parser fuzzed; limits for each person. | 13, 14 |
| T14 | Converting at import | ffmpeg decodes a download's files, and writes files that are filed | On a worker only, never in `axisd`, under `AXIS_SANDBOX_CONVERT` with descriptors only and limits of time, memory and size; the arguments by the audio grammar, checked by the daemon and again by the worker, never through a shell; the gapless facts read by ffprobe under the probe profile; each result checked by the daemon (A1 to A12) before anything is filed, and never filed in place of its source. | 7 |
| T15 | The song search and the groups that hold a recording | A person's words; JSON of a database anyone may edit | T2's and T1's rules: the words cut and escaped; the bounded reader, text cleaned, UUIDs checked; at most 3 pages of releases and 50 groups kept for each recording; the fuzz target `fuzz-meta-musicbrainz` gains seeds of both answers. | 9 |
| T16 | Get this song, Stop wanting this song, Look again, and the songs ticked on a hold | Ids that a browser posts | For administrators, with the form's token; a recording id must be a UUID; the album must be one of the recording's stored groups, or an album Axis has that holds it, read again at the post; a ticked song must be one the decision found among the download's files, checked under the import's lock with the question token. | 9 |
| T17 | A song from another release (a single, another edition) filed under its album's name | Files and tags that name another album | Matched by its recording id, or by its title and its length within the grace; tags that name one of the song's own groups expected, any other held; the safe names of section 7 inside the album's folder only, never over a name and never a second copy of a recording; a file that is no track of the album never filed; tagged as the album's song by the tag writer of stage 1c before songs from singles are filed. | 9 |

## 25. Migrations

One migration for each stage that needs one, each only adding tables, columns and wider check constraints, made with `make new-migration`, each new foreign key with its index:

| Stage | Migration | Adds |
|---|---|---|
| 1a | `music_catalogue` | The kind `album` in the checks of `meta_title`, `meta_external_id` and `meta_search`; `meta_music_group`, `meta_music_artist`, `meta_music_credit`, `meta_music_release`, `meta_music_medium`, `meta_music_track`, `meta_music_recording`; `music_artist`, `music_artist_folder`, `music_album`, `music_event`; `music_profile` with the two built-in profiles, so that an album added in 1a has its profile, whose checks at search come in 1b. |
| 1b | `music_search` | `music_search`, `music_candidate`, `music_grab`, `music_blocklist`, of the shape of the movies'; `music_categories` on each indexer source, defaulting to 3000, 3010 and 3040. |
| 1c | `music_import` | `music_file` and `music_hold`; `music` in the checks of `import_file.kind` and `import_file.role`; the registry of each module's tables for history, plugins and notices, with the rows of the four modules; the plugin triggers on `music_grab` and `music_file`. |
| 2 | None expected | |
| 3 | `music_navidrome` | The kind `navidrome` in the media servers' checks. |
| 4 | `music_identify` | What a file of a Music folder said (`music_disk_file`); the import folder's settings for music; the values `on_disk` and `import_folder` in the check of `music_album.added_how`, and `identify` and `import_folder` in that of `music_file.came`. |
| 5 | `music_follow` | `music_follow`, `music_follow_skip`. |
| 6 | `music_tags` | `music_tag_plan`, `music_tag_change`, `music_move_plan`, and their kinds of `music_event`. |
| 7 | `music_convert` | `import_convert_unit` and `import_convert_song` (an album's conversion at import and each song's plan, result and checks); `music_profile.convert_m4a` and `music_profile.keep_lossless_root`; `music_file.converted_from` and `music_file.convert_song`; `music_kept_copy` (section 14). |
| 8 | `music_soulseek` | The client kind `slskd` and the protocol `soulseek` in the checks of `download.protocol`, `import.protocol`, `music_grab` and `music_candidate`; the source's searches and releases. |
| 9 | `music_songs` | `music_song`, `music_grab_song`, `music_grab.for_songs` and the catalogue's `meta_music_recording_group` (section 16); the kinds `song_wanted`, `song_unwanted`, `song_not_found` and `song_looked_again` in the rebuilt check of `music_event.kind`. |
| 12 | `music_requests` | The kind `album` on `request`, `request.album_id`, and the module's switch and limit on `app_user`. |
| 13 | `music_listen` | `app_user.music_listen`. |
| 14 | `music_subsonic` | `music_api_key`: a person's key for one app, its hash, when made, when last used, when revoked. |

## Stages

Each stage stands alone, ends in something the owner can use on their own system, and adds its guide page, its known limits and the updates of the shared guide pages that list modules. The order is the owner's decisions of 2026-12-24 written into the survey's order: the player and Navidrome right after the first import, following right after the recognition of the collection, and converting at import directly after the tags stage and before Soulseek.

| Stage | What the owner can do at its end | Pull requests | Review |
|---|---|---|---|
| 1a | Switch Music on, pick the naming, find an artist, review its albums by type and add them; see album pages with tracks and covers; see them on Wanted. | One. | A new fetch from the internet, with redirects: reviewed. |
| 1b | Have an album found on Usenet or a torrent indexer, ranked by its format profile, and sent to a download client. | Two: the reader and the profiles; the search and the grab. | |
| 1c | Have the download checked, matched to a release, tagged and filed by the naming choice; a partial or near album held with one question. | Three: the tag helper's design, then the helper with TagLib in the image, then the import. | Writes into a library and runs another project's parser of hostile files: the helper's design reviewed before code, and each pull request reviewed. |
| 2 | Play an album's tracks on its page, one after another where the browser allows, or in another player through a list of play links. | One. | |
| 3 | Have Navidrome told after Axis files or changes music, and listen on a phone through Navidrome. | One. | Keeps a secret of another service: reviewed. |
| 4 | See the albums a Music folder holds added to Axis, without a change to their files; answer the few unsure ones; see Missing songs and switch some on; see duplicates; put albums into an import folder and have them filed. | Two: recognition with Missing songs; the import folder. | Moves the files a person put into the import folder: reviewed. |
| 5 | Follow an artist, with all albums from a reviewed list or only new ones. | One. | |
| 6 | Switch Fix tags on, preview and run a plan that fixes the tags of albums already there, undo it; bring a library to the naming choice by a reviewed plan; replace an album's files by hand. | Three: the design; Fix tags with undo; names and folders. | Writes into files Axis did not make: the design reviewed before code, and the code. |
| 7 | Keep lossless downloads as MP3 V0, and have M4A downloads re-encoded to MP3 when the profile's rule is on: each album converted as a unit at import on a worker, and filed as it came when its conversion fails. | Three: the design; audio conversion of an album in the conversion layer; the profiles and the import. | Files converted files in place of a download: the design reviewed before code, and the code. |
| 8 | Have albums searched and fetched from Soulseek through the slskd already running, in the order of sources. | Two: the client; the source. | Keeps a key, and the files come from strangers: reviewed. |
| 9 | Want one song, or an album's missing songs, and have each found and filed in its album's folder. | Two, and a third with stage 8: wanting a song; songs from singles; Soulseek for songs (section 16). | Writes into an album's folder that holds files already, and files a file of another release under the album's name: each reviewed. |
| 10 | Have a song that no other source has fetched from YouTube Music, labelled as served. | One. | A new kind of fetch: reviewed. |
| 11 | Convert albums already in a library to save space, through conversion runs. | One or two. | Replaces files in a library: reviewed. |
| 12 | Let others ask for an album, in Axis and in the portal. | Two. | Changes the portal API: reviewed. |
| 13 | Listen outside the house through the portal. | Its design, then two or three. | Streams a library to the internet: the design reviewed before code, and the code. |
| 14 | Connect a phone app that speaks the Subsonic API to Axis. | Its design, then four or five. | A new API that apps sign in to: the design reviewed before code, and the code. |

Dependencies: 1b needs 1a; 1c needs 1b; 2 and 3 need 1c; 4 needs 1c (its checks and names) and 3 only for telling Navidrome; 5 needs 1a and is best after 4, so that a follow knows what is on disk; 6 needs 1c's tag writer and 4's recognized files; 7 needs 1c's tag writer and the conversion layer's workers, and could move earlier, since it does not need 6, if the owner wants a library of MP3 served sooner; 8 needs 1c; 9 needs 8 for Soulseek's single tracks and works with indexers without it, its first pull request needs 4's recognition (pull request 207) and its second 1c's tag writer (pull request 202); 10 needs 9; 11 needs 7; 12 needs 4; 13 needs 12's portal work; 14 needs 13 for listening outside the house and can serve the home network before it.

**Retiring Lidarr and Soularr.** Lidarr's work for the owner (wanted albums, new releases of followed artists, Usenet and torrent searches, the import, tags and names) is covered after stage 5. Soularr's (Soulseek for the wanted albums) is covered after stage 8. A household whose library is kept as MP3 from lossless sources also waits for stage 7.

## Where it is hard

- **Many files to many tracks.** The import's assignment, its distance, its hold and its rule of filing only what an album lacks are new to Axis and write into libraries. The tests are tables of made-up albums with every shape of fault: a missing track, an extra track, two discs, a deluxe edition, a vinyl rip with long gaps, files numbered wrongly, two album tags in one folder.
- **A release among many.** Popular albums have dozens of releases. The reference release decides what "complete" means, and a person's choice of release changes it; a test checks each rule of section 2.
- **Writing into a person's files.** A tag write must never change the audio, never leave a half-written file under a library's name, and never lose the original before the result is checked. The design of the helper says how, and its review tries a crash at each step, a full disk, a file changed between the copy and the rename, and a helper that writes garbage.
- **Another project's parser in the image.** TagLib is large and parses hostile files. It stays out of the daemon by the sandbox, is fuzzed by Axis, and is linked by the helper alone.
- **MusicBrainz at one request a second.** Recognizing a large library takes hours, and a person's searches must stay quick meanwhile. The queue of lookups gives a person the first token of each second.
- **The metadata kind runs through everything,** as it did for books: four checks, the provider's parts, the header's search, and the branches on the kind.
- **Shared SQL that names each module's tables.** The registry of stage 1c touches history, plugins and notices of every module; their tests are the guard.
- **"Track" and "artist" are words the code uses for other things** (an audio track of a film's file, a person of a film's cast). Every name of the catalogue says "music".
- **Audio conversion of an album as a unit** is new to the conversion layer. Its gapless facts depend on records that ffmpeg applies by version and by where they sit, its MP3 muxer writes a short padding for one length in 25, and its checks of the sound have thresholds measured on generated sound only (section 14). The known limit of the Space saver that converted nothing was a fault of the scale test's data (task 9.1).
- **Files from strangers through slskd,** whose names and folders are text from anyone.
- **A song from another release filed under its album's name** (stage 9): a single's file is the album's track only by its recording id or by its title and length, and a wrong version filed would make the album's page and tags say what it is not; the rules of section 16 decide song by song, and its tags wait for the tag writer.
- **The browser decides the player's continuity.** Whether the next track starts by itself is the browser's choice; the page says what happens.

## Assumptions to verify

Each is believed and not confirmed. The stage that depends on it checks it, and its result goes into the stage's known limits or into this list's history.

MusicBrainz and the Cover Art Archive (stage 1a):

- A1. Whether MusicBrainz's 503 carries Retry-After.
- A2. That browsing release groups by artist with no type gives every primary and secondary type.
- A3. That the count of a browse of release groups is named `release-group-count`; it was read in other software, not on a page of MusicBrainz.
- A4. That a browse of release groups by artist lists a group under every artist of its credit.
- A5. That a lookup of a merged id answers with the entity it was merged into.
- A6. That MusicBrainz's core data is released under CC0.
- A7. That two redirects reach every image of the Cover Art Archive.
- A8. How the Cover Art Archive chooses a group's front beyond "the community", and its rate limit, about which its page contradicts itself.
- A42. That an artist's lookup takes `inc=aliases`, which was not on the page read; the header's search would use the aliases.

What stage 1a's sessions found (task 1.6). Both ran in the foreground with the User-Agent `Axis/1.1.0 ( https://github.com/averagenative/axis )`, and MusicBrainz's own load stopped both early. The first, on 2026-12-24 at one request a second, was answered 503 at its first request, a search of one well-known artist, and stopped there. The second, on 2026-12-25 at one request every 2 seconds, tried a 503 at most twice more after the wait it asked for and stopped when a request failed three times: it made 5 requests to musicbrainz.org and none to coverartarchive.org. Its search of artists was answered 503 and then 200; its look-up of that artist was answered 503 three times, 4 seconds apart. `src/meta/axis-meta-musicbrainz-assumed.h` holds each item, and `tests/fixtures/musicbrainz/recorded/` the answers' shape.

- A1: CONFIRMED, twice. Every 503 carried `Retry-After: 1` and a JSON body with one member, `error`. Its `X-RateLimit-Zone` and `X-RateLimit-Who` named the limit of the whole service (`global`) or of its search servers shedding load (`search`, `search-shed`), never the address's own, so a 503 comes from others' load as well as from Axis's own pace, and one second's wait does not always end it. The provider pauses for the time asked and sends the request once more.
- Call 1, the search of artists: CONFIRMED as Axis reads it. `count`, `offset` and `artists`; each artist's `score` is a whole number, not text; `country` and `disambiguation` are left out when there is none, never sent empty. Axis's reader read every artist of the real answer and left none out. A search's answer also gives each artist's aliases without being asked.
- A2 to A8 and A42: STILL ASSUMED, untried. The fixtures are written by hand to the documented shapes. A3's names are kept in one place, the assumed header. A4 is no longer needed for an album of two artists to be each one's (see the departures below).

The third session, at stage 1c's start (2026-12-25), ran at one request every 3 seconds with the same limits, ran to its end, and was never answered 503 or 429: 13 requests to musicbrainz.org (11 calls of the web service and the pages of its data licence and of the Cover Art Archive's API), 4 to coverartarchive.org, and 4 to archive.org's hosts, the redirects of two covers followed one at a time. It asked an artist of about 600 release groups, an album of about 40 releases, and a group of two artists. Nothing it saw changed the code. `tests/fixtures/musicbrainz/recorded/` holds each answer's shape with made-up values, and `tests/test-meta-musicbrainz.c` reads them (`/meta/musicbrainz/parse/recorded-artist`, `recorded-groups`, `recorded-releases`, `recorded-release`).

- A2: CONFIRMED. A browse with no type gave the primary types Album, Single, EP, Broadcast and Other, groups with no primary type (null), and the secondary types Compilation, Live, Remix, Soundtrack, Demo and Interview. A group's `first-release-date` may be the empty text.
- A3: CONFIRMED. `release-group-count` and `release-group-offset`, `release-count` and `release-offset`, whole numbers. A page of releases with recordings held 31 of 39 releases at `limit=100` (483 tracks): the offset advances by the releases a page gives, as the fetch does.
- A4: CONFIRMED. A browse of one artist listed groups whose credit names it second ("vs.", "feat."), and none whose credit does not name it. A duo that MusicBrainz keeps as an artist of its own is one credit.
- A5: STILL ASSUMED. The session knew no merged id to ask for, and the web service lists none.
- A6: CONFIRMED by MusicBrainz's page of the data's licence: the core data under CC0, the supplementary data under a Creative Commons licence that forbids commercial use.
- A7: CONFIRMED for a group's `front-500` and a release's `front-1200`: a 307 to `archive.org/download/`, a 302 to a storage host under `.archive.org`, all over HTTPS, then the JPEG. A JSON listing is a 307 to an `index.json`; Axis asks for none.
- A8: CONFIRMED as far as could be seen. A group's front is the front of one of its releases that the community chose, here not the first official release of the browse; so the import's rule (the matched release's own front first, section 8) stands. The Cover Art Archive's page still says both that no rate limit is in place and that a rate exceeded is 503, and its answers carried no rate-limit header: the limit stays unknown, and covers keep MusicBrainz's limiter.
- A42: CONFIRMED. An artist's look-up takes `inc=aliases`; its aliases name their dates `begin`, `end` and `ended`, where a search's name them `begin-date` and `end-date`. Axis asks for no aliases yet.
- The shapes of calls 2 to 6: CONFIRMED as Axis reads them, no entry left out. A look-up and a browse send `disambiguation` always, the empty text when there is none, and a medium's `title` likewise; a release's `barcode` is the empty text or null; Axis reads an empty text as none. A track's title and length are its own and may differ from its recording's; a record's track numbers are printed ("A1"), its position a number. Stage 1c's import matches files to tracks by the track's own length and title, with the recording's as evidence (section 6).

Departures of stage 1a's first part from this design, each recorded where the code has it:

- The browse of an artist's release groups asks for each group's credit (`inc=artist-credits`). An artist's albums are read from the stored credits, so an album of two artists is listed under each whatever A4 comes to, with no table of membership.
- An artist merged into another keeps its old ids in `meta_music_artist.former_mbids`, as an album keeps its old id in `meta_external_id`. An answer that names the artist by an old id (a search's, while its index lags), or a credit that does, is that artist and changes nothing of it: a merge is never undone (task 1.77).
- A track's credit is stored only when it differs from its release's.
- A search of artists is not cached in `meta_search`: it is a person's, and it is asked for once a page.
- The 200 bytes of a query hold the whole query, its field, quotes and the artist's part included, so that the query sent is at most 200 bytes. The artist's name takes at most half.
- A text over 1,000 bytes leaves its entry out. Control and bidirectional characters are dropped from a text, as for every provider (`axis_meta_clean_text()`), and do not leave the entry out.
- A cover passes the artwork cache's checks as every provider's does: a JPEG, PNG or WebP of at most 4 MiB whose header gives its size.
- A person's request goes first through the limiter of whichever provider it waits for, not MusicBrainz's alone.
- An answer over 4 MB fails the look-up as "unavailable", with the reason "larger than the limit", as for other providers.
- The stored releases of an album are read with the reference release first, then the earliest.
- The module's own tables (`music_artist`, `music_artist_folder`, `music_album`, `music_event`, `music_profile`) come in the second part of stage 1a, with the module, in a migration of their own. The first part's migration, `music_catalogue`, holds the metadata layer's.
- The header's search (task 1.1's last part) asks MusicBrainz at most once a search, for the artists, and only for a search that an administrator sent: the box's form, a tab or a kind chosen, not what htmx sends after each pause in typing (the trigger is the box, `search-q`). The albums it shows are those the store has, by title or by a credited artist's name; an album is found by its title on MusicBrainz on Add music, which the results link to. A search typed and not sent, one of a person who is not an administrator, and another kind's tab ask nothing; Music is never a section that comes later, as books are in "All". The aliases that a search of artists gives (A42) are not read yet.

Departures of stage 1b's first part (the names, the words and the profiles' decision) from this design:

- The reader reports what a name states and infers no format. The scene's rule for a name with no codec (V0, or 320 from WEB, in MP3's category; lossless in 3040's) is `axis_music_format_of()` in `src/modules/music/axis-music-format.c`, which knows the category. A bitrate or a LAME quality with no codec is MP3 in the reader itself.
- A scene name is read as one only with a mark understood at its third field or later, and an artist and an album that are not empty; else it is read as a dotted name. Its fields after the album that are not understood are joined with spaces, so that no text the reader reports is longer than the name.
- What is read off the end of a tracker title (a year, the mark EP) is kept whole beside it in `album_whole` ("Summer of 1999", "Example Lanterns EP"), so that a matcher compares both: a word that is a mark may be a title's.
- The words of titles and artists fold through `axis_release_title_words()`, beside the title key in `src/release/axis-release-match.c`, which keeps the words apart and reads no roman numeral. "Goin'" is "going" only for a word of four letters or more, so that "Sin" is not "Sing"; a censoring mark stands for one letter.
- The size checks use kilobits a second over the album's length. The floors not in section 4 are the project's: 230 for MP3 256, 170 for MP3 192, 100 for an MP3 of a rate not stated, 48 for Opus, 64 for Vorbis. The tops are CD audio (1,411) for a lossless format at 16 bits, and 24 bits at 192 kHz (9,216) for one whose depth is not stated, since a FLAC that names no depth is placed as 16-bit until its files say.
- A release that names no format, in a profile that takes one, is placed by its category at the profile's last MP3 or last lossless format, and with no category after every format the profile names, never preferred.
- A word a profile refuses is matched by folded words, whatever separates them in the name ("live at the example hall" is in "Live_at_the_Example_Hall"), not as a pattern.
- The Format profiles page changes a built-in profile's wait and words; a profile whose formats are all preferred has no wait to set. What each format is kept as is read from `music_profile.kept_as` and shown; widening its check to the conversion targets is in migration `music_search`.
- Question 3: stage 1b takes its default for the built-in profiles, which the owner's decisions of 2026-12-24 bind (MP3 V0 the target of converting, 24-bit after 16-bit); the default profile stayed "Lossless" until the owner's answer of 2026-12-25 made it "MP3 first" (see "Decisions for the owner"). Task 0.1 stays open for the owner's word on the rest; the owner set the wait of "MP3 first" to 1 day on 2026-12-25.

Departures of stage 1b's second part (the indexers, the search and the grab) from this design:

- An album with no Music folder stays Wanted, says "It has no Music folder yet", and is not searched; it is not Needs attention, since an album may be added without one. A folder that is gone is not told apart from none yet.
- Needs attention after 20 searches is read from `music_album.searches_unfound`, which the search counts: no state is stored. The twentieth writes one event, `attention`, and the album's next search comes no sooner than a week. A change of profile sets the count to 0.
- Between the grab and the import (stage 1c) a finished download stays at its client, its grab open and marked completed: the album is To import, and no search runs for it (no automatic one, no Search now). Nothing is moved, renamed or removed.
- `music.protocol` is a choice of two orders, "Usenet, then torrent" and "Torrent, then Usenet", not a list a person orders; Soulseek and YouTube join it in stages 8 and 10.
- A MusicBrainz id stated by an indexer is not read: a release is matched by its name alone. Task 2.4 named it; the owner deferred it on 2026-12-25 (not wanted now), and it waits for the owner's word, with a stand-in indexer that states one.
- A Newznab or Torznab indexer whose music search takes `q` alone is asked with `t=search` and the words "artist album", as one with no music search; no second request with the words in the other order is made, unlike a book's.
- A person may grab by force a release refused as another kind, by a year before the album or by its category (the codes `music_kind`, `music_year` and `music_category` join the list in `src/acquire/axis-acquire-hand.c`); a discography and an image with a cue sheet stay refused for everyone, since the import of an album cannot take them.
- The Search card is a card of its own on the album's page, "Search", since "Releases" lists MusicBrainz's releases.
- The owner's decision of 2026-12-25: an album that needs attention is on the Needs attention page, with the kinds `music.unfound` (20 searches) and `music.chosen_release` (a chosen release gone or moved), subject the album's id, each with its reason in the catalogue of `src/web/axis-web-attention-reason.c`. Notices outside Axis hear of it through the board, once for each kind and album while it stands. `music.unfound` stands while the album's weekly search is queued or running, so that a search does not end it and raise it again; an open grab ends both. A grab of an album is no notice and no plugin event; it writes the album's history only. The album with no Music folder stays out of it, as above.
- The wait of a profile counts from the album's first search that asked the indexers and had an answer (`AxisAcquireSearchReport.answered`): a search skipped before asking (not out yet, no folder, a grab in flight) or ended in indexers' errors alone does not start it, and a change of the album's profile clears it.
- A text query at a site definition (the whole series, an anime's words) says what its words are of (`AxisIndexerRequest.words_of`: a movie, a series, a book or an album, or anything); a definition that covers none of it is not asked, so a music-only definition is not asked for a series by its words. A person's own search and the checks still ask every definition. Newznab, Torznab and the built-in sites ignore it.
- A release filed under 3020 (music videos) or 3030 (audiobooks) is not music whatever else it is filed under, such as the parent 3000.
- A name that the music reader refuses (longer than 512 bytes, not UTF-8, or holding a control character) is refused with the code `music_unreadable`, a rule that protects the system, which no one sets aside by force.
- Removing an album whose grab is open leaves the download at its client, which Axis no longer follows; the confirmation names the download and says so, and that adding the album again searches and downloads it again.

Indexers and names (stage 1b):

- A9. How a music search appears in an indexer's capabilities: `music-search` in Prowlarr's definitions, `audio-search` in revisions of the Newznab and Torznab pages, and neither in the Newznab page's examples. Checked on 2026-12-25 as far as the pages could be read: the Torznab 1.3 specification's example of capabilities writes `<audio-search available="no" supportedParams="q" />`, and the Servarr wiki's page of Cardigann definitions writes `music-search: [q, album, artist, label, track, year, genre]`; the Newznab API page answered 404. Axis reads both names.
- A10. The names of the categories 3050 and 3060 (Audio/Other and Audio/Foreign in Prowlarr's page and Axis's table; the Newznab attribute list stops at 3040). Checked on 2026-12-25: the Servarr wiki's table of categories names 3000 Audio, 3010 MP3, 3020 Video, 3030 Audiobook, 3040 Lossless, 3050 Other and 3060 Foreign. Prowlarr's music type was not tried against a running Prowlarr.
- A38. The 24-bit tag of scene WEB FLAC names (`24BIT`), inferred from the rule for the bit depth, since the rules show 16-bit examples only; and the trackers' marks in brackets and the genre prefix, whose shapes Lidarr's parser confirms but whose forms are from memory.

Tags (stage 1c):

- A11. How ffprobe names an ID3 user text frame. CHECKED at stage 1c's start (section 8, "Reading"): by its description alone; an ID3 UFID frame is not shown, so an MP3's recording id is not read.
- A12. That every hardware player reads ID3v2.3 with UTF-16.
- A13. That TagLib's C binding offers memory streams and gives back the bytes it wrote, and whether TagLib rewrites a file in place when it is given a path. Read on 2026-12-25 in the `tag_c.h` of Debian's TagLib 2.0.2: the binding makes a memory stream (`taglib_memory_iostream_new()`) and opens a file on it (`taglib_file_new_iostream()`), but no call gives back the stream's bytes after `taglib_file_save()`, so through the C binding alone a write is made to a file by its path. TagLib's C++ `ByteVectorStream` gives back its bytes. Not tried.
- A14. That the MD5 in a FLAC file's STREAMINFO block is a sound check that its audio is unchanged.
- A15. The ffmpeg command that hashes a file's audio packets by a stream copy.
- A16. That a tag write by TagLib keeps an MP3's frame of encoder delay and padding and an Opus file's pre-skip; and whether an ffmpeg remux keeps them.
- A17. That TagLib is written in C++, so that the helper needs the C++ runtime. Read on 2026-12-25: Debian's `libtag2` and `libtag-c2` depend on `libstdc++6`, which the image's base (`debian:stable-slim`) has already. The C binding saves with `taglib_file_save()`, which takes no ID3v2 version, and sets only the default text encoding (`taglib_id3v2_set_default_text_encoding()`): ID3v2.3 for MP3 (section 8) needs TagLib's C++ interface (`MPEG::File::save()` with `ID3v2::v3`), so a part of the helper in C++.
- A18. Whether Debian's stable release carries TagLib 2.x with its C binding, or the image builds it from a pinned submodule. Read on 2026-12-25 in the image's pinned base (Debian 13): `libtag2` and `libtag-c2` 2.0.2, with `libtag-dev`, `libtag-c-dev` and the `taglib_c.pc` of `pkg-config`; installing `libtag-c2` in the base adds those two packages alone (1.4 MB installed). A package's TagLib is not built with the sanitizers or the fuzzer's coverage, so that the helper's fuzz target and `make check-music-tag-sanitizers` would cover Axis's code and not TagLib's, unlike libmobi, which the Makefile builds from a pinned submodule. The choice between the package and a submodule is the owner's, before task 3.2.
- A35. That TagLib's C binding writes and reads back any key, such as `MUSICBRAINZ_ALBUMID`, in each format.
- A36. That libFLAC uses a temporary file when a file's padding is too small (only if libFLAC is chosen).
- A37. That an LGPL-2.1 library can be linked by a helper of an AGPL-3.0-or-later program as section 8 says: the project's reading, by analogy with libmobi, not a legal opinion.
- A43. Which ID3 version ffmpeg writes and how it writes user text frames, which matters only if question 7 is answered with an ffmpeg remux.
- A44. The string that joins several artists in an ID3v2.3 frame: "; " is Axis's choice, since MusicBrainz's tagger's default join string was not on its page. That the album artist is written by the artist's own name and the track artist as credited is the project's recommendation, not a page's (open question 3).
- A40. Lidarr's import checks that were not read (an upgrade, a release wanted, the artist's path, more tracks, a close track match, not unpacking), the default primary types of its metadata profile, its naming defaults, and which of its two cloud addresses is its metadata server; and beets' threshold for a medium, of which only the strong threshold (0.04) was read.

The player (stage 2):

- A19. The browsers' support of each format, from their documents and tables, not tried by the project: in particular which browsers play WAV and AIFF, FLAC on iOS, where the two tables disagree, and Opus and Vorbis on Safari before 18.4, which one table calls partial; and that VLC or another outside player plays every format named in section 9.
- A20. Whether htmx hears `ended` on the audio element itself, and whether an element swapped in after a person played another may start by itself.
- A21. Whether the file handler answers a request for several ranges, and whether any browser asks for one. (Answered for the handler by a test, stage 2: the whole file with 200. Whether a browser asks is not tried.)
- A41. That the content security policy already lets an `<audio>` element play from Axis's own address, as the file preview does.

Navidrome (stage 3):

- A22. That Navidrome watches its folders, with a wait of 5 seconds by default. MEASURED on 2026-12-26 with 0.66.0 (section 10, "As measured"): true; `ND_SCANNER_WATCHERWAIT=0` turns the watcher off.
- A23. That Navidrome offers OpenSubsonic's API key extension to an administrator, and otherwise takes Subsonic's token sign-in. MEASURED: 0.66.0 offers it, 0.58.0 does not; the token sign-in works in both.
- A24. That `startScan` takes `target=<library id>:<folder>` for an administrator. MEASURED: from 0.59.0 (0.58.0 ignores it and scans every library), for an administrator alone (error 50 otherwise); a second request while a scan runs is dropped.
- A25. That Navidrome offers OpenSubsonic's `formPost` extension. MEASURED: 0.58.0 and 0.66.0 offer it.
- A26. That writing MusicBrainz ids into files that had none changes Navidrome's ids for those albums and loses their stars and play counts: an inference from its rules for ids. MEASURED: the album's id changes, and its star, rating and play count move to the new id; nothing is lost in 0.66.0.

slskd (stage 8):

- A27. Where slskd puts a finished file, and the suffix on a name already taken; read in other software only.
- A28. Whether the Soulseek network bans an account that shares nothing, or only its peers throttle it.
- A29. That a search's answer may not list a whole folder.
- A39. slskd's strings of a transfer's state ("Completed, Succeeded"), the full list of a key's roles, the values of a search's state, and whether a transfer queued at a peer can be cancelled.

Single songs (stage 9):

- A61. That a recording search's answer lists each recording's releases with each release's group (its id, title, primary and secondary types), status, date and country, and the track's medium and position. The stage 1a fixture `tests/fixtures/musicbrainz/recording-search.json` gives a release's id and title only, written by hand. Where the answer has no groups, Add music shows how many releases hold the song, and Get this song reads its groups.
- A62. That `GET /ws/2/release?recording=<mbid>&inc=release-groups+media` browses every release that holds the recording, with `release-count` and `release-offset` as a browse by group gives them (A3), in pages of 100; and in what order, which decides what 3 pages hold of a song on more than 300 releases (most of them compilations).
- A63. That indexers name a single by its title as the album ("Bo Sample - Harbour Clerk (Single) (2019) [MP3 320]", `Bo_Sample-Harbour_Clerk-SINGLE-WEB-2019-GRP`), and that few answer Newznab's `track` parameter, which Axis does not use; from the forms of section 5, not tried against an indexer.
- A64. That a single's files carry the single as their album tag, with its release ids, and that a media server (Navidrome among them, A26) groups files by their album tags, so that a song from a single not tagged again shows as an album of its own inside the album's folder.

YouTube (stage 10):

- A30. YouTube's audio formats and their bitrates (Opus at about 160 kbit/s, AAC at 128 kbit/s).
- A31. That yt-dlp's audio-only fetch keeps a stream without re-encoding with the options Axis passes.
- A32. That an album on YouTube Music is a playlist.

The Subsonic API (stage 14):

- A33. Which apps take OpenSubsonic's API keys; also the platforms of Plexamp, the price of play:Sub and whether a Jellyfin server needs a paid account for its apps, none of which this design relies on.
- A45. Whether a Subsonic server may answer a request to transcode with the original file, as S3 does.
- A34. Its size: a guess from the size of similar code, not a design.

The conversion layer (stage 7):

- A46. That converting audio files is not built: a reading of `src/transcode/axis-convert-plan.c` with `openspec/project.md`, not a test. Read again on 2026-12-25 for section 14, with the lines it names: the plan, the gates and a run refuse an audio profile, and the argument grammar has no MP3.

Measured on 2026-12-25 for stage 7's design, and again on 2026-12-26 for its rework, with ffmpeg 7.1.6 (`7.1.6-0+deb13u1`, the Axis image 1.1.0) and 9.0.3 (this machine's), on generated sound only: tones, white and pink noise, silence with a click, music-like material of a melody, a bass and noise bursts, at 32, 44.1, 48, 88.2, 96, 176.4 and 192 kHz, from FLAC, ALAC in M4A and AAC in M4A that ffmpeg wrote, and M4A files whose atoms were rewritten (the scripts and their outputs stay outside the repository, in the writers' scratch space). Each is checked again by the tests of the stage's second pull request, which assert no figure that depends on the ffmpeg version:

- A47. Measured: `-c:a libmp3lame -q:a 0` written to a seekable descriptor 4 has a Xing and LAME frame with a delay of 576. ffmpeg's MP3 muxer writes as padding the last packet's discard plus 529, at most 1681, while the true padding is 1728 - r for r = N mod 1152 from 1 to 1151 (576 for r 0). So an MP3 of N samples decodes to `E(N)`: N when r is 0 or at least 47, else N - r + 47. No exception in 6912 encodes of every remainder at 32, 44.1 and 48 kHz, in songs of 4 minutes, in songs of 1 to 2305 samples, and in each version's files decoded by the other (section 14, "What the MP3 holds"). For 145530 samples (r 378): 128 frames, a padding of 1350, the first packet skipping 1105 samples and the last discarding 821. ffprobe's duration of the same file differs: 3.343673 s in 7.1.6, 3.300000 s in 9.0.3, so the checks count samples and never compare a duration.
- A48. Measured: whether ffmpeg applies an M4A's records depends on the version and on where `iTunSMPB` sits. With an edit list, 7.1.6 decodes 146432 samples (the padding of 902 kept) and 9.0.3 decodes 145530. ffmpeg applies an `iTunSMPB` that comes before `covr`, or with no cover, even with `-ignore_editlist 1`, and not one after `covr`. With `-ignore_editlist 1 -flags2 +skip_manual`, both versions decode every sample held (147456) in all ten variants of section 14's table, and the trim from P to P + N gives exactly N. An edit list shows as a difference between ffprobe's run with it applied (first `pts` -1024, `duration_ts` 145530) and its run with `-ignore_editlist 1` (`pts` 0, `duration_ts` 146554), in both versions; the first packet's skip alone does not tell an edit list from an applied `iTunSMPB`. Only 9.0.3 shows the stream's `initial_padding` and the last packet's `discard_padding`, so the plan reads neither.
- A49. Measured: the ID3v2.3 frames written from made-up tags of an M4A and a FLAC, listed in section 14, and that ffprobe reads every carried tag back under the source's name and value. Comments, lyrics, the compilation flag and the sort names are TXXX frames; `-map_metadata 0` carries `major_brand`, `minor_version`, `compatible_brands` and `gapless_playback` (iTunes's `pgap`) as TXXX frames unless they are removed; `-metadata NAME=` removes a tag; TSSE is written whatever the plan says.
- A50. Measured: a cover copied from an M4A or from a FLAC that ffmpeg wrote is APIC type 0 without `-metadata:s:v:0 "comment=Cover (front)"` and type 3 with it; its packet's SHA-256, by ffprobe's `-show_data_hash sha256`, is the source's in both versions.
- A51. Measured: `-ignore_editlist 1` before a FLAC input ends ffmpeg with "Option ignore_editlist not found" and exit status 8, so the plan gives it for an M4A only.
- A52. Measured: with `-ar`, a count of N samples becomes N' = floor(N x out / in + 1/2), rounded half up, and then decodes to `E(N')` (A47). No exception from 96 kHz to 48 kHz at every remainder of N', from an even and an odd N (4608 encodes), nor from 88.2 and 176.4 kHz to 44.1 kHz and from 192 kHz to 48 kHz at the remainders 0 to 60, 570 to 580 and 1140 to 1151, each with every remainder of N modulo the ratio of rates, in both versions.
- A53. Measured on generated sound, assumed for real music: that the four checks A9a to A9d, with their thresholds (E(0) below E(-1) and E(+1); E(0) at most -10 dB; the level within 0.5 dB; the side's E(0) at most -3 dB when the side is at most 30 dB below the mid; channels quieter than -90 dBFS bound by level only), both sides low-passed at 12 kHz, pass every good MP3 V0 and fail the faults of section 14's tables. The good results kept a margin of at least 12.2 dB for A9a and 3.2 dB for A9b (white noise at 32 kHz is the closest), at most 0.03 dB of level, and a side's E(0) of at most -7.9 dB within A9d's range; the 7.1.6 and 9.0.3 encodes gave the same figures to 0.1 dB in all 120 rows compared. Real music, dense and bright above all, may sit closer to A9b's threshold than white noise did; it is measured before the stage is built.
- A54. Assumed: that M4A files from shops and rippers state their priming in an edit list, in `iTunSMPB` or both, that the two agree, that their priming is from 1024 to 4096 samples (2112 is usual for iTunes, and was not reproduced here: ffmpeg's encoder primes 1024), that their padding is below 2048 samples, that the samples the trim drops are at least 15 dB below the kept ones next to them or below -60 dBFS (measured on two ffmpeg-made files: 26.0 to 64.3 dB below with true records, 2.5 to 5.7 dB with records off by 512 samples or more), and that their time base is the sample rate. The rule that files them as they came when a record disagrees, is missing or is out of bounds is what keeps a wrong guess from being filed; a wrong bound costs albums filed as they came, not songs cut short.
- A55. Measured on generated sound: a good result's RMS level is within 0.05 dB of its source's. Assumed: that a source's ReplayGain holds for its MP3 V0 within 0.1 dB on real music, so it is carried and not measured again.
- A56. Measured: `libmp3lame` at V0 encodes a song of 236 seconds in 2.06 s from 16-bit FLAC at 44.1 kHz and in 2.51 s from 24-bit FLAC at 96 kHz made 48 kHz with 9.0.3, and in 2.26 s and 2.60 s with 7.1.6, on one thread of this machine: about 90 to 115 times real time. The comparison's decode (M3) of such a song takes about 0.3 s. Assumed: about 30 seconds of one core for an album of 45 minutes, more on a smaller machine; the time limits of section 14 leave a factor of about 200.
- A57. Assumed: that LAME at V0 never writes free format or a frame above 320 kbit/s, so the size limit of section 14 cannot refuse a good result.
- A58. Assumed: that a worker whose `ffmpeg -encoders` lists `libmp3lame` can encode with it; no test encode is made when it claims. A worker for which it fails costs its album an attempt.
- A59. Measured: under `-protocol_whitelist fd` with one demuxer in `-format_whitelist` and the same demuxer forced by `-f`, a FLAC opens as `flac`, also with an ID3v2 tag before it, and an M4A as `mov`; an M4A forced as `flac`, a FLAC forced as `mov` and an HLS playlist named `.flac` forced as `flac` each end ffmpeg with exit status 183; a format forced outside the whitelist ends it with "Format not on whitelist", exit status 234. The same in both versions.
- A60. Measured: a 16-bit FLAC reaches `libmp3lame` as `s16p`, and a 24-bit FLAC as `s32p`, also when its rate is lowered from 96 kHz to 48 kHz, in both versions (the review measured it first).

## Independent review

Stages 1a, 1c, 3, 4, 6, 7, 8, 9, 10, 11, 12, 13 and 14 are reviewed by someone who did not write them before they are merged, and this section is updated with the reviewer and the findings. Stages 1b, 2 and 5 are not. The designs of the tag helper (1c), of stages 6, 7 and 9, and of stages 13 and 14 are also reviewed before their code is written. What each review tries:

- **1a:** MusicBrainz's answers of every hostile shape (too long, not UTF-8, ids that are not UUIDs, a list of another shape); a redirect of the Cover Art Archive to another host, to a private address, or a third redirect; an image that is not an image or is too large; the contact in no other request.
- **1c:** the helper with hostile files of each format; a crash at each step of a write; a full disk; a file changed between its copy and its rename; a result whose audio differs; a helper that cannot run; an album whose names from MusicBrainz try to leave the library folder; a download of two albums, of an archive, of an image with a cue sheet; and the import's decision on every table of made-up albums.
- **3:** the credential followed through every request, log line and page; a server that answers slowly, wrongly or not at all.
- **4:** the import folder as Books' review tried it; recognition never writing a file; a library of thousands of made-up albums at MusicBrainz's pace.
- **6:** a crash at each step of a plan; Undo after each.
- **7:** before code, the design (section 14): the audio grammar against hostile tags and names; the gapless facts of hostile M4A files (two records that disagree, an edit list that lies, a time base that is not the rate); each check's catch and miss. On the code: a crash and a lost worker at each step of section 14's table; an album half converted, which must be filed as it came; a check that fails on the last song; a worker that reports wrongly; a download dismissed during the encode.
- **8:** slskd's answers with hostile names; a finished file that is a link or outside slskd's folder; a peer that sends another size.
- **9:** a song filed into a folder that holds other files, and names that are taken, also by case and Unicode's form; a crash at each step of section 16's table; the forms with ids of another album, track or download; titles with markup and path separators; and in the second pull request, a single's files filed under another album's name: a version of another length, a live version, a single whose B-side is a track of the album, tags of a third album, an album named as a single.
- **10:** the search's words; yt-dlp's sandbox; a video that is not the song.
- **11, 12, 13, 14:** as their designs say.

**Stage 7's design, first review** (2026-12-26, by a reviewer of the Music crew who did not write it, of the branch `music-7-design` at 3fec715; measured on generated sound in both ffmpeg versions): needs rework, with 15 findings. The rework of the same day answers each in section 14:

1. A truncating `iTunSMPB` or edit list passed every check, and the M4A went with the download: "Gapless playback" (the bound by MusicBrainz at the plan; check A13 by the raw count T, the padding below 2048 and the quiet rule; the review's example worked through), and A54.
2. Check A6 failed one song in 25 for ffmpeg's short LAME padding: "What the MP3 holds" (the formula, measured at every remainder, at three rates, after resampling and in both versions; way (a) taken), check A6, A47, A52 and Known limits.
3. The encode ran without whitelists: "The plan of one song" (both forms with `-protocol_whitelist fd`, one demuxer in `-format_whitelist` and forced by `-f`), the audio grammar, and A59.
4. The trim cut again an `iTunSMPB` that ffmpeg had applied: `-flags2 +skip_manual` in the M4A form; "Gapless playback" (ffprobe's runs A and B, the table of ten files), and A48.
5. A unit outlived a change of the profile: "When a profile changes during a conversion", and check A12.
6. A9 was not defined, and 12 dB failed good encodes while passing wrong ones: "The checks of a result" (M3 defined; A9a to A9d; the tables of good and bad results), and A53.
7. `recover()` keys on the download's file: the crash table, step 8, with the branch of task 9.6 and its tests.
8. The time limit of 50 times the length, and the give-up timed from the first queueing: "An album is one job" (each song's limits, each attempt's deadline, `unclaimed_since`), and A56.
9. Room computed from a length that nothing bounds: the bound by MusicBrainz before the size limits, and the wait for room of at most 24 hours.
10. The ALAC rule referred to the AAC rules: a rule of its own in "Gapless playback".
11. The kinds are in claim, not register, and the new kind's bounds were not stated: "What exists" and "Changes to the worker protocol" (one argument, one song, one unit, the result).
12. Kept as was not defined for mixed formats within one family: "What is converted", the album converted whole or not at all.
13. The sample format was misstated: "What is converted", and A60.
14. The folder for lossless copies could be another Music folder: "The rules of a profile".
15. A7 compared with the plan's own expectation: "Tags and the cover", the comparison against the source's tags and the album's rows, and the test `/music/convert/tags-golden`.

The review of the reworked design is to come (task 9.2).

## Open questions

The questions that change the design are "Decisions for the owner" below. Smaller ones, with what is assumed:

1. **An artist's folder that exists, named otherwise than the naming choice.** Assumed: new albums of that artist go into it (section 7).
2. **How few is "a few" missing songs.** Assumed: at most 3 for the Missing songs page's default filter (section 11).
3. **The album artist's name.** Assumed: written by the artist's own name in MusicBrainz, so that one artist's albums land in one folder, while the track artist is written as credited (section 8).
4. **Requests for a single song.** Assumed: not in stage 12; albums only.
5. **The User-Agent's contact when none is set.** Assumed: the project's repository address, with the recommendation to set a contact of one's own (section 2).
6. **The default format profile.** Assumed: asked at setup with the naming choice, with "MP3 first" selected (the owner's choice of 2026-12-25 for new albums); albums recognized on disk take it for songs fetched later.
7. **A group with no official release** (a bootleg, a broadcast). Assumed: all its releases are candidates, and its page says so (section 2).

## Decisions for the owner

Each question has the default that this design takes, and the owner may change it before its stage is built. They start from the survey's twelve. The owner's decisions of 2026-12-24 settled three of those: a partial download is held and asked (the survey's question 7); naming is a choice among built-in forms (question 9); and a single song goes into its album's folder (question 10). They narrowed two: where 24-bit ranks and whether converting profiles exist (question 3), and whether an album may hold songs of several downloads (question 6). They also settled the survey's two points beyond its list: phones (Navidrome first, then the Subsonic API served by Axis) and following an artist (wanted, as a regular stage).

1. **Which release is the reference for an album's track list?** Default: the earliest official release, then the fewest tracks (the standard edition), then Digital Media before CD, then the region's country; any official release of the group is accepted at import and recorded; a person may choose one. The alternative is Lidarr's "the most tracks", which makes a deluxe edition's bonus tracks count as missing.
2. **Which albums does an artist's list tick, and which types does a follow take?** Default: studio albums and EPs ticked; singles, live albums, compilations, soundtracks, remixes, DJ-mixes and demos listed and not ticked.
3. **Which built-in format profiles, with which targets and wait?** Default: in stage 1b, "Lossless" (FLAC, FLAC 24-bit, ALAC and ALAC 24-bit preferred; MP3 320 and V0 accepted after a wait of 7 days) and "MP3 for players" (MP3 320, V0 and V2). In stage 7, "Lossless source, kept as MP3" with the target MP3 V0, "Lossless source, kept as Opus" with Opus at 128 kbit/s, and "Lossless, kept as 16-bit FLAC". The alternatives: MP3 320 as the MP3 target (larger, and no audible gain is claimed for it), Opus at 160 kbit/s, and no wait before a lower format. (Stage 7's part was changed by the owner's decisions of 2026-12-25 and 2026-12-26: MP3 V0 is the one target, and no built-in profile converts; section 14.)
4. **What does YouTube give, and as what?** Default: single songs only, kept as served (Opus or AAC) and labelled so. A profile of MP3 only takes YouTube only when its switch "Convert YouTube audio to MP3" is on, which is lossy to lossy.
5. **Who may use the player?** Default: administrators, as the file preview is today; household members once a switch for listening exists (stage 13 brings "May listen to music").
6. **May a missing song come in another format than the album's other songs?** Default: yes, in any format the album's profile accepts, and the album's page marks it ("1 song in MP3 320"). The alternative is only the format of the album's other songs, so that some albums stay incomplete.
7. **Which tag writer?** Default: a sandboxed helper of Axis's own that links TagLib, taken under the LGPL-2.1. The alternative is an `ffmpeg` remux, with no new library and less control over what is written.
8. **Which ID3 version for MP3?** Default: ID3v2.3 with UTF-16, and no ID3v1. The alternative is ID3v2.4, MusicBrainz's tagger's default, which some older players read badly.
9. **When do fingerprints come?** Default: not in this module. AcoustID needs an application key and, from 2027-01-01, a key of each user, and is free only for non-commercial use; Chromaprint is LGPL-2.1 as a whole. Clean releases do not need it.
10. **What does the owner's installation convert at import?** Default: "MP3 first" with FLAC and FLAC 24-bit kept as MP3 V0, **Convert M4A to MP3** on (the owner's decision of 2026-12-26), and no folder for lossless files; set by the owner on the Format profiles page once stage 7 is deployed. The built-in profiles ship converting nothing. The alternative is to ship "MP3 first" converting, which would convert on every installation from its upgrade on.
11. **Should "MP3 first" take AAC and ALAC releases, now that they can be converted?** Default: no change to the search; an M4A album comes in through a profile that takes AAC or ALAC, or a person's grab by hand that sets the profile aside. The alternative adds AAC and ALAC after every other format, not preferred, which takes more releases and more lossy to lossy conversions.
12. **Is an album filed as it came after a failed conversion a notice?** Default: no; it is in the library and playable, and its page says why. The alternative is one notice for each such album, on Needs attention.
13. **Do a converted album's sources go to the recycle folder for two days?** Default, recommended: yes, through `import_recycle` rows on the download's disk for `import.recycle_retention`, before the download is removed, except while torrents are kept seeding. A conversion is the one import step that keeps less than it was given, its checks are measured on generated sound only, and two days of the sources let a person who hears a fault put the original back without a new download, at a cost of about 6 GB of 16-bit FLAC, or 19 GB of 24-bit FLAC at 96 kHz, for 10 converted albums a day (section 14, "When the sources go"). The alternative is today's rule, which removes them with the download at once, as for every import, in keeping with re-downloading over keeping.
14. **May a song whose MusicBrainz track has no length be converted?** Default, recommended: no; its album is filed as it came, since the bound by MusicBrainz is what catches a record that cuts a long song short before anything is encoded. The alternative bounds such a song by its decoded count alone (check A13), which catches the same faulty records, but only after an encode, and lets a STREAMINFO of hundreds of hours reach the size limits and the wait for room.
15. **Which album does a wanted song go into, when several hold it?** Default, recommended: an album Axis has that holds it (one with files first); else, of the groups credited to its artist, the studio album, then an EP, a single, a soundtrack, then compilations, live albums and the rest; the earliest within each; the person may choose another on Get this song (section 16). The alternative is the earliest official release of any kind, the reference rule applied across albums, which files most songs that came out as a single first into that single's own folder.
16. **May Axis download a whole album to file one song?** Default, recommended: only when the person ticks **If only the whole album can be found, download it and file this song** for that song, up to 300 MB, after any single of an acceptable format; the album's other songs are never filed, and the download is removed after its import as any download is (section 16, "Downloading a whole album for one song"). The alternatives are a rule of the format profile, which decides for every song of every album of the profile at once, or never, which leaves an album track that never came out as a single to Soulseek alone.
17. **Is a wanted song that is not found given up quietly?** Default, recommended: after 20 searches that asked for it, it is Not found: no notice, no more scheduled searches, listed on Wanted and on its album's page with Look again, and looked for again when a new kind of source is switched on. The alternative is one notice for each such song on Needs attention, as an album has after 20 searches, which for a person who wants many songs is many notices.
18. **Is a live or remix version of a wanted song held, or refused?** Default, recommended: refused as another recording, since MusicBrainz keeps it as one, which a person can want itself; a version of the same title and another length (a radio edit, a single's version) is held with one question. The alternative holds both, so that a live version can be filed as the studio track at a person's word, and the album's page and tags then name a recording that the file is not.
19. **Are the other songs that a download brings filed?** Default, recommended: never by themselves; listed with boxes to tick only on a hold that is made anyway, and named in the import's record otherwise. The alternative holds every download that brings other songs of the album to ask about them, which is one notice for each such grab.

The owner's answers of 2026-12-25:

- Question 1: the default. The reference release is the earliest official release, then the fewest tracks.
- Question 2: the default. An artist's list ticks studio albums and EPs.
- Question 3: changed. Stage 1b adds the built-in profile "MP3 first" (MP3 V0 and MP3 320 preferred, V0 first; FLAC, FLAC 24-bit and MP3 V2 after the wait), and new albums take it; "Lossless" and "MP3 for players" stay as choices. The owner's words: "I prefer mp3 v0/320 now, so we don't have to convert. I want to prefer those when downloading but default to higher if needed if that's all that is available". Converting at import (stage 7) stays in the plan as it is. The wait of "MP3 first" was the project's 7 days at first, as for "Lossless"; on review of pull request 195 the owner made it 1 day ("wait 1 day for flac"), and kept the 7 days of "Lossless" and the order V0, 320, FLAC, FLAC 24-bit, V2, with MP3 V2 accepted last.
- On review of pull request 195: an album that needs attention (20 searches without an acceptable release, or a chosen release that MusicBrainz no longer lists or lists under another album) has one notice on Needs attention, which names it and links to its page, "as long as it's not too noisy": one for each album and reason, not again at each weekly search; a grab is no notice. Reading a MusicBrainz id that an indexer states is not wanted now: deferred by the owner, and a release is matched by its name alone.
- Question 7: the default. Tags are written by a sandboxed helper of Axis's own that links TagLib.
- Question 8: the default. MP3 files are tagged as ID3v2.3.

The owner's decisions of 2026-12-26, given with the task of stage 7's design:

- A download in M4A is re-encoded to MP3 at import, in place of being filed as it came: the profile's rule **Convert M4A to MP3**, on in the owner's installation (question 10's default).
- When a conversion happens, the converted format is MP3 V0; tags are written with ffmpeg as ID3v2.3; a conversion runs only on a worker; an album is one job, filed as it came on any failure; nothing already in a library is converted by this stage.
- Questions 10 to 12 are open, and are needed before the stage's third pull request (the profiles and the import). Questions 13 and 14 came from the rework of the design after its review, and are needed before the same pull request.

Stage 9's design (2026-12-26) needs question 6 and questions 15 to 19 before its first pull request; its second needs none. Each has the default that section 16 is written with.
