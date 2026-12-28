# Add a Music module

## Why

Axis finds, downloads and files movies, series and books. Music is the next media type on the roadmap (`openspec/project.md`, "New modules"). Today a person who wants albums runs Lidarr beside Axis, and often Soularr beside Lidarr to reach Soulseek, each with its own search, its own sources, its own idea of what the library holds, and its own "monitoring" switches on artists, albums and releases. The owner wants one place for a household's media, as the Books module made it for books, and has decided what the Music module is.

**The owner's decisions of 2026-11-17** (recorded in `openspec/project.md`, "New modules"):

1. **Albums first, and single songs.**
2. **No playlist sync in this module.** Playlists may come later as a module of their own.
3. **MusicBrainz and the Cover Art Archive** for details and covers: no key, one request a second, and a contact string.
4. **Format profiles.** MP3 for players and FLAC both matter.
5. **Sources in an order that a person sets.** The default order is Usenet, torrents, Soulseek through slskd, then YouTube.
6. **Axis may rename, retag and move a music library.** That is for music only.

**The owner's decisions of 2026-12-24**, made the day the survey for this change was read:

1. **The collection on disk is recognized, and nothing is imported from Lidarr.** Axis reads what is in the Music folders and adds its artists, albums and songs to Axis as entries of its own, as Books stage 3 adds the books it recognizes. Reading never writes to the files. An unsure match is held and asked, narrowly. No setting of Lidarr's is read, and there is no "monitoring": a person adds an album, or an artist's albums, and Axis gets them.
2. **The goal is that Lidarr and Soularr can be retired.**
3. **A player in Axis's own pages,** rudimentary, to check files by ear. Later, a music section in the request portal, to listen outside the house.
4. **Phone apps.** Axis speaks the Subsonic API, with the OpenSubsonic extensions, itself, and also supports Navidrome. The order: first Axis tells a Navidrome server to rescan after it files or changes music; later, Axis serves the API itself.
5. **The slskd that the owner already runs is a source.** Axis talks to an slskd; it does not run one.
6. **Tags.** Retagging files already in a library is off until a person switches it on. Axis tags what it downloads. "Fix tags" is a feature of its own, with a preview before anything is written.
7. **Saving space is wanted,** through the existing conversion profiles, runs and workers.
8. **Following an artist is wanted.** A person follows an artist, and Axis adds and fetches new albums as MusicBrainz lists them, in the shape of following an author in Books: all albums from a list the person reviews, or only new ones, by album type. What the owner rejected is Lidarr's monitoring flags and its settings, not following.
9. **Missing songs are a person's choice for each album.** A person often has, and wants, single songs without the whole album, and wants an album that lacks one or two songs completed. Each album has its own switch, "Get the missing songs". An album recognized on disk starts with it off, so that recognizing a collection never starts a mass download; an album a person adds whole starts with it on. Axis offers a list of albums that lack only a few songs, where a person switches it on for the ones they choose. "The songs I have of this album" is a normal, quiet state, never a fault. A download that brings only part of an album is still held and asked, narrowly.
10. **A single song is filed in its album's folder.**
11. **Formats, and converting at import.** 24-bit FLAC ranks after 16-bit, as long as Axis can convert down. A profile that fetches a lossless release and converts it to the preferred format after the import's check ("Lossless source, kept as MP3", "Lossless source, kept as Opus") is first-class, beside profiles that keep what was fetched. The converted files are what is filed, and the lossless download is not kept unless the profile says so. A library that is all MP3 is the main case, not an edge. So the part of audio conversion that such a profile needs comes early, directly after the tags stage and before Soulseek; converting albums already in the library comes later on the same machinery. Nothing is converted from lossy to lossy without a person's explicit switch.
12. **Naming.** Axis offers built-in naming choices that a person picks from when they set Music up, among them "Artist/Album (Year)/NN - Title" and "Artist/Artist -Year- Album/NN - Title", with a folder for each disc of an album of several discs. Axis does not rename files that are already in a library unless a person asks for it through the rename plan of the tags stage.

