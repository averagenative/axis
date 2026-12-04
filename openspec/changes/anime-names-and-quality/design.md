# Design

## Decided by the owner

On 2026-12-03 the owner put this change in 1.0. It holds findings 2 and 5 of the check of anime searches against a public Torznab anime indexer, made that day for item 22 of the 1.0 table. Findings 1, 4, 8, 10 and 11 were fixed and merged the same day. Findings 3, 6, 7 and 9 are not in this change (see "Left out"). The report of the check holds real release names and stays outside the repository; every name here is made up.

## What the code already does

Some of what the brief for this change assumed is already built. The design starts from the code:

- **A series marked as anime exists.** `series.kind` is `standard` or `anime` (`0075_series_kind.sql`). Only a person or a migration from Sonarr sets it. Both parts of this change key on it.
- **Other names exist.** TMDb's alternative titles (with a country) come with every record of a series (`append_to_response=alternative_titles`). TheTVDB's aliases and name translations (with a language) come with its record, which a series that follows TheTVDB's order fetches, and an anime series follows that order to have absolute numbers. Both are stored in `meta_alt_title` (`0018_metadata.sql`), at most 100 a title. A refresh of the record provider (TMDb) replaces them, and TheTVDB's are added again at its next refresh. No new provider, request or key is needed.
- **Other names are used.** Every release of a film or a series is matched by its title, original title and other names (`axis_release_match()`). An anime episode search already asks by one more name, the romanised one (`axis_tv_anime_second_name()`). The import matches by the same names.
- **Finding 5 is not a failure to match.** The releases under the romanised name were matched. They were then held to a person's grab by the rule for a low number under another name (`src/modules/tv/axis-tv-state.c`, about lines 2111 to 2126, `own_title()` and `beyond_parts()`). That rule is documented (project.md, Anime) and was written to be loosened later. The fix is to that rule, not to matching.
- **The series import judges the profile again.** `unit_quality()` in `src/import/axis-import-decide.c` decides each file against the profile, and refuses unknown quality as a search does. A rule that only the search knew would grab releases that every import then holds.
- **`accept-unknown-verdict` is about something else.** It accepts an unknown playback verdict for conversions. It holds nothing about a release's quality.

## A. A release with a resolution and no source

### The rule

When a release is judged for a series marked as anime, and its name states a resolution and no source, it is placed as WEBRip of that resolution. `[Group] The Lantern Keepers - 21 (1080p) [0A1B2C3D].mkv` is WEBRip 1080p for such a series.

- The parser does not change. It still reads no source, as "Nothing is inferred" requires. The placement is a rule of the decision, in `src/quality/axis-quality-decide.c`, where `v->quality` is set.
- `AxisQualityTitle` gets a field, `web_from_resolution`. The decision applies the rule only when it is set, the source is none, and the resolution is one of 480p, 576p, 720p, 1080p and 2160p. 480p and 576p give the ladder's WEB 480p, as `axis_quality_of()` does for a web source.
- A name that states a source is placed by it, as before. A name with no resolution stays unknown.

### Where it applies, and where it does not

| Where | Applies |
| --- | --- |
| A series' searches: scheduled, Search now, a manual search | Yes, for an anime series |
| "Which profile would take them" on a series' search | Yes, as the search |
| The import of a series' download (`unit_quality()`) | Yes, for an anime series |
| A series not marked as anime | No |
| Films | No |
| "Try a release name" on the Quality page | No: it has no title |
| The Duplicates page and identification of files on disk | No: files are compared as recorded |

The acquisition layer carries the flag: `AxisAcquireWant` gets `web_from_resolution`, which the TV module's `prepare()` sets from `series.kind`, and `decide()` and the profile trial in `axis-acquire-search.c` copy into `AxisQualityTitle`. `AxisImportTarget` gets the same field, which the series import sets.

### What the decision says

