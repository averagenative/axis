-- 20261217025830_books_in_hand.sql - each person's switch "May read and
-- send books", and each person's place in a book read in the browser
-- SPDX-License-Identifier: AGPL-3.0-or-later
--
-- (add-books-module, stage 2b, the reader's part: design.md, sections 6c,
-- "What is stored", and 6d, "The place kept".)  The design names one
-- migration, books_in_hand, for everything stage 2b stores; the reader is
-- built before the mail client, so this migration holds the reader's part
-- only, and the mail client's tables (book_device, book_send,
-- book_send_wish, book_mail_status and the new kinds of book_event) come in
-- a migration of their own when it is built.
--
--  - app_user.books_in_hand: whether a user may read books in the browser,
--    download a book's file and (once the mail client is built) send books
--    (question A4).  An administrator may always; a requester never, which
--    the web shell decides by the role whatever this column says.  Off for
--    every person until an administrator turns it on.
--  - book_place: where each person is in a book they read in the browser:
--    the book's file it was in (so that a place in another file of the book
--    starts again), the item of the spine (1 to 5,000) and the page of it
--    (1 to 200).  One row a person and book.  It goes with its person and
--    with its book; a file that is no longer there leaves the place without
--    its file.
--
-- On a live database: one transaction.  The new column has a constant
-- default, so adding it rewrites nothing; it holds an exclusive lock on
-- app_user (a few rows) until the commit.  The new table's references hold
-- writes to app_user, book and book_file until then too.

ALTER TABLE app_user ADD COLUMN books_in_hand boolean NOT NULL DEFAULT false;

CREATE TABLE book_place (
	user_id      bigint      NOT NULL REFERENCES app_user (id) ON DELETE CASCADE,
	book_id      bigint      NOT NULL REFERENCES book (id) ON DELETE CASCADE,
	book_file_id bigint      REFERENCES book_file (id) ON DELETE SET NULL,
	item         integer     NOT NULL,
	page         integer     NOT NULL,
	updated_at   timestamptz NOT NULL DEFAULT now(),

	PRIMARY KEY (user_id, book_id),
	CONSTRAINT book_place_item CHECK (item BETWEEN 1 AND 5000),
	CONSTRAINT book_place_page CHECK (page BETWEEN 1 AND 200)
);

CREATE INDEX book_place_book_idx ON book_place (book_id);
CREATE INDEX book_place_file_idx ON book_place (book_file_id);
