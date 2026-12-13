# Design: notices that say what failed, grouped by title

## Where the plain words are made

`axis_download_failure_words()` turns a client's reason into a sentence and a kind. The download layer calls it once, when it records a failure, and stores the sentence in `download.message` and the kind in `download.failure`. Every reader then has the same words: the Downloads page, the follow-up's history line ("The download failed at Client: ..."), and the plugin events, which read `message`. The Downloads page also calls it when it draws a failure, so a row recorded before the change is shown plainly; the function is idempotent, so a sentence given again comes back the same. The client's parse layer still returns the raw text, which its own tests check.

An address is removed wherever it is, not only at the end: a text that Axis does not know keeps its words.

## What a notice names, in the database

The facts are made by the triggers, in SQL, from the grab, its search, the title and the import, at the moment of the event: `plugin_grab_facts()` and `plugin_import_facts()`. They are merged under the trigger's own fields, so an earlier field keeps its meaning (a grab's `season` stays the season of a grab of a whole season). The download trigger looks up the grab only for an event that a plugin wants, and never for `download.progress`. The import trigger stays one statement over the new rows, with `enable_nestloop` off as before.

**By hand** is true for a release a person chose, a release of a manual search or of **Search now** of a movie or one episode, a release of the search that adding a movie starts, for 15 minutes after a person added it (a movie placed for a portal request has the person who decided it, or the requester, as `added_by`), and an import a person asked for, overrode or assigned. **Search now** of a season or a series is not, nor the search that adding a series starts, by a person or for a portal request, at any time: both are work on many episodes, the case the grouping is for (adding five series with hundreds of episodes must not send each failure on its own). A movie is one title and one item, so its first search is what the person asked for. The first event of each kind for a title is sent at once anyway, so the person who added a series still hears at once that its search started.

`blocklist` and `retry` follow the follow-up's own rules: a YouTube video goes on no blocklist, and a grab set aside by hand is not searched for again. `retry` does not ask whether the title is monitored, because a failed download is searched for again either way.

## Grouping, in the plugin

Grouping lives in the Webhook notifier, not in Axis: it is about one destination's messages, and other plugins want every event.

A window is one destination, one event name and one title id. Its state is a key file in the plugin's store, `tmp:hold:<N>:<event>:<title id>`, and each destination has a list of its windows with their times, `tmp:group:<N>`, which a tick reads without opening every window. The list is written before the window, so a window the list does not name is never sent, and one the list names that is gone is taken off it. Both are written whenever the window changes, so the seven-day expiry of `tmp:` values never removes a window that holds something.

1. An event opens a window and is sent at once.
2. Within the window, an event is held: it is counted (its kind of failure, whether Axis blocks and retries, its episodes, the season, the title's page), and the plugin answers Axis that it took it, so the delivery is done.
3. A tick sends a window that holds something when the title has been quiet for the quiet time since the last held event, or the longest wait has passed since the first. One event is sent as itself, with its own text, link and JSON, and its own transaction id; more are sent as a summary.
4. After the summary, the window stays open while the title is busy, and closes when it has been quiet for the quiet time.

A held event counts as taken for the delivery, so it is not tried again. A summary that a destination does not take is tried by the tick, six times with a growing wait, then dropped with a line in the log. The ids of the last 50 events held are kept with the window, so an event that Axis delivers again is not counted twice.

The windows of one destination are capped at 100; an event that would open one more is sent at once. A destination whose address is removed has its windows dropped at the next tick, with the count in the log. A destination set to **Off** has its windows sent at the next tick.

A mutex of the plugin's own guards the read, change and write of a window, since events of different downloads can be delivered at once (`parallel`), and a set of windows being sent keeps an event from joining a summary that is on its way.

## The tick

The plugin interface had no timer, and a summary must go out when no further event comes. `AxisPluginInfo` gets `tick`, appended after the last member; the description is padded with zeros for an older plugin, so it reads `NULL` and is never called. The delivery thread calls each active plugin's `tick` about every 30 seconds, on a thread of its own and one at a time per plugin, with the event deadline, and once at the start so that what was held while Axis was stopped goes out when it is due. `axis_plugin_manager_tick()` calls it at once with a given time, for the tests.

## The Notices page

The page draws the three settings with the plugin's own labels and help. A choice setting is drawn as a list, as **Service** is. The numbers are checked with the setting's own bounds, in the page's words, before the manager's check. Each row of the destinations' table says how its destination groups.

## The upgrade

The migration sets `group` (and `group_2` to `group_5`) to **By title** where a destination has an address and no value, so the setting is there to see; a destination without one would group by its default anyway. It also adds `download.failure` with its check, and replaces the four trigger functions in place.

## Left as it is

- Quiet hours is not asked about notices.
- A summary is no event of Axis's: the plugin's page shows the held events as "Held back, ...", and **Deliver again** does not reach a summary.