- The quality is WEBRip of that resolution: its tier in the profile, its size limits, and the profile's rules (the HEVC preference, the avoided hard-coded subtitles, the refused 3D) as for any release of that quality.
- A note: "Its name states 1080p and no source. For an anime series that is taken as WEBRip 1080p: fansub groups seldom name their source."
- The ranking within the tier is as for any release. No key puts a stated source first: within a tier a stated WEB-DL is often an English dub (finding 3), and a rule that ranked it above a fansub would make that worse.
- The stored candidate keeps the quality `webrip_1080p` and the note's words, so the manual search page and the releases list say the same after the search.

### Never an upgrade, and one copy

The owner's rule is that Axis never replaces a file with a better release by itself. This change keeps it twice:

- A release placed by this rule is never an upgrade over a file on disk, whatever the profile and Settings, Better releases, say. `check_upgrade()` gives the reason `not_better`: "its source was taken from its resolution, not stated in its name, so it is not known to be better than the file on disk (X)". With Better releases at its default, "Never", nothing is an upgrade anyway.
- The import records such a file as of an unknown source at its resolution: quality unknown, and `series_file.resolution` set from the picture, else the name. Today an import writes no resolution (`axis-tv-import.c`, the `INSERT INTO series_file`), so the file would count as "nothing known" and any acceptable stated quality would replace it where profiles may upgrade. As an unknown source at 1080p it is replaced only by a profile that upgrades a file of unknown source (`upgrade_unknown`), which no built-in does. This is done for an anime series only, so that the imports of other series record what they do today.

An episode with a file is not wanted, so a second copy is never grabbed.

### The import

The series import judges the file with the same rule, so a grab taken this way is not held as unknown quality. If a person clears the anime mark between the grab and the import, the import holds the file as unknown quality, and "Import anyway" takes it. That is written as a known limit.

### What keeps junk out

- The release must first match the series by name and number. Those rules are unchanged.
- The size limits of WEBRip at that resolution apply. A release of unknown quality had only the profile's absolute limit, so the rule refuses more fakes than before, not fewer.
- The fixed rules (a sample, a password, an archive or a program) and the profile's rules apply.
- The name must state a resolution.

A broadcast capture that names a channel and no source (`(TX 1280x720 x264 AAC)`) is placed as WEBRip 720p, one place above HDTV 720p. That is written as a known limit; no built-in 1080p profile takes 720p.

### Why WEBRip

WEBRip and WEB-DL of one resolution share a tier in every built-in profile, so the choice changes nothing there. In a copied profile that lists them apart, WEBRip is the lower, so a stated WEB-DL wins, and a profile that lists WEB-DL alone does not take a guessed release. See the open questions.

### Ways not taken

- **The parser infers a web source.** It would break "Nothing is inferred", and change films, standard series and every import's record.
- **The anime category (5070).** The indexer in the check tagged every item 5070, 2020, 5030 and 5040, so the category says little. A series' mark is a person's statement.
- **A switch in each profile.** It needs a new field in the profile's format, a control on its page, and a person who finds it. The anime mark already says what the switch would say. A switch can come later if a person asks.
- **Every built-in takes an unknown source at a known resolution.** The report offered this. It changes films and standard series, where a resolution with no source often marks a re-encode of unknown origin.

### A Blu-ray mark with a resolution

`[BD1080]` is a common fansub form for a Blu-ray encode, and today it gives neither a source nor a resolution. The parser reads `BD` followed at once by 480, 576, 720, 1080 or 2160, with an optional `p`, as BluRay and that resolution. It states the source, so it is reading, not inferring. `BD25`, `BD50`, `BD66` and `BD100` stay disc images: no resolution is one of those numbers. The words go in `src/release/axis-release-tables.c` or, if the table cannot hold a word with a number, in the parser where `1920x1080` is read.

## B. Other names of a series

### What is wrong

