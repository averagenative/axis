#!/usr/bin/env python3
# make-hardcover-fixtures.py - writes the stand-in Hardcover's answers of
# tests/fixtures/hardcover/ from made-up books
# SPDX-License-Identifier: AGPL-3.0-or-later
#
#   python3 -I tests/tools/make-hardcover-fixtures.py [DIR]   write the files
#   python3 -I tests/tools/make-hardcover-fixtures.py --check [DIR]
#                                   exit 1, naming each file, when a file is
#                                   not exactly what this writes
#
# No answer of the real Hardcover was ever fetched for these: their shape is
# what src/meta/axis-meta-hardcover-assumed.h assumes from Hardcover's
# documentation (its GraphQL schema pages and its sign-in guide), and every
# value is made up here.  Task 1.5 of add-books-module records the real
# shape, and these files change if it differs.
#
#  - The books are made-up ones by made-up people: "The Saltmere Ledger"
#    (9100001), whose paperback and ebook have the ISBNs of the stand-in
#    Open Library's work OL9000001W (tests/fixtures/openlibrary), so the two
#    are one work found twice; "The Copperfen Gate" (9100003), book 3 of
#    "Saltmere Cycle"; an omnibus of books 1 to 3 (9100004), a compilation;
#    and a duplicate of the third (9100099) merged into it (canonical_id).
#  - A followed series and a followed author (stages 4 and 5): the series'
#    books (series-7100001.json) are the first book, "The Brinewater Oath"
#    (9100002, book 2), a novella at 2.5 (9100005), the third book and the
#    omnibus; Ann Example's works (author-8100001.json) are those, a German
#    translation of the first book (9100007) and a summary of it (9100008).
#    Later (the -later files) Hardcover lists a fourth book, "The Saltmere
#    Reckoning" (9100006), first published in 2090, so not out yet; and
#    among her works an older one too, "The Saltmere Letters" (9100009, 2015).
#  - Identifiers are numbers chosen here (books 91000NN, editions 61000NN,
#    people 81000NN, series 71000NN); ISBNs are of the reserved-looking run
#    978-0-00-0000NN-C with their right check digits.
#  - An answer of another shape (work-other-shape.json) has one member of
#    the work of another type than Axis reads: its year as text.  The books
#    of a search with one of another shape (books-other-shape.json) have the
#    omnibus's "compilation" as text: Axis leaves that book out and reads
#    the others.
#  - Errors: a question that no longer fits (errors.json, "validation-failed"),
#    one Hardcover could not answer just now (graphql-busy.json,
#    "postgres-error"), and a token it does not take, answered with a 200 as
#    Hasura does (graphql-invalid-jwt.json, "invalid-jwt").
#  - Covers: the third book's on assets.hardcover.app, the host Axis reads
#    (assumption 12); the omnibus's on another host and the duplicate's over
#    http, which Axis does not read; the first book has none.
#  - A search by an author's name, of two pages: "Gus Mockname", made up
#    here, has 25 works ("Made-up Tale 01" to "Made-up Tale 25", 91003NN).
#    The plain search (search-gus-1.json, search-gus-2.json) finds 28
#    books: three of other people's with the words in their titles (one,
#    9100203, titled "Gus Mockname" exactly) and his 25 in an order of the
#    words alone; the search of the authors' names (author-gus-1.json,
#    author-gus-2.json) finds his 25, most read first, which is not the
#    order of their numbers.  books-gus.json has the 28 briefs.
#
# The files are written in a fixed order with fixed indentation, so running
# this again writes the same bytes; `make check-made-up` runs --check.
#
# It writes files only, runs nothing it reads, and fetches nothing.

import json
import os
import sys

sys.dont_write_bytecode = True

ROOT = os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__))))
DEFAULT_DIR = os.path.join(ROOT, "tests", "fixtures", "hardcover")

ANN = {"id": 8100001, "name": "Ann Example"}
BEA = {"id": 8100002, "name": "Bea Sample"}
CAL = {"id": 8100003, "name": "Cal Placeholder"}

CYCLE = {"id": 7100001, "name": "Saltmere Cycle", "primary_books_count": 5}
TALES = {"id": 7100002, "name": "Made-up Harbour Tales", "primary_books_count": None}

ENGLISH = {"code2": "en", "code3": "eng"}
FRENCH = {"code2": "fr", "code3": "fre"}
GERMAN = {"code2": "de", "code3": "ger"}
HOUSE = {"name": "Made-up House"}


def isbn13(stem):
    """The ISBN-13 of the 12 digits @stem, with its check digit."""
    total = sum(int(d) * (1 if i % 2 == 0 else 3) for i, d in enumerate(stem))
    return stem + str((10 - total % 10) % 10)


