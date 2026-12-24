# Tasks

## 1. Following in the settings store

- [ ] 1.1 `axis_settings_follow_register()`, `axis_settings_follows()`, `axis_settings_is_following()`, `axis_settings_format_followed()`; the followed value worked out after a load and after each write and removal, under the write lock; subscribers of a follower told when it changes.
- [ ] 1.2 A list's items checked by the setting's validator.

## 2. The choice

- [ ] 2.1 `src/core/axis-region.c` and `.h`: the `region` module (required, first), its three settings, the countries and their names, the languages' codes; the follow functions; `axis_region_tmdb_language()`.
- [ ] 2.2 `movies.languages`, `tv.languages`, `metadata.tmdb_language`, `metadata.tmdb_region`, `metadata.tvdb_language` and the new `discover.languages` register their following.
- [ ] 2.3 Migration `region_rule`: `region` added to `setup_step_known`; for a database with an account, `region.languages` `[]` and `region.audio_check` `false` where no row is stored.

## 3. Pages

- [ ] 3.1 The Settings page: "Follows Region and language: ..." or "Set here ..." under a follower, and "Follow Region and language again" beside one that is set (the clear route takes it).
- [ ] 3.2 The setup guide's step "Region and language", after "What to download": the form, its state and its suggestion.
- [ ] 3.3 Discover: the default languages from `discover.languages`, named as this Axis's choice; the browser's when it is empty.
- [ ] 3.4 The quality profile's form and description: "Audio language at import".
- [ ] 3.5 The import's page: the help of Import anyway names the audio language.
- [ ] 3.6 Books' Format profiles page: the languages a profile takes, or that it follows.

## 4. The audio check

- [ ] 4.1 The walk keeps each audio stream's language and whether it is a commentary.
- [ ] 4.2 The target carries the title's original language.
- [ ] 4.3 The import's settings carry the check and the wanted languages; the profile's `"audio"` member is parsed, checked and written.
- [ ] 4.4 The decision: the film's and each episode's file held with `audio_language`, overridable, in plain words.
- [ ] 4.5 The notice `import.audio`, one for each title up to five; left out of the count of blocked imports.

## 5. Books

- [ ] 5.1 A format profile with no languages takes the wanted languages at the search's judge, the import's check, the weighing of an author's works and a request's other languages.

## 6. Tests

- [ ] 6.1 The store: follows, a stored value wins, saved unchanged stays following, cleared follows again, a change of the source tells the follower's subscribers, a list item refused by its validator.
- [ ] 6.2 The region: defaults, a code refused, TMDb's and TheTVDB's codes, the upgrade's migration on a database with and without an account.
- [ ] 6.3 The decision: dub only, original language, none stated, `und`, one stream of several, commentary, original not known, profile off, profile's own languages, installation off, override, an episode of a pack.
- [ ] 6.4 An import through the run with the fake ffprobe: held with its sentence, imported anyway; the notice names the title and links to the import.
- [ ] 6.5 The pages: the Settings page's follower lines and the button; the setup step; Discover's default.
- [ ] 6.6 Books: a built-in profile follows the wanted languages.
- [ ] 6.7 Each guard taken out once and seen to fail.

## 7. Documents

- [ ] 7.1 `docs/01` (the setup step), `docs/04` (Discover, the profile's switch), `docs/05` (a held import), `docs/07` (series), `docs/29` (books), `docs/19` (the notice), each with its Verified note.
- [ ] 7.2 `openspec/project.md`: the decisions table, the source layout and the known limits.

## 8. Not done here

- [ ] 8.1 Per-person choices.
- [ ] 8.2 Nothing has run against a real TMDb, TheTVDB, ffprobe on real files, or in a browser other than the screenshot tool.