A series whose title is English and whose original title is in Japanese script has its romanised name only among the providers' other names, when the providers list it at all. Under that name, `[Group] Rantan no Mamoribito - 05 (1080p)` for a series with a second season of twelve is a person's grab: the name may be a later season's own, and 5 that season's count. Every earlier season's release from the most common groups is named so. The reverse also happens: a series whose title is the romanised name, with releases under the English name. And a provider can lack the name that releases use, or list a short name that is a common word.

### Names added by hand, and names left out

- An administrator can add a name to a series. A name added by hand is one of the series' own names, with the title and the original title: an absolute number under it counts the whole series' episodes. A person who adds a name says that it is the whole series' name, which no rule of names can tell (`part_name()`'s comment says so).
- An administrator can leave out a name that a provider lists. A left-out name is not matched, not read after, and not asked by. This is the remedy for a provider's name that is wrong or a common word. A left-out name can be put back.
- The providers' names that are not left out stay other names. The rule for a low number under another name stays for them. See the open questions for the other ways considered.
- A provider's name can be added by hand from the card in one step. It then counts as an own name.

### Storage

One table, in a migration named `NNNN_series_names.sql`. The number is the next free one on `main` when the slice is built: `0102` unless `notices-outside-axis`, built the same week, takes it first, and then `0103`. Neither change assumes a number.

```sql
CREATE TABLE series_name (
	series_id  bigint      NOT NULL REFERENCES series (id) ON DELETE CASCADE,
	name       text        NOT NULL,
	standing   text        NOT NULL,
	changed_by text,
	changed_at timestamptz NOT NULL DEFAULT now(),

	PRIMARY KEY (series_id, name),
	CONSTRAINT series_name_standing CHECK (standing IN ('added', 'left_out')),
	CONSTRAINT series_name_text CHECK (char_length(name) BETWEEN 1 AND 500 AND name !~ '[\x01-\x1f\x7f]'),
	CONSTRAINT series_name_by CHECK (changed_by IS NULL OR char_length(changed_by) BETWEEN 1 AND 200)
);
```

- The primary key leads with `series_id`, so the foreign key has its index.
- A name added by hand is at most 200 characters. A left-out name is a provider's text, which `meta_alt_title` allows up to 500.
- No title key is stored. The key is computed in C (`axis_release_title_key()`), and a stored key would go stale if its rules changed. Names are few, so each reader computes the keys.
- Two rows of one series with the same key are kept from being written by the code, under the series' row lock: adding or leaving out a name replaces any row of the same key. If two are found all the same, `added` wins.
- At most ten rows `added` and 200 rows `left_out` for a series, counted under the same lock.
- The table is new and empty: nothing is rewritten, and the migration is safe on a live database. `data/schema-manifest.txt` is written again.

### One reader of a series' names

`axis_tv_series_names()` (new, in `src/modules/tv/`) reads a series' names once for every use. It returns:

- the own names: the title, the original title, then the names added by hand in the order they were added;
- the other names: the providers' names whose key is neither an own name's nor a left-out name's;
- the left-out names, for the card.

Its users are the search's `prepare()` (the titles matched, the anime reading and the name asked by), `axis_tv_anime_init()` (its `n_own` grows by the names added by hand), the series import (the query at about line 335 of `axis-tv-import.c`), and the card. Nothing else reads `meta_alt_title` for a series.

### The card "Other names"

On the series' page, after "Settings for this series". Everyone who can see the page sees the names. Only an administrator has the forms, behind the route's administrator check and the CSRF token, and each change is written in the series' history (`changed`) with the person.

- The first line: "Axis matches a release to this series by its title, its original title and these names."
- **Added by hand**: each name, who added it and when, and **Remove**. Under it a field **Name** and **Add this name**, with the help: "Add a name that releases use for the whole series, such as its romanised Japanese name. Do not add the name of one season or a sequel." For an anime series one more line: "An episode number under a name you add counts from the series' first episode, as under its title."
- **From TMDb and TheTVDB**: a disclosure with the count, closed when there are more than ten. Each name with its language or country, **Add as a name of the whole series** and **Leave out**. A left-out name says who left it out and when, and has **Put back**.
- For an anime series: "Searches also ask by the words of "NAME" and the episode's number." It names the name the search asks by, or says that there is none.
- One route: `POST /series/:id/names` with `action` (`add`, `remove`, `leave_out`, `put_back`) and `name`. The answer is the card again, with the notice of what was done or why it was refused (htmx), as the series' other cards do.

