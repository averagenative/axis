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
| 16 | A single song is filed in its album's folder, as a song of that album, by the album's naming. Its album is the song's own album first, then a regular release that holds it, then a compilation. | Owner, 2026-12-24 (decision 10). A song then has one place, and an album that gains its other songs later is already in its folder. |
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

Later stages add: `music_follow` (stage 5), `music_tag_plan` and `music_move_plan` (stage 6), `import_convert_unit`, `import_convert_song` and `music_kept_copy` (stage 7), `music_song` (stage 9, a song a person wants apart from its album), and slskd's searches and transfers (stage 8).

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
6. **A single song** (stage 9). `GET /ws/2/recording?query=recording:"<title>" AND artist:"<name>"&limit=25&fmt=json`, then the releases that hold it, `GET /ws/2/release?recording=<mbid>&inc=release-groups+media&limit=100&fmt=json`.

A query is MusicBrainz's search syntax. Axis writes it: the words a person typed are cut to 200 bytes, and each character that the syntax gives a meaning (`+ - & | ! ( ) { } [ ] ^ " ~ * ? : \ /`) is escaped before it is put between the quotes. A query can only change what the search finds.

### What a request costs

- Adding one album: one or two requests (the group, then its releases; more pages for a group of more than about 100 releases).
- An artist's reviewed list: one request for the artist and one for each page of 100 release groups.
- Adding twelve albums from the list: twelve requests for their releases, about twelve seconds, made after the answer. The post adds the albums at once and queues the job `music.releases` for each (on the metadata layer's queue, in the background lane, one queued or running an album), so that no page waits for MusicBrainz. An album's page shows "Getting its releases from MusicBrainz" and fills in when they come, by a part that htmx asks for every 3 seconds, which has the page drawn again once the job ended. Only an administrator's visit queues the job for an album whose releases were never fetched; a failed ask is not made again on a visit for five minutes, and Try again on the page makes it now.
- The refresh: each stored artist's release groups every 14 days, and each album's releases every 30 days, spread across the day. A refresh takes only its share of the second's token, so that a person's search is answered first.
- A person's search goes before scheduled work. With the queue of music lookups busy, a search waits at most a few seconds.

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

`music.protocol` is an ordered list of the kinds of source: Usenet, torrent, Soulseek and YouTube, in that order by default (owner, 2026-11-17). It is a tie-break between releases that the profile ranks equal, never a reason to take a lower format. Until stage 8 only the first two exist. Soulseek (stage 8) is asked after the indexers, in the same search, when they found no release of a preferred format; YouTube (stage 10) only for a single song that no other source has.

### Pacing

Wanted albums are searched on a schedule (`music.searches_per_run`, 5, every 15 minutes, as for books), least recently searched first, with the time between searches of one album growing from 6 hours to 7 days while nothing acceptable is found. An album searched 20 times without an acceptable release needs attention and is searched weekly from then on. A new album is searched within the next run, never at the moment it is added. MusicBrainz is not asked by a search.

## 6. The import of an album

The import gets a fourth kind of run beside films, series and books: an album, many files to the tracks of one release. The music import owner (`src/modules/music/axis-music-import.c`) says which files it takes (the kind audio), its folder kind (Music), its names (section 7) and its checks, as the books owner does.

### What the album lacks

Let **L** be the songs the album lacks: the tracks of its release (chosen, matched or reference, section 1) that have no file. For an album that has nothing, L is every track. The import's aim is to file L, and nothing that the album has already.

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
- **A hold is the import's own block**, not a `music_hold` row: its code is `music_part`, `music_near`, `music_tags_say_other`, `music_far` or `music_folder_songs`, overridable, so that File these songs is the import's Import anyway with the code in its overrides (`axis_music_file_held()`) and Refuse this download is the import's Delete this download with the release blocked, on the confirmation page Imports has. File these songs is tied to the question that its page showed: the page posts a token of the import's reason and words (`axis_import_question_token()`), and a post whose question is not the import's any more, looked at under the import's lock, files nothing and shows the page again with the question as it is (`axis_import_act_on_question()`). The album's page shows the hold's sentence, and the import's page its files with their reasons; the track-by-track view of the design is that page. A block that no answer lifts (`music_too_many`, `music_no_release`, `music_no_match`) offers Retry the import, for when what it says is put right, and Refuse this download; it offers no choice that would do nothing. Refuse this download is not offered when files of the download are in the library already, as its release would then be blocked and its download deleted after it filed songs. "It is another album" and `other_album` are not built. While a hold waits, the grab stays open, so that the album's own searches wait for the answer; other albums' imports and searches go on. One notice of the album (`music.held`) links to its question, and the shared notice of blocked imports leaves music out.
- **A refusal** ends the import dismissed with the reason `refused`, filing nothing, and its words say what follows: the acquisition layer's follow-up (`handle_refused()`) closes the grab as not imported, puts the release on the album's blocklist with the reason `refused` and the import's words, removes the download from its client with its files, and searches again. A refusal makes no notice. The run refuses only a download none of whose files is in the library (its row's update checks it), and the follow-up, for any module, neither blocks the release nor removes the download of an import that filed files: it closes the grab and says why. A download that brings none of the songs the album lacks is refused; one for an album that has every song ends dismissed with the reason `nothing_wanted`, its grab closed, the download left with its client and its release not blocked, so that nothing waits for it and the album's next import is not kept waiting behind it.
- **What a person set aside at the grab** (Grab it anyway, or a release grabbed by hand: the grab's `set_aside`) stays set aside at the import. The format profile is not asked; a download whose files are far off the album, or that tags name another album without its lengths fitting, is held (`music_far`, `music_tags_say_other`) rather than refused; one that matches no release at all is blocked (`music_no_match`) with Retry the import and Refuse this download; one that brings none of the songs the album lacks ends as nothing wanted. What nobody can set aside is still refused: a file that does not decode, a lossless claim over a lossy stream, mixed formats, an archive, an image with a cue sheet, tags of another artist; and too many files is still a block.
- **An import that nothing waits for any more.** Each run of the follow-up closes, dismissed with the reason `grab_closed` and words that say so, a blocked import of music whose download's grabs are all closed, unless a file of it is half placed or a job runs it: a closed grab means no person is asked any more and no search waits, and the import would otherwise keep the album's later imports waiting behind it.
- **The candidates** are the group's releases as the store has them, not fetched again when older than 7 days. The profile's formats are compared as exactly as at the grab: a lossless file by its family and its depth (FLAC at 16 bits is "FLAC", at more "FLAC 24-bit"; a depth the probe does not give is either), and a lossy one by its family and the album's bit rate, each file's weighted by its length, against the least floor of section 4 of the profile's formats of that family (`axis_music_format_rates()`: MP3 V2 from 140 kbit/s); a bit rate the probe does not give is taken, as a name that states none is at the search. A folder of two formats is refused as mixed formats, and two album tags in one folder are not told apart yet (task 3.49).
- **Names and folders.** The artist's folder is the one recorded for the artist in that Music folder (`music_artist_folder`), else a folder at the top of the Music folder of the artist's name in any case that the index has seen, else the safe name of the credit; the album's folder, once filed, is kept in `music_album.folder`, and later songs of the album go there whatever the naming choice says by then. When the album's folder exists in the library already and holds audio files that are not the album's own songs (no `music_file` row of the album), a person's own copy, the import is held (`music_folder_songs`: "Your library already has a folder for this album with songs Axis did not file: ... Axis has not touched it.") and nothing is filed into it unless a person says File these songs beside them; a name that is taken stays as it is even then. An empty folder, or one with no audio file, is filed into; an artist's folder that exists is used as before. Recognising the collection is stage 4's: until then this is the guard. It looks twice: the owner asks the index (what a scan has seen, at any depth), and the run, before it files anything, reads the album's folder and each folder in it on disk itself (below the root without following a link, a link in it not followed, regular files of an audio extension counted, at most 4,000 names read; one it cannot read whole holds the import too), the album's own songs known by their inodes, so that a Music folder added and not scanned yet is guarded as well. A song's name is also taken when the folder has a name that differs from it only in case or in Unicode's form (NFD against NFC), so that a folder never shows two names that look the same. `cover.jpg` is the cover the album's page shows (the group's front from the Cover Art Archive), written only when it is a JPEG the artwork store has and the folder has no cover of its own (`cover`, `folder`, `front` or `albumart`, `.jpg`, `.jpeg` or `.png`, in any case); its temporary name is the import's own, so that one an earlier run left at a crash is removed before it is written again.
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

