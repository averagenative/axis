# What the real MusicBrainz answered, in shape

Task 1.6 of `add-music-module` ran a scripted session against the real
MusicBrainz web service on 2026-12-24, in the foreground, at no more than
one request a second, with the User-Agent
`Axis/1.1.0 ( https://github.com/averagenative/axis )` and nothing else of
the machine it ran on. It asked for one well-known public artist by name,
the first call of the design (`/ws/2/artist?query=artist:"<name>"&limit=10&fmt=json`).

MusicBrainz answered that first request with 503, so the session stopped
there, as its brief said: no other call was made, and the Cover Art
Archive was not asked. The answer is kept here in shape only, every value
replaced by a made-up one.

| File | Holds |
|---|---|
| `artist-search-503.json` | The body of the 503: one member, `error`, a sentence. The sentence here is made up. |

The answer's headers, by name, with made-up or generic values:

| Header | What it held |
|---|---|
| `Retry-After` | A whole number of seconds (1). |
| `Content-Type` | `application/json` |
| `X-RateLimit-Zone` | A word that names the limit that refused it (here, the limit of the whole service). |
| `X-RateLimit-Who` | The same word. |
| `X-MB-Rate-Limiter` | The name of the limiter's program. |
| `X-MB-Gateway` | A name of MusicBrainz's own gateway host, left out here. |
| `Server`, `Date`, `Access-Control-Allow-Origin` | What any web server sends. |

What it settles: a 503 of MusicBrainz carries `Retry-After` (assumption
A1), and it comes from a limit of the whole service as well as of one
address. What each other assumption came to is in
`src/meta/axis-meta-musicbrainz-assumed.h`.
