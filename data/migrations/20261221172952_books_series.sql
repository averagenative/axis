-- 20261221172952_books_series.sql - the follows of the Books module: a
-- followed series, a followed author, and what each did with every work it
-- met
-- SPDX-License-Identifier: AGPL-3.0-or-later
--
-- (add-books-module, stages 4 and 5, design.md sections 1 and 2, tasks 6.1
-- and 7.1.)  The series tables (meta_book_series, meta_book_series_member)
-- came in books_hardcover, with stage 1a; an author is meta_book_author.
--
--  - book_follow: one row for each followed series or author: its kind, the
--    series or the author (one follow of each at most), the name as it was
--    followed (kept for History), for an author the mode ('new': only new
--    books; 'all': all books after a review, then as 'new'), for a series
--    whether only main books are taken, the format profile and the library
--    folder of the books it adds, who followed it and when, and its refresh:
--    when it was last read, when it is read next, and the failures in a row
--    with the last one's words (three in a row are a notice), and when the
--    last read failed at all (tried_at; a failure that may be Hardcover's
--    for every follow counts only when another follow was read in the same
--    run of the refresh).
--    When its start finished (started_at), NULL until every book that the
--    start took is added; for "All books" the works the review listed and
--    those the person left ticked (pending_listed, pending_picked) are kept
--    with it until then, so that a start cut short by an error or a restart
--    is finished as the person chose.
--  - book_follow_work: what a follow did with each work it met, so that it
--    never adds a book twice and never changes a book a person stopped (a
--    book a person removed is known by its history's 'removed' line, which
--    outlives the follow): 'added' (it added the book), 'managed' (Axis managed the
--    work already), 'before' (an author's work first published before the
--    follow began), 'unticked' (one a person left unticked in the review of
--    "All books"), each final; 'skipped' (left out, with the reason) and
--    'waiting' (an author's work whose first publication is not yet known
--    to be before or after the follow's day), which each read weighs again;
--    and when the provider stopped listing it (gone_at).
--  - book.follow_id: the follow that added the book; NULL for one added
--    otherwise, or whose follow was removed.
--  - book_event.kind: 'followed' and 'unfollowed', a follow's own lines of
--    History (with no book).
--
-- Safe on a live database: two new tables; book gains a nullable column
-- with no default (a change of the catalogue only) and an index built while
-- the table is locked, which for the books of one household is short; the
-- check of book_event is replaced NOT VALID and then validated, which reads
-- the table under a SHARE UPDATE EXCLUSIVE lock and lets writes go on.

CREATE TABLE book_follow (
	id              bigint      GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
	kind            text        NOT NULL,
	-- A series' or an author's catalogue row goes only when no provider
	-- knows it by a key, which a followed one always has.
	series_id       bigint      REFERENCES meta_book_series (id) ON DELETE CASCADE,
	author_id       bigint      REFERENCES meta_book_author (id) ON DELETE CASCADE,
	name            text        NOT NULL,
	mode            text,
	main_only       boolean     NOT NULL DEFAULT true,
	profile_id      bigint      NOT NULL REFERENCES book_profile (id) ON DELETE RESTRICT,
	root_id         bigint      REFERENCES library_root (id) ON DELETE SET NULL,
	followed_by     text,
	followed_at     timestamptz NOT NULL DEFAULT now(),
	refreshed_at    timestamptz,
	next_refresh_at timestamptz NOT NULL DEFAULT now(),
	failures        integer     NOT NULL DEFAULT 0,
	failed_at       timestamptz,
	tried_at        timestamptz,
	last_error      text,
	started_at      timestamptz,
	pending_listed  bigint[],
	pending_picked  bigint[],

	CONSTRAINT book_follow_kind CHECK ((kind = 'series' AND series_id IS NOT NULL AND author_id IS NULL
		AND mode IS NULL) OR (kind = 'author' AND author_id IS NOT NULL AND series_id IS NULL
		AND mode IN ('new', 'all'))),
	CONSTRAINT book_follow_texts CHECK (char_length(name) BETWEEN 1 AND 500
		AND (followed_by IS NULL OR char_length(followed_by) BETWEEN 1 AND 200)
		AND (last_error IS NULL OR char_length(last_error) BETWEEN 1 AND 1000)),
	CONSTRAINT book_follow_failures CHECK (failures BETWEEN 0 AND 100000),
	CONSTRAINT book_follow_pending CHECK ((pending_listed IS NULL AND pending_picked IS NULL)
		OR (kind = 'author' AND mode = 'all' AND started_at IS NULL AND pending_listed IS NOT NULL
		AND pending_picked IS NOT NULL AND cardinality(pending_listed) <= 1000
		AND cardinality(pending_picked) <= 1000))
);

CREATE UNIQUE INDEX book_follow_series ON book_follow (series_id) WHERE series_id IS NOT NULL;
CREATE UNIQUE INDEX book_follow_author ON book_follow (author_id) WHERE author_id IS NOT NULL;
CREATE INDEX book_follow_profile ON book_follow (profile_id);
CREATE INDEX book_follow_root ON book_follow (root_id);
CREATE INDEX book_follow_due ON book_follow (next_refresh_at);

CREATE TABLE book_follow_work (
	follow_id bigint      NOT NULL REFERENCES book_follow (id) ON DELETE CASCADE,
	title_id  bigint      NOT NULL REFERENCES meta_title (id) ON DELETE CASCADE,
	state     text        NOT NULL,
	reason    text,
	seen_at   timestamptz NOT NULL DEFAULT now(),
	gone_at   timestamptz,

	PRIMARY KEY (follow_id, title_id),
	CONSTRAINT book_follow_work_state CHECK (state IN ('added', 'managed', 'skipped', 'before', 'unticked',
		'waiting')),
	CONSTRAINT book_follow_work_reason CHECK (reason IS NULL OR char_length(reason) BETWEEN 1 AND 1000)
);

CREATE INDEX book_follow_work_title ON book_follow_work (title_id);

ALTER TABLE book ADD COLUMN follow_id bigint REFERENCES book_follow (id) ON DELETE SET NULL;

CREATE INDEX book_follow_ref ON book (follow_id) WHERE follow_id IS NOT NULL;

ALTER TABLE book_event DROP CONSTRAINT book_event_kind;
ALTER TABLE book_event ADD CONSTRAINT book_event_kind CHECK (kind IN ('added', 'removed', 'changed', 'searched',
	'skipped', 'grabbed', 'not_sent', 'failed', 'blocklisted', 'unblocked', 'removal', 'completed', 'abandoned',
	'attention', 'imported', 'import_blocked', 'import_waiting', 'import_action', 'upgraded', 'hand_link',
	'handed_over', 'handover_taken', 'handover_not_taken', 'taken_back', 'converted', 'convert_failed',
	'identified', 'unlinked', 'in_calibre', 'handover_imported', 'copy_removed', 'followed', 'unfollowed')) NOT VALID;
ALTER TABLE book_event VALIDATE CONSTRAINT book_event_kind;