### Who may play, and the load

- Administrators, as the file preview is today. A household member may play once the switch that lets a person read books, or one of its own, covers music (question 5).
- The players share the preview's limit of streams at once. A page loads no audio until Play is pressed.
- The answer is the preview's: the type of the format, never sniffed; ranges of one span (whether the handler answers a request of several spans, which browsers are believed not to make, is A21); the content security policy as it is, since the preview already plays audio from Axis's own address.

## 10. Telling Navidrome (stage 3)

### Why Navidrome

The owner decided on 2026-12-24 that Axis speaks the Subsonic API itself (stage 14), and that it also supports Navidrome, first. Navidrome is a music server under the GPL-3.0 that speaks the Subsonic API with the OpenSubsonic extensions, reads MusicBrainz ids from tags, never writes to the files, and watches its folders, with a wait of 5 seconds by default (believed, A22). Many phone apps speak to it. A household that runs Navidrome beside Axis can listen on a phone from the day Axis files its first album.

### What Axis does

Navidrome is a third kind of media server in `src/compat/`, beside Plex and Jellyfin, through the same server-neutral notify layer (`src/compat/axis-compat-notify.h`). It gives no evidence of devices: only the rescan.

- **The connection:** an address (with a base path, as for any client), and the credential of a Navidrome administrator: an API key, when Navidrome offers OpenSubsonic's API key extension, which needs no user name; otherwise a user name and a password for Subsonic's token sign-in, in which each request carries the MD5 of the password and a salt that Axis picks (A23). The key or the password is a secret setting, kept and shown as any secret setting is.
- **The libraries:** Axis asks Navidrome for its music folders (`getMusicFolders`), and the form asks, for each Music library folder of Axis's, which Navidrome library holds it and where Navidrome sees it, through the path map of the notify layer.
- **The request:** after Axis files, tags, renames, converts or removes music, the folder that changed is recorded and, once it is quiet, sent as `startScan` with `target=<library id>:<folder>` for that folder, which Navidrome is believed to take for an administrator (A24). It is sent as a POST with a form body where Navidrome offers OpenSubsonic's `formPost` extension, so that the credential is not in an address; otherwise as a GET, whose address is never logged and is blanked in every message (A25). Events for one folder merge, and a failed request is tried again as for Plex and Jellyfin.
- **Order with Axis's own writes:** Navidrome's guide asks that tags and moves not be changed in one step: retag, rescan, then move and rescan. The plans of stage 6 send a rescan after each step.
- **Navidrome's ids:** Navidrome builds an album's id from `musicbrainz_albumid` when a file has one. Writing ids into files that had none may change its ids for those albums, and with them stars and play counts (an inference, A26). Stage 3's live test checks it on a made-up album, and stage 6's plan says so, before a run, to a person whose Music folders a Navidrome serves.

### Where to get it, and the check

- The form says where a Navidrome administrator makes an API key, or that a user name and password of an administrator are needed, links to Navidrome's page about it (its host added to `NAMED_HOSTS` with the code), and recommends a Navidrome user made for Axis.
- "Test the connection" asks `ping` and `getMusicFolders`, and says what came back in one sentence.
- A check outside the gates, `make check-navidrome`, runs a real Navidrome in a container with made-up music, as `make check-jellyfin` does for Jellyfin.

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

## 12. Following an artist (stage 5)

The owner decided on 2026-12-24 that following is wanted, in the shape of following an author in Books, and that what is rejected is Lidarr's monitoring flags and settings, not following.

- **Follow** on an artist's page opens a form: **All albums, from a list I review** or **Only new albums**; the album types to take (by default studio albums and EPs, as in section 3; question 2); and the format profile and Music folder for what it adds. A follow is a person's choice for each artist, off until chosen.
- **All albums** first shows the artist's reviewed list (section 3), with the types ticked as the follow says, the albums Axis has shown with their states, and adds what the person leaves ticked. After that it behaves as "only new albums".
- **Only new albums** adds nothing at once. It adds a release group of a chosen type whose first release is after the follow's date, when the refresh finds it.
- **The refresh** (`music.refresh_follows`, daily) reads each followed artist's release groups again, spread across the day, and takes at most `music.provider_share` (half by default) of MusicBrainz's requests in any hour, so that a person's searches and recognition go on.
- An album that the follow adds has its switch on, and is Not out yet when MusicBrainz lists it before its date.
- An album that a person removed from Axis is never added again by the follow (`music_follow_skip`).
- **Stop following** keeps the albums the follow added. A second button, **Stop following and remove its albums without files**, also removes the albums it added that have no file, and its confirmation lists them; no file is touched by either.
- An album added by a follow is history and an event for plugins, not a notice. A follow whose refresh failed three times in a row is one notice, linking to the artist's page.

Table: `music_follow` (the artist, the mode, the album types, since when, the profile and folder, who followed, the last refresh and its failures) and `music_follow_skip`.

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

### What exists, and what is not built

Read on main at 6926743 (2026-12-25):

