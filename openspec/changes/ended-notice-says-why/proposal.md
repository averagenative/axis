# An ended notice says why it ended

## Why

A notice told outside Axis ends with a line such as "No longer needs attention: The worker attic-gpu has not been heard from for 13 minutes. https://axis.example.com/workers". The line repeats what the notice said, and a person who reads it on a phone has to open Axis to learn what happened: whether the worker came back, was removed, or Axis stopped counting it for some other reason. The owner asked that the message say why the notice no longer needs attention.

## What changes

- `attention.ended` gets a field `reason`: one plain sentence that says what is true now and names what the notice was about, so that it can be read without the notice's own sentence, such as "The disk Attic is online again, after 25 minutes offline.", "The indexer Gull was deleted." or "The worker attic-gpu is back, after 25 minutes of silence.". It is short, active and in the present tense, and each sentence is true for every cause it covers.
- The sentence names the thing by the name the probe reads now, or else by the name the notice named it by when it was told, which Axis keeps for this (a thing may be gone by the end). A kind whose notice counts things names what it counts and how many there were ("No import is blocked or partly done now, down from 3."). How long the problem lasted is folded in only where the notice itself said how long (a disk offline, a download client, an indexer or a media server not working, the outbound interface down, a worker silent), from the notice's `since` to the reading that found it gone, less a reading, rounded down: never longer than it was, and left out when `since` is not known or it was less than a minute. Nothing is read out of a notice's words.
- `attention.ended` gets a field `reason_stands_alone`: `true` when the reason names what the notice was about, `false` when it cannot (a thing whose name Axis can no longer tell, a kind that is not in the catalogue, an empty reason). Every kind in the catalogue declares which it is: one that always stands alone, or one that stands alone when the name of its thing is known.
- Axis works out the reason at telling time, on the reading's thread, just before `attention_tell()`. It reads the rows that are about to end, and for each one uses the kind of the notice and what it can read cheaply at that moment:
  - Whether the subject is still in Axis, its name and its state, by one small query by id (a disk, a download client, an indexer, a media server's connection, a conversion run, a migration's connection) or by name (the worker that a notice names).
  - Whether the module of the notice's source is switched off.
  - Whether the kind's notices went from one each to one for many, or back (more than five indexers failing, and so on).
- Every kind of notice has a sentence of its own, kept in one catalogue (`src/web/axis-web-attention-reason.c`) with the source each kind comes from. A kind that is not in the catalogue ends with "This no longer applies.". A test fails when a source in `src/` gives a kind that the catalogue lacks.
- A reason never claims more than Axis read. When Axis cannot tell which of several causes ended a notice, the sentence says what is true for all of them, such as "Axis no longer counts the disk Attic as offline for 10 minutes or more.".
- The Webhook notifier's line for an ended notice is "Resolved: <reason>" when the reason stands alone, and "Resolved: <reason> Earlier: <what the notice said>" when it does not, then the link, on ntfy, Gotify, Discord and Matrix. With an empty reason the line is as before. A JSON destination and a script get both fields as they are (`AXIS_REASON`, `AXIS_REASON_STANDS_ALONE`).
- The Test button's made-up `attention.ended` has a made-up reason that stands alone.

## What does not change

- When a notice is told raised or ended: the five quiet minutes, the hour after a start, what a reading that is not whole and a notice not known yet do.
- What is stored, but for the name. The migration `20261210224900_attention_end_reason.sql` replaces `attention_tell()` with one that takes the reasons as an eighth argument and puts each in its `attention.ended`. The migration `20261211171710_attention_end_stands_alone.sql` adds `attention_told.name` (the name the notice's sentence drew as a name, as last told; NULL for a notice that names none and for a row told before it), makes `attention_items()` read it, and replaces `attention_tell()` again: it keeps the name, and puts `reason_stands_alone` in each `attention.ended` from the reasons the board gives. `attention_tell()` keeps its arguments.
- The bell, the Needs attention page and the dashboard's card.
- `attention.raised`.

## Impact

- Code: `src/web/axis-web-attention-reason.c` and `.h` (new: the catalogue of kinds, the probes, the sentences), `src/web/axis-web-attention.c` (`tell_reasons()`, `probe_end()`, the sources switched off and the kinds' forms in `Tell`, a check that a kind comes from the source the catalogue names), `src/plugin/axis-plugin-catalogue.c`, `src/plugin/axis-plugin-deliver.c`, `plugins/webhook.c`.
- Database: `data/migrations/20261210224900_attention_end_reason.sql` (the function only), `data/migrations/20261211171710_attention_end_stands_alone.sql` (a nullable column, and the two functions).
- Tests: `tests/test-web-attention-reason.c` (new), `tests/test-web-attention.c`, `tests/test-plugin-events.c`, `tests/test-plugin-builtins.c`.
- Docs: `docs/PLUGIN-EVENTS.md`, `docs/26-get-notices-outside-axis.md`.
- Specs: attention, plugins.
