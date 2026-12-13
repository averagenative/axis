# The Needs attention counts follow a person's own change at once

## Why

The lines "N movies need attention" and "N series need attention" on the page Needs attention are counted only after a search or an import ended, never sooner than 5 minutes after the count before, and every 10 minutes otherwise. The owner stopped monitoring five titles: the Wanted list followed at once, and the notice kept the old number for up to ten minutes. A person who has just put something right looks for its effect.

## What changes

- **One function marks a person's change.** `axis_web_attention_titles_changed(web, module)` says that a person changed what can change a module's count ("movies", "tv", or every module's), once the change is committed. The board keeps the modules named until its next reading, as it keeps the jobs that ended, and is read again soon. A post handler calls it from its answer, once the action worked: the movies' and the series' actions (`act_done()`, every action but a search, whose end is told by its job), Grab this one and Grab it by force, Block this release, Block and search again, an import's action and Import all anyway. A post that is refused calls nothing.
- **The floor stays for the jobs.** `axis_attention_titles_due()` counts at once after a person's change, whatever the 5 minutes, but two counts that a person's changes began are at least 10 seconds apart (`AXIS_ATTENTION_TITLES_ASKED_GAP_S`, the board's own gap between readings), so a burst of clicks is one count. A change within the gap is remembered and counted at the first reading after it. A search's or an import's end waits for the floor, as before.
- **The series' count begins again.** The series are counted fifty at a time over as many readings as they need. A person's change while that count is under way begins it again from the first series (what it went through may be out of date) instead of finishing it with the old figures and counting again after it. Two counts never run side by side.

## What does not change

- The readings themselves: at most once in 10 seconds, every minute, bounded by their deadline.
- What is counted, and the words of the lines.
- A change not made through those forms (a quality profile's own settings, a library folder removed) waits as a job's end does.

## Impact

- Capability: `attention` (the requirement "The count costs a page view nothing" is modified).
- Code: `src/web/axis-web-attention.{c,h}` (the function, the reading's set, `axis_attention_titles_due()` and `axis_attention_titles_taken()`), `src/modules/movies/axis-movies-web.c`, `src/modules/tv/axis-tv-web.c` (the sources and the calls), `src/web/axis-web-manual.{c,h}`, `src/web/axis-web-block.{c,h}` (the module's id in their info, and the calls), `src/web/axis-web-imports-pages.c`.
- Tests: `tests/test-web-attention.c`, `/web-attention/person/titles-at-once` and `/web-attention/person/series-count-begins-again` (seen to fail without the count begun again).
- Documentation: `docs/19-see-what-needs-your-attention.md`, `openspec/project.md` (Known limits, Needs attention).
- No migration.
- Not run: a real server and a browser.