- **The conversion layer converts video only.** The plan builder refuses an audio profile with `AXIS_CONVERT_REFUSE_NOT_VIDEO` (`src/transcode/axis-convert-plan.c:760-762` and `1214-1218`). The gates say "It is an audio profile; Axis does not convert audio files yet." (`src/transcode/axis-conversion-gates.c:490-492`), and a run says "it is an audio profile." (`src/transcode/axis-conversion-run.c:640-642`).
- **The argument grammar** `axis_convert_args_valid()` (`src/transcode/axis-convert-check.c`) takes the video encoders and `copy`, `aac`, `libvorbis`, `mov_text` and `srt` (lines 77-81), Matroska or MP4 only (464-465), `-ac 2` only (435-436), exactly `-fd 3 -i fd:` (335, 372-373), maps of the form `0:N` (378-381), and `-fd 4 fd:` last (339, 466-467). It has no MP3 muxer, no `libmp3lame`, no `-af`, no `-q:a` and no `-metadata`.
- **The ten checks of a converted file** (`axis_conversion_check_label()`, `src/transcode/axis-conversion.c:45-62`, `AXIS_CONVERSION_CHECKS_VERSION` 3) are those of a video file in a library: the picture's properties, its similarity, the saving.
- **The worker protocol** is version 4 (`src/api/axis-worker-proto.h:68`), whose readers take only their own version and refuse a member they do not know (lines 36-38). Its kinds are `worker.capabilities`, `estimate.sample.remote`, `convert.encode`, `convert.verify` and `disc.assemble`, on the queue `remote`. `disc.assemble` was added without a new version, because a worker that does not list a kind is never given one and a daemon that does not know it never hands one out (lines 87-93).
- **The worker's encode** (`encode_once()`, `clients/worker/axis-worker-work.c:615-637`) runs ffmpeg under the sandbox profile `AXIS_SANDBOX_CONVERT` (`src/probe/axis-sandbox.h:79-82`) with the source as descriptor 3 and the output as descriptor 4, and limits the output to the source's size: a larger output is "not smaller". A converted MP3 can be larger than its AAC source, so that limit does not fit.
- **The measured capabilities** are the six video encoders; `aac`, `mov_text` and `subrip` come from `ffmpeg -encoders` alone. No audio encoder is measured. `libmp3lame` appears only in the arguments of a sample (`src/transcode/axis-sample-args.c:114-123`).
- **The import** never waits inside its run: it sets itself `waiting` with a time to look again, and the end of the job it waits for queues it again (the DVD title of `dvd-disc-folders`, `src/import/axis-import-disc.c`). It places only a file that its walk found (`axis_import_open_found()`, `src/import/axis-import-run.c:2126`): the DVD title gets in by being put into the download.
- **The built-in profiles** of the conversion layer (`src/transcode/axis-profile-builtin.c:55-80`): Keep lossless (FLAC), Space saver for music (Opus at 128 kbit/s, lossless sources only), Maximum compatibility for music (MP3, LAME V0) and Audiobooks. They are profiles of a library folder, for runs. This stage does not use them: what an import converts to is set by the album's format profile (section 4).

### What is converted

| Source in the download | Converted to MP3 V0 when | Lossless source | The original after the import |
|---|---|---|---|
| FLAC, FLAC 24-bit | the format's **Kept as** is MP3 V0 | Yes | Goes with the download, or kept by **Also keep the lossless files** |
| ALAC, ALAC 24-bit, in M4A | **Convert M4A to MP3** is on, or the format's **Kept as** is MP3 V0 | Yes | Goes with the download, or kept by **Also keep the lossless files** |
| AAC-LC in M4A | **Convert M4A to MP3** is on | No: lossy to lossy | Goes with the download; never kept |
| Everything else: MP3, Opus, Vorbis, WavPack, APE, WAV, HE-AAC, AAC outside M4A | Never in this stage | | Filed as it came |

- **The target, MP3 V0:** `libmp3lame` at `-q:a 0`, MPEG-1 Layer III, ID3v2.3, no ID3v1. MP3 has no bit depth: a 24-bit source is given to the encoder as floating point, and no dither is needed.
- **Rates:** 32, 44.1 and 48 kHz are kept; 88.2 and 176.4 kHz become 44.1 kHz; 96 and 192 kHz become 48 kHz. Another rate (22.05 kHz, 384 kHz) is a reason to file the album as it came.
- **Channels:** one or two. More is a reason to file the album as it came.
- **"M4A"** is a file the probe reads as the MP4 family (`mov,mp4,m4a,3gp,3g2,mj2`) with one audio stream of `aac` or `alac`. An AAC stream whose profile is not LC (HE-AAC, HE-AACv2) is filed as it came: its decoder's delay differs and was not measured.
- **Only downloads.** The rule applies to the import of a grab, from a search or by hand. It never applies to a file already in a library, to the import folder of stage 4, to an album that recognition added, or to a person's replacing of an album's files (stage 6).

### The rules of a profile

A format profile (section 4) gains three settings:

- **Kept as,** for each accepted format: "As fetched" or "MP3 V0". MP3 V0 is offered for FLAC, FLAC 24-bit, ALAC and ALAC 24-bit only. The column `music_profile.kept_as` exists (migration `music_search`); its check also allows "MP3 320", "Opus 128" and "FLAC 16-bit", which the page does not offer, and an import that reads one of them files the album as it came with "Axis converts to MP3 V0 only".
- **Convert M4A to MP3** (`music_profile.convert_m4a`): every M4A of a download is re-encoded to MP3 V0. It changes nothing at the search: a profile that does not take AAC still refuses an AAC release by its name, and an M4A album comes in through a profile that takes AAC or ALAC, or through a person's grab by hand that set the profile aside. Switching it on asks for a confirmation that states the cost for AAC (the guide's text, below).
- **Also keep the lossless files** (`music_profile.keep_lossless_root`): a Music folder, or none. When it names one, the lossless originals of a converted album are filed there too, under the same naming choice, as a second copy recorded as kept on purpose (`music_kept_copy`), never listed on Duplicates, and never recognized as an album of their own by stage 4. An AAC original is never kept.

The built-in profiles ship with every format kept as fetched and the rule off, since lossy to lossy is never a default (`openspec/project.md`, "Audio conversion"), and an upgrade must not start converting what it filed as it came before. The Format profiles page changes these settings of a built-in profile as it changes its wait, and copies a profile. The owner's installation has, by the owner's own setting after the stage is deployed: "MP3 first" with FLAC and FLAC 24-bit kept as MP3 V0, **Convert M4A to MP3** on, and no folder for lossless files ("Decisions for the owner", question 10).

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

4. Keep the lossless originals: **Also keep the lossless files** and its folder; keep that folder out of what Navidrome reads, or Navidrome shows each album twice.
5. What is carried over: the tags and the front cover; the gaps between songs stay as the source had them.
6. When a conversion fails: the whole album is filed as it came, and the album's page says why. Nothing is retried by hand in this stage; converting an album already in a library is stage 11.
7. Where conversions run: this server's own worker, or a worker of yours; what happens when none can.
8. Known limits: listed below.