def isbn10(stem):
    """The ISBN-10 of the 9 digits @stem, with its check digit."""
    total = sum(int(d) * (10 - i) for i, d in enumerate(stem))
    check = (11 - total % 11) % 11
    return stem + ("X" if check == 10 else str(check))


def credit(person, role=None):
    return {"contribution": role, "author": person}


def place(series, position, details=None, compilation=False, featured=True):
    return {"position": position, "details": details, "compilation": compilation, "featured": featured,
            "series": series}


def edition(number, title, reading_format, edition_format, thirteen=None, ten=None, asin=None, date=None,
            language=ENGLISH, publisher=HOUSE):
    return {"id": 6100000 + number, "isbn_13": thirteen, "isbn_10": ten, "asin": asin, "title": title,
            "edition_format": edition_format, "reading_format_id": reading_format, "release_date": date,
            "language": language, "publisher": publisher}


def cover(url):
    return {"url": url}


def brief(number, title, date, year, people, subtitle=None, compilation=False, partial=False, canonical=None,
          image=None):
    """A book as the search's last question gives it."""
    return {"id": 9100000 + number, "title": title, "subtitle": subtitle, "release_date": date,
            "release_year": year, "compilation": compilation, "is_partial_book": partial,
            "canonical_id": canonical, "image": image, "contributions": people}


def full(book, description, series, editions):
    """A book as books_by_pk gives it."""
    out = dict(book)
    out["description"] = description
    out["book_series"] = series
    out["editions"] = editions
    return out


LEDGER = brief(1, "The Saltmere Ledger", "2019-03-12", 2019, [credit(ANN)])
GATE_COVER = "/editions/6100003/made-up-copperfen-cover.jpg"
GATE = brief(3, "The Copperfen Gate", "2021-04-06", 2021, [credit(ANN), credit(BEA, "Translator"),
                                                          credit(CAL, "Foreword")],
             subtitle="A Saltmere Tale", image=cover("https://assets.hardcover.app" + GATE_COVER))
OMNIBUS = brief(4, "Saltmere Cycle Omnibus", "2022-10-04", 2022, [credit(ANN)], compilation=True,
                image=cover("https://images.example/editions/6100008/omnibus.jpg"))
DUPLICATE = brief(99, "The Copperfen Gate", None, 2021, [credit(ANN)], canonical=9100003,
                  image=cover("http://assets.hardcover.app/editions/6100099/duplicate.jpg"))

# The followed series and author (stages 4 and 5).
OATH = brief(2, "The Brinewater Oath", "2020-02-11", 2020, [credit(ANN)])
INTERLUDE = brief(5, "A Saltmere Interlude", "2020-09-15", 2020, [credit(ANN)])
RECKONING = brief(6, "The Saltmere Reckoning", "2090-05-02", 2090, [credit(ANN)])
GERMAN_LEDGER = brief(7, "Das Saltmere-Kontobuch", "2020-06-01", 2020, [credit(ANN), credit(CAL, "Translator")])
SUMMARY = brief(8, "Summary of The Saltmere Ledger", "2019-05-20", 2019, [credit(ANN)])
LETTERS = brief(9, "The Saltmere Letters", "2015-01-20", 2015, [credit(ANN)])


def member(book, position, details=None, compilation=False):
    """A row of book_series: the place, the series and the book."""
    return {"position": position, "details": details, "compilation": compilation, "series": CYCLE, "book": book}


def series_books(later):
    rows = [member(LEDGER, 1, "1"), member(OATH, 2, "2"), member(INTERLUDE, 2.5, "2.5"), member(GATE, 3, "3"),
            member(OMNIBUS, 1, "1-3", compilation=True)]
    if later:
        rows.insert(4, member(RECKONING, 4, "4"))
    return rows


def languages(book, *codes):
    """A book with its editions' languages, as the author's works give it."""
    out = dict(book)
    out["editions"] = [{"id": 6100100 + 10 * (book["id"] - 9100000) + n, "language": code}
                       for n, code in enumerate(codes)]
    return out


def author_works(later):
    works = [languages(GERMAN_LEDGER, GERMAN), languages(OMNIBUS, ENGLISH), languages(GATE, ENGLISH, FRENCH),
             languages(INTERLUDE, ENGLISH), languages(OATH, ENGLISH), languages(SUMMARY, ENGLISH),
             languages(LEDGER, ENGLISH, None)]
    if later:
        works.insert(0, languages(RECKONING))
        works.append(languages(LETTERS, ENGLISH))
    rows = [{"contribution": None, "book": book} for book in works]
    # Her foreword to a book of another's is not an authorship.
    rows.insert(1, {"contribution": "Foreword", "book": languages(brief(10, "Made-up Harbour Stories", "2018-03-03",
                                                                        2018, [credit(BEA), credit(ANN, "Foreword")]),
                                                                  ENGLISH)})
    return rows


