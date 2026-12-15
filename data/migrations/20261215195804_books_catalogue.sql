-- 20261215195804_books_catalogue.sql - the metadata kind book, a work's
-- people and editions, and the Books module's books, format profiles and
-- history
-- SPDX-License-Identifier: AGPL-3.0-or-later
--
-- (add-books-module, stage 1a.)  A book is a title of the kind 'book' in
-- meta_title: one work, never an edition.  Its subtitle, how precise its
-- first publication date (release_date) is, and whether its provider marks
-- it a compilation or a part of a book are columns of its own there.  Its
-- people are meta_book_credit rows in the provider's order, each naming a
-- meta_book_author, an author known under each provider's key
-- (meta_book_author_key).  Its editions are meta_book_edition rows, evidence
-- only: each with its ISBN-13 (one edition an ISBN, whatever work holds it),
-- ISBN-10, ASIN, the title as printed, language, format family, publisher
-- and date, and its keys at each provider (meta_book_edition_key).  A work
-- found again by an ISBN of one of its editions is the same title.
--
-- What a person manages is the module's: book (one managed work, unique,
-- with its format profile and its Books library folder), book_profile (the
-- format profiles, the two built-in ones written here) and book_event (what
-- Axis did, for History).  A book follows its title when two records of it
-- merge, as a film does.
--
-- Safe on a live database: the three kind checks are dropped and added NOT
-- VALID, then validated (a read of each table under a lock that lets reads
-- and writes go on); the four columns of meta_title have constant defaults
-- or none, so no row is rewritten; everything else is new.

ALTER TABLE meta_title DROP CONSTRAINT meta_title_kind;
ALTER TABLE meta_title ADD CONSTRAINT meta_title_kind CHECK (kind IN ('film', 'series', 'book')) NOT VALID;
ALTER TABLE meta_title VALIDATE CONSTRAINT meta_title_kind;
ALTER TABLE meta_external_id DROP CONSTRAINT meta_external_id_kind;
ALTER TABLE meta_external_id ADD CONSTRAINT meta_external_id_kind CHECK (kind IN ('film', 'series', 'book')) NOT VALID;
ALTER TABLE meta_external_id VALIDATE CONSTRAINT meta_external_id_kind;
ALTER TABLE meta_search DROP CONSTRAINT meta_search_kind;
ALTER TABLE meta_search ADD CONSTRAINT meta_search_kind CHECK (kind IN ('film', 'series', 'book')) NOT VALID;
ALTER TABLE meta_search VALIDATE CONSTRAINT meta_search_kind;

-- A book's own facts (NULL and false for a film or a series).
ALTER TABLE meta_title ADD COLUMN subtitle text;
ALTER TABLE meta_title ADD COLUMN date_precision text;
ALTER TABLE meta_title ADD COLUMN compilation boolean NOT NULL DEFAULT false;
ALTER TABLE meta_title ADD COLUMN partial_book boolean NOT NULL DEFAULT false;
ALTER TABLE meta_title ADD CONSTRAINT meta_title_book_facts CHECK ((subtitle IS NULL
	OR char_length(subtitle) BETWEEN 1 AND 500) AND (date_precision IS NULL
	OR date_precision IN ('day', 'month', 'year')));

-- One author, as the providers name them.
CREATE TABLE meta_book_author (
	id         bigint      GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
	name       text        NOT NULL,
	sort_name  text,
	photo_ref  text,
	fetched_at timestamptz NOT NULL DEFAULT now(),
	created_at timestamptz NOT NULL DEFAULT now(),

	CONSTRAINT meta_book_author_texts CHECK (char_length(name) BETWEEN 1 AND 200
		AND (sort_name IS NULL OR char_length(sort_name) BETWEEN 1 AND 200)),
	CONSTRAINT meta_book_author_photo CHECK (photo_ref IS NULL OR photo_ref ~ '^/[A-Za-z0-9._/-]{1,199}$')
);

-- An author's key at a provider (the scheme is the provider's name).
CREATE TABLE meta_book_author_key (
	scheme    text   NOT NULL,
	value     text   NOT NULL,
	author_id bigint NOT NULL REFERENCES meta_book_author (id) ON DELETE CASCADE,

	PRIMARY KEY (scheme, value),
	CONSTRAINT meta_book_author_key_scheme CHECK (scheme ~ '^[a-z][a-z0-9]{1,15}$'),
	CONSTRAINT meta_book_author_key_value CHECK (value ~ '^[A-Za-z0-9]{1,24}$')
);