The project's standing rules hold for music as for films and books. Axis never replaces a file with a "better" release by itself. One copy of an album is the norm. Nothing seeds after import by default. A notice names its one thing and links to where it can be acted on. A confirmation page states the outcome. A page that needs a key or an account of an outside service links to where it is got. An unsure match is held for a person, narrowly. Page and job names are plain words. Everything that can be pressed in a row of actions is a button (the change `action-rows`). The module is off by default. Every stage updates the guide pages that list modules.

Music differs from films and books in ways that reach into shared code. An album is many files, each of which must be matched to one track. One album has many releases (editions, countries, formats), and a person rarely cares which one. Quality is a codec and a bitrate or a bit depth, not a resolution. Its names follow scene rules and tracker habits that no reader of Axis reads. Two of its sources, Soulseek and a YouTube search, are new kinds of fetch. And Axis must write into files it did not make: tags. `design.md` lists each place where shared code assumes a film, a series or a book.

## What Changes

The change is built in fourteen stages. Stage 1 is three pull requests (1a, 1b and 1c). Each stage ends in something the owner can use on their own system. Nothing is on until an administrator switches the Music module on. This revision writes stages 1a to 2 in detail, stages 3 to 7 in some detail, and stages 8 to 14 as outlines that a later revision fills in before each is built.

**The order of the work.** A stage with "Yes" under "Independent review" is reviewed by someone who did not write it before it is merged. The rule: a stage that writes into a library, adds a new kind of fetch from the internet, changes the portal API, or keeps a secret.

| Order | Stage | Independent review |
|---|---|---|
| 1 | 1a: the module, MusicBrainz, the Cover Art Archive and adding albums | Yes: a new fetch from the internet, with redirects to an archive's hosts. |
| 2 | 1b: music release names, format profiles, the search and the grab | No: the indexers are asked as today, and the name reader is fuzzed. |
| 3 | 1c: checking, tagging and filing an album | Yes, twice: the tag writer's design before any code, and the code (it writes into a library and runs another project's parser of hostile files). |
| 4 | 2: the player | No. |
| 5 | 3: telling Navidrome | Yes: it keeps a credential of another service and sends requests with it. |
| 6 | 4: the music already there, and the import folder | Yes: it moves the files that a person put into the import folder. |
| 7 | 5: following an artist | No. |
| 8 | 6: Fix tags, and names and folders | Yes, twice: the design before any code, and the code (it writes into files that Axis did not make). |
| 9 | 7: converting at import | Yes, twice: the design before any code, and the code (it files converted files in place of the download). |
| 10 | 8: Soulseek through slskd | Yes, its design before any code and then its code: it keeps a key, and the files come from strangers. |
| 11 | 9: single songs and missing songs | Yes: it writes into an album's folder that holds files already. |
| 12 | 10: YouTube for single songs | Yes: a new kind of fetch, a search of YouTube. |
| 13 | 11: saving space in the library | Yes: it replaces files in a library. |
| 14 | 12: requests for music | Yes: it changes the portal API. |
| 15 | 13: listening outside the house, through the portal | Yes, twice: the design before any code, and the code (it streams a library to the internet). |
| 16 | 14: the Subsonic API, served by Axis | Yes, twice: the design before any code, and the code (a new API that phone apps sign in to). |

Lidarr can be retired after stage 5, and Soularr after stage 8. A household whose library is kept as MP3 from lossless sources waits for stage 7 as well.

