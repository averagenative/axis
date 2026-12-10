# Tasks

## 1. The groups

- [x] 1.1 `axis_web_notify_event_groups()` (`src/web/axis-web-notify.c`): the events, in the order the page lists them, in the named groups by their prefixes, each event once and in its first group, then Other with every event of no group; a group with no event left out.
- [x] 1.2 `events_field()` and `group_field()`: a fieldset for each group, its legend with "N of M chosen", the box `group:<key>` ("Every event in <group>", described by the help line, ticked when every event is chosen), the hidden `group-was:<key>`, the two lines of what saving will do (hidden), and each event's own box as before.
- [x] 1.3 `read_events()`: a group's box changed from how it was drawn chooses all of the group's events or none; otherwise the events' own boxes; the value written in the catalogue's order, as before.
- [x] 1.4 The style sheet (`data/web/axis.css`): each group a box, its events side by side where there is room, the line of a changed box shown by `:has()` and `:default`.

## 2. Tests

- [x] 2.1 `/web-notify/event-groups`: the groups and their order on made-up events, the order within a group, an event of no prefix known (and "grabbed", which is not of `grab.`) in Other; Axis's own events each in one named group, none in Other.
- [x] 2.2 `/web-notify/event-groups/form`: the fieldsets in their order, no Other, the counts, each event in its group with its label, the group's box with its label, description and state, how it was drawn, the hidden lines, and the counts on a new destination's form.
- [x] 2.3 `/web-notify/event-groups/whole`: a group ticked and cleared as a whole, the other events kept; one event cleared from a whole group; a group's box changed wins over an event's own; a whole group on a new destination; a form without its events changes none. Seen to fail with the rule switched off.
- [x] 2.4 `/web-notify/event-groups/same-value`: the events' own boxes alone store the same value as before the groups; the form saved as drawn keeps what is stored.

## 3. Documents

- [x] 3.1 The guide (`docs/26-get-notices-outside-axis.md`): "Choose events by group", and what was verified.
- [x] 3.2 The demo shows the Notices page and a destination's form (`tests/tools/axis-demo.c`).
