-- 20261223111735_books_requests.sql - requests for books: the kind 'book',
-- the book that an approval added, and each person's switch and limit
-- SPDX-License-Identifier: AGPL-3.0-or-later
--
-- (add-books-module, stage 7, design.md section 10.)  A request for a book is
-- for one work.  What became of it is the book's own state, read from the
-- books' tables, and is not stored here.
--
--  - request.kind and request_closed_title.kind: a third value, 'book'.
--  - request.book_id: the managed book that an approval added, or found.  An
--    approval of a book adds it in the same transaction, so an approved
--    request for a book always has one (request_book_approved); when the book
--    is removed from Books the request closes as 'removed', as a movie's does.
--  - request.book_profile_id: the format profile of the approval.  Its library
--    folder is root_id, as for the other kinds.
--  - request.wait_reason: seven more values, why a request for a book waits
--    although its person's requests are approved automatically: the work is a
--    compilation, or a part of a book; it looks like the same book as another;
--    a person removed it from Books, or stopped it there; its author is not
--    known; or its whole record could not be read, so that whether Books has it
--    already is not known (no_record).
--  - request_one_open_book: one open request for a book, the database's rule.
--  - app_user.request_auto_books and request_books_limit: a person's switch
--    (off) and limit (none: the installation's), beside those of the two other
--    kinds.
--  - The trigger that closes a request whose title was removed looks at the
--    book too, and the function that follows a merge of two records of a title
--    does for a book what it does for a movie.
--
-- Safe on a live database: request, request_closed_title and app_user hold a
-- few rows for each person.  The new columns have a constant default or none,
-- so no row is rewritten; the checks are added NOT VALID and then validated,
-- which reads each small table under a lock that lets reads and writes go on;
-- the three indexes are built on request, which takes no writes for the
-- moment that takes.  An older daemon does not start on this database: its
-- migration step refuses a database with a migration that it does not have.

ALTER TABLE request ADD COLUMN book_id bigint REFERENCES book (id) ON DELETE SET NULL;
ALTER TABLE request ADD COLUMN book_profile_id bigint REFERENCES book_profile (id) ON DELETE SET NULL;

ALTER TABLE request DROP CONSTRAINT request_kind;
ALTER TABLE request ADD CONSTRAINT request_kind CHECK (kind IN ('movie', 'series', 'book')) NOT VALID;
ALTER TABLE request VALIDATE CONSTRAINT request_kind;

ALTER TABLE request DROP CONSTRAINT request_wait_reason;
ALTER TABLE request ADD CONSTRAINT request_wait_reason CHECK (wait_reason IS NULL
	OR wait_reason IN ('no_defaults', 'defaults_gone', 'too_many_seasons', 'compilation', 'partial_book', 'same_book',
		'removed_before', 'not_monitored', 'unknown_author', 'no_record')) NOT VALID;
ALTER TABLE request VALIDATE CONSTRAINT request_wait_reason;

ALTER TABLE request DROP CONSTRAINT request_waiting;
ALTER TABLE request ADD CONSTRAINT request_waiting CHECK (decision <> 'waiting'
	OR (decided_at IS NULL AND approved_how IS NULL AND added_at IS NULL AND movie_id IS NULL AND series_id IS NULL
		AND book_id IS NULL)) NOT VALID;
ALTER TABLE request VALIDATE CONSTRAINT request_waiting;

-- What each kind's rows may name.
ALTER TABLE request ADD CONSTRAINT request_book_only CHECK (CASE WHEN kind = 'book'
	THEN movie_id IS NULL AND series_id IS NULL AND quality_profile_id IS NULL
	ELSE book_id IS NULL AND book_profile_id IS NULL END) NOT VALID;
ALTER TABLE request VALIDATE CONSTRAINT request_book_only;

-- Approved and added are one step for a book.
ALTER TABLE request ADD CONSTRAINT request_book_approved CHECK (kind <> 'book' OR decision <> 'approved'
	OR (book_id IS NOT NULL AND added_at IS NOT NULL)) NOT VALID;
ALTER TABLE request VALIDATE CONSTRAINT request_book_approved;

CREATE UNIQUE INDEX request_one_open_book ON request (title_id)
	WHERE kind = 'book' AND decision IN ('waiting', 'approved');
CREATE INDEX request_book ON request (book_id) WHERE book_id IS NOT NULL;
CREATE INDEX request_book_profile ON request (book_profile_id) WHERE book_profile_id IS NOT NULL;

ALTER TABLE request_closed_title DROP CONSTRAINT request_closed_title_kind;
ALTER TABLE request_closed_title ADD CONSTRAINT request_closed_title_kind
	CHECK (kind IN ('movie', 'series', 'book')) NOT VALID;
ALTER TABLE request_closed_title VALIDATE CONSTRAINT request_closed_title_kind;

ALTER TABLE app_user ADD COLUMN request_auto_books boolean NOT NULL DEFAULT false;
ALTER TABLE app_user ADD COLUMN request_books_limit integer;
ALTER TABLE app_user ADD CONSTRAINT app_user_request_books_limit
	CHECK (request_books_limit IS NULL OR request_books_limit BETWEEN 0 AND 1000) NOT VALID;
ALTER TABLE app_user VALIDATE CONSTRAINT app_user_request_books_limit;

-- An approved request whose book was removed from Books closes too.
DROP TRIGGER request_closes_when_removed ON request;
CREATE TRIGGER request_closes_when_removed BEFORE UPDATE ON request
	FOR EACH ROW WHEN (OLD.decision = 'approved' AND NEW.decision = 'approved' AND OLD.added_at IS NOT NULL
		AND ((OLD.movie_id IS NOT NULL AND NEW.movie_id IS NULL) OR (OLD.series_id IS NOT NULL AND NEW.series_id IS NULL)
			OR (OLD.book_id IS NOT NULL AND NEW.book_id IS NULL)))
	EXECUTE FUNCTION request_title_removed();

-- As in 0083_requests.sql, which says why, with one change: the first loop is
-- for the kinds of which a title is asked for whole, a movie and a book.
CREATE OR REPLACE FUNCTION request_follow_title_merge() RETURNS trigger
	LANGUAGE plpgsql AS $$
DECLARE
	pair  record;
	stays bigint;
	loses bigint;
BEGIN
	IF OLD.title_id = NEW.title_id
	   OR EXISTS (SELECT 1 FROM meta_external_id WHERE title_id = OLD.title_id) THEN
		RETURN NULL;
	END IF;
	PERFORM pg_advisory_xact_lock(hashtext('axis.request.title'),
		(least(OLD.title_id, NEW.title_id) % 2147483647)::integer);
	PERFORM pg_advisory_xact_lock(hashtext('axis.request.title'),
		(greatest(OLD.title_id, NEW.title_id) % 2147483647)::integer);

	-- The movie or the book: at most one open request on each record.
	FOR pair IN
		SELECT g.id AS going, g.decision AS going_decision, k.id AS kept, k.decision AS kept_decision
		FROM request g
		JOIN request k ON k.title_id = NEW.title_id AND k.kind = g.kind AND k.decision IN ('waiting', 'approved')
		WHERE g.title_id = OLD.title_id AND g.kind IN ('movie', 'book') AND g.decision IN ('waiting', 'approved')
	LOOP
		IF pair.going_decision = 'approved' AND pair.kept_decision = 'waiting' THEN
			stays := pair.going;
			loses := pair.kept;
		ELSE
			stays := pair.kept;
			loses := pair.going;
		END IF;
		PERFORM request_follow_merged(loses, stays);
		UPDATE request SET decision = 'replaced' WHERE id = loses;
	END LOOP;

	-- The seasons, one at a time: at most one open request on each record
	-- lists a season.
	FOR pair IN
		SELECT g.id AS going, g.decision AS going_decision, k.id AS kept, k.decision AS kept_decision, s.season
		FROM request_season s
		JOIN request g ON g.id = s.request_id
		JOIN request_season ks ON ks.title_id = NEW.title_id AND ks.season = s.season AND ks.open
		JOIN request k ON k.id = ks.request_id
		WHERE s.title_id = OLD.title_id AND s.open
		ORDER BY s.season
	LOOP
		IF pair.going_decision = 'approved' AND pair.kept_decision = 'waiting' THEN
			stays := pair.going;
			loses := pair.kept;
		ELSE
			stays := pair.kept;
			loses := pair.going;
		END IF;
		PERFORM request_follow_merged(loses, stays);
		IF (SELECT count(*) FROM request_season WHERE request_id = loses) > 1 THEN
			DELETE FROM request_season WHERE request_id = loses AND season = pair.season;
		ELSE
			UPDATE request SET decision = 'replaced' WHERE id = loses;
		END IF;
	END LOOP;

	UPDATE request_season SET title_id = NEW.title_id WHERE title_id = OLD.title_id;
	UPDATE request SET title_id = NEW.title_id WHERE title_id = OLD.title_id;
	DELETE FROM request_closed_title c WHERE c.title_id = OLD.title_id
		AND EXISTS (SELECT 1 FROM request_closed_title k WHERE k.title_id = NEW.title_id);
	UPDATE request_closed_title SET title_id = NEW.title_id WHERE title_id = OLD.title_id;
	RETURN NULL;
END $$;