- **Every stage: where to get it.** Wherever Axis asks for a key, an account, an address or an approval of an outside service, the page names where a person gets it and links straight to that page, or writes out the steps when the service has no stable address for it. In this change: the MusicBrainz page on its rules for applications and the contact string (stage 1a), Navidrome's page on its API keys and users (stage 3), slskd's page on its API keys (stage 8), and YouTube's terms (stage 10).
- **Stage 1a: the module, MusicBrainz and adding albums.** A Music module, off by default. Artists, release groups, releases, media, tracks and recordings from MusicBrainz, asked at one request a second with a User-Agent that names Axis and a contact, and stored so that pages read the store. Covers from the Cover Art Archive, whose answers redirect to the Internet Archive's hosts, followed only to those hosts. An album is a release group; its releases are evidence, and one of them, the reference release, gives the track list that pages and the wanted list show. An administrator finds an artist, reviews the artist's albums by type, and adds the ones they tick, or adds one album; each album gets a format profile and a Music library folder. Pages: All, Artists, Wanted, History, an album's page, an artist's page and Add. Nothing is searched yet.
- **Stage 1b: music names, format profiles, the search and the grab.** A reader of music release names in `src/release/` (scene MP3, scene FLAC and WEB FLAC, tracker forms, discographies), with a fuzz target. Format profiles of the module's own: formats in order, each accepted or not, a check of size for each minute against the claimed format, and a wait before a lower format is taken. The built-in profiles keep what is fetched in this stage. Axis searches the indexers in their audio categories (`t=music` with the artist and the album where an indexer offers it), ranks what the profile accepts, sends the best to a download client and follows it.
- **Stage 1c: checking, tagging and filing an album.** The import's fourth kind of run: many files to the tracks of one release. Axis probes each file, refuses one that does not decode or that claims lossless over a lossy stream, groups the files into one album, assigns them to the tracks of any official release of the group by the length, the title, the numbers and the identifiers, and takes the album when it is complete and close. A download that brings only part of the album, or that fits only nearly, is held with one question; a download of another album is refused with its reason. Axis tags each MP3 and FLAC file from MusicBrainz with its own writer in pure C, which writes a new file holding Axis's tags and every other byte of the download's, proven byte for byte before it is renamed into place (the owner's decisions of 2026-12-25 and 2026-12-26: no C++, no new library, and no ffmpeg rewrite); Ogg Vorbis, Opus and M4A files are filed as they came. It writes `cover.jpg`, and files the album by the naming choice the person picked. The tag writer's design is reviewed before any code.
- **Stage 2: the player.** An album's page plays its tracks, one after another, in the browser, through the file handler that plays a file already (`/library/file/:id/play`), with no script of Axis's own. For administrators by default.
- **Stage 3: telling Navidrome.** A Navidrome server joins Plex and Jellyfin as a media server that Axis tells about a change, with its address and the credential of a Navidrome administrator (an API key, or a user name and a password) kept as a secret setting, and a link to where it is got. After Axis files, tags, renames, converts or removes music, it asks Navidrome to rescan the folder that changed.
- **Stage 4: the music already there, and the import folder.** Axis recognizes the albums in a Music folder by their tags, their MusicBrainz identifiers and their folder names, and adds the artists, albums and songs it is sure of as entries, with "Get the missing songs" off. It writes nothing to the files. An unsure album is held, with one question each. A **Missing songs** page lists the albums that lack only a few songs, with the switch on each. An album already there is not downloaded again; two copies of one album are listed on Duplicates. **The import folder** of Books gains music: files or folders put there are checked, recognized, and moved into a Music folder that Axis keeps, by the naming choice; their tags are not changed unless the folder's own switch says so.
- **Stage 5: following an artist.** A person follows an artist with all albums from a list they review, or only new ones, by album type. Axis adds an album of the chosen types when MusicBrainz lists it, and gets it.
- **Stage 6: Fix tags, and names and folders.** Off until an administrator switches it on. An album's page shows where its files' tags differ from MusicBrainz, and Fix tags shows a preview of each change, file by file, before anything is written. A plan of renames and moves brings a library to the naming choice, reviewed before it runs. Nothing is renamed otherwise.
- **Stage 7: converting at import.** The part of audio conversion that a profile keeping a lossless format as MP3 V0 needs, and the profile's rule "Convert M4A to MP3" (the owner's decision of 2026-12-26): an album converted as a unit right after its import's check, on this server's own worker or on a conversion worker and never in the daemon's process, with the source's tags and cover carried over by ffmpeg and compared, and Axis's own fields written by Axis's tag writer as each song is placed (the owner's answer of 2026-12-27 to question 24 of `design.md`). The converted files are filed; an album whose conversion fails in any song is filed as it came. Nothing lossy is converted to lossy except by that rule, which is off unless a person turns it on. Opus and FLAC at 16 bits are deferred.
- **Stage 8: Soulseek through slskd.** slskd 0.26.0 or later as a download client (an address, a key kept as a secret setting and sent in a header only, the downloads folder through a path map that Axis checks through slskd) and Soulseek as a source of the module's own, searched through slskd after the indexers when they have no release of a preferred format, every request to the network made by one job, one search at a time, the schedule's at the network's own wishlist pace, within a budget that a person can lower and not raise, and stopped when slskd's login stays lost for more than an hour, whatever the cause, or when peers ban it, until a person has reviewed what happened and switches it on again. Axis touches only its own batches at slskd. A release is one person's folder, its format judged by its size, checked before it is fetched, and its files are imported as any download's. A person's searches and the schedule's each have a switch, off until a person turns it on, and the first time a person confirms the Soulseek account by its name. Its design is written in full (`design.md` section 15).
- **Stage 9: single songs and missing songs.** A person wants one song, or an album's missing songs, and Axis finds each as a single, as a track on Soulseek, or on an indexer, and files it in its album's folder.
- **Stage 10: YouTube for single songs.** A song that no other source has, fetched from YouTube Music, kept as served and labelled so. Off by default.
- **Stage 11: saving space in the library.** The albums already in a library converted through conversion runs, as a unit, on the machinery of stage 7.
- **Stage 12: requests for music.** A person asks for an album in Axis's pages and in the request portal, under a quota, and an administrator approves it.
- **Stage 13: listening outside the house.** A music section in the request portal, for the people an administrator allows, that plays albums streamed from the daemon through the portal.
- **Stage 14: the Subsonic API served by Axis.** Phone apps that speak the Subsonic API, with the OpenSubsonic extensions, connect to Axis on a listener of its own, off by default, for the home network and a VPN; the daemon serves it, and it is never meant to face the internet: the app key is the protection, and refusing addresses outside the home network is a second layer. A person makes an app key for each app on their account page, shown once and stored as a hash; the account's own password never works there. Apps browse and search the albums the Music module holds, play and download the original files with byte ranges, see covers, and keep their stars, ratings and plays for each account. No transcoding, no token sign-in and no playlists in the first slices; each is a later slice if the owner says yes. Everyone who may listen sees the one Music library. Its design was written on 2026-12-26 and brought up to main on 2026-12-28 (`design.md` section 21), and is reviewed before any code, its sign-in by a security review of its own.

What stays out:

- Playlists, playlist sync, radio and "similar artists".
- Lidarr's settings and database: nothing is read from them. Lidarr's folders are read as any folder.
- Monitoring flags on an artist, an album or a release, and "monitor new items". An album is wanted while its "Get the missing songs" is on and it lacks songs; an artist's new albums come only through a follow that a person chose.
- Upgrades: Axis never replaces an album's files with a better release by itself. A person can replace them from a manual search.
- Lidarr's own metadata server: Axis asks MusicBrainz directly.
- AcoustID fingerprints (question 9 of `design.md`).
- A file of several tracks with a cue sheet: refused with a message, never split.
- Converting from lossy to lossy by default.
- Running or configuring slskd, its shares or its VPN.
- Audiobooks, which are a module of their own.

## Capabilities

### New Capabilities

- `music`: the Music module: an album as a release group with its releases as evidence; artists; adding an album or an artist's albums from a reviewed list; an album's state and why; "Get the missing songs"; format profiles; matching a release name to an album; the import of an album as many files, its hold and its question; tagging at import; names and folders by the naming choice; the player; and, in later stages, the music already on disk, the import folder for music, following an artist, Fix tags, converting at import, Soulseek, single songs, YouTube, requests, listening through the portal and the Subsonic API.

### Modified Capabilities

- `metadata`: MusicBrainz as the provider of music, its rate and its User-Agent, and the Cover Art Archive with its redirects.
- `indexers`: a music search (`t=music` with `artist` and `album` where an indexer offers it, else a text search) in each source's audio categories; music results kept for music and left out of every other search.
- `release-parsing`: a reader of music release names.
- `media-probe`: the values of a music file's tags kept, not only whether they are present.
- `helper-sandbox`: the tag writer, which runs no helper program: Axis's own reader and writer in the daemon, on two descriptors, bounded and fuzzed.
- `web-shell`: Music as a media type under Media, and its rows of actions as buttons.
- `client-compatibility`: Navidrome as a third kind of media server, told which music folder changed (stage 3).
- Later stages modify `library-identification` (stage 4), `import` (the import folder for music, stage 4), `conversion-execution` and `conversion-runs` (stages 7 and 11), `downloaders` (slskd, stage 8), `youtube` (a search, stage 10), `requests` and `portal` (stages 12 and 13). Their deltas are written in the revision that details each stage. Stage 14's requirements are in the `music` delta (2026-12-26); its changes to shared code (`design.md` section 21.14) change no requirement of `file-preview`, `web-auth` or the API.

## Impact

- **Database.** One migration for each stage that needs one, each only adding tables, columns and wider check constraints, safe on a live database (outline in `design.md`, "Migrations").
- **Daemon.** A new module, `src/modules/music/`, registered in `src/axisd/main.c` after Books, with its acquire, import and identification owners. New code in `src/meta/` (the kind `album`, its tables and the MusicBrainz provider), `src/release/` (the music name reader), `src/indexer/` (the music search and categories), `src/import/` (a run of many files to many tracks, and the assignment), `src/probe/` (tag values), `src/compat/` (Navidrome, stage 3), `src/download/` (slskd, stage 8) and `src/youtube/` (an audio search, stage 10).
- **No new library in the image.** Stage 1c writes tags with Axis's own writer of MP3 and FLAC files, in pure C inside `axisd` (the owner's decision of 2026-12-26, which replaced ffmpeg's rewrite of 2026-12-25, which had replaced a helper linking TagLib; `design.md`, section 8 and question 7).
- **Shared code made less video-shaped.** The places that still name the movies', the series' and the books' tables (history retention, plugin triggers, the facts of notices) get a registry of each module's tables in stage 1c, as the Books design foresaw for music. Each such change keeps the other modules' behaviour and their tests.
- **Settings.** `music.*`: the contact for MusicBrainz, the naming choice, the pace of searches, the refresh of follows and its share of the budget, the order of sources, the switch for Fix tags, and per stage what `design.md` lists.
- **Outbound traffic.** MusicBrainz and the Cover Art Archive through `src/core/axis-http.c` under the metadata traffic kind, with the Internet Archive's hosts as the only redirect hosts of images. slskd is a download client, and Navidrome a media server, under their existing kinds. A YouTube search is YouTube's traffic. Nothing new listens on a port until stage 14, whose listener for phone apps is off by default and answers the home network and a VPN only.
- **Review.** Stages 1a, 1c, 3, 4, 6, 7, 8, 9, 10, 11, 12, 13 and 14 are reviewed by someone who did not write them before they are merged. The designs of the tag writer (1c), of stages 6, 7, 13 and 14 are also reviewed before their code.
- **Decisions for the owner.** Thirty-nine questions, each with the default the design takes, end `design.md`. They start from the survey's twelve; the owner's decisions of 2026-12-24 settled three of those and narrowed two.
- **User guide.** A page for each stage, as the stage lands, and the shared pages that list modules updated by each stage.
- **Known limits.** Each stage adds its limits to `openspec/project.md`, in a part "Music". The ones known before any code is written are in `design.md`.