### What a name must be

A name is cleaned as a profile's name is: control and invisible characters dropped, runs of spaces made one, none at the ends. It is refused, with these words and nothing stored:

| When | Words |
| --- | --- |
| Fewer than three letters or digits | "A name needs at least three letters or digits." |
| Digits and no letter | "A name of digits alone cannot be added." |
| Longer than 200 characters | "A name can have at most 200 characters." |
| Its key is the title's, the original title's or a name added | "The series already has this name." |
| It holds one of the series' names as whole words with more words | "This name holds the series' name "X" with more words, as the name of a season or a sequel does. An episode number under it would count that part's episodes, so it cannot be added." |
| Another series in the library has a name of that key | "The series "Y" in your library has this name. A release under it would fit both series, so it cannot be added." |
| Ten names added already | "A series has at most ten names added by hand. Remove one first." |

- The check against the library reads `meta_title.name_keys` (each title's keys joined by `|`, `0029_title_lists.sql`; filled first where it is still empty, as the lists' name filter does) of every other series, and the names added by hand of every other series.
- The part's-name check uses the same function as the matcher (`holds_a_name()`), over the series' own and other names.
- When the details provider lists other series under the name, the name is added all the same and the notice says: "TMDb lists N other series named "X". A release under this name alone is taken by a search only when its year or its indexer's identifier says it is this series." The lookup is the one a search makes (`axis_meta_search()`), answered from the store while it is fresh, so it costs at most one request to TMDb.
- A short name that a longer name of the whole series holds makes releases under the longer name read as a part's, as a provider's short name does today. The help does not try to explain this. Adding the longer name too puts it right, since an own name is never a part's. It is a known limit.

### Matching

- Every series' search, import and absolute reading matches by the one list. The year rule is unchanged: a name that states a year must be the series' year or one off, under any name.
- The titles a search compares were the series and the series of its title that the provider lists. They are now also the series the provider lists under each name added by hand (from the store while fresh), and every other series in the library that has one of the series' names, at most twenty, by the same `name_keys` and names added by hand. A release that fits one of them as well is ambiguous and is not a search's to take, unless its year or an identifier its indexer states settles it (`match-by-stated-identifier`). A person can still take it with "Grab it by force".
- The second part is new for every series, not only anime: two series of the library that share a provider's name no longer both claim a release under that name. It costs one query of the library's series per search.
- Under a name added by hand, a low number is the whole series'. Under a provider's name the rule stays. The held release's reason gains a sentence: "Adding "X" under Other names on the series' page makes it a name of the whole series."

### Searches: which requests, and how many

No name adds a request. For each indexer:

| Search | Requests, in order | Names used |
| --- | --- | --- |
| An episode of an anime series with an absolute number | 1. The request of any series: by the series' TheTVDB identifier with season and episode where the indexer takes it, else the title's words with `S02E09`. 2. The title's words with the number. 3. One more name's words with the number, when there is one. | 1 needs no name where the indexer takes the identifier. |
| Another episode of an anime series | The request of any series. | As for any series. |
| A season of an anime series | The request of any series for the season, then the title alone for batches. | The title. |
| The whole series | The title alone. | The title. |
| Any search of a standard series | One request, as before. | Names added by hand are matched, never asked by. |

- "One more name" is the first name added by hand, by the order added, that is written in Latin letters, whose key is not the title's and does not hold it. When there is none, it is chosen as today (the original title in Latin letters, else the first name the details mark as Japanese in Latin letters), passing over left-out names.
- So an anime episode search makes at most three requests of each indexer, as today. Each reads at most five pages, as every request does. An indexer that takes no words is asked the first only. Each request counts against the indexer's limits as before.
- The season search does not ask by the second name. The indexer in the check takes TheTVDB's identifier and files romanised releases under it (its answer to the identifier request held every form of the name). See the open questions.

