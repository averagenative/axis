# Design

## What exists

- **Release-name languages.** `movies.languages` and `tv.languages` are lists of two-letter codes, empty by default (no check). The shared search code reads them through `axis_acquire_setting_languages()` (`src/acquire/axis-acquire.c`), and the quality decision rejects a release that names its languages, none of them wanted, with no multi-language mark (`src/quality/axis-quality-decide.c`). Books name `books.languages` in their acquire table but never declare it: their format profiles (`book_profile.languages`, empty for "any") decide instead, at the search's judge (`src/modules/books/axis-books-search.c`), the import's check of what a file says of itself (`axis-books-import.c`), the weighing of an author's works (`axis-books-follows.c`) and a request's other languages (`axis-books-requests.c`). This version cannot change a format profile.
- **The providers.** `metadata.tmdb_language` (`en-US`) and `metadata.tmdb_region` (`US`), `metadata.tvdb_language` (`eng`), each a string with a validator (`src/meta/axis-meta-tmdb.c`, `axis-meta-tvdb.c`). A provider reads its setting at each request through `axis_meta_fetch_get_setting()`.
- **Discover.** Its lists are filtered by default by the original languages the viewer's browser asks for (`Accept-Language`, `discover-language`); without a usable header, every language.
- **The settings store** (`src/core/axis-settings.c`). A key without a stored row reads as its declared default; `axis_settings_is_set()` says whether a row is stored; a write of a value equal to the one in use stores nothing; `axis_settings_clear()` removes a row. The Settings page builds one form per module from the declarations; the setup guide shows those forms for a step's keys (`axis_web_settings_form_new()`).
- **The probe** keeps every stream with its `language` tag as ffprobe gives it (`src/probe/axis-probe-map.c`), but the import takes only the first audio stream's codec and channels (`take_info()`, `src/import/axis-import-walk.c`).
- **The import's decision** (`src/import/axis-import-decide.c`) is pure. What a person may override has a code ("runtime", "wrong_name", "quality"); "Import anyway" overrides every overridable code of an import, and "Block this release and delete its files" puts the release on the blocklist, has the client remove the download with its files and searches again (`src/web/axis-web-imports-delete.c`).
- **Quality profiles** are JSON definitions with optional members, absent meaning the old behaviour (`"small"`, `"wait"`), written canonically (`src/quality/axis-quality-profile.c`).

## The choice and its settings

A required module, `region` ("Region and language"), declared in `src/core/axis-region.c` and registered first, so that its card is the first of the Settings page:

| Key | Type | Default | What it is |
| --- | --- | --- | --- |
| `region.country` | choice of the ISO 3166-1 alpha-2 codes, shown by their English names | `US` | Region |
| `region.languages` | list of ISO 639-1 codes, best first, at most 8, each a code Axis knows (in any case; a code given twice counts once) | `en` | Languages you want |
| `region.audio_check` | on or off | on | Hold an import whose audio is in none of these languages |

A list's items are now checked by the setting's validator, one item at a time (until now only string settings had one).

## Following, and how "set by hand" is told

A setting can follow another: its module registers, beside its table, a function that gives the value it follows and the name of what it follows (`axis_settings_follow_register()`, keyed by the setting, as validators and choice labels are). The store works the followed value out after it loads and after every write and removal (under its write lock, so two writes cannot install them out of order), keeps it beside the stored value, and uses it in place of the default:

- **Set by hand** is a row in the `setting` table for the key, the same row `axis_settings_is_set()` reads. A value set by hand wins over what it follows.
- **Not set by hand** is no row: the setting's value is what it follows, and its subscribers are told when that changes.
- Saving a card on the Settings page writes only what differs from the value in use, so saving a card without touching a follower keeps it following. Typing another value stores it. **Follow Region and language again**, beside a follower that is set, removes its row (the route that removes a stored secret, `/admin/settings/:module/clear`, now also takes a follower).
- A book format profile has no row of its own in `setting`: its languages are set by hand when its list is not empty, and follow when it is. This version cannot change a format profile, so both built-in ones follow.

What each follows:

| Setting | Follows | With no language wanted |
| --- | --- | --- |
| `movies.languages`, `tv.languages`, `discover.languages`, a book profile's languages | the list, as it is | empty: as before (no check; Discover by the browser; any language) |
| `metadata.tmdb_language` | the first language and the region, `en-US`, when the region is one of the first language's own countries (a short table in `axis-region.c`), else the first language alone (`en`), which TMDb takes too | its default, `en-US` |
| `metadata.tmdb_region` | the region | the region |
| `metadata.tvdb_language` | the first language's ISO 639-2/T code (`eng`, `deu`, `fra`) | its default, `eng` |

`discover.languages` is new: "Languages Discover shows first", the original languages Discover's lists show by default. The Discover page takes it as its default when it is not empty, and names it so ("English (this Axis's choice)"); empty, the default is the browser's as before. The request portal is not changed: it still sends its viewer's languages.

## Upgrading: what an existing installation sees