GUS = {"id": 8100010, "name": "Gus Mockname"}
IVY = {"id": 8100011, "name": "Ivy Sample"}
JO = {"id": 8100012, "name": "Jo Example"}
KIT = {"id": 8100013, "name": "Kit Placeholder"}
GUS_WORKS = 25
# His works by how many people read them, most first: tale numbers in an
# order that is not theirs.
GUS_READ = [((rank * 7 + 3) % GUS_WORKS) + 1 for rank in range(GUS_WORKS)]
# The other people's books with his name's words in their titles.
GUS_OTHERS = [
    brief(201, "The Mockname Papers", "2016-02-02", 2016, [credit(IVY)]),
    brief(202, "Gus and the Mockname Fair", "2018-08-08", 2018, [credit(JO)]),
    brief(203, "Gus Mockname", "2020-05-05", 2020, [credit(KIT)]),
]


def gus_tale(number):
    return brief(300 + number, "Made-up Tale %02d" % number, None, 2000 + number, [credit(GUS)],
                 image=cover("https://assets.hardcover.app/editions/%d/made-up-tale.jpg" % (6100300 + number)))


def search_page(ids, found, page):
    """A page of a search: the ids, and Typesense's own answer, of which
    Axis reads the count alone."""
    return {"ids": ids, "results": {"found": found, "out_of": 100000, "page": page, "search_time_ms": 3,
                                    "hits": [{"document": {"id": str(i)}} for i in ids]}}

LEDGER_PAPERBACK = isbn13("978000000001")
LEDGER_EBOOK = isbn13("978000000002")
GATE_PAPERBACK = isbn13("978000000003")
GATE_EBOOK = isbn13("978000000004")


def work_ledger():
    return full(LEDGER, "A made-up first tale of the Saltmere Cycle.", [place(CYCLE, 1, "1")], [
        edition(1, "The Saltmere Ledger", 1, "Paperback", LEDGER_PAPERBACK, isbn10("000000001"),
                date="2019-03-12"),
        edition(2, "The Saltmere Ledger", 4, "Kindle Edition", LEDGER_EBOOK, asin="B000000001",
                date="2019-03-12"),
    ])


def work_gate():
    return full(GATE, "A made-up third tale of the Saltmere Cycle.", [
        place(CYCLE, 3, "3"),
        place(TALES, None, None, featured=False),
    ], [
        edition(3, "The Copperfen Gate", 1, "Paperback", GATE_PAPERBACK, isbn10("000000003"), date="2021-04-06"),
        edition(4, "The Copperfen Gate", 4, "Kindle Edition", GATE_EBOOK, asin="B000000002", date="2021-04-06"),
        edition(5, "The Copperfen Gate", 2, "Audiobook", language=None, publisher=None),
        edition(6, "La Porte de Copperfen", 1, "Paperback", None, None, date="2022-09-01", language=FRENCH,
                publisher={"name": "Made-up Maison"}),
        # The paperback again, under another id: read once.
        edition(7, "The Copperfen Gate", 3, "Paperback", GATE_PAPERBACK, None),
    ])


def work_omnibus():
    return full(OMNIBUS, None, [place(CYCLE, 1, "1-3", compilation=True)], [
        edition(8, "Saltmere Cycle Omnibus", 4, "Ebook", None, None),
    ])


def other_shape():
    work = work_gate()
    work["release_year"] = "2021"
    return work


def data(member, value):
    return {"data": {member: value}}


