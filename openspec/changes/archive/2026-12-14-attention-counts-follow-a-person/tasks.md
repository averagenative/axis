# Tasks: the Needs attention counts follow a person's own change at once

One slice. Tests use the real shell on a loopback port, a real database and made-up titles only (Lantern Bay, Copper Kettle Lane, Gullwing Ferry, The Morning Tide Report, Harbour Lights, Generated Series).

## 1. The board

- [x] 1.1 `src/web/axis-web-attention.{c,h}`: `axis_web_attention_titles_changed()`, the reading's set `titles_changed`, `AXIS_ATTENTION_TITLES_ASKED_GAP_S`, `axis_attention_titles_due()` with the module's id and `axis_attention_titles_taken()`.
- [x] 1.2 The movies' source takes the count when it is made; the series' source begins its count again at a person's change.

## 2. The calls

- [x] 2.1 The movies' and the series' `act_done()`, for every action that worked but a search.
- [x] 2.2 The manual search's Grab this one, Grab it by force and Block this release, and Block and search again, by the module's id in their info.
- [x] 2.3 An import's action and Import all anyway, for every module.

## 3. Tests

- [x] 3.1 `/web-attention/person/titles-at-once`: a removal counted within the floor, a second one within the gap remembered and counted after it, a search's end still waiting for the floor, and a refused post that asks for nothing.
- [x] 3.2 `/web-attention/person/series-count-begins-again`: 3,000 series over many readings, one removed while the count is under way, and the first count finished after it without that series (seen to fail with the count finished first).

## 4. Documentation

- [x] 4.1 `docs/19-see-what-needs-your-attention.md`: when the counts follow, two rows of "What can go wrong", and the **Verified** note.
- [x] 4.2 `openspec/project.md`: the known limit of the counts.