CREATE INDEX meta_book_author_key_author ON meta_book_author_key (author_id);

-- A work's people, in the provider's order: the first author is the one a
-- book is filed under.
CREATE TABLE meta_book_credit (
	title_id  bigint  NOT NULL REFERENCES meta_title (id) ON DELETE CASCADE,
	position  integer NOT NULL,
	author_id bigint  NOT NULL REFERENCES meta_book_author (id) ON DELETE CASCADE,
	role      text    NOT NULL,

	PRIMARY KEY (title_id, position),
	CONSTRAINT meta_book_credit_position CHECK (position BETWEEN 0 AND 99),
	CONSTRAINT meta_book_credit_role CHECK (role IN ('author', 'editor', 'translator', 'illustrator', 'contributor'))
);

CREATE INDEX meta_book_credit_author ON meta_book_credit (author_id);

-- One edition of a work: evidence for matching and identification only.
CREATE TABLE meta_book_edition (
	id             bigint      GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
	title_id       bigint      NOT NULL REFERENCES meta_title (id) ON DELETE CASCADE,
	isbn13         text,
	isbn10         text,
	asin           text,
	title          text,
	language       text,
	format         text,
	publisher      text,
	published      date,
	date_precision text,
	fetched_at     timestamptz NOT NULL DEFAULT now(),

	CONSTRAINT meta_book_edition_isbn13_unique UNIQUE (isbn13),
	CONSTRAINT meta_book_edition_codes CHECK ((isbn13 IS NULL OR isbn13 ~ '^97[89][0-9]{10}$')
		AND (isbn10 IS NULL OR isbn10 ~ '^[0-9]{9}[0-9X]$')
		AND (asin IS NULL OR asin ~ '^[0-9A-Z]{10}$')
		AND (language IS NULL OR language ~ '^[a-z]{2,3}$')),
	CONSTRAINT meta_book_edition_texts CHECK ((title IS NULL OR char_length(title) BETWEEN 1 AND 500)
		AND (publisher IS NULL OR char_length(publisher) BETWEEN 1 AND 200)),
	CONSTRAINT meta_book_edition_format CHECK (format IS NULL OR format IN ('ebook', 'print', 'audio')),
	CONSTRAINT meta_book_edition_precision CHECK (date_precision IS NULL OR date_precision IN ('day', 'month', 'year'))
);

CREATE INDEX meta_book_edition_title ON meta_book_edition (title_id);

-- An edition's key at a provider.
CREATE TABLE meta_book_edition_key (
	scheme     text   NOT NULL,
	value      text   NOT NULL,
	edition_id bigint NOT NULL REFERENCES meta_book_edition (id) ON DELETE CASCADE,

	PRIMARY KEY (scheme, value),
	CONSTRAINT meta_book_edition_key_scheme CHECK (scheme ~ '^[a-z][a-z0-9]{1,15}$'),
	CONSTRAINT meta_book_edition_key_value CHECK (value ~ '^[A-Za-z0-9]{1,24}$')
);

CREATE INDEX meta_book_edition_key_edition ON meta_book_edition_key (edition_id);

-- A format profile: the formats a book is taken in, in order of preference
-- ("epub", "azw3", "mobi", "pdf"), whether a release that names no format
-- is taken (after every named one), the languages taken (empty: any), the
-- largest release in bytes, whether a retail release is preferred within a
-- place, and words a release's name must not have.  The built-in ones can
-- be copied, not changed (stage 1b).
CREATE TABLE book_profile (
	id            bigint      GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
	name          text        NOT NULL,
	formats       text[]      NOT NULL,
	unstated_ok   boolean     NOT NULL DEFAULT false,
	languages     text[]      NOT NULL DEFAULT '{}',
	max_bytes     bigint      NOT NULL DEFAULT 52428800,
	prefer_retail boolean     NOT NULL DEFAULT true,
	refused_words text[]      NOT NULL DEFAULT '{}',
	built_in      boolean     NOT NULL DEFAULT false,
	created_at    timestamptz NOT NULL DEFAULT now(),

	CONSTRAINT book_profile_name_unique UNIQUE (name),
	CONSTRAINT book_profile_name CHECK (char_length(name) BETWEEN 1 AND 100),
	CONSTRAINT book_profile_formats CHECK (cardinality(formats) BETWEEN 1 AND 8
		AND formats <@ ARRAY['epub', 'kepub', 'azw3', 'azw', 'mobi', 'pdf']::text[]),
	CONSTRAINT book_profile_languages CHECK (cardinality(languages) <= 20),
	CONSTRAINT book_profile_size CHECK (max_bytes BETWEEN 10240 AND 4294967296),
	CONSTRAINT book_profile_words CHECK (cardinality(refused_words) <= 50)
);

