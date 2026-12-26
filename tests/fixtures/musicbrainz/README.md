# MusicBrainz fixtures

These files are written by hand, with made-up artists, albums, releases,
songs, labels, barcodes and ids. Nothing in them came from MusicBrainz.

Their shape is that of MusicBrainz's web service (`/ws/2/`, `fmt=json`) as
its documentation describes it, for the calls of the Music module's design
(`openspec/changes/add-music-module/design.md`, section 2). The third
session against the real service, on 2026-12-25, read an answer of each
call, and their shapes are the ones these files have;
`src/meta/axis-meta-musicbrainz-assumed.h` says what each assumption came
to.

| File | Holds |
|---|---|
| `artist-search.json` | A search of artists: two artists named Bo Sample, each with its disambiguation, and an entry whose id is not a UUID. |
| `artist-a1.json` | The first Bo Sample, as the look-up of the artist answers. |
| `groups-a1-0.json`, `groups-a1-3.json`, `groups-a1-6.json` | The three pages of a browse of that artist's release groups, at offsets 0, 3 and 6 of seven: albums, an EP, a live album, a compilation, a single, and an album credited to Bo Sample and The Placeholders together. |
| `group-b1.json` | One release group, Copperfen Nights, with its artist credit. |
| `group-b2.json` | Another, Tidewater Almanac, first out in a year only. |
| `group-b9.json` | Copperfen Nights entered a second time: the tests have MusicBrainz merge it into the first. |
| `group-search.json` | A search of release groups: Copperfen Nights and a remix album of that title by the other Bo Sample. |
| `group-search-two.json` | The same search when the tests ask for two groups (stage 4): Copperfen Nights, and an album of the same title by the other Bo Sample (`b1...0010`). |
| `group-search-single.json` | The same search when the tests ask for the single (stage 4): Copperfen Nights, and the single of its title track by the same Bo Sample (`b1...0011`). |
| `group-search-various.json` | The same search when the tests ask for a compilation (stage 4): Harbour Songs, credited to Various Artists (`b1...0012`). |
| `releases-b1-0.json` | The releases of Copperfen Nights: the standard edition of 12 tracks, a deluxe edition of 15 tracks on the same day, and an earlier release with a DVD among its media. |
| `releases-b10-0.json` | The releases of that second Copperfen Nights: those of `releases-b1-0.json` with their own ids (`c2`, `d7` to `d9`, `e2`) and credited to the other Bo Sample, so that a folder's files fit both albums alike. |
| `releases-b11-0.json` | The release of that single: one track, Copperfen Nights, of the album's recording. |
| `releases-b12-0.json` | The release of Harbour Songs: four tracks, each by one of three made-up artists. |
| `releases-b2-0.json` | The releases of Tidewater Almanac: an official one on Digital Media, a promotion, and between them an entry whose id is not a UUID. |
| `release-c1.json` | The standard edition of Copperfen Nights as the look-up of one release answers, with its release group and its recordings' ISRCs. |
| `recording-search.json` | A search of recordings: one song. |

The ids are made-up UUIDs of a pattern: `a1000000-0000-4000-8000-` and a
number for artists, `b1` for release groups, `c1` and `c2` for releases, `d1` to
`d9` for the tracks of each release, `e1` and `e2` for recordings, and `f1` to `f7`
for the ids of types, areas and labels. The ISRCs start with `XX`, which
is no country's code. The one id that is not made up is that of Various
Artists, the special artist MusicBrainz credits compilations to, which
Axis knows by it (`AXIS_META_MUSIC_VARIOUS_ARTISTS` in
`src/meta/axis-meta-music.h`).

`recorded/` holds the shape of what the real service answered in the
session, every value replaced by a made-up one (`recorded/README.md`).
