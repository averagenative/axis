# Rank a torrent with no seeders last

## Why

An automatic search for a movie found two torrents that the quality profile accepted: `Example.Movie.2010.1080p.BluRay.x264-GRP`, BluRay 1080p, with 0 seeders, and `Example.Movie.2010.1080p.WEB.H264-OTHER`, WEB-DL 1080p, with 52 seeders. Axis grabbed the BluRay, because the profile's order of qualities ranks first and the number of seeders decides only between releases that are equal in everything ranked before it. The download sat at 0% until the stall rule gave up on it, blocklisted it and searched again, hours later, with no sign to the person that a working release was there all along (issue 39).

## What changes

- A torrent whose indexer reports exactly 0 seeders is the last resort: it ranks after every other acceptable release, torrent or Usenet, whatever its quality, and a search takes it only when nothing above it can be had. When it is the only acceptable release, it is taken as before.
- The rule is the first key of the ranking (`axis_quality_keys_compare()`), before the profile's order of qualities. It splits the acceptable releases in two, and each half is ranked by the keys that follow, as before. Among several torrents with no seeders, the order is the one of before.
- A plugin's `rank` orders releases of one quality as before, and never lifts a torrent with no seeders above one that is not.
- Where Axis explains a ranking, it says so: the reason a grab records ("Ranked 1 of 2 acceptable, above the next for the other is a torrent with no seeders, which ranks after every other acceptable release, whatever its quality"), the help of **Acceptable under the profile** on the manual search page, the help of **Within a place, take the smaller release first** on the quality profile form, the ranking on **Try a release name**, the profile page's **Rules on the release name** and **Within a place**.

## What does not change

- A torrent whose seeders are not known. It is not the last resort, and it ranks as before against every release but a torrent that reports 0 seeders, which now ranks below it.
- A torrent with 1 seeder or more. There is no new setting for the fewest seeders a torrent needs.
- Usenet releases, but for ranking above a torrent with no seeders.
- What is accepted or rejected: a torrent with no seeders is still acceptable, listed under **Acceptable under the profile**, and a person can grab it by hand.
- Upgrades. Whether a release is better than the file on disk is decided by the profile's upgrade rules, which do not read the ranking; `quality.upgrades` `never` still keeps a file Axis has.
- The database. There is no migration.

## Impact

- Code: `src/quality/axis-quality.h` (`AXIS_QUALITY_KEY_LAST_RESORT`, `AxisQualityKeys.last_resort`), `src/quality/axis-quality-decide.c` (`fill_keys()`, `axis_quality_keys_compare()`, `axis_quality_explain_rank()`), `src/acquire/axis-acquire-search.c` (`same_run()`, `compare_preferred()`, `ask_plugins()`), and the words in `src/web/axis-web-manual.c`, `src/web/axis-web-quality-form.c`, `src/web/axis-web-quality-pages.c` and `src/quality/axis-quality-profile.c`.
- Tests: `tests/test-quality.c`, `tests/test-movies.c`, `tests/fuzz/fuzz-quality-profile.c`.
- Docs: `docs/04-find-and-download-a-movie.md`, `docs/07-add-a-series.md`, `docs/PLUGIN-EVENTS.md`, the decision "Kind of source" in `openspec/project.md`.
- Specs: quality-profiles.
