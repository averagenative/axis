# Tasks

## 1. The reasons

- [x] 1.1 The catalogue of kinds (`src/web/axis-web-attention-reason.c`): each kind of notice that a source gives, the name of that source, the probe that reads its subject (if any), and its sentence or the function that chooses one. The fallback "This no longer applies." for a kind that is not in it, and the sentence for a source switched off with its module.
- [x] 1.2 The probes: a disk, a download client, an indexer (state, key, capabilities), a media server's connection, a conversion run, a migration's connection, by id; the worker that a notice of one names, by name: revoked, refused, paused, heard from in the last two minutes, heard from after the notice was told, or silent for more than a day.
- [x] 1.3 `tell_reasons()` (`src/web/axis-web-attention.c`): on the reading's thread, only for a whole reading, the rows that `attention_tell()` is about to end, by its own rule; each one's reason, from the sources switched off, the kinds' forms on the board (one each or one for many, the conversion runs' three kinds counted as one) and its probe, which also runs for a notice counted into the one for many, since its thing may have mended. When the rows cannot be read, none has a reason.
- [x] 1.4 A sound source that gives a kind the catalogue has from another source is logged as critical, so that a kind and its source stay matched.

## 2. Telling

- [x] 2.1 `data/migrations/20261210224900_attention_end_reason.sql`: `attention_tell()` takes the reasons as `p_reasons jsonb` and puts each in its `attention.ended` as `reason` (empty when none was given, at most 1000 characters). No table changes.
- [x] 2.2 `reason` in the catalogue of events for `attention.ended` (`src/plugin/axis-plugin-catalogue.c`), and a made-up one for the Test button (`src/plugin/axis-plugin-deliver.c`).
- [x] 2.3 The Webhook notifier (`plugins/webhook.c`): "Resolved: <reason> Was: <text>" on ntfy, Gotify, Discord and Matrix, the link after it; the line of before when the reason is empty.

## 3. Tests

- [x] 3.1 `tests/test-web-attention-reason.c`: the sentence of every kind in each way it can end that Axis tells apart; every kind of the catalogue has a sentence of its own, never the fallback; the fallback; the keys the probes read by; the catalogue's form; every kind that a source in `src/` gives is in the catalogue, every kind of the catalogue is given, and each kind's source is registered by that name.
- [x] 3.2 `tests/test-web-attention.c`: the disk back ("The disk Attic is online again."), the finished download's client, an indexer that answers again and one that was deleted ended in one reading, the TV module switched off, every probe runs against the schema, and the worker probe tells heard, back, still silent, silent for a day and paused apart.
- [x] 3.3 `tests/test-plugin-events.c`: the reason given is the one written, a reason for a notice that does not end is not used, an ended notice without one has an empty one, and a raised notice has none.
- [x] 3.4 `tests/test-plugin-builtins.c`: the line on Discord, ntfy, Gotify and Matrix with a reason and without one, and the field in the JSON.

## 4. Documents

- [x] 4.1 `docs/PLUGIN-EVENTS.md` (`reason` of `attention.ended`), `docs/26-get-notices-outside-axis.md` (What is sent).