def fixtures():
    out = {}
    out["work-9100001.json"] = data("books_by_pk", work_ledger())
    out["work-9100003.json"] = data("books_by_pk", work_gate())
    out["work-9100004.json"] = data("books_by_pk", work_omnibus())
    out["work-other-shape.json"] = data("books_by_pk", other_shape())
    out["work-missing.json"] = data("books_by_pk", None)
    # Ids as Typesense keeps them (strings) and as numbers; both are read.
    out["search.json"] = data("search", search_page(["9100003", 9100001, "9100004", "9100099"], 4, 1))
    out["search-empty.json"] = data("search", search_page([], 0, 1))
    out["books.json"] = data("books", [DUPLICATE, OMNIBUS, LEDGER, GATE])
    out["books-other-shape.json"] = data("books", [DUPLICATE, dict(OMNIBUS, compilation="yes"), LEDGER, GATE])
    # The plain search by his name: the titles with his words first, then
    # his works by the words alone (least read first, as the words do not
    # tell them apart), 20 a page.
    by_words = [b["id"] for b in GUS_OTHERS] + [9100300 + n for n in reversed(GUS_READ)]
    total = len(by_words)
    out["search-gus-1.json"] = data("search", search_page(by_words[:20], total, 1))
    out["search-gus-2.json"] = data("search", search_page(by_words[20:], total, 2))
    by_author = [9100300 + n for n in GUS_READ]
    out["author-gus-1.json"] = data("search", search_page(by_author[:20], GUS_WORKS, 1))
    out["author-gus-2.json"] = data("search", search_page(by_author[20:], GUS_WORKS, 2))
    out["books-gus.json"] = data("books", GUS_OTHERS + [gus_tale(n) for n in range(1, GUS_WORKS + 1)])
    out["series-7100001.json"] = data("book_series", series_books(False))
    out["series-7100001-later.json"] = data("book_series", series_books(True))
    out["author-8100001.json"] = data("contributions", author_works(False))
    out["author-8100001-later.json"] = data("contributions", author_works(True))
    out["isbn-9100001.json"] = data("editions", [{"book_id": 9100001}])
    out["isbn-9100003.json"] = data("editions", [{"book_id": 9100003}, {"book_id": 9100003}])
    out["isbn-none.json"] = data("editions", [])
    out["errors.json"] = {"errors": [{"message": "field 'made_up_field' not found in type: 'books'",
                                      "extensions": {"path": "$.selectionSet.books_by_pk", "code": "validation-failed"}}]}
    out["graphql-busy.json"] = {"errors": [{"message": "database query error",
                                            "extensions": {"path": "$", "code": "postgres-error"}}]}
    out["graphql-invalid-jwt.json"] = {"errors": [{"message": "Could not verify JWT: JWTExpired",
                                                   "extensions": {"path": "$", "code": "invalid-jwt"}}]}
    out["device.json"] = {"device_code": "made-up-device-code-0001", "user_code": "WXYZ-2345",
                          "verification_uri": "https://hardcover.app/link",
                          "verification_uri_complete": "https://hardcover.app/link?user_code=WXYZ-2345",
                          "expires_in": 900, "interval": 5}
    # An answer whose addresses are on another host: never shown.
    out["device-elsewhere.json"] = {"device_code": "made-up-device-code-0002", "user_code": "WXYZ-6789",
                                    "verification_uri": "https://link.example/hardcover",
                                    "verification_uri_complete": "https://link.example/hardcover?c=WXYZ-6789",
                                    "expires_in": 900, "interval": 5}
    out["pending.json"] = {"error": "authorization_pending"}
    out["slow-down.json"] = {"error": "slow_down"}
    out["denied.json"] = {"error": "access_denied"}
    out["expired.json"] = {"error": "expired_token"}
    out["invalid-grant.json"] = {"error": "invalid_grant", "error_description": "The refresh token is not valid."}
    out["invalid-token.json"] = {"error": "invalid_token"}
    out["insufficient-scope.json"] = {"error": "insufficient_scope", "scope": "read:catalog"}
    out["capacity.json"] = {"errors": ["request_exceeds_capacity"], "message": "The query asks for too much."}
    return out


def text_of(document):
    return json.dumps(document, ensure_ascii=False, indent=1) + "\n"


def main(argv):
    check = len(argv) > 1 and argv[1] == "--check"
    args = argv[2:] if check else argv[1:]
    if len(args) > 1 or (args and args[0].startswith("-")):
        sys.stderr.write("usage: make-hardcover-fixtures.py [--check] [DIR]\n")
        return 2
    directory = args[0] if args else DEFAULT_DIR
    files = fixtures()
    if check:
        stale = []
        for name, document in files.items():
            path = os.path.join(directory, name)
            try:
                with open(path, "r", encoding="utf-8") as source:
                    same = source.read() == text_of(document)
            except OSError:
                same = False
            if not same:
                stale.append(name)
        present = set(n for n in os.listdir(directory) if n.endswith(".json")) if os.path.isdir(directory) else set()
        stale += sorted(present - set(files))
        for name in stale:
            print("%s: not what tests/tools/make-hardcover-fixtures.py writes" % os.path.join(directory, name))
        return 1 if stale else 0
    os.makedirs(directory, exist_ok=True)
    for name, document in files.items():
        with open(os.path.join(directory, name), "w", encoding="utf-8") as out:
            out.write(text_of(document))
    sys.stderr.write("written: %d files in %s (ISBNs %s %s %s %s)\n" % (len(files), directory, LEDGER_PAPERBACK,
                                                                        LEDGER_EBOOK, GATE_PAPERBACK, GATE_EBOOK))
    return 0


if __name__ == "__main__":
    sys.exit(main(sys.argv))
