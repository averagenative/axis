## Which numbering, and when it is decided

A Sonarr's series follow TheTVDB's aired order while Axis has a TheTVDB key (`axis_arr_series_tvdb()`), and the details provider's own numbering (TMDb's) under the strict check while it has none. The numbering of the moment decides at every step:

- **The reading** asks for what that numbering needs. With a key: TheTVDB's aired order of each matched series, as before. Without one: a series is matched by its title alone, its two Sonarr lists are read, and then TMDb's full record of it (which lists its seasons) and the episodes of each season, each asked only when the store's are not fresh. At most 20,000 seasons a reading and 200 of one series (`AXIS_ARR_SEASONS_MAX`, `AXIS_ARR_SEASONS_A_SERIES`), and nothing more once TMDb has not answered the lookups' limit in a row. TheTVDB is asked nothing.
- **The preview** decides under the numbering of the moment. A plan read under the other one has nothing to decide by: a series of it is "Not looked up yet", and reading again fixes that. So no flag of the plan is needed, and no migration.
- **The confirmation** is of the numbering: it is part of the choices the digest covers ("|own" or "|tvdb"). A key set or taken away between the page and the post refuses the run, and a job that starts under another numbering than it was confirmed under stops before it brings anything.

## The strict check

One statement (`axis_arr_numbering_check()`, `src/arr/axis-arr-numbering.c`) compares Sonarr's episodes in the plan (`arr_plan_episode`) with TMDb's in the metadata store (`meta_episode` of the title's record provider), for every series of the plan at once, and returns the first fault of each series by place and how many places do not agree. It errs toward skipping. A series passes only when all of these hold:

1. **Every place Sonarr monitors or has a file for agrees.** TMDb has an episode at the same season and number, and the two give it the same air date. Dates are compared as they are: a day apart is not the same, whatever the cause (time zones, a late listing). An episode that Sonarr neither monitors nor has a file for brings nothing, and is not checked.
2. **Specials (season 0) are checked as any season.** A special that Sonarr monitors or has a file for must agree too. A special that Sonarr neither monitors nor has a file for (the usual case) is not checked, and it is never monitored by the bringing over either.
3. **An episode without an air date.** It agrees only when it has no file and neither side dates it: an announced episode, which nothing can be fetched for until it airs. A date on one side only does not agree, and neither does an episode with a file that neither side dates: there is nothing to compare, and a file on the wrong episode is the one mistake that matters.
4. **A file on several episodes** (a double episode in one file) is the file of each of its episodes: each place is checked by rule 1. The file is linked to all of them, or the series is skipped. A double episode that TMDb splits differently shows as a date that does not agree, and skips the series.
5. **A place Sonarr lists twice**, and an entry of Sonarr's lists that could not be read, with a place or without, do not agree.
6. **No aired episode of TMDb's that the series would monitor is missing from Sonarr's list.** Under TMDb's numbering such an episode would be monitored (its season is monitored in Sonarr, or it is in a season Sonarr does not list while Sonarr monitors later seasons; never a special) and searched for as missing, while Sonarr's file for it most likely sits on another of its places. An episode of TMDb's that has not aired, or has no date, is monitored as it would be under TheTVDB's order: it is to come.
7. **What was not read does not agree.** A season of TMDb's whose episodes were not read, where a checked place is or that the series would monitor, and a series whose record lists no season at all, are "Not looked up yet" rather than a disagreement: reading again reads them.

The first fault, by place (regular seasons before the specials, a definite fault before what was not read), is named on the preview with both dates, and how many more do not agree. For example: "TMDb's numbering does not agree with Sonarr's: Sonarr dates S01E02 2020-01-13, and TMDb 2020-01-14."

Rules 1 to 7 decide only whether a series comes over. Once it passes, it is brought exactly as under TheTVDB's order (`axis_tv_bring()`), with two differences. TheTVDB's episode ids are not handed to the TV module, since TMDb's episodes carry TMDb's ids, and the strict check has compared every place that matters by its date instead. And no absolute numbers are compared for an anime series, since an episode has none under TMDb's numbering.

### Checked again in the run

The run decides from the preview at its start, and then takes each series in a transaction of its own, after the series' record and episodes were fetched (`axis_tv_bring_prepare()`, which may refresh them). A series taken in its provider's own numbering is checked again by the same statement, in that transaction, before anything is written. One that does not pass now is not brought, and is counted as refused with the episode at fault. For example: "1 series was not migrated: ... TMDb's numbering of it no longer agrees with Sonarr's: ...".

### A later run

A later run links a file of Sonarr's that became visible to a series migrated before. Sonarr's places are used in the numbering the series follows now when that is TheTVDB's aired order, as before, or when it is its record provider's own and the strict check passes for it against the series' own episodes. The second case covers a series migrated under TMDb's numbering, and also one migrated under TheTVDB's and switched by a person since, when the two agree. The extra-episode rule does not apply then, since a later run changes no monitoring. Anything else is counted as "Not linked: ... whose numbering in Axis Sonarr's places cannot be used in", as a series switched by a person was before.

### Cost

The check is one statement over the plan's episodes, hash-joined to the store's, on every preview and once a series in the run. The preview of a plan already reads every episode file in batches. No row is written.

## The links to Migrate

`axis_web_arr_migrate_offered()` is true for an administrator while the Migrate module is on. Then:

- the setup guide's step "Identifying the movies already on disk" shows a card, "Coming from Radarr or Sonarr", with a link to `/migrate`;
- the Movies list, empty and not filtered by name, says "Coming from Radarr? ..." with the link; the TV list says "Coming from Sonarr? ...".

A person who is not an administrator sees neither: the Migrate page is not theirs.

## The held titles of a forgotten connection

"Forget this connection" deletes the connection's rows of `arr_brought`, and leaves the titles, their links and their holds as they are (the existing requirement). A movie or a series held as brought (or as downloading) that no row of `arr_brought` names is therefore a forgotten connection's (`AXIS_ARR_FORGOTTEN_MOVIE_SQL`, `AXIS_ARR_FORGOTTEN_SERIES_SQL`). No column is needed.

- The Migrate page shows a card while any are held, with the counts and a button to `/migrate/held`.
- `/migrate/held` says what starting does: how many titles are held, how many of them are missing something monitored, the schedulers' pace, and what stays held because the app had a file Axis does not see. With no connection left, Axis cannot read the app's queue or what it still monitors, so the page warns, and starting always needs the person's statement that Radarr and Sonarr are stopped or no longer monitor these titles. The post carries the digest of the counts: a page made before something changed is refused.
- Starting ends both holds through the modules' own "Start searching" (`axis_movies_start_brought()`, `axis_tv_start_brought()`), in one transaction. Each title's history says it was started, "migrated from Radarr (a connection that was forgotten)". Nothing is searched for at once. A movie or an episode held because the app had a file Axis does not see stays held.
- Nothing that has its file is searched for. A migrated file is not upgraded automatically, and with Better releases at "never" no file is replaced at all. The scheduler takes the titles at its ordinary pace and finds only what is missing and monitored.
- Needs attention has one notice for such movies and one for such series, while any of them is missing something monitored, counted as a connection's notice is, with a link to `/migrate/held`.

## Tests

| What | Test |
| --- | --- |
| Without a key: Sonarr read, TheTVDB asked nothing, TMDb's episodes read; one series for each rule: a date a day apart on a file, a special with a file, a double episode TMDb splits, an undated episode with a file and one dated on one side, a monitored episode TMDb lacks, an aired extra episode in a monitored season, a place listed twice, a season not read; an unmonitored episode without a file, an announced episode and an episode to come do not stop a series | `/web-sonarr-strict/reading/no-key` |
| The run brings the two that agree under TMDb's numbering: links by place, a double episode on both, monitoring, holds, no search, nothing on disk changed, anime without absolute numbers | `/web-sonarr-strict/run/brings` |
| The check made again in the run (seen to fail with it switched off) | `/web-sonarr-strict/run/checked-again` |
| A later run links a file by place in TMDb's numbering | `/web-sonarr-strict/run/second` |
| The confirmation is of the numbering; with the key a plan read without it is read again | `/web-sonarr-strict/preview/numbering`, `/web-sonarr/reading/no-tvdb-key` |
| A series switched by a person: the words of what is not linked | `/web-sonarr-run/run/renumbered` |
| The setup guide's card | `/web/setup/migrate-link` |
| The empty Movies list and the empty TV list | `/web-arr/links/empty-list`, `/web/tv/empty-list` |
| Start the held titles: the card, the confirmation, the tick, the digest, what stays held, the scheduler afterwards | `/web-arr/run/forgotten-held` |
| The notices of a forgotten connection's titles | `/web-attention/source/migration` |

## Known limits

- Dates must be equal. A series whose episodes TMDb and TheTVDB date a day apart (an episode that airs near midnight, or abroad first) is skipped, though the numbering may be the same. A TheTVDB key migrates it.
- A monitored episode that one side dates and the other does not skips the series, also when it is only announced.
- The check compares places and dates, not titles: two lists that number and date every checked episode alike but mean other episodes would pass. No such case is known.
- An anime series under TMDb's numbering has no absolute numbers, so a release named by an absolute number is not matched to it.
- With the key set or taken away, a plan read before is "Not looked up yet" until it is read again.
- A reading without a key asks TMDb for every season of every matched series that is not fresh in the store: a library of 500 series with five seasons each is about 2,500 more requests, at TMDb's pace.
- Starting the held titles of a forgotten connection cannot check what Radarr or Sonarr are downloading or still monitor.