The migration `region_rule` writes two rows, and only when the database has an account already (`EXISTS (SELECT 1 FROM app_user)`) and no row for the key (`ON CONFLICT DO NOTHING`):

- `region.languages` = `[]`: no language is wanted. Every follower then behaves as it did before this version: the release-name checks that were not set check nothing, TMDb stays `en-US` and `US` (the region's default is TMDb's), TheTVDB `eng`, Discover follows the browser, the book profiles take any language.
- `region.audio_check` = `false`.

A new installation has no account when its migrations run (the first administrator is made after), so it writes nothing and gets English and the check on. A value an installation set by hand before is a row already and is left as it is. Nothing else is rewritten.

An existing installation sees: the "Region and language" card first on the Settings page, Region United States, no language, the check off; each follower saying "Follows Region and language: none"; and a step "Region and language" in the setup guide that is not done: "No language is chosen yet: Axis checks none, as before this version." The step's form is filled with English and the check on (the fields only: nothing is stored until it is saved), so one press of Save switches it all on.

**Why the check is off for an existing installation.** An import that went through yesterday must not wait today because of an upgrade, and the release-name checks it builds on were opt-in. An administrator who wants it saves the step. The owner's own installation gets it by saving the step after the upgrade; this change does not write a live installation.

## The setup step

`AXIS_SETUP_REGION`, slug `region`, after "What to download" (the migration adds the slug to `setup_step_known`). It shows the settings form of the `region` module for its three keys, posting to the Settings page's own handler, which comes back to the step. It is done when at least one language is wanted, as the quality step is done with Axis's starting profile; its sentence says whether the choice is Axis's starting one or saved. A step not done fills the form with Axis's suggestion and says so.

## The audio check at import

**What is read.** `take_info()` keeps, for each audio stream that is not an attached picture, its language as ffprobe gives it, and whether its title calls it a commentary. A code is read to its ISO 639-1 form: two letters as they are, three letters by ISO 639-2 in either form (`ger` and `deu` are German). `und`, `mul`, `mis`, `zxx`, an empty or missing tag is no language stated; a code Axis does not know is a language of its own, named by its code. A commentary stream is not counted.

**The rule.** At the import of a movie's file or of an episode's:

1. Off when the profile says off, or when the profile follows the installation and `region.audio_check` is off, or when no language is wanted (the profile's own list, else `region.languages`).
2. Fine when no counted audio stream states a language (undetermined is not another language), when one is in a wanted language, or when one is in the title's original language (`meta_title.original_language`, TMDb's, read to its two-letter form).
3. Otherwise the file is held with the code `audio_language`, which a person can override. Its sentence names the languages found and those wanted: "Its audio is German only; you want English." With an original language that is not wanted: "Its audio is German only; you want English, or the movie's original language, Japanese." (the series' for an episode). With none known: "Its audio is German only; you want English, and Axis does not know the movie's original language." With a stream that states none beside: "Its audio is German, and one stream does not say its language; you want English." With the profile's own languages: "...; its quality profile wants German."

A movie's import then waits for a person as any blocked import does; a series' import holds that episode's file and imports the others. The rule changes nothing on disk: a held import deletes and replaces nothing, and a file in the library stays as it is.

**The page.** The import's page shows the sentence. "Import anyway" says that it also takes a file whose audio is not in the languages wanted, and imports it with the override recorded under the person's name. "Block this release and delete its files" says, as today, that the release goes on the blocklist, the download client removes the download with its files, and Axis searches again.

**The notice.** An import held for this alone is one notice of its own under Needs attention, `import.audio`, for its title: "The import of Example Movie (2019) waits for you: its audio is German only; you want English.", linking to the import's page ("Open the import"). Up to five are named; more are one notice with their number, linking to Imports. The count of blocked imports leaves them out, so that one wait is one notice.

## The quality profile's switch

A definition may carry `"audio"`: `"off"` switches the check off for the profile's titles; a list of two-letter codes (`["de", "en"]`, at most 8) checks against those languages instead, whatever `region.audio_check` says. Absent (every stored definition) follows the installation. The profile's form offers it as one choice, "Audio language at import", with "As Region and language says", "Do not check" and "Check against these languages", and its description says which.

## Per-person choices later

Not built. The owner said a per-person account "might be something good to have" but not now. A person's own choice would cover what a person sees rather than what Axis fetches: the language of the titles and summaries shown to them (a second record of a title's text per language, fetched when a person who wants it opens it), Discover's and the request portal's default languages for them, and the language of the pages themselves. What Axis downloads and imports would stay the installation's: one file per movie serves everyone, and a release held for its audio is held for the household. The installation's choice would stay the default for a person who has made none.

## Risks

- A release whose audio streams say no language passes, as the owner's rule says; one whose dub is tagged with the original's code passes too. The check reads tags, not sound.
- A title whose original language TMDb does not give holds a file in another language than those wanted, though it may be the original: the sentence says that the original is not known.
- A commentary in a wanted language does not make a dub fine; a commentary named otherwise than "commentary" does.
- TMDb's answers for a language and region pair other than its own are not checked against the live service: the pair is used only for the regions the table lists for the language, and the first language alone otherwise.
