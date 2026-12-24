## ADDED Requirements

### Requirement: A row of actions has one look and one order
Everything that can be pressed in a row of actions SHALL look like a button, whether it is a link that opens another page or a form that posts; such a link SHALL stay a link, drawn as a button. A link drawn as text SHALL be only navigation inside text or a name that opens its thing, and no row SHALL mix such a link with buttons. An action SHALL have one of three looks: filled for the one main action of a page or card, of which a card SHALL hold at most one; outlined for every other action; outlined in the warning colour for an action that deletes or cannot be undone. In a row, the actions SHALL come in one order: what edits the thing first, then what is done to it, and an action in the warning colour last, set apart from the others. A row that does not fit its width SHALL wrap from the left, with one gap between buttons and the same gap between lines; no button SHALL be spread to or pushed against the far edge, and the action set apart SHALL be set apart by a wider gap before it, starting at the left edge when it starts a line. On a title's page, the way to its settings card SHALL be the first button of its row of actions, named for the card in sentence case ("Movie settings", "Series settings", "Book settings"), the one kind of button whose label MAY be a name rather than a verb, and the same for a person who can only look; and the line with the title's mark SHALL hold its mark and its words only. A destructive action SHALL keep its confirmation page where it has one, and a reversible action SHALL act at once; no action's address, method or confirmation SHALL change for its look. The pages SHALL make their rows by one helper of the web shell, which takes the actions in order with their kind.

#### Scenario: Notices
- **WHEN** an administrator opens the Notices page with a destination set up
- **THEN** the destination's row has Change, Send a test, Switch off and Remove, all drawn as buttons, in that order: Change a link to its form, Send a test and Switch off posts, and Remove, a link to its confirmation page, last, apart and in the warning colour

#### Scenario: A movie's page on a phone
- **WHEN** an administrator opens a movie's page at 400 pixels while it downloads
- **THEN** the mark and "Quality profile: ..." are each on a line of their own width, and the row under them is Movie settings, Files and links, the search's button, Manual search, Give up on this download and Remove, wrapped from the left with even gaps, the last two in the warning colour, none of them alone at the right edge

#### Scenario: Override
- **WHEN** a release can be grabbed against the profile's verdict
- **THEN** the action, "Grab it anyway", is a button

#### Scenario: A list of releases
- **WHEN** a movie's search found several releases that its profile accepts
- **THEN** each row's Grab is an outlined button, and the card holds no filled one

#### Scenario: A confirmation page
- **WHEN** an administrator opens the page that removes a disk
- **THEN** its way back, Cancel, is drawn as a button first, and "Remove this disk from Axis", in the warning colour, comes after it

#### Scenario: Every page the tests fetch
- **WHEN** a web test fetches a whole page
- **THEN** no row of actions on it has a bare link beside a button, no action comes after one in the warning colour in its row, every action whose label starts with a word that deletes (Remove, Delete, Cancel the run, Clear the blocklist and the like) is in the warning colour, no card holds more than one filled button, a link to the page's settings card is the first action of its row, and no title's state line holds a link to a card of its page

## MODIFIED Requirements

### Requirement: Names and details have room on a phone
On a screen at most 40rem wide, a data table's rows SHALL be stacked: each row a block with its first cell and its state on its first line (a short first cell keeps the name beside it), a progress bar next when it has one, then every other cell after its column's heading, then its buttons; no table SHALL scroll sideways, and no table SHALL be laid out any differently on a wider screen. For this every body cell of a column with a heading SHALL carry the heading as its label. A heading longer than the room before its cell SHALL wrap, and SHALL NOT be cut with an ellipsis.

#### Scenario: A phone
- **WHEN** the Downloads page is shown at 390 pixels
- **THEN** each download shows its name and state on its first line, its progress next, and its client, size, speed and time left each after its heading, and no part of it is off the screen

#### Scenario: Labels
- **WHEN** any page with a data table is rendered
- **THEN** every body cell of a column with a heading carries the heading as its label, and a cell across columns or under an empty heading carries none, also in a row rendered on its own as a live update

#### Scenario: A long heading
- **WHEN** the Notices page is shown at 400 pixels with a destination set up
- **THEN** the heading before each of the destination's cells is whole, on two lines if it needs them, and the column of what it last answered is headed "Last answer"

#### Scenario: A desktop
- **WHEN** the same table is shown at 1280 or 1440 pixels
- **THEN** its columns are where they were

## REMOVED Requirements

### Requirement: Row actions look like actions
**Reason**: Replaced by "A row of actions has one look and one order", which holds its scenario ("Grab it anyway" is a button) and says the same of every row, not only a table's.
**Migration**: None; the new requirement is stricter.
