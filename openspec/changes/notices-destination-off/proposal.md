# A destination of notices can be switched off without removing it

## Why

Someone with a Matrix room and a Discord channel can want one of them quiet for a while, such as a channel that is busy this week, without losing its address, its token and the events it was set up with. Today the only ways to quiet a destination are to remove it and set it up again, or to clear its events by hand on the plugin's page. The owner asked for "a control way to turn off".

## What changes

- **A state for each destination.** The Notices page's table has, on each destination's line, the button **Switch off**, and **Switch on** while it is off. Each is a post with the session's token, for an administrator, like the other buttons there. The page keeps the state as `off:N` in the Webhook notifier's store (the same kind of value as `place:N`: the page's own, and not under `tmp:`, which Axis removes after seven days). The value holds the time and the name of the person who switched it off.
- **Off means quiet.** The plugin sends nothing to a destination that is off, and holds nothing back for it: an event is done with it as with a destination that is not in use. What the grouping held for it is dropped at the next tick, with a line in the log. When it is switched on again it gets only what happens from then on, and the page says so.
- **A test still works.** **Send a test** to a destination that is off is sent, and its answer says that it is off. A test to every destination, from the plugin's own page, leaves it out and says so.
- **The line says it.** In place of what it last answered, the line says "Off since <time>, by <who>".
- **The log says it.** Each switch writes an audit line, "notices switched off" or "notices switched on", with the destination, the person and the client address.
- **Remove and Add.** Removing a destination, and adding one in a place, delete the place's `off:N`, so that the next destination in it is on.
- The settings of the destination are not touched. No migration: the value is a row of `plugin_data`, which the page writes as it writes `place:N`.

## What does not change

- The destinations' settings, their keys and their events.
- What a destination that is on is sent, and when.
- Who may change a destination: an administrator, with the session's token.

## Impact

- Capabilities: `attention` (notices outside Axis).
- Code: `plugins/webhook.c`, `src/web/axis-web-notify.c`.
- Tests: `tests/test-plugin-builtins.c`, `tests/test-web-notify.c`.
- Documents: `docs/26-get-notices-outside-axis.md`.