### Films

Nothing changes. A film's release is matched by its title, original title and the providers' other names, as before. Names by hand for films would need a table and a card of their own, and no finding asks for them.

## Tests, with made-up names

The series in the tests is *The Lantern Keepers* (2024), original title in Japanese script, romanised name "Rantan no Mamoribito", two seasons of twelve, absolute 1 to 24, so that absolute 21 is S02E09. Its releases: `[Group] The Lantern Keepers - 21 (1080p) [0A1B2C3D].mkv`, `[Group] The Lantern Keepers - 21 [1080p HEVC x265 10Bit][AAC]`, `[Group] Rantan no Mamoribito - 05 (1080p) [0A1B2C3D].mkv`, `[Group] Rantan no Mamoribito (01-12) (1080p) [Batch]`, and `The Lantern Keepers S1 [BD1080][Dual-Audio][Group]`. Another series of the library is *Copper Lanterns*. Each slice in `tasks.md` names its tests.

## What is owed on a real indexer

After the change is merged, the check of 2026-12-03 is run again with its harness, against the same indexer, for the same two series as made-up rows, with the romanised names added by hand:

- First with the answers the check stored, which costs no request.
- Then live: at most 40 requests in all, at least 2.5 seconds apart, `t=caps`, `t=search` and `t=tvsearch` only, nothing downloaded.
- Expected: the episode search of S02E09 accepts the releases that finding 2 named; the search of S01E05 and of season 1 takes the romanised `- 05` releases and the `(01-12)` batch; the season 2 search with the "2nd Season" name still refuses those (finding 6, left out).
- The result goes to the private reviews folder. Item 22 of the 1.0 table in project.md gets the counts, and no real name.

## Decided with the owner on 2026-12-03: each as recommended

1. **Should anything but a person make a provider's name a name of the whole series?** Two ways were considered. (a) The romanised name that the search asks by counts as an own name by a fixed rule. A provider can list a sequel's romanised name and not the whole series', and then a part's count is read as the series' and a wrong file is grabbed, which no upgrade replaces. (b) The indexer states the series' TheTVDB identifier, season and episode, and they are the episode the number maps to. The indexer in the check states them, but Axis reads only the identifier today: (b) needs two more attributes read and stored, and helps only on indexers that state them. **Recommendation: neither in 1.0.** A person adds the name once for each series, in one step from the card or from the held release's reason. Revisit when the rerun counts how many releases stay a person's.
2. **WEBRip or WEB-DL for a release placed by its resolution?** **Recommendation: WEBRip.** It shares a tier with WEB-DL in every built-in, ranks below a stated WEB-DL in a copied profile that lists them apart, and is not taken by a profile that lists WEB-DL alone.
3. **Should a season search of an anime series also ask by the second name, for batches under the romanised name?** It adds one request of up to five pages to every season search. **Recommendation: no, not in 1.0.** An indexer that takes TheTVDB's identifier, as the one in the check does, returns romanised releases for it. An indexer that takes no identifier misses romanised batches, which is written as a known limit.

## Left out

- `[Group] Rantan no Mamoribito 2nd Season - 09` read as S02E09 (finding 6). It stays refused as a part's name.
- `[Group] Rantan no Mamoribito (The Lantern Keepers) - S02E09` matched on either name (finding 7). The title stays both names joined, which matches nothing.
- A streaming service's continuing numbering, `S02E21` for S02E09 (finding 9). It stays "no such episode", a person's grab.
- A preference for audio or subtitle language, so that an English dub or another language's subtitles do not rank first (finding 3).
- Names added by hand for films, names added on the add form, Sonarr's alternate titles brought over by a migration, and names used by the identification of folders on disk.
- The placement rule for anime films (a film has no anime mark), a switch for it in each profile, and a season search by the second name.
