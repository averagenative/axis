# Tasks: stop monitoring many at once, from Wanted

One slice. Tests use the real shell on a loopback port, a real database and made-up titles only (Lantern Bay, Copper Kettle Lane, Harbour Lights, Gullwing Ferry, Pebble Harbour, Kettle Point, The Morning Tide Report, Harbour Watch).

## 1. What a film's state says

- [x] 1.1 A film that is not monitored is Wanted, not Needs attention, for a reason about finding it, in `axis_movie_derive_attention()` and in `STATE_SQL` alike; what is in flight still needs attention.
- [x] 1.2 `axis_movies_set_monitored()`: the edit's own transaction with the film's profile, destination and availability as they are.

## 2. The pages and the posts

- [x] 2.1 `src/web/axis-web-unmonitor.{c,h}`: the tick box, what a post names (bounded, each once), the counts in the address and the notice, the two buttons.
- [x] 2.2 Movies, Wanted: the reasons' row, the form for an administrator, `POST /films/wanted/unmonitor`.
- [x] 2.3 TV, Wanted: the reasons' row, the series filter (a line naming the series, no list of every series: `/web/tv-scale/pages` keeps a page of a hundred under its budget), the form for an administrator on Needs attention and Waiting for Grab this one, `POST /series/wanted/unmonitor`; the link from a series' page.

## 3. Tests

- [x] 3.1 `/web-attention/person/wanted-unmonitor-movies`: the ticks, a viewer, the refusals (a viewer's post, no token, none, 501 ids, the second button without a reason), the ticked (stopped, in flight, gone), the second button (stopped, no longer needed, another reason), the history line and the count.
- [x] 3.2 `/web-attention/person/wanted-unmonitor-series`: the ticks, the reason and series filters, a viewer, the ticked and the second button for one series, the history and the count.

## 4. Documentation

- [x] 4.1 `docs/04-find-and-download-a-movie.md` and `docs/07-add-a-series.md`: the steps, what the notice says, What can go wrong, Verified.
