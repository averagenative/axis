# Region and language, and the audio check at import (the region rule)

## Why

A release can name no language and still hold only a dub. The checks Axis has read a release's name ("Languages wanted in movie releases" and its like for series and books), so a release named `Example.Movie.2019.1080p.WEB-DL` whose only audio is German is grabbed, imported and filed as if it were fine, and a person finds out when they press play. The owner asked for a rule that catches it ("let's call it region rule maybe"), for English (United States) as the default, "part of the setup wizard as well", and for defaults that an installation sets once and that each setting can still leave ("should be able to set defaults but users should be able to set their own"). Earlier they asked for "a more us/american based feed".

Today the language of an installation is spread over six settings that know nothing of each other: the release-name languages of movies and of series (empty by default: no check), TMDb's language (`en-US`) and region (`US`), TheTVDB's language (`eng`), and the browser of whoever opens Discover. A person who wants another language sets each by hand, and nothing reads a file's own audio.

## What changes

- **One choice for the installation, "Region and language".** A required module of its own with three settings: **Region** (`region.country`, a country of ISO 3166-1, United States by default), **Languages you want** (`region.languages`, two-letter ISO 639-1 codes in order, English by default, at most eight) and **Hold an import whose audio is in none of these languages** (`region.audio_check`, on by default). Its card comes first on the Settings page.
- **Settings that follow it.** "Languages wanted in movie releases" (`movies.languages`), "Languages wanted in TV releases" (`tv.languages`), "Language (TMDb)" and "Region (TMDb)", "Language (TheTVDB)", Discover's default languages (a new setting, `discover.languages`) and the languages of a book format profile follow the installation's choice while they are not set by hand. A setting is set by hand when the settings table holds a row for it, as `axis_settings_is_set()` already tells; a book format profile is set by hand when its list of languages is not empty. A value set by hand wins. The Settings page says of each follower which it is ("Follows Region and language: English" or "Set here"), and a button, **Follow Region and language again**, removes the row. TMDb's language follows as the first language and the region (`en-US`) where the region is one of that language's own, else the first language alone; TheTVDB's as the first language's three-letter code (`eng`).
- **A step of the setup guide.** "Region and language", after "What to download", shows the real form of the three settings, preset to United States, English and the check on.
- **The audio check at import (the region rule).** At the import of a movie or an episode, Axis reads the languages of the file's audio streams as the probe gives them. The file is fine when one stream is in a wanted language or in the title's original language, or when no stream states a language. Otherwise the import waits for a person with the reason in plain words ("Its audio is German only; you want English."), and the import's page offers **Import anyway** and **Block this release and delete its files**, each with what it does. The rule never deletes and never replaces a file by itself. A quality profile can switch it off or name its own languages. Such a wait is one notice under Needs attention for its title, which names it and links to its import.
- **Per-person choices** are not built. The design says what they could cover later.

## Upgrading

An upgrade changes nothing that behaves today. The one migration writes, for an installation that has an account already, an empty list of wanted languages and the audio check off, and only where no value is stored. With no language wanted, every follower behaves as before: no release-name check where none was set, TMDb `en-US` and region `US`, TheTVDB `eng`, Discover by the browser, a book profile that takes any language, and no audio check. Such an installation sees the new card on the Settings page and a new step in the setup guide that is not done, preset to English and the check on; saving it switches everything on at once. A new installation has no account when the migration runs and gets English and the check on.

## What does not change

- Each release-name check works as before; only where its languages come from changes.
- The request portal's lists still follow the viewer's browser.
- No file is deleted, moved or replaced by the rule. Books have no audio check.

## Impact

- Capabilities: `region` (new), `settings`, `setup`, `import`, `quality-profiles`, `discover`, `metadata`, `attention`, `books`.
- Code: `src/core/axis-region.c` and `.h` (new), `src/core/axis-settings.c` and `.h` (following), `src/disc/axis-disc-lang.c` (codes), `src/web/axis-web-settings-page.c`, `src/web/axis-web-setup*.c`, `src/import/axis-import-walk.c`, `axis-import-decide.c`, `axis-import.c`, `axis-import-run.c`, `src/web/axis-web-imports.c`, `axis-web-imports-pages.c`, `src/quality/axis-quality-profile.c`, `src/web/axis-web-quality-form.c`, `src/discover/axis-discover.c`, `src/web/axis-web-discover.c`, `src/meta/axis-meta-tmdb.c`, `axis-meta-tvdb.c`, `src/modules/movies/axis-movies.c`, `src/modules/tv/axis-tv.c`, `src/modules/books/`, `src/axisd/main.c`.
- Database: one migration, `region_rule`: the setup step's name, and the two settings of an existing installation.
- Documentation: `docs/01`, `docs/04`, `docs/05`, `docs/07`, `docs/17` (books), `docs/27`, `openspec/project.md`.
