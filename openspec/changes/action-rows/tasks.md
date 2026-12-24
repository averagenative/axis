# Tasks: One rule for the buttons and links in a row of actions

Tests use made-up names and addresses only.

## 1. The rule and the helper

- [x] 1.1 `openspec/project.md`: the rule under Conventions, "Pages".
- [x] 1.2 `src/web/axis-web-action-row.c` and `.h`: a row that takes its actions in order with their kind (main, plain, danger) and as a link or a post, puts the dangerous ones last and the first of them apart; a link drawn as a button of a kind; the class of a button of a kind.
- [x] 1.3 `data/web/axis.css`: a link with the class `button` is drawn as the outlined button, filled with `button-primary`, in the warning colour with `button-danger`, small in a table and with `button-small`; `.actions > .actions-apart` sets the dangerous action apart; the heading before a stacked cell wraps (a float in the cell's padding) instead of being cut.

## 2. The pages

- [x] 2.1 Notices (the destinations' row, the removal's page, the Matrix pages' rows; the column "Last answer").
- [x] 2.2 Movies and TV: a title's page (Remove on its own line, in the warning colour), a movie's and a series' row of actions (Files and links first, Give up behind its disclosure in the warning colour and last), a season's row (Delete this season's files last and apart), an episode's row, the settings cards (Remove this movie, Remove this series), the release lists (Grab outlined in every row), the resolve boxes (Clear the blocklist in the warning colour after Search again; Use this profile outlined), the links, numbering and placing pages (the way back drawn as a button), the removal pages (the way back first, both removals in the warning colour), the deletion pages of a season and of a series on disk, "Add with options" as a button.
- [x] 2.3 The manual search pages of movies, TV and books (the last automatic search's releases as a button; Grab this one outlined in every row).
- [x] 2.4 Imports, Downloads, Leftovers, Duplicates, a file's page (the deletions in the warning colour; the downloads' row with what can be undone first; Import this file outlined beside Import anyway).
- [x] 2.5 Requests (Approve and Try adding it again outlined in the list, filled on a request's own page; Request outlined in the lists of books), Users (Request limits as a button).
- [x] 2.6 Books: the import folder (a row by the rule; the deletions of many in the warning colour), its duplicates, book sources (one main button a card; Switch off outlined; the key's removal in the warning colour), IRC (a trusted server's Remove in the warning colour; Switch IRC off outlined), Calibre (Choose the book as a button).
- [x] 2.7 Disks and library folders (the disk's row, the removal pages, Remove in the tables), the setup guide (the links to an indexer's or a client's page as buttons), indexers (Check and Add an indexer as buttons, Remove definition in the warning colour, Add the indexer outlined in the lists, the Jackett list outlined), download clients (a mapping's Remove in the warning colour; Save outlined in the setup guide's list), quality and conversion profiles (Edit as a button; one main button a card), player compatibility (a path mapping's Remove in the warning colour), identify (Confirm and Keep this link outlined in the review list), workers (Measure and Revoke in a row, Revoke in the warning colour; Attach a worker the card's main button), conversion runs (Switch standing off in the warning colour: it cannot be switched on again), plugins (Approve filled; Try again, Compile again and Switch it off in a row, outlined; a stored value's removal in the warning colour), jobs, Needs attention and Discover (the quiet look replaced by the outlined one).
- [x] 2.9 After the owner's look at a movie's page on a phone (2026-12-24): one wrap rule for every row in `data/web/axis.css` (from the left, one gap, the wider gap before the dangerous action carried by the action before it; the `margin-left: auto` of `.film-actions > .actions-apart` and of the setup guide's way on, on a phone, removed); a movie's and a series' page with Movie settings or Series settings first in the row (named for the card, the owner's exception to a verb) and Remove last in it, no link beside the mark; the mark and its words wrap instead of squeezing; the disclosure that confirms Give up drawn in the warning colour (its rule came before the one it overrides); a season's box and button wrap inside the card; a season's two links as small as its buttons; a form's button keeps its own width.
- [x] 2.8 Looked at and left as they are: the request portal's pages (one main button a page, no destructive action); the header's Log out; the presets of Settings (a choice, not a row); the quality profile form's Up, Down, Equal to above and Remove (controls of the form being edited); rows of navigation links only (pagers, the setup guide's Next, Duplicates' names).

## 3. Tests

- [x] 3.1 `tests/axis-test-actions.c`: the check of the rule, run by `axis_test_web_request()` on every whole page; with `AXIS_TEST_ACTIONS_SURVEY` set to a folder it writes what it finds there instead of failing.
- [x] 3.2 `tests/test-web-actions.c`: the helper's order, looks and small box; each break of the rule found; what keeps it passes.
- [x] 3.3 `tests/test-web-tv.c`: the season's deletion link expected with its classes.
- [x] 3.5 `tests/axis-test-actions.c`: a link to `#settings` is first in its row; a title's state line holds no link to a card of its page. `tests/test-web-movies.c`, `tests/test-web-tv.c`: Movie settings or Series settings first, Remove last.
- [x] 3.4 Every `test-web-*` program and `test-portal*` run under `tests/with-postgres.sh`.

## 4. Documents and images

- [x] 4.1 `docs/images/`: the guide's images that show a changed row taken again with `tests/tools/axis-guide-images.sh` (02-add-disk, 05-leftovers, 06-identify-tv, 07-series, 11-workers, 19-attention, 24-plugin, 24-plugins); their rows in `docs/SCREENSHOTS.md` still hold. `docs/26-get-notices-outside-axis.md`: the column is called Last answer.
- [x] 4.3 `docs/04-find-and-download-a-movie.md`, `docs/07-add-a-series.md`: Movie settings or Series settings and Remove in the row; `07-series.png` and `11-workers.png` taken again.
- [x] 4.2 Before and after screenshots at 1400 and 400 pixels of the pages the brief names, outside the repository.
