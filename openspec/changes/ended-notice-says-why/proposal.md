# An ended notice says why it ended

## Why

A notice told outside Axis ends with a line such as "No longer needs attention: The worker attic-gpu has not been heard from for 13 minutes. https://axis.example.com/workers". The line repeats what the notice said, and a person who reads it on a phone has to open Axis to learn what happened: whether the worker came back, was removed, or Axis stopped counting it for some other reason. The owner asked that the message say why the notice no longer needs attention.

## What changes

- `attention.ended` gets a field `reason`: one plain sentence that says what is true now, such as "The disk Attic is online again.", "The download client was deleted." or "The worker attic-gpu is heard from again.".
- Axis works out the reason at telling time, on the reading's thread, just before `attention_tell()`. It reads the rows that are about to end, and for each one uses the kind of the notice and what it can read cheaply at that moment:
  - Whether the subject is still in Axis, its name and its state, by one small query by id (a disk, a download client, an indexer, a media server's connection, a conversion run, a migration's connection) or by name (the worker that a notice names).
  - Whether the module of the notice's source is switched off.
  - Whether the kind's notices went from one each to one for many, or back (more than five indexers failing, and so on).
- Every kind of notice has a sentence of its own, kept in one catalogue (`src/web/axis-web-attention-reason.c`) with the source each kind comes from. A kind that is not in the catalogue ends with "This no longer applies.". A test fails when a source in `src/` gives a kind that the catalogue lacks.
- A reason never claims more than Axis read. When Axis cannot tell which of several causes ended a notice, the sentence says what is true for all of them, such as "Axis no longer counts the disk Attic as offline for 10 minutes or more.".
- The Webhook notifier's line for an ended notice is "Resolved: <reason> Was: <what the notice said>", then the link, on ntfy, Gotify, Discord and Matrix. With an empty reason the line is as before. A JSON destination and a script get the field as it is (`AXIS_REASON`).
- The Test button's made-up `attention.ended` has a made-up reason.

## What does not change

- When a notice is told raised or ended: the five quiet minutes, the hour after a start, what a reading that is not whole and a notice not known yet do.
- What is stored. `attention_told` gets no column. The migration `20261210224900_attention_end_reason.sql` replaces `attention_tell()` with one that takes the reasons as an eighth argument and puts each in its `attention.ended`; the function is otherwise the same.
- The bell, the Needs attention page and the dashboard's card.
- `attention.raised`.

## Impact

- Code: `src/web/axis-web-attention-reason.c` and `.h` (new: the catalogue of kinds, the probes, the sentences), `src/web/axis-web-attention.c` (`tell_reasons()`, `probe_end()`, the sources switched off and the kinds' forms in `Tell`, a check that a kind comes from the source the catalogue names), `src/plugin/axis-plugin-catalogue.c`, `src/plugin/axis-plugin-deliver.c`, `plugins/webhook.c`.
- Database: `data/migrations/20261210224900_attention_end_reason.sql` (the function only).
- Tests: `tests/test-web-attention-reason.c` (new), `tests/test-web-attention.c`, `tests/test-plugin-events.c`, `tests/test-plugin-builtins.c`.
- Docs: `docs/PLUGIN-EVENTS.md`, `docs/26-get-notices-outside-axis.md`.
- Specs: attention, plugins.
