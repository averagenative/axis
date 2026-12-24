# One rule for the buttons and links in a row of actions

## Why

On the Notices page, one row of a destination held two underlined links (Change, Remove) and two boxed buttons (Send a test, Switch off), and on a phone the heading of a column was cut ("What it last an..."). Other pages had the same mix: a row of buttons with a link at its end, a link that deletes drawn like one that opens a page, a dangerous button before a harmless one, and lists where every row had a filled button. The owner asked for "a cohesive design decision on buttons/links for pages like this" and agreed to the rule below.

## What changes

- **One look for what can be pressed in a row.** Everything that can be pressed in a row of actions is drawn as a button, whether it opens a form on another page (a link, a GET) or acts at once (a post). A link that is an action stays an `<a>`, with the class `button` that draws it as one. Underlined links stay for navigation inside text and for a name that opens its thing.
- **Three looks, each with one meaning.** Filled (`button-primary`): the one main action of a page or a card, at most one in a card. Outlined: every other action. Outlined in the warning colour (`button-danger`): what deletes or cannot be undone. The quiet look leaves the rows.
- **One order.** In a row: what edits first, then what is done to the thing, and the destructive action last, set a little apart (`actions-apart`), so that it is not pressed by accident on a phone.
- **Confirmation as it is.** A destructive action goes to its confirmation page where it has one; a reversible one acts at once. No action's address, method or confirmation changes.
- **Labels never cut.** A label is a verb, but for a button that opens a settings page or card, which may be named for it to save room ("Movie settings", "Series settings", "Book settings"; the owner's exception). On a phone, a heading before a cell of a stacked table wraps instead of being cut with an ellipsis, and the Notices column is renamed **Last answer**.
- **One way to make a row.** `src/web/axis-web-action-row.h`: a row takes its actions in order, each with its kind (main, plain, danger) and as a link or a post, and writes them by the rule. A page's single action link outside a row is made by the same file.
- **A test that holds it.** Every whole page that a web test fetches is checked: no row mixes a bare link with buttons, a destructive action is last and carries the danger class, and a card holds at most one main button.

## What does not change

- What any action does, its address, its method and its confirmation page.
- The request portal's pages, which keep their own stylesheet: they hold one main button a page and no destructive action, and are checked by the same test.

## Impact

- Capabilities: `web-shell`.
- Code: `src/web/axis-web-action-row.c` and `.h` (new), `data/web/axis.css`, and the pages of `src/web/` and `src/modules/` that have rows of actions.
- Tests: `tests/axis-test-actions.c` and `.h` (the check, run by `tests/axis-test-web.c` on every page), `tests/test-web-actions.c` (new), `tests/test-web-tv.c` (one expected markup).
- Documents: `openspec/project.md` (the rule, under Conventions), `docs/26-get-notices-outside-axis.md` (the column's new name), and the guide's images that show a changed row (`docs/images/`).
