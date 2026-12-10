# The events of a destination in groups

## Why

On the Notices page, a destination's form (Add and Change, and the Matrix steps that add one) lists all 68 events of the catalogue under **Events**, one box each, in one alphabetical list. The owner, using the page, asked for the events to be put into groups that can be chosen as a whole, or one by one still: today the list is long and hard to read.

## What changes

- **Groups, in the order a person thinks of what Axis does.** Needs attention (`attention.*`), Downloads (`grab.*`, `download.*`, `client.*`), Imports (`import.*`), Library and files (`title.*`, `library.*`, `file.*`), Conversions (`conversion.*`, `worker.*`), Indexers (`indexer.*`), Disks (`disk.*`), Requests (`request.*`), YouTube (`youtube.*`), and Axis itself (`system.*`, `settings.*`, `job.*`). An event that is in no group, such as one the catalogue gains later, is listed in a last group, Other, and never left out. A group with no event is not shown. Within a group, the events follow the order of its prefixes, and Needs attention keeps `attention.raised` before `attention.ended`.
- **Each group is a fieldset**, its legend the group's name and how many of its events are chosen ("2 of 13 chosen"), as drawn. Each event keeps its own box, label and field (`events:<name>`).
- **A box for the whole group**, first in the group, labelled "Every event in <group>" and described by a help line. It is ticked when every event of the group is chosen. The form also carries how it was drawn (`group-was:<key>`). On save, a group's box that the person ticked chooses all of the group's events, and one the person cleared chooses none, whatever the events' own boxes say; a group's box left as it was drawn leaves the choice to the events' own boxes. A line under a changed box says what saving will do, shown by the style sheet (`:has()` and `:default`), without script.
- **The guide** (page 26) says how to choose events by group.

## Why this mechanism

The project serves no script of its own (`openspec/project.md`, "Frontend"; the content security policy allows no inline script), so the whole-group control works without script. A button that draws the form again with a group ticked would lose an address and a token that were typed, since a secret is never sent back to the browser, and the Enter key in a field would press the first button of the form. A box read on save keeps one Save, keeps what was typed, and works in any browser. Recording how the box was drawn lets a person tick or clear a whole group, and still clear one event of a group that was whole.

## What does not change

- What is stored: the Webhook notifier's `events` setting of each destination, its events a line each in the catalogue's order. A form that posts only the events' own boxes, as before, stores the same value as before. The plugin's own page is unchanged. There is no migration.
- The summary of a destination's events in the table of the Notices page ("5 events" and their names).

## Impact

- Code: `src/web/axis-web-notify.c` (`axis_web_notify_event_groups()`, `group_field()`, `events_field()`, `read_events()`), `src/web/axis-web-notify.h`, `data/web/axis.css`.
- Demo: `tests/tools/axis-demo.c` switches the Webhook notifier on once and off again with one made-up destination, and lists the Notices page and that destination's form.
- Tests: `tests/test-web-notify.c`.
- Docs: `docs/26-get-notices-outside-axis.md`.
- Specs: attention.
