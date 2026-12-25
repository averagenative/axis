# What the real MusicBrainz answered, in shape

Task 1.6 of `add-music-module` ran two scripted sessions against the real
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
