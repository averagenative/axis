# What the real MusicBrainz answered, in shape

Task 1.6 of `add-music-module` ran three scripted sessions against the real
MusicBrainz web service, in the foreground, with the User-Agent
`Axis/1.1.0 ( https://github.com/averagenative/axis )` and nothing else of
the machine they ran on. Every answer is kept here in shape only, every
value replaced by a made-up one. What each assumption came to is in
`src/meta/axis-meta-musicbrainz-assumed.h`.

## The first session, 2026-12-24

At no more than one request a second, it asked for one well-known public
artist by name, the first call of the design
(`/ws/2/artist?query=artist:"<name>"&limit=10&fmt=json`). MusicBrainz
answered that first request with 503, and the session stopped there, as its
brief said: no request was tried again, and the Cover Art Archive was not
asked.

## The second session, 2026-12-25

At no more than one request every 2 seconds, with at most 40 requests to
musicbrainz.org and 6 to coverartarchive.org, a 503 or a 429 tried at most
twice more after the wait that its `Retry-After` asked for, and the session
stopped when a request failed three times. It made 5 requests, all to
musicbrainz.org, and none to coverartarchive.org:

| Request | Answers |
|---|---|
| The search of one well-known artist by name (call 1) | 503, then 200 when tried again. |
| The look-up of that artist by its id (call 2) | 503 three times, 4 seconds apart. The session stopped. |

| File | Holds |
|---|---|
| `artist-search-503.json` | The body of a 503: one member, `error`, a sentence. Both sessions' 503s had this shape. The sentence here is made up. |
| `artist-search.json` | The body of the 200 to the search of artists, with three artists. |

The headers of a 503, by name, with made-up or generic values:

| Header | What it held |
|---|---|
| `Retry-After` | A whole number of seconds (1, each time). |
| `Content-Type` | `application/json` |
| `X-RateLimit-Zone` | A word that names the limit that refused it: `global` (the whole service), or `search` (the search servers). |
| `X-RateLimit-Who` | `global` with the zone `global`; `search-shed` with the zone `search`, the search servers shedding load. |
| `X-MB-Rate-Limiter` | The name of the limiter's program. |
| `X-MB-Gateway` | A name of MusicBrainz's own gateway host, left out here. |
| `Server`, `Date`, `Access-Control-Allow-Origin` | What any web server sends. |

The headers of the 200 named the limit in three more: `X-RateLimit-Limit`
and `X-RateLimit-Remaining`, each a whole number, and `X-RateLimit-Reset`, a
Unix time. Axis reads none of them.

What the answers settle:

- **A 503 of MusicBrainz carries `Retry-After`** (assumption A1), and it
  comes from a limit of the whole service or of its search servers, not
  only of one address: in the second session every 503 came from the
  service's own load, at one request every 2 seconds or slower.
- **A search of artists** has the members `created` (a time as text),
  `count`, `offset` and `artists`. Each artist has `id`, `name`,
  `sort-name`, `type` (`Person`, `Group`), `type-id` and `score`, a whole
  number from 0 to 100, not text; `country` (two letters) only when it is
  known, and `disambiguation` only when there is one, never as an empty
  text. An artist also carries members that Axis does not read: `area`,
  `begin-area`, `life-span`, `isnis`, `gender`, `gender-id`, `tags` and
  `aliases`, a list of names each with `name`, `sort-name`, `type` (such as
  `Search hint`, or null), `locale`, `primary`, `begin-date` and `end-date`.
  A search's answer gives an artist's aliases without being asked for them.
  Axis's reader read every artist of the real answer and left none out;
  `/meta/musicbrainz/parse/recorded-artists` reads this file the same way.

## The third session, 2026-12-25

At no more than one request every 3 seconds, with the same limits and the
same rule for a 503 or a 429, and a wait of 10 minutes once before it gave
up, it ran to its end with no 503 and no 429. It made 13 requests to
musicbrainz.org (11 calls of the web service and two pages of its
documentation), 4 to coverartarchive.org, and 4 to archive.org's hosts,
following the redirects of two covers one at a time. It asked for one
well-known artist of about 600 release groups, one of its albums of about 40
releases, and a release group of two artists.