### An album is one job

- **The unit** is the songs that this import files for one album, as the album's decision chose them (section 6): 1 to 200 songs (`AXIS_MUSIC_ASSIGN_MAX_TRACKS`). A song the album has already is not converted, since it is not filed.
- **The job** is of a new kind, `convert.audio`, on the queue `remote`, with `max_attempts` 3 and the key `convert.audio:<unit>`. One claim converts every song of the unit, one after another, each into its own output, and one report gives them all.
- **Who runs it:** this server's own worker, which lists the kind (it leaves out only `disc.assemble`), or a worker of a person that registered the download's volume and lists the kind. `axisd` never runs it itself: there is no "on this server, by itself" path, as the DVD title has (`import.disc`). A worker lists the kind only when its ffmpeg lists `libmp3lame` among its encoders.
- **The choice of a worker** is that of the DVD title (`able_workers()`, `src/import/axis-import-disc.c:789-813`), with the kind `convert.audio`, and this server's own worker counts unless it is off (`convert.on_this_server` off, or `convert.checks_where` set to `worker_only`). A worker of a person is preferred by the existing deferral of 30 seconds.
- **No worker that can:** when none is registered, connected and able, the album is filed as it came with "No worker can convert to MP3: <why>", and one notice for administrators says so (below). A unit that waits unclaimed for 30 minutes with no able worker connected is filed as it came in the same way (`UNCLAIMED_S` of the DVD title).
- **The work area:** `.axis-work` at the top of the download's volume, made by the daemon with mode 0700 before the job is queued. Each output is `audio-<unit>-<attempt>-<k>.tmp`, where k is the song's place in the unit. `axis_volume_write_work_name_valid()` and the leftovers' accounting of `convert.tidy` learn this form.
- **Room:** before the job is queued, the volume's free space must hold the sum of the songs' size limits and a twentieth more, as for the DVD title (`src/import/axis-import-disc.c:1730`). Without it the import waits, as it waits for room to place.
- **Each song's size limit** replaces the source's size for this kind: 320 kbit/s over the song's length (the highest standard rate of MPEG-1 Layer III; LAME at V0 never writes free format), plus the picture's bytes, plus 64 KiB for the tags and the gapless frame. An output that reaches it ends with SIGXFSZ, and the song fails as "larger than an MP3 of its length can be".
- **Each song's time limit** is the layer's for an encode: 600 seconds plus 50 times the song's length.
- **Attempts:** a lost worker, a lost lease, a killed ffmpeg or an error of ffmpeg ends the attempt, and the next attempt converts every song again under new names. After the third, the album is filed as it came with the last attempt's reason. A check that fails is not tried again: the same bytes give the same result.

### The plan of one song

The daemon makes each song's plan from the source's probe and its gapless facts; the worker runs it as given, after checking it against the same grammar. The arguments, measured with ffmpeg 7.1.6 (the Axis image) and 9.0.3:

```
ffmpeg -nostdin -y [-ignore_editlist 1] -fd 3 -i fd:
       -map 0:a:0 [-map 0:v:K]
       [-af atrim=start_sample=P:end_sample=E,asetpts=PTS-STARTPTS]
       [-ar 44100 | -ar 48000]
       -c:a libmp3lame -q:a 0
       [-c:v copy -metadata:s:v:0 "comment=Cover (front)"]
       -map_metadata 0 [-metadata NAME=] ... [-metadata NAME=VALUE] ...
       -id3v2_version 3 -write_id3v1 0 -f mp3 -fd 4 fd:
```

