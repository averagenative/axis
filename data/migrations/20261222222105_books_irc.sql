-- 20261222222105_books_irc.sql - IRC as a direct source of Books
-- SPDX-License-Identifier: AGPL-3.0-or-later
--
-- (add-books-module, stage 6b, design.md section 5b.)  IRC is one row of
-- book_source, of the kind 'irc', built into Axis: it has no definition,
-- cannot be installed or removed, and is off until an administrator
-- switches it on.
--
--  - book_source.kind.  Of an IRC source, host is the network ("host:port";
--    NULL: the one the code names), and next_request_at is before when no
--    message is sent to the channel.  Its revision goes up with its
--    network, its channel or its search bot.
--  - book_source.rest_reason gains 'refused' (kicked, banned, or refused by
--    the network or the channel: until a person acts), 'certificate' (a
--    server whose certificate is not known: until a person acts) and
--    'stopped' (a person stopped the job: an hour).
--  - book_source_use.kind gains 'kept': a book's search that read a list
--    Axis already had.  It counts for no limit.  'search' and 'fetch' are,
--    for IRC, one message to the channel each.
--  - book_irc: the settings of the IRC source, and what its page shows.
--  - book_irc_certificate: the certificates of the network's servers that do
--    not verify in the usual way: those that an administrator has trusted,
--    16 at most, and the one that Axis met last and does not know.  A change
--    of the network removes them all.
--  - book_irc_search: a question to the search bot, with the list that
--    answered it: the lines Axis can use, as they came.  The list is kept
--    for 30 days, the row for a year.
--  - book_irc_request: one request of a file, made to one bot, for a fetch
--    (book_source_fetch).  The row is written before the message is sent.
--  - book_search.cause gains 'arrived': the search that a list's arrival
--    asks for.
--
-- Safe on a live database: the four tables are new.  The checks that
-- change allow everything the old ones did; each is added NOT VALID and
-- then validated, which reads its table once.  The migration runs in one
-- transaction, so book_source, book_source_use and book_search are locked
-- from their first change until the commit, and book and book_source_fetch,
-- which the new tables refer to, are locked against writes: a book's search
-- waits for that long.  Dropping NOT NULL and the new column with its default
-- rewrite no table.

ALTER TABLE book_source ADD COLUMN kind text NOT NULL DEFAULT 'definition';
ALTER TABLE book_source ALTER COLUMN definition DROP NOT NULL;
ALTER TABLE book_source ADD CONSTRAINT book_source_kind CHECK (
	kind IN ('definition', 'irc')
	AND (kind = 'definition') = (definition IS NOT NULL)
	AND (kind = 'irc') = (definition_id = 'axis.irc')) NOT VALID;
ALTER TABLE book_source VALIDATE CONSTRAINT book_source_kind;

ALTER TABLE book_source DROP CONSTRAINT book_source_rest;
ALTER TABLE book_source ADD CONSTRAINT book_source_rest CHECK ((rest_reason IS NULL) = (rest_until IS NULL)
	AND (rest_reason IS NULL OR rest_reason IN ('challenge', 'not_itself', 'no_answer', 'asked', 'quota', 'key',
		'refused', 'certificate', 'stopped'))) NOT VALID;
ALTER TABLE book_source VALIDATE CONSTRAINT book_source_rest;

ALTER TABLE book_source_use DROP CONSTRAINT book_source_use_kind;
ALTER TABLE book_source_use ADD CONSTRAINT book_source_use_kind
	CHECK (kind IN ('search', 'fetch', 'kept')) NOT VALID;
ALTER TABLE book_source_use VALIDATE CONSTRAINT book_source_use_kind;

ALTER TABLE book_search DROP CONSTRAINT book_search_cause;
ALTER TABLE book_search ADD CONSTRAINT book_search_cause CHECK (cause IN ('added', 'manual', 'scheduled', 'retry',
	'profile', 'list', 'arrived')) NOT VALID;
ALTER TABLE book_search VALIDATE CONSTRAINT book_search_cause;

