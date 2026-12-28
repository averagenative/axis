# What a person has first in the search, and a book's page that reads well

## Why

The owner searched for a book that was in the library, and found four things wrong:

- The book's card opened the catalogue's title page. The way from there to the book in Books was a link drawn like a badge ("In library") beside a real badge ("Available").
- The results showed what is in the library among everything else, in the provider's order: "is there a better way to browse our actual collection?"
- A book's description was in the header of its page, beside the cover, as wide as the page and as long as the provider wrote it. Markdown's marks around bold words were printed.
- The subtitle was printed under a heading that ended with it.

## What changes

- **What a person has comes first.** Each kind's results start with **In your library**, the titles with a file, and the others follow under a heading of their own. The counts of the tabs stay, and no provider is asked for it: the modules know from their own tables. The section is in each kind and not one above all kinds, because the books of **All** arrive after the movies and TV: one section above would change under the person's eyes.
- **A card opens the thing itself.** The card of a book or an album that Axis manages opens its page in Books or Music, and that of a series that Axis manages or has on disk opens its page in TV, with a way back to the results. Its state on the card is a label.
- **One button on the title page.** The title page of such a book, album or series has one filled button on a line of its own, **Open in your library** (**Open in Books**, **Open in Music** or **Open in TV** when there is no file yet). The states beside it are labels.
- **The description opens the card.** On both of a book's pages the description is the first part of the card below the header, at the width of text. A long one is cut after six lines, with **Show all**, which needs no script. Marks of bold and emphasis become bold and emphasis; everything else a provider wrote stays text.
- **The subtitle once.** It has a line of its own only when the heading does not end with it.

## What does not change

- The header of a movie's and a series' title page, with its overview, and where a movie's card leads: a movie has no page but its title page.
- What is asked of a provider, and when.

## Left out

- **Covers for results without one.** Hardcover's image of the book is empty for these books in both of its answers, the search's and the details'. Another source for them, such as an edition's image or Open Library by ISBN, has to be verified first.

## Impact

- Capabilities: `web-shell`.
- Code: `src/web/axis-web-description.c` and `.h` (new); the search page, the title page, the title actions and the way back in `src/web/`; the web parts of Books, Music, Movies and TV; `data/web/axis.css`.
- Documents: guide pages 04, 07, 16, 29 and 39.
