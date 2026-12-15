-- 20261215214053_books_hardcover.sql - a work's series, a book's cover from
-- the second provider, and the sign-in to a books provider
-- SPDX-License-Identifier: AGPL-3.0-or-later
--
-- (add-books-module, stage 1a, the Hardcover part.)  Three things Hardcover
-- brings that the catalogue of 20261215195804_books_catalogue.sql has no
-- place for:
--
--  - A work's place in its series.  A series is meta_book_series, known under
--    each provider's key (meta_book_series_key), with the number of works its
--    provider counts in it; a work's place is meta_book_series_member: the
--    position as the provider writes it ("3", "2.5", "0", "1-3" for a
--    compilation), the first number of it for sorting, and whether the work
--    is a main book (a whole number, neither a compilation nor a part of a
--    book).  design.md had these two tables in stage 4's migration; a work's
--    series is part of its record from the first stage that reads one.
--  - A book's cover from a provider that is not its record's.  Open Library
--    gives the covers of works Hardcover's record made: poster_provider names
--    whose image poster_ref is; NULL is the record's provider, as for every
--    film and series.
--  - The sign-in (meta_signin): when the present sign-in was made, a renewal
--    of the refresh token under way, and how the last one ended when it ended
--    without a person.  No token is in it: the refresh token is a secret
--    setting, the access token is in memory only.  A renewal under way when
--    the daemon stopped means the token being renewed may have been spent:
--    the sign-in is then lost, and the Book details page says so.
--
-- Safe on a live database: meta_title gains one column without a default
-- and a check added NOT VALID, then validated (a read of the table under a
-- lock that lets reads and writes go on); everything else is new.

ALTER TABLE meta_title ADD COLUMN poster_provider text;
ALTER TABLE meta_title ADD CONSTRAINT meta_title_poster_provider CHECK (poster_provider IS NULL
	OR (poster_provider ~ '^[a-z][a-z0-9]{0,15}$' AND kind = 'book' AND poster_ref IS NOT NULL)) NOT VALID;
ALTER TABLE meta_title VALIDATE CONSTRAINT meta_title_poster_provider;

-- One series of books, as the providers name it.
CREATE TABLE meta_book_series (
	id         bigint      GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
	name       text        NOT NULL,
	-- How many works its provider counts in it (its main books), when known.
	works      integer,
	fetched_at timestamptz NOT NULL DEFAULT now(),
	created_at timestamptz NOT NULL DEFAULT now(),

	CONSTRAINT meta_book_series_name CHECK (char_length(name) BETWEEN 1 AND 500),
	CONSTRAINT meta_book_series_works CHECK (works IS NULL OR works BETWEEN 0 AND 100000)
);

-- A series' key at a provider (the scheme is the provider's name).
CREATE TABLE meta_book_series_key (
	scheme    text   NOT NULL,
	value     text   NOT NULL,
	series_id bigint NOT NULL REFERENCES meta_book_series (id) ON DELETE CASCADE,

	PRIMARY KEY (scheme, value),
	CONSTRAINT meta_book_series_key_scheme CHECK (scheme ~ '^[a-z][a-z0-9]{1,15}$'),
	CONSTRAINT meta_book_series_key_value CHECK (value ~ '^[A-Za-z0-9]{1,24}$')
);

CREATE INDEX meta_book_series_key_series ON meta_book_series_key (series_id);

-- A work's place in a series.  A work may be in several.
CREATE TABLE meta_book_series_member (
	series_id bigint  NOT NULL REFERENCES meta_book_series (id) ON DELETE CASCADE,
	title_id  bigint  NOT NULL REFERENCES meta_title (id) ON DELETE CASCADE,
	position  text,
	sort_key  numeric,
	main      boolean NOT NULL DEFAULT false,

	PRIMARY KEY (series_id, title_id),
	CONSTRAINT meta_book_series_member_position CHECK (position IS NULL
		OR position ~ '^[0-9]{1,5}(\.[0-9]{1,3})?(-[0-9]{1,5}(\.[0-9]{1,3})?)?$'),
	CONSTRAINT meta_book_series_member_sort CHECK (sort_key IS NULL OR sort_key BETWEEN 0 AND 100000)
);

CREATE INDEX meta_book_series_member_title ON meta_book_series_member (title_id);

-- The sign-in to a provider that Axis signs in to (Hardcover).
CREATE TABLE meta_signin (
	provider       text        PRIMARY KEY,
	-- When the present sign-in was made; NULL: none.
	signed_in_at   timestamptz,
	-- A renewal of the refresh token is under way: its token was taken out
	-- of the store before it was sent.
	renewing_since timestamptz,
	-- How the last sign-in ended, when it ended without a person: the
	-- provider refused the refresh token, or a renewal's answer was lost.
	ended_at       timestamptz,
	ended_why      text,
	updated_at     timestamptz NOT NULL DEFAULT now(),

	CONSTRAINT meta_signin_provider CHECK (provider ~ '^[a-z][a-z0-9]{0,15}$'),
	CONSTRAINT meta_signin_ended CHECK ((ended_at IS NULL) = (ended_why IS NULL)
		AND (ended_why IS NULL OR ended_why IN ('refused', 'lost')))
);