CREATE TABLE book_irc (
	source_id         bigint      PRIMARY KEY REFERENCES book_source (id) ON DELETE CASCADE,
	-- NULL: the channel and the search bot that the code names.
	channel           text,
	search_bot        text,
	-- The one other nickname whose list is taken.  NULL: only the search bot's.
	list_bot          text,
	-- No default: the source is not switched on without one.
	nickname          text,
	-- The connections that failed one after the other, and since when.
	failures          integer     NOT NULL DEFAULT 0,
	failing_since     timestamptz,
	-- How often in a row the network turned Axis away before its welcome, and
	-- how many searches in a row the search bot said nothing to.
	refusals          integer     NOT NULL DEFAULT 0,
	silent            integer     NOT NULL DEFAULT 0,
	-- How often in a row the channel did not let Axis in, with a refusal that
	-- Axis does not know.
	not_let_in        integer     NOT NULL DEFAULT 0,
	-- When Axis last began to connect.  The next connection is a minute later
	-- at the soonest, whatever ended the last one: a daemon that starts again
	-- and again does not connect each time.
	connected_at      timestamptz,
	-- When Axis was last in the channel, and the channel's topic then.
	joined_at         timestamptz,
	topic             text,
	-- The last word of the network or of a bot to Axis, and whose it was.
	said              text,
	said_by           text,
	said_at           timestamptz,
	-- Who offered a list that fits a question and is neither bot: it was not
	-- taken, and the source's row says so.
	offered_by        text,
	offered_at        timestamptz,
	-- Goes up each time that the settings are saved: a form carries the one
	-- that it was drawn with.
	saves             integer     NOT NULL DEFAULT 1,

	CONSTRAINT book_irc_form CHECK (
		(channel IS NULL OR channel ~ '^#[^\x01-\x20\x7f,:]{1,49}$')
		AND (search_bot IS NULL OR search_bot ~ '^[A-Za-z0-9_`^{}|\\\[\]-]{1,30}$')
		AND (list_bot IS NULL OR list_bot ~ '^[A-Za-z0-9_`^{}|\\\[\]-]{1,30}$')
		AND (nickname IS NULL OR nickname ~ '^[A-Za-z][A-Za-z0-9_-]{2,23}$')
		AND failures >= 0 AND refusals >= 0 AND silent >= 0 AND not_let_in >= 0 AND saves > 0
		AND (failures = 0) = (failing_since IS NULL)
		AND (topic IS NULL OR char_length(topic) BETWEEN 1 AND 400)
		AND (said IS NULL OR char_length(said) BETWEEN 1 AND 200)
		AND (said_by IS NULL OR char_length(said_by) BETWEEN 1 AND 60)
		AND (said IS NULL) = (said_at IS NULL)
		AND (offered_by IS NULL OR offered_by ~ '^[A-Za-z0-9_`^{}|\\\[\]-]{1,30}$')
		AND (offered_by IS NULL) = (offered_at IS NULL))
);

CREATE TABLE book_irc_certificate (
	id          bigint      GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
	source_id   bigint      NOT NULL REFERENCES book_source (id) ON DELETE CASCADE,
	-- Of the certificate as the server presents it.
	sha256      text        NOT NULL,
	-- Where Axis last met it, and what it says of itself: a stranger's words.
	address     text        NOT NULL,
	subject     text,
	ends_at     timestamptz,
	met_at      timestamptz NOT NULL DEFAULT now(),
	-- Who trusted it, and when.  NULL: it is not trusted, and is what the
	-- source's row asks a person about.
	trusted_by  text,
	trusted_at  timestamptz,

	CONSTRAINT book_irc_certificate_form CHECK (
		sha256 ~ '^[0-9a-f]{64}$'
		AND address ~ '^[0-9a-f.:]{2,45}$'
		AND (subject IS NULL OR (char_length(subject) BETWEEN 1 AND 200 AND subject !~ '[\x01-\x1f\x7f]'))
		AND (trusted_by IS NULL OR char_length(trusted_by) BETWEEN 1 AND 200)
		AND (trusted_by IS NULL) = (trusted_at IS NULL))
);

-- A certificate is kept once, and one is asked about at a time.
CREATE UNIQUE INDEX book_irc_certificate_sha256 ON book_irc_certificate (source_id, sha256);
CREATE UNIQUE INDEX book_irc_certificate_met ON book_irc_certificate (source_id) WHERE trusted_at IS NULL;

