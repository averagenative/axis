# Direct sources of books

What a site of the kind that a shipped definition reads answers, for
`tests/test-books-sources.c`. The pages are made up: they have the elements,
attributes and cells that a real site had on 2026-12-22, and nothing else of
it. Every title, name, number, checksum and host in them is invented, and what
the definition does not read (styles, scripts, advertisements) is cut to a
line of its kind. The ones of Project Gutenberg and Standard Ebooks were made
without an answer of the site: see below.

| File | What it stands for |
| --- | --- |
| `library-genesis-search.html` | The answer to a search: the tabs with their counts, and the table of files. |
| `library-genesis-download.html` | A file's download page, with its one link. |
| `project-gutenberg-search.xml` | The answer of the catalog feed to a search: entries for books, among them one whose content is no author and one without content, and entries that are no books. |
| `standard-ebooks-search.xhtml` | The page of a search, with a translator in one path, two authors in another, and one path that leads out of the books, which is this file's own. |

The test puts the checksum and the size of its own file in the place of
`@MD5@` and `@SIZE@`.

One thing in the search page was not seen in an answer, and is written as the
notes of other programs tell of it: the row of five cells. Seen on 2026-12-22,
and made up here in the same shape: the ISBNs of more than one edition beside a
title, a series before a title, a search that finds nothing, and the download
page of a file that the site does not have (an alert on a page that answers
200). The tests make the last two in their own text.

Nothing was asked of Project Gutenberg or Standard Ebooks for the other two.
The feed has the form that the site's public software writes, described in words
and not copied, and the page has the elements and attributes that were read on
the site's search page on 2026-12-23. What a search without a hit answers wasn't
seen at either: the tests make one of the least that it can be.