- `-ignore_editlist 1` and the trim are given for every M4A, and never for FLAC (the option is the MP4 demuxer's: with a FLAC input, ffmpeg ends with "Option ignore_editlist not found", exit 8; measured).
- `-map 0:v:K` is given when the probe found a picture stream with `attached_pic`: the one whose comment is "Cover (front)", else the first. A video stream that is not an attached picture is a reason to file the album as it came.
- The picture's comment "Cover (front)" makes the APIC frame's type 3, the front cover. Without it, a cover copied from an M4A or from a FLAC that ffmpeg wrote lands as type 0, "Other" (measured).
- `-metadata NAME=` with an empty value removes a tag that `-map_metadata 0` carried (measured).
- Descriptor 4 is a file in the work area, so it is seekable, and ffmpeg's MP3 muxer goes back to write the Xing and LAME frame at the end (measured: an MP3 written to a seekable descriptor 4 has the frame, in both versions).

**The audio grammar,** `axis_convert_audio_args_valid()`, sits beside the video grammar and is not a widening of it. It takes exactly the form above, in that order: decimals for P, E and K with P < E; a rate of 44100 or 48000; names of `-metadata` from the drop list and the rename table only with an empty value, and from the rename table and stage 1c's table of Axis's fields only with a value; values of at most 1000 bytes of UTF-8 without control characters; at most 128 arguments and 32 KiB in all. The daemon checks it when it makes the plan, and the worker checks it again before it runs ffmpeg.

### Gapless playback

A song's gapless facts are its first sample of music, P, and its number of samples of music, N. They are read before the plan by a sandboxed `ffprobe` under the probe profile, as the import's probe already is (reading, not converting): the stream's codec, profile, sample rate, channels, time base and `duration_ts`; the first packet's `pts` and its "Skip Samples" side data; and the format tag `iTunSMPB`.

- **FLAC:** N is `duration_ts` at the time base 1/rate (the total samples of STREAMINFO), and P is 0; no trim. A FLAC whose STREAMINFO states no length is filed as it came.
- **ALAC in M4A:** read as AAC below; ALAC has no priming, so P is 0 when the file has no edit list.
- **AAC in M4A** has two records. The edit list, as ffprobe shows it with the edit list applied: the first packet's `pts` is -P and its side data skips P samples, and the stream's `duration_ts` is N at the time base 1/rate (measured on an AAC that ffmpeg wrote: P 1024, N 145530, in both versions). And `iTunSMPB`, whose second, third and fourth fields are the priming, the padding and N, in hexadecimal.
  - Both present: they must give the same P and N. Otherwise the album is filed as it came, with "The song's two records of where its music starts and ends disagree".
  - The edit list only (the first packet skips samples): it is used.
  - `iTunSMPB` only: it is used when P + N is at most the samples the stream holds.
  - Neither: the album is filed as it came, with "The song does not say where its music starts and ends, so converting it would add silence between songs". An edit list that cuts only the end cannot be told from none, so such a file needs `iTunSMPB`.
  - A time base other than 1/rate is filed as it came.

**Why an explicit trim.** ffmpeg 7.1.6 applies an AAC's edit list at the start and not at the end: it decodes 146432 samples from an AAC of 145530, 902 samples (20 ms) of the encoder's padding left at the end of each song. ffmpeg 9.0.3 decodes 145530. Neither version applies `iTunSMPB`: with only `iTunSMPB`, 7.1.6 decodes all 147456 samples and 9.0.3 decodes 146554, the priming kept in both. With `-ignore_editlist 1` and the trim from P to P + N, both versions decode exactly N (all measured, on made-up tones).

**What the MP3 holds.** LAME writes its delay and padding into the Xing and LAME frame of the result: for a song of 145530 samples, 128 frames, a delay of 576 and a padding of 1350 (128 x 1152 = 576 + 145530 + 1350). Both versions decode the result to exactly 145530 samples. ffprobe shows the first packet skipping 1105 samples (576 and the decoder's 529) and the last packet discarding the padding less 529 (all measured). A player that reads the LAME frame, as most do, plays the songs without a gap. The checks below read it the same way, through ffprobe in the sandbox, so the daemon parses no audio.

**A resampled song** decodes to N x out / in samples: 240000 from a source of 480000 at 96 kHz, and 220500 from 441000 at 88.2 kHz, in both versions (measured on generated sound). From 176.4 and 192 kHz it is assumed (A52).

### Tags and the cover

- **Carried by ffmpeg:** `-map_metadata 0` carries every tag of the source. The plan then:
  - removes a fixed drop list: `major_brand`, `minor_version`, `compatible_brands` (the MP4 container's, which ffmpeg otherwise writes as TXXX frames), `iTunSMPB` and `iTunNORM` (which describe the M4A's own encoding and would be wrong in the MP3), `encoder`, and `gapless_playback` (ffmpeg's name of iTunes's gapless flag, which it otherwise carries into the MP3; measured);
  - renames a Vorbis comment's name to the name an MP3 carries, by stage 1c's table (`MUSICBRAINZ_ALBUMID` to "MusicBrainz Album Id", and the like): without it, a FLAC's `MUSICBRAINZ_ALBUMID` is written as `TXXX:MUSICBRAINZ_ALBUMID`, which ffprobe reads back but players that look for "MusicBrainz Album Id" do not (measured);
  - and writes Axis's own fields over them, when tags at import are on (stage 1c), from the same table and values as stage 1c's tag writer. A converted song is not written again by the tag writer: the encode is its one write.
- **What ffmpeg writes,** measured in both versions on made-up tags: TIT2, TPE1, TPE2, TALB, TCOM, TCON, TYER, TRCK, TPOS, TSSE, APIC of type 3, and TXXX for the rest: ReplayGain, the MusicBrainz ids, the comment (not COMM), the lyrics (a TXXX named USLT, not a USLT frame), the compilation flag (not TCMP) and the sort names (not TSOP). ffprobe reads each one back under the source's name and value. Players that read COMM, USLT, TCMP or TSOP do not find them: a known limit, the same as stage 1c's.
- **ReplayGain** is carried as the source's. The MP3's loudness is assumed to be within 0.1 dB of the source's (A55).
- **The cover:** one picture, copied without re-encoding. A source with more pictures keeps only the front cover, or the first, and the album's line says so. The picture's bytes are compared by the SHA-256 of its packet as ffprobe reads it (`-show_data_hash sha256`): equal for an M4A's and a FLAC's cover and their MP3s, in both versions (measured).
- **The comparison** (check A7 below): the tags ffprobe reads from the result equal the expected set, which is the tags ffprobe read from the source, less the drop list, renamed by the table, with Axis's fields over them. Names compare without case, as ffmpeg's do, and values byte for byte. `encoder` is left out on both sides: ffmpeg's muxer writes its own (TSSE) even when the plan removes it (measured).

### The checks of a result

The audio checks have their own version, `AXIS_AUDIO_CHECKS_VERSION` 1, recorded with each song's result. The daemon decides every check. A3, A4, A7, A8 and A10 are read by the daemon's own sandboxed ffprobe and its own reads. A5, A6 and A9 are measured where `convert.checks_where` says: on this server, or by the worker in the same job, whose measurements the daemon binds to the file by its SHA-256. A measurement that could not be made fails its check. The album passes only when every song passes every check.

| Check | It passes when | A bad result it catches | One it would miss |
|---|---|---|---|
| A1. The file asked for | The output has the planned name in the work area, one link, and the size and SHA-256 that the report gave; the daemon reads the whole file (a song is small, so `convert.confirm_whole_file` does not apply). | A worker that reports another job's file, or a file replaced in the work area after the report. | A worker that writes a wrong file under the right name and reports its true SHA-256: the checks after A1 are for that. |
| A2. The source unchanged | The source in the download has the inode, size, times and digest of samples that the plan read. | A download still being written by its client. | A change of bytes that the samples do not cover, with the size and times put back. |
| A3. The streams | One audio stream of `mp3`, MPEG-1 Layer III, at the planned rate and channels; at most one more stream, an attached picture, only when planned; nothing else. | An encode at the wrong rate, a stereo song made mono, a picture lost. | A stereo song whose two channels are the same: A9 is for that. |
| A4. The container | The file starts with an ID3v2.3 header, and its last 128 bytes are not an ID3v1 tag. | A newer ffmpeg that writes ID3v2.4 by default, or an ID3v1 tag. | A frame inside the tag written in an ID3v2.4 form, which ffprobe reads either way. |
| A5. Decodes whole | The decode reads every packet with no error. | A song cut short, a damaged frame. | A song that decodes cleanly to the wrong sound: A6 and A9. |
| A6. The length | It decodes to exactly N samples, or to N x out / in within one sample when resampled (A52). | A missing gapless frame (the encoder's delay and padding decoded as sound), the padding of an AAC left in (902 samples more in A48), a song cut short. | A song shifted by a wrong P, which keeps the count: A9. |
| A7. The tags | The comparison of the section above. | A tag dropped or cut short by another ffmpeg, a container's tag carried as TXXX. | A tag written as a frame that players do not read (TXXX for COMM): a known limit, by design. |
| A8. The cover | The picture's SHA-256 is the source's, and its comment is "Cover (front)". | A cover re-encoded, dropped, or written as type 0. | A second picture of the source, which is not carried, by design. |
| A9. Sounds like its source | The difference between the decoded source (trimmed and resampled as planned) and the decoded result is at least 12 dB below the source's level over the song (A53). | A wrong P, the channels swapped, a silent result, the output of another song. | A small loss of quality, such as an encode at V2 in place of V0; and on a song of near silence the difference says little, so a song quieter than -60 dB passes on A5 and A6 alone. |
| A10. The gapless frame | ffprobe shows the result's first packet skipping samples and its last packet discarding some. | A muxer that wrote no LAME frame, for example to a descriptor that cannot seek. | A frame with the wrong delay that a decoder honours to the right count: A6 holds the count, A9 the alignment. |
| A11. The album | One result for each song of the unit, each song's checks passed, the unit's songs those of the decision. | A report with a song missing or twice. | Nothing within the unit; a song the decision left out is not the unit's. |
| A12. Still wanted | The import is still open, waiting for this unit and attempt, and its album, release and profile are those of the plan. | A download dismissed, assigned elsewhere or deleted during the encode; a person's change of the album's profile. | A change of the profile's other settings, such as its wait, which does not bear on the result. |

Measured on generated sound for A9 (pink noise on one channel, a sweep on the other, 5 seconds), in both versions: the source at -16.3 dB, the difference of the MP3 V0 at -44.8 dB (28.5 dB below), of an MP3 shifted by 2 samples at -19.5 dB (3.3 dB below), shifted by 50 samples at -13.0 dB, with its channels swapped at -13.2 dB, and of an MP3 from 96 kHz to 48 kHz at -44.5 dB. The floor of 12 dB is between those, and is assumed until real music is measured (A53).

### Each step, what a crash leaves, and what the next run does

The import's rows record each step before it is taken, as for the DVD title. The tables are the import layer's (`import_convert_unit` and `import_convert_song`, below), so that the conversion layer knows nothing of music.

| Step | What is recorded first | A crash leaves | The next run |
|---|---|---|---|
| 1. Decide | The album's decision takes the download (section 6), and the unit and its songs are inserted with the target, state `wanted`, in the import's transaction. | Before the commit: nothing. After: a unit `wanted`. | Before: decides again. After: reads the gapless facts. |
| 2. Read the facts and plan | Each song's facts, plan and size limit; the unit `planned`, or `refused` with its reason. Read only. | A unit `wanted` with some songs planned. | Reads and plans every song again; nothing was written. |
| 3. Queue the job | The work area made; the job queued and the unit `queued` with its attempt and output names, in one transaction; the import `waiting`. The worker is recorded when it claims. | Before the commit: a work area, no job. After: a job. | Before: queues it. After: waits for the job's end. |
| 4. Encode, on the worker | The worker writes each output under its name; its heartbeat says how many songs are done. | Some outputs of this attempt, the last one partial. | The lease ends. A worker that lives stops ffmpeg and removes every output of the job; the outputs of one that died stay as leftovers of an attempt that ended, removed by the daemon or by `convert.tidy` after its grace. The job is claimed again with a new attempt and new names. |
| 5. Report | The outputs' sizes, SHA-256 and measurements recorded on the songs, the unit `checking`, and the check job `convert.audio.check` queued (queue `convert`, 3 attempts), in one transaction. | Before the commit: a worker that retries its report, or a lease that ends as in step 4. After: a check job. | Before: as step 4. After: the check runs. |
| 6. Check, in the daemon | Each song's checks and the checks version; the unit `checked`, or `failed` with the song and the check, its outputs removed; the import queued again in the same transaction. | A check half done (it writes nothing to the files). | The check job runs again; after its third failure, the unit is `failed` with "The results could not be checked", and the album is filed as it came. |
| 7. Place | For each song, the import's own record of the destination and the temporary name before anything is written (`place_one()`), then the output moved to `.axis-partial-<row>` on the same file system or copied across, checked again (one link, the same size, inode and times as at the check), and published. | One song between its steps, as any file of an import. | The import's `recover()` settles the step from the recorded names and inodes, as for a downloaded file, and places the rest. |
| 8. Keep the lossless files | When the profile names a folder: the originals placed there as a second set of the same run, after the MP3s. | As step 7. | As step 7. |
| 9. Finish | Each `music_file` with what it was converted from; the outputs left in the work area removed; the unit `placed`. | Outputs left in the work area. | Removes them by their recorded names; `convert.tidy` counts them as the open import's until then. |

**A failure at any step before 7** (a refusal at the plan, no worker, three attempts, a failed check, the import's album changed) records the unit `failed` with a plain reason, removes its outputs, and the import files the album's songs as they came, in the same run, as if no conversion had been planned. The album's line says, for example, "Filed as FLAC: converting to MP3 V0 failed: song 4 did not decode to its length". No song of the album is filed converted. At step 7 every output is checked again before the first song is placed, so an output changed after its check fails the unit before anything is filed. Once the first song is published, no song of the album is filed as it came: a placing that waits for room or a lost disk waits as any import waits, and an output that changes before its own publish blocks the import as a half-placed import is blocked (`half_placed`), whose retry converts again what the album still lacks. Every song placed is a checked result.

**The import's place step changes:** a song of a unit is placed from its checked output, opened by its recorded name and inode in the work area, not by the walk. This is the one change to the rule that an import places only what its walk found, and it holds only for an output whose unit is `checked`.

**Stopping:** dismissing the import, assigning it elsewhere or deleting the download cancels the job and removes the outputs, as for the DVD title (`axis_import_disc_stop()`).

### Changes to the worker protocol

The protocol stays at version 4. Each change below is new members inside a new kind, which a worker that does not list the kind is never sent, and which a daemon that does not know the kind never hands out, the precedent of `disc.assemble`:

1. **The kind `convert.audio`** (`AXIS_WORKER_KIND_AUDIO`), on the queue `remote`, is added to both parsers' lists of kinds, and to the kinds of this server's own worker.
2. **Its description,** in the claim's answer: the unit, the volume, whether to measure (from `convert.checks_where`), and for each song its source (the path, size, times, inode and digest of samples, as `convert.encode` gives them), its output name, its arguments, its size limit and its time limit, and the expected count of samples for the measurement. At most 200 songs, and within the answer's bound of 1 MiB.
3. **Its result,** in complete: for each song its output name, size and SHA-256, and when asked its measurements (the errors of the decode, the count of samples, the first packet's skip and the last packet's discard, the level of the source and of the difference). Or the song that failed and why, which fails the job.
4. **Its progress,** in the heartbeat: the songs done of the unit, in the member that video's progress uses already.
5. **The worker's own changes,** not the protocol's: it lists the kind in register only when its ffmpeg lists `libmp3lame`; `encode_once()` takes the size limit from the description in place of the source's size; and its fence removes every output of the job, not only the one that `axis_worker_work_drop_output()` knows from a conversion's result (`clients/worker/axis-worker-work.c:1575-1576`).

Nothing changes in register, claim, the capabilities or the error answers. A worker of an older release keeps working: it does not list the kind and is never given one.

### The record

Migration `music_convert` (the stage's third pull request):

- `import_convert_unit`: the import, the album's owner (`music`), the target (`MP3 V0`), the state (`wanted`, `planned`, `queued`, `checking`, `checked`, `placed`, `failed`, `refused`), the job, where it ran and on which worker, the attempt, the volume, the reason, the checks version and the times.
- `import_convert_song`: the unit, the source's `import_file` row, the source's identity and digest of samples, the facts (P, N, the rate and the channels), the plan's arguments, the size limit, the output's name, inode, size and SHA-256, the measurements, and each check's outcome.
- `music_profile.convert_m4a` and `music_profile.keep_lossless_root`.
- `music_file.converted_from` (the format the download had, such as "FLAC" or "AAC") and `music_file.convert_song` (its row of `import_convert_song`).
- `music_kept_copy`: a lossless original kept by **Also keep the lossless files**, with its library file and the `music_file` it was converted into.

### Pages and notices

- **Format profiles:** for each format, **Kept as**; the switch **Convert M4A to MP3**, whose confirmation states the cost for AAC in the guide's words and which originals are not kept; **Also keep the lossless files** with its folder; **Copy this profile**.
- **An import's page,** while it converts: "Converting 12 songs to MP3 V0 on This server: 5 done", with the existing **Dismiss this import** and its confirmation, which says that the conversion stops and its files are removed.
- **An album's page:** each song's format says "MP3 V0, converted from FLAC"; an album filed as it came says why, in one line.
- **Notices:** one, for administrators, when no worker can convert at import ("No worker can convert downloads to MP3"), naming the cause (this server's own worker off, no worker with `libmp3lame`, no worker that registered the download's disk) and linking to the Workers page; it ends when a worker can. An album filed as it came is not a notice: it is in the library and playable, and its page says why.

### Known limits

- The MP3 of an AAC has the losses of both encoders, and the M4A is not kept.
- Comments, lyrics, the compilation flag and the sort names are written as TXXX frames, which some players do not read (A49).
- Only one picture is carried.
- HE-AAC, AAC outside M4A, more than two channels and unusual rates are filed as they came.
- An M4A that states neither an edit list nor `iTunSMPB` is filed as it came.
- An album filed as it came is not converted later by this stage.
- A conversion takes a worker's time: about a minute for an album, assumed (A56).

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

An outline; its revision writes it in full.

- **A single song.** A person searches MusicBrainz's recordings by title and artist, and adds one. Its album is chosen by rank: the song's own album first, then a regular release that holds it, then a compilation, by the group's secondary types. That album is added with its switch off when Axis does not have it, and the song is wanted on its own (`music_song`: the album, the recording, the track of the album's release, who and when).
- **A missing song** is a track that an album with its switch on lacks. From this stage on, Axis also looks for missing songs one by one, after a whole album's search found nothing that brings them.
- **Where to look, in the order of sources:** a release of the song's single group on an indexer; a track on Soulseek (one file of a peer's folder); a whole album that holds it, of which only the song is filed; and YouTube (stage 10) last.
- **Taking a song:** its title and artist fit by the rules of section 5, and its length is within 3 seconds of the recording's. Axis holds the song and asks when the length fits and the title does not, or the other way.
- **Filing:** in its album's folder, by the album's naming, tagged with the album's release (owner, 2026-12-24). A song whose format differs from the album's other songs is filed and marked on the album's page ("1 song in MP3 320"), when the profile accepts that format (question 6).
- **Mixing:** an album may hold songs of several downloads when its switch is on; each file records where it came from.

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
| Wanted | `/music/wanted` | The albums that are wanted, wait for a person or need attention, each with why. |
| Missing songs | `/music/missing` | Stage 4: the albums that lack only a few songs, with their switch. |
| History | `/music/history` | What Axis did for music: added, searched, grabbed, held, filed, tagged, refused. |
| An album | `/music/albums/<id>` | The cover, the artist, the year and type, the state and why; the release (reference, matched or chosen) with Choose the release; the tracks, with their files and, from stage 2, their players; "Get the missing songs" or "Get this album", or "Stop looking"; a hold's question; the last search's releases with their verdicts; Search now and Search by hand; **Album settings** (profile, folder); from stage 6 the Tags card; Remove. |
| An artist | `/music/artists/<id>` | The artist's albums from MusicBrainz by type, ticked as section 3 says, with Add these albums; from stage 5, Follow. |
| Add music | `/music/add` | Search by artist, album or both, or a MusicBrainz address; also reached from the header's search, whose results get a Music tab of artists (asked of MusicBrainz) and stored albums, and link here. |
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

Not notices: an album Partly in library, a refused download, an album added by a follow, and the recognition's progress. Each of them is in History, and the ones that plugins can carry are events.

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
| 9 | `music_songs` | `music_song`. |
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
| 9 | Want one song, or an album's missing songs, and have each found and filed in its album's folder. | One or two. | Writes into an album's folder that holds files already: reviewed. |
| 10 | Have a song that no other source has fetched from YouTube Music, labelled as served. | One. | A new kind of fetch: reviewed. |
| 11 | Convert albums already in a library to save space, through conversion runs. | One or two. | Replaces files in a library: reviewed. |
| 12 | Let others ask for an album, in Axis and in the portal. | Two. | Changes the portal API: reviewed. |
| 13 | Listen outside the house through the portal. | Its design, then two or three. | Streams a library to the internet: the design reviewed before code, and the code. |
| 14 | Connect a phone app that speaks the Subsonic API to Axis. | Its design, then four or five. | A new API that apps sign in to: the design reviewed before code, and the code. |

Dependencies: 1b needs 1a; 1c needs 1b; 2 and 3 need 1c; 4 needs 1c (its checks and names) and 3 only for telling Navidrome; 5 needs 1a and is best after 4, so that a follow knows what is on disk; 6 needs 1c's tag writer and 4's recognized files; 7 needs 1c's tag writer and the conversion layer's workers, and could move earlier, since it does not need 6, if the owner wants a library of MP3 served sooner; 8 needs 1c; 9 needs 8 for Soulseek's single tracks and works with indexers without it; 10 needs 9; 11 needs 7; 12 needs 4; 13 needs 12's portal work; 14 needs 13 for listening outside the house and can serve the home network before it.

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
- **Audio conversion of an album as a unit** is new to the conversion layer, and its known limit (the Space saver that converted nothing) is not understood yet.
- **Files from strangers through slskd,** whose names and folders are text from anyone.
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
- A21. Whether the file handler answers a request for several ranges, and whether any browser asks for one.
- A41. That the content security policy already lets an `<audio>` element play from Axis's own address, as the file preview does.

Navidrome (stage 3):

- A22. That Navidrome watches its folders, with a wait of 5 seconds by default.
- A23. That Navidrome offers OpenSubsonic's API key extension to an administrator, and otherwise takes Subsonic's token sign-in.
- A24. That `startScan` takes `target=<library id>:<folder>` for an administrator.
- A25. That Navidrome offers OpenSubsonic's `formPost` extension.
- A26. That writing MusicBrainz ids into files that had none changes Navidrome's ids for those albums and loses their stars and play counts: an inference from its rules for ids.

slskd (stage 8):

- A27. Where slskd puts a finished file, and the suffix on a name already taken; read in other software only.
- A28. Whether the Soulseek network bans an account that shares nothing, or only its peers throttle it.
- A29. That a search's answer may not list a whole folder.
- A39. slskd's strings of a transfer's state ("Completed, Succeeded"), the full list of a key's roles, the values of a search's state, and whether a transfer queued at a peer can be cancelled.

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

Measured on 2026-12-25 for stage 7's design, with ffmpeg 7.1.6 (`7.1.6-0+deb13u1`, the Axis image 1.1.0) and 9.0.3 (this machine's), on made-up tones of 145530 samples at 44.1 kHz and generated noise, from FLAC, ALAC in M4A and AAC in M4A that ffmpeg wrote (the scripts and their outputs stay outside the repository, in the writer's scratch space). Each is checked again by the tests of the stage's second pull request, which assert no figure that depends on the ffmpeg version:

- A47. Measured: `-c:a libmp3lame -q:a 0` written to a seekable descriptor 4 has a Xing and LAME frame with a delay of 576 and the padding that fills the last frame (1350 for 145530 samples: 128 frames). Both versions decode it to exactly 145530 samples, and ffprobe shows the first packet skipping 1105 samples and the last discarding 821. ffprobe's duration of the same file differs: 3.343673 s in 7.1.6, 3.300000 s in 9.0.3, so the checks count samples and never compare a duration.
- A48. Measured: an AAC in M4A with an edit list decodes to 146432 samples in 7.1.6 (the end's padding of 902 samples kept) and 145530 in 9.0.3. With only `iTunSMPB`, 7.1.6 decodes 147456 and 9.0.3 146554: neither applies it, and both carry it into an MP3 as a TXXX frame unless it is removed. With `-ignore_editlist 1` and `atrim` from P to P + N, both decode exactly N. With the edit list applied, ffprobe shows in both versions the first packet's `pts` of -1024 with side data skipping 1024, and `duration_ts` 145530 at the time base 1/44100. Only 9.0.3 shows the stream's `initial_padding` and the last packet's `discard_padding`, so the plan reads neither.
- A49. Measured: the ID3v2.3 frames written from made-up tags of an M4A and a FLAC, listed in section 14, and that ffprobe reads every carried tag back under the source's name and value. Comments, lyrics, the compilation flag and the sort names are TXXX frames; `-map_metadata 0` carries `major_brand`, `minor_version`, `compatible_brands` and `gapless_playback` (iTunes's `pgap`) as TXXX frames unless they are removed; `-metadata NAME=` removes a tag; TSSE is written whatever the plan says.
- A50. Measured: a cover copied from an M4A or from a FLAC that ffmpeg wrote is APIC type 0 without `-metadata:s:v:0 "comment=Cover (front)"` and type 3 with it; its packet's SHA-256, by ffprobe's `-show_data_hash sha256`, is the source's in both versions.
- A51. Measured: `-ignore_editlist 1` before a FLAC input ends ffmpeg with "Option ignore_editlist not found" and exit status 8, so the plan gives it for an M4A only.
- A52. Measured in part: with `-ar`, 480000 samples at 96 kHz decode to 240000 at 48 kHz, and 441000 at 88.2 kHz to 220500 at 44.1 kHz, in both versions. Assumed: the counts from 176.4 and 192 kHz, and the rounding of a count that does not divide; check A6 allows one sample either way for a resampled song until they are measured.
- A53. Assumed: that 12 dB between a source's level and the level of its difference from the MP3 separates a good result from a shifted or wrong one on real music. Measured only on generated sound (28.5 dB for a good MP3 V0, 3.3 dB for one shifted by 2 samples, about -3 dB for a shift of 50 samples or swapped channels).
- A54. Assumed: that M4A files from shops and rippers state their priming (2112 is usual for iTunes) in an edit list, in `iTunSMPB` or both, that the two agree, and that their time base is the sample rate. Measured only on files that ffmpeg wrote (priming 1024). The rule that files them as they came when the records disagree or are missing is what keeps a wrong guess from being filed.
- A55. Assumed: that a source's ReplayGain holds for its MP3 V0 within 0.1 dB, so it is carried and not measured again.
- A56. Assumed: about a minute of one core for an album of 45 minutes at V0 (LAME at 30 to 50 times real time), and as much again for the decode of checks A5, A6 and A9.
- A57. Assumed: that LAME at V0 never writes free format or a frame above 320 kbit/s, so the size limit of section 14 cannot refuse a good result.
- A58. Assumed: that a worker whose `ffmpeg -encoders` lists `libmp3lame` can encode with it; no test encode is made at register. A worker for which it fails costs its album an attempt.

## Independent review

Stages 1a, 1c, 3, 4, 6, 7, 8, 9, 10, 11, 12, 13 and 14 are reviewed by someone who did not write them before they are merged, and this section is updated with the reviewer and the findings. Stages 1b, 2 and 5 are not. The designs of the tag helper (1c), of stages 6 and 7, and of stages 13 and 14 are also reviewed before their code is written. What each review tries:

- **1a:** MusicBrainz's answers of every hostile shape (too long, not UTF-8, ids that are not UUIDs, a list of another shape); a redirect of the Cover Art Archive to another host, to a private address, or a third redirect; an image that is not an image or is too large; the contact in no other request.
- **1c:** the helper with hostile files of each format; a crash at each step of a write; a full disk; a file changed between its copy and its rename; a result whose audio differs; a helper that cannot run; an album whose names from MusicBrainz try to leave the library folder; a download of two albums, of an archive, of an image with a cue sheet; and the import's decision on every table of made-up albums.
- **3:** the credential followed through every request, log line and page; a server that answers slowly, wrongly or not at all.
- **4:** the import folder as Books' review tried it; recognition never writing a file; a library of thousands of made-up albums at MusicBrainz's pace.
- **6:** a crash at each step of a plan; Undo after each.
- **7:** before code, the design (section 14): the audio grammar against hostile tags and names; the gapless facts of hostile M4A files (two records that disagree, an edit list that lies, a time base that is not the rate); each check's catch and miss. On the code: a crash and a lost worker at each step of section 14's table; an album half converted, which must be filed as it came; a check that fails on the last song; a worker that reports wrongly; a download dismissed during the encode.
- **8:** slskd's answers with hostile names; a finished file that is a link or outside slskd's folder; a peer that sends another size.
- **9:** a song filed into a folder that holds other files, and names that are taken.
- **10:** the search's words; yt-dlp's sandbox; a video that is not the song.
- **11, 12, 13, 14:** as their designs say.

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
- Questions 10 to 12 are open, and are needed before the stage's third pull request (the profiles and the import).
