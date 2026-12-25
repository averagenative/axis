# MusicBrainz fixtures

These files are written by hand, with made-up artists, albums, releases,
songs, labels, barcodes and ids. Nothing in them came from MusicBrainz.

Their shape is that of MusicBrainz's web service (`/ws/2/`, `fmt=json`) as
its documentation describes it, for the calls of the Music module's design
(`openspec/changes/add-music-module/design.md`, section 2). The session
against the real service in stage 1a was stopped at its first request,
which MusicBrainz answered with 503, so no answer of the calls themselves
was read: each shape here is still the documented one, and
`src/meta/axis-meta-musicbrainz-assumed.h` says what is assumed.

| File | Holds |
|---|---|
| `artist-search.json` | A search of artists: two artists named Bo Sample, each with its disambiguation, and an entry whose id is not a UUID. |
| `artist-a1.json` | The first Bo Sample, as the look-up of the artist answers. |
| `groups-a1-0.json`, `groups-a1-3.json`, `groups-a1-6.json` | The three pages of a browse of that artist's release groups, at offsets 0, 3 and 6 of seven: albums, an EP, a live album, a compilation, a single, and an album credited to Bo Sample and The Placeholders together. |
| `group-b1.json` | One release group, Copperfen Nights, with its artist credit. |
| `group-b2.json` | Another, Tidewater Almanac, first out in a year only. |
| `group-b9.json` | Copperfen Nights entered a second time: the tests have MusicBrainz merge it into the first. |
| `group-search.json` | A search of release groups: Copperfen Nights and a remix album of that title by the other Bo Sample. |
| `releases-b1-0.json` | The releases of Copperfen Nights: the standard edition of 12 tracks, a deluxe edition of 15 tracks on the same day, and an earlier release with a DVD among its media. |
| `releases-b2-0.json` | The releases of Tidewater Almanac: an official one on Digital Media, a promotion, and between them an entry whose id is not a UUID. |
| `release-c1.json` | The standard edition of Copperfen Nights as the look-up of one release answers, with its release group and its recordings' ISRCs. |
| `recording-search.json` | A search of recordings: one song. |

The ids are made-up UUIDs of a pattern: `a1000000-0000-4000-8000-` and a
number for artists, `b1` for release groups, `c1` for releases, `d1` to
`d6` for the tracks of each release, `e1` for recordings, and `f1` to `f7`
for the ids of types, areas and labels. The ISRCs start with `XX`, which
is no country's code.

`recorded/` holds the shape of what the real service answered in the
session, every value replaced by a made-up one (`recorded/README.md`).
