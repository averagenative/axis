# The stray-download check for series

## Why

When a film's download is in flight and a person chooses another release, the confirmation checks first whether another download of the film is still at a download client that no grab follows. If one is, it offers no replace and links to the Downloads page, because Axis grabs nothing for the film while that download is there, and a replace would end the download in flight and then send nothing.

A series had no such check. A download of a series that no grab followed any more (one that Axis gave up on and whose removal was recorded as done while it stayed at the client, for example) did not stop a replace or a grab. The series' page said "nothing else is grabbed for it until it is gone", and that was not true.

## What changes

- A series' claim is refused while a download of the series is still at a client and none of the series' grabs follows it, as a film's is. A season pack's one download is followed by its one grab, whatever number of episodes it serves, so it is never a stray.
- The confirmation of a grab by hand for a series names such a download, in the words used for a film ("another download of the series is still at a download client"), offers no replace and links to the Downloads page. When no grab of the series is in flight at all, the confirmation says that a download of the series is still at a download client and that Axis does not grab it again while that one is there.
- The check is one query, shared by both modules' confirmations (`stray_download()` in the acquire layer); a series' claim asks the same question in its own tables.

## What does not change

- The database. There is no migration.
- A film's check, its wording and its page.
- What counts as in flight for an episode: an open grab, or a closed one whose download is still being removed.

## Impact

- Code: `src/acquire/axis-acquire-replace.c`, `src/modules/tv/axis-tv-search.c`.
- Behavior: an installation with such a download of a series sees a refusal where a replace or a grab went through before. Removing the download on the Downloads page ends it.
- Specs: tv.
