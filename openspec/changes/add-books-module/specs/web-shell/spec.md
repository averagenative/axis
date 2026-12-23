# web-shell Specification (delta)

## ADDED Requirements

### Requirement: Books is a media type under Media
When the Books module is on, Media's second row SHALL name Books after Movies and TV, and Books' third row SHALL list its pages in this order: All, Wanted, Series, Authors, History, and for administrators Format profiles, Sending books, Book sources, Import folder (while an import folder exists) and Calibre library (while a Calibre library exists). Wherever the interface names the type (navigation, headings, the search's kind and its results' tabs, the dashboard and its checklist, form labels) it SHALL call it Books; running sentences SHALL use plain nouns such as "book", "author" and "series". The header's search SHALL give a Books tab of results while the module is on.

#### Scenario: Three media types
- **WHEN** the movies, TV and Books modules are on and a book's page is open
- **THEN** Media's second row reads Movies, TV, Books with Books marked, and the third row lists Books' pages

#### Scenario: A checklist item
- **WHEN** a book is added and no Books library folder exists
- **THEN** the dashboard's card "Still needed before Axis can download" has the item "A library folder for Books"

### Requirement: A page of a module that is switched off says so to an administrator
A page of a module that is switched off SHALL answer 404 to everyone. When a signed-in administrator opens such a page with GET, the answer SHALL say which module is switched off and link to Modules (`/admin/modules`), where it is switched on. Anyone else, and any other method, SHALL get the answer of an address that does not exist, word for word, so that a person who is not an administrator learns nothing of which modules exist.

#### Scenario: A page of a module that is switched off
- **WHEN** the Books module is switched off and an administrator follows a link to `/books/details`
- **THEN** the answer is 404, it says "The Books module is switched off.", and it links to Modules

#### Scenario: Someone who is not an administrator
- **WHEN** the Books module is switched off and a user who is not an administrator, or nobody logged in, opens `/books/details`
- **THEN** the answer is what an address that does not exist answers, word for word, and it names no module

### Requirement: A page that asks for something of an outside service says where to get it
Wherever a page asks a person for a key, an account, an address or an approval of an outside service, the page SHALL name where the person gets it and SHALL link straight to that page of the service, or, when the service has no stable address for that page, SHALL write out the steps. A link SHALL be an address that Axis's code holds, or one made from the host that an administrator set for a source, and SHALL carry nothing of the installation: no key, token, user name or address of Axis. Where the service asks for something that costs money, such as a paid membership, the page SHALL say so.

#### Scenario: A Kindle's address
- **WHEN** a person adds a device address on their account page
- **THEN** the page writes out the steps to where Amazon shows a Kindle's address and to its approved senders list, shows the address that Axis sends from to be added there, and links to no page of Amazon's

#### Scenario: An app password
- **WHEN** an administrator opens the SMTP settings on Sending books
- **THEN** the password's field says that a Gmail account takes an app password, recommends a Gmail account made only for Axis's sending, writes out the steps, and links to the App passwords page of the Google Account

#### Scenario: Hardcover's authorised applications
- **WHEN** an administrator opens the Book details page while Axis is signed in to Hardcover
- **THEN** the page links to the page of Hardcover where an authorised application is revoked, or writes out the steps

#### Scenario: An IRC network
- **WHEN** an administrator opens the row of the IRC source on Book sources
- **THEN** it names the network and the channel, links to the network's own rules, says that the channel's rules are in its topic and shows the topic when Axis has read it, and says that everyone in the channel sees the nickname and the titles asked for, that others there may see the internet address or a part of it, and that the bot that gives a file always sees it

#### Scenario: Two administrators with the card of IRC
- **WHEN** one administrator saves another nickname, List bot or daily number, and a second saves the form of a page that was opened before
- **THEN** nothing of the second is saved, and the page says that the settings were changed and shows them as they are now