CREATE TABLE book_irc_search (
	id           bigint      GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
	source_id    bigint      NOT NULL REFERENCES book_source (id) ON DELETE CASCADE,
	revision     integer     NOT NULL,
	-- The book it is for; none once that is removed.
	book_id      bigint      REFERENCES book (id) ON DELETE SET NULL,
	-- The words sent, and their letters and digits, by which a list is found
	-- again and the search bot's offer is told.
	question     text        NOT NULL,
	question_key text        NOT NULL,
	-- A person asked (else the scheduler), and what follows the list: the
	-- manual search's page, a search that may grab, or both.  The flags stay
	-- until the book's search was made.
	person       boolean     NOT NULL,
	for_list     boolean     NOT NULL DEFAULT false,
	for_grab     boolean     NOT NULL DEFAULT false,
	state        text        NOT NULL DEFAULT 'waiting',
	tries        integer     NOT NULL DEFAULT 0,
	not_before   timestamptz NOT NULL DEFAULT now(),
	asked_at     timestamptz,
	ended_at     timestamptz,
	-- The lines kept, a line feed after each; removed after 30 days.
	list         text,
	n_lines      integer,
	n_kept       integer,
	message      text,
	created_at   timestamptz NOT NULL DEFAULT now(),

	CONSTRAINT book_irc_search_state CHECK (state IN ('waiting', 'asked', 'listed', 'nothing', 'failed')),
	CONSTRAINT book_irc_search_form CHECK (
		revision > 0
		AND octet_length(question) BETWEEN 3 AND 100 AND question !~ '[\x01-\x1f\x7f]'
		AND question_key ~ '^[a-z0-9]{3,100}$'
		AND (state NOT IN ('waiting', 'asked') OR for_list OR for_grab)
		AND tries >= 0
		AND (state IN ('waiting', 'asked')) = (ended_at IS NULL)
		AND (state <> 'asked' OR asked_at IS NOT NULL)
		AND (list IS NULL OR (state = 'listed' AND octet_length(list) BETWEEN 1 AND 524288))
		AND (n_lines IS NULL OR n_lines >= 0)
		AND (n_kept IS NULL OR n_kept BETWEEN 0 AND 2000)
		AND (message IS NULL OR char_length(message) BETWEEN 1 AND 300))
);

-- One question is open once for a book, and one is asked at a time.
CREATE UNIQUE INDEX book_irc_search_open ON book_irc_search (source_id, question_key, book_id)
	WHERE state IN ('waiting', 'asked');
CREATE UNIQUE INDEX book_irc_search_asked ON book_irc_search (source_id) WHERE state = 'asked';
CREATE INDEX book_irc_search_answer ON book_irc_search (source_id, question_key, ended_at);
CREATE INDEX book_irc_search_book ON book_irc_search (book_id) WHERE book_id IS NOT NULL;
CREATE INDEX book_irc_search_age ON book_irc_search (ended_at);

CREATE TABLE book_irc_request (
	id         bigint      GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
	source_id  bigint      NOT NULL REFERENCES book_source (id) ON DELETE CASCADE,
	fetch_id   bigint      NOT NULL REFERENCES book_source_fetch (id) ON DELETE CASCADE,
	file_key   text        NOT NULL,
	-- The bot, in lower case, and the line of the list that asks for the file.
	bot        text        NOT NULL,
	line       text        NOT NULL,
	state      text        NOT NULL DEFAULT 'asked',
	-- Whether the bot said anything since: it holds the request in its queue.
	spoke      boolean     NOT NULL DEFAULT false,
	asked_at   timestamptz NOT NULL DEFAULT now(),
	offered_at timestamptz,
	size_bytes bigint,
	ended_at   timestamptz,
	-- How it ended: whose fault that is follows from it.
	outcome    text,
	message    text,

	CONSTRAINT book_irc_request_state CHECK (state IN ('asked', 'taking', 'ended')),
	CONSTRAINT book_irc_request_outcome CHECK (outcome IS NULL OR outcome IN ('taken', 'bad_file', 'silent',
		'not_given', 'bad_offer', 'broke', 'lost', 'stopped')),
	CONSTRAINT book_irc_request_form CHECK (
		file_key ~ '^id:[0-9a-f]{64}$'
		AND bot ~ '^[a-z0-9_`^{}|\\\[\]-]{1,30}$'
		AND octet_length(line) BETWEEN 5 AND 350 AND line ~ '^!' AND line !~ '[\x01-\x1f\x7f]'
		AND (size_bytes IS NULL OR size_bytes > 0)
		AND (state <> 'taking' OR offered_at IS NOT NULL)
		AND (state = 'ended') = (ended_at IS NOT NULL)
		AND (state = 'ended') = (outcome IS NOT NULL)
		AND (message IS NULL OR char_length(message) BETWEEN 1 AND 300))
);

-- One request in hand at each bot, and one for each fetch.
CREATE UNIQUE INDEX book_irc_request_bot ON book_irc_request (source_id, bot) WHERE state <> 'ended';
CREATE UNIQUE INDEX book_irc_request_open ON book_irc_request (fetch_id) WHERE state <> 'ended';
CREATE INDEX book_irc_request_fetch ON book_irc_request (fetch_id);
CREATE INDEX book_irc_request_past ON book_irc_request (source_id, bot, ended_at);
CREATE INDEX book_irc_request_file ON book_irc_request (source_id, file_key, ended_at);

INSERT INTO book_source (definition_id, name, kind, definition) VALUES ('axis.irc', 'IRC', 'irc', NULL);
INSERT INTO book_irc (source_id) SELECT id FROM book_source WHERE kind = 'irc';