| Request | Answers |
|---|---|
| The search of the artist by name (call 1) | 200 |
| The look-up of the artist (call 2), without and with `inc=aliases` (A42) | 200, 200 |
| The browse of its release groups with no type and `inc=artist-credits` (call 3), offsets 0 and 100 | 200, 200 |
| The browse of one album's releases with `inc=recordings+media+artist-credits+labels` (call 4), offsets 0 and 31 | 200 (31 of 39 releases at `limit=100`), 200 (the other 8) |
| The look-up of one release with its group and ISRCs (call 4) | 200 |
| The search of a release group by album and artist (call 5) | 200 |
| The browse of the release groups of an artist of that group's credit, `type=album` (A4) | 200 |
| The search of a recording by title and artist (call 6) | 200 |
| The pages of MusicBrainz's data licence (A6) and of the Cover Art Archive's API (A8) | 200, 200 |
| The JSON listings of a release group's and a release's covers | 307 to an `index.json` at archive.org, not followed |
| A release group's `front-500` and a release's `front-1200` (A7) | 307 to archive.org, 302 to a storage host under `.archive.org`, 200 `image/jpeg` |

| File | Holds |
|---|---|
| `artist.json` | The look-up of an artist with `inc=aliases`: a group with an empty `disambiguation`, its areas, `life-span` and two aliases. |
| `groups-browse.json` | A page of a browse of release groups: an album, a remix single credited to two artists with the browsed one second, a group with a null `primary-type` and an empty `first-release-date`, and a live compilation. |
| `releases-browse.json` | A page of a browse of releases that lists fewer than its `release-count`: a CD release and a vinyl release, with media, tracks, recordings, labels, events and `cover-art-archive`. |
| `release.json` | The look-up of one release with its `release-group` and each recording's `isrcs`. |

What the answers settle, each in `src/meta/axis-meta-musicbrainz-assumed.h`:

- **A browse with no type gives every type** (A2): Album, Single, EP,
  Broadcast, Other, and groups with no primary type at all (null), with the
  secondary types Compilation, Live, Remix, Soundtrack, Demo and Interview.
- **The counts and offsets** are `release-group-count` and
  `release-group-offset`, `release-count` and `release-offset` (A3), each a
  whole number. A page of releases with recordings holds fewer releases
  than asked for (31 at `limit=100`, 483 tracks), so the next offset is the
  number of releases the page gave.
- **A group is listed under every artist of its credit** (A4): the browse
  of an artist listed groups that credit it second. A duo kept by
  MusicBrainz as an artist of its own is one credit, not two.
- **The core data is CC0** (A6), by MusicBrainz's page of the data's
  licence.
- **Two redirects reach a cover** (A7): a 307 from coverartarchive.org to
  archive.org, a 302 to a storage host under `.archive.org`, all over HTTPS.
- **A group's front is one of its releases' fronts** (A8), chosen by the
  community. The Cover Art Archive's page still says both that it has no
  rate limit and that a rate exceeded is 503, and its answers carried no
  rate-limit header.
- **An artist's look-up takes `inc=aliases`** (A42). Its aliases name
  their dates `begin`, `end` and `ended`, where a search's name them
  `begin-date` and `end-date`.
- **Empty texts:** in a look-up and a browse, `disambiguation` is always
  there, as the empty text when there is none, and so is a medium's
  `title`; a release's `barcode` is the empty text or null. A search leaves
  an empty `disambiguation` out. Axis reads an empty text as none.
- **A track's title and length are its own**, and may differ from its
  recording's (a track of an edit, a length measured from another source).
  A record's track numbers are printed as `A1`, `B1`; the position is a
  number.

A merged id (A5) was not tried: the session knew none to ask for.