INSERT INTO book_profile (name, formats, unstated_ok, max_bytes, built_in) VALUES
	('Ebook, EPUB first', ARRAY['epub', 'azw3', 'mobi'], false, 52428800, true),
	('Ebook, any format', ARRAY['epub', 'azw3', 'mobi', 'pdf'], true, 314572800, true);

-- A work Axis manages for a person.
CREATE TABLE book (
	id             bigint      GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
	title_id       bigint      NOT NULL REFERENCES meta_title (id) ON DELETE RESTRICT,
	profile_id     bigint      NOT NULL REFERENCES book_profile (id) ON DELETE RESTRICT,
	-- Where it goes when it is imported; a removed folder leaves the book
	-- without one, which the book's page says.
	root_id        bigint      REFERENCES library_root (id) ON DELETE SET NULL,
	monitored      boolean     NOT NULL DEFAULT true,
	-- Why it is managed: added by hand, by a followed series or author, or
	-- by a request (the last three from later stages).
	added_how      text        NOT NULL DEFAULT 'hand',
	added_by       text,
	added_at       timestamptz NOT NULL DEFAULT now(),
	updated_at     timestamptz NOT NULL DEFAULT now(),
	-- The pacing of automatic searches (stage 1b), as a film's.
	last_search_at timestamptz,
	next_search_at timestamptz,
	search_floor_s integer     NOT NULL DEFAULT 21600,

	CONSTRAINT book_title_unique UNIQUE (title_id),
	CONSTRAINT book_added_how CHECK (added_how IN ('hand', 'series', 'author', 'request')),
	CONSTRAINT book_added_by CHECK (added_by IS NULL OR char_length(added_by) BETWEEN 1 AND 200),
	CONSTRAINT book_floor CHECK (search_floor_s BETWEEN 60 AND 31536000)
);

CREATE INDEX book_profile_ref ON book (profile_id);
CREATE INDEX book_root ON book (root_id);

-- What Axis did for a book, for its page and History.
CREATE TABLE book_event (
	id          bigint      GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
	book_id     bigint      REFERENCES book (id) ON DELETE SET NULL,
	title_id    bigint      REFERENCES meta_title (id) ON DELETE SET NULL,
	title_label text        NOT NULL,
	kind        text        NOT NULL,
	text        text        NOT NULL,
	by_user     text,
	created_at  timestamptz NOT NULL DEFAULT now(),

	CONSTRAINT book_event_kind CHECK (kind IN ('added', 'removed', 'changed')),
	CONSTRAINT book_event_texts CHECK (char_length(title_label) BETWEEN 1 AND 600
		AND char_length(text) BETWEEN 1 AND 4000
		AND (by_user IS NULL OR char_length(by_user) BETWEEN 1 AND 200))
);

CREATE INDEX book_event_book ON book_event (book_id, id DESC);
CREATE INDEX book_event_title ON book_event (title_id);
CREATE INDEX book_event_created ON book_event (created_at DESC);

-- When two records of a work merge (src/meta/axis-meta-store.c), a book of
-- the record that goes follows its identifiers to the one kept, as a film
-- does (movie_follow_title_merge()).  When both are books Axis manages the
-- merge is refused (book_title_unique): two books that turn out to be one
-- need a person.
CREATE FUNCTION book_follow_title_merge() RETURNS trigger
	LANGUAGE plpgsql AS $$
BEGIN
	IF OLD.title_id <> NEW.title_id
	   AND NOT EXISTS (SELECT 1 FROM meta_external_id WHERE title_id = OLD.title_id) THEN
		UPDATE book SET title_id = NEW.title_id, updated_at = now() WHERE title_id = OLD.title_id;
	END IF;
	RETURN NULL;
END $$;

CREATE TRIGGER book_follows_title_merge AFTER UPDATE OF title_id ON meta_external_id
	FOR EACH ROW EXECUTE FUNCTION book_follow_title_merge();
