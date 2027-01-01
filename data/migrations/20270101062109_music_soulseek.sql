-- 20270101062109_music_soulseek.sql - Soulseek as a source of Music: its
-- searches, folders, fetches, uses, strikes and peers, and its one row
-- SPDX-License-Identifier: AGPL-3.0-or-later
--
-- (add-music-module, stage 8, task 10.4; design.md section 15.)  Axis asks
-- the slskd that a person runs; every request that reaches the Soulseek
-- network is made by the job music.soulseek, under the lock of the one row of
-- music_soulseek_source.  Nothing is switched on by this.
--
--  - music_soulseek_source: one row.  The client it uses, who confirmed the
--    account (never the account's name), the pace, the last read of slskd's
--    state, the loss of its login, the silence, and a stop.
--  - music_soulseek_search: a search of one album, waiting, at slskd or
--    ended.  The row is the request; kept a year, for the caps of an album.
--    It holds no stranger's text.
--  - music_soulseek_folder: the folders of an answer that became releases.
--    Every text in it is a stranger's, stored after it passed Axis's rules.
--  - music_soulseek_use: each request that reached the network, written before
--    it was made, for the budget; kept two days.
--  - music_soulseek_fetch: the fetch of a folder for a grab.
--  - music_soulseek_strike: a fetch that failed, and whose fault it was; kept
--    a year.
--  - music_soulseek_peer: a peer that rests or that banned Axis.
--  - music_event.kind gains 'soulseek': what Soulseek did for an album.
--
-- When an album is removed, its searches, uses, fetches and strikes stay, with
-- no album: a removal gives no budget and no refusal back.
--
-- Safe on a live database: the tables are new, and the one row of
-- music_soulseek_source is the only row written.  music_event's check allows
-- what the old one did; it is added NOT VALID and then validated, which reads
-- its table once.  The tables that the new ones refer to are locked against
-- writes until the commit.

CREATE TABLE music_soulseek_source (
	id                        smallint    PRIMARY KEY DEFAULT 1,
	-- The slskd client it uses.  NULL: none is chosen.
	client_id                 bigint      REFERENCES download_client (id) ON DELETE SET NULL,
	-- Who confirmed the account that Axis acts under, and at which slskd: the
	-- client, its address and base path, and when its key was set.  It holds
	-- while the client has the same.  The account's name is not kept.
	account_confirmed_at      timestamptz,
	account_confirmed_by      text,
	account_confirmed_client  bigint      REFERENCES download_client (id) ON DELETE SET NULL,
	account_confirmed_address text,
	account_confirmed_path    text,
	account_confirmed_key_at  timestamptz,
	-- The pace: the last request to the network, and the schedule's last search.
	last_request_at           timestamptz,
	last_scheduled_at         timestamptz,
	-- Nothing is asked before this: after a loss of 5 minutes or longer, and
	-- after a person ended a stop.
	quiet_until               timestamptz,
	-- Half the day's budget is all there is until then, counted from 24 hours
	-- before it.
	half_until                timestamptz,
	-- slskd's state as it was last read.
	state_read_at             timestamptz,
	state_seen                text,
	state_words               text,
	watchdog                  text,
	next_attempt_at           timestamptz,
	shared_folders            bigint,
	shared_files              bigint,
	good_at                   timestamptz,
	-- The one clock of a loss: since when slskd was not known to be logged in,
	-- and what was seen.
	login_lost_at             timestamptz,
	login_lost_seen           text,
	-- The loss before this one that was 5 minutes or longer.
	earlier_loss_at           timestamptz,
	-- The last request after which no read has said yet whether the login was
	-- lost, and the last requests in a row after which it was.
	unsettled_request_at      timestamptz,
	lost_after_requests       timestamptz[] NOT NULL DEFAULT '{}',
	-- The searches in a row that nobody answered.
	silent                    integer     NOT NULL DEFAULT 0,
	rest_until                timestamptz,
	-- The searches in a row that slskd itself failed to make or to finish, and
	-- until when it is asked for none after them.
	failures                  integer     NOT NULL DEFAULT 0,
	failing_until             timestamptz,
	-- A stop, which only a person ends.
	stopped_at                timestamptz,
	stop_kind                 text,
	stop_since                timestamptz,
	stop_seen                 text,
	stop_good_at              timestamptz,
	stop_times                timestamptz[] NOT NULL DEFAULT '{}',
	resumed_at                timestamptz,
	resumed_by                text,

	CONSTRAINT music_soulseek_source_one CHECK (id = 1),
	CONSTRAINT music_soulseek_source_account CHECK (
		(account_confirmed_at IS NULL) = (account_confirmed_by IS NULL)
		AND (account_confirmed_at IS NULL) = (account_confirmed_address IS NULL)
		AND (account_confirmed_at IS NULL) = (account_confirmed_path IS NULL)
		AND (account_confirmed_at IS NOT NULL OR (account_confirmed_client IS NULL AND account_confirmed_key_at IS NULL))
		AND (account_confirmed_by IS NULL OR char_length(account_confirmed_by) BETWEEN 1 AND 200)),
	CONSTRAINT music_soulseek_source_state CHECK (
		(state_read_at IS NULL) = (state_seen IS NULL)
		AND (state_seen IS NULL OR state_seen IN ('no_answer', 'logged_out', 'logged_in'))
		AND (state_words IS NULL OR state_words ~ '^[A-Za-z, ]{1,100}$')
		AND (watchdog IS NULL OR watchdog IN ('off', 'on', 'trying', 'vpn'))
		AND (shared_folders IS NULL OR shared_folders >= 0) AND (shared_files IS NULL OR shared_files >= 0)),
	CONSTRAINT music_soulseek_source_loss CHECK (
		(login_lost_at IS NULL) = (login_lost_seen IS NULL)
		AND (login_lost_seen IS NULL OR login_lost_seen IN ('no_answer', 'logged_out', 'both'))
		AND cardinality(lost_after_requests) <= 3 AND array_position(lost_after_requests, NULL) IS NULL),
	CONSTRAINT music_soulseek_source_silence CHECK (silent >= 0 AND failures >= 0),
	CONSTRAINT music_soulseek_source_stop CHECK (
		(stopped_at IS NULL) = (stop_kind IS NULL)
		AND (stop_kind IS NULL OR stop_kind IN ('lost', 'lost_twice', 'lost_after_requests', 'bans', 'silent'))
		AND (stop_seen IS NULL OR stop_seen IN ('no_answer', 'logged_out', 'both'))
		AND cardinality(stop_times) <= 10 AND array_position(stop_times, NULL) IS NULL
		AND (resumed_at IS NULL) = (resumed_by IS NULL)
		AND (resumed_by IS NULL OR char_length(resumed_by) BETWEEN 1 AND 200))
);
CREATE INDEX music_soulseek_source_client ON music_soulseek_source (client_id) WHERE client_id IS NOT NULL;
CREATE INDEX music_soulseek_source_confirmed ON music_soulseek_source (account_confirmed_client)
	WHERE account_confirmed_client IS NOT NULL;
INSERT INTO music_soulseek_source (id) VALUES (1);

CREATE TABLE music_soulseek_search (
	id              bigint      GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
	-- NULL once the album is removed.
	album_id        bigint      REFERENCES music_album (id) ON DELETE SET NULL,
	-- The client it was made at; the search at slskd is deleted there.
	client_id       bigint      REFERENCES download_client (id) ON DELETE SET NULL,
	-- Axis's words, from MusicBrainz's.
	query           text        NOT NULL,
	-- The id that Axis made for it at slskd, written before it is posted.
	slskd_id        uuid,
	state           text        NOT NULL DEFAULT 'queued',
	cause           text        NOT NULL,
	-- It counts in a person's half of the budget.
	person          boolean     NOT NULL,
	created_by      text,
	created_at      timestamptz NOT NULL DEFAULT now(),
	-- When a person's search that could not be sent is dropped.
	drop_at         timestamptz,
	-- Not tried again before this, and why it waits (a word of Axis's).
	next_at         timestamptz,
	waits           text,
	-- Until when the album's search takes no release that is not preferred, and
	-- whether the search at that time was made.
	hold_until      timestamptz,
	hold_followed   boolean     NOT NULL DEFAULT false,
	-- Who waits for the answer: a search by hand, a search that may grab.  Each
	-- is false again once that search was made.
	for_list        boolean     NOT NULL DEFAULT false,
	for_grab        boolean     NOT NULL DEFAULT false,
	posted_at       timestamptz,
	ended_at        timestamptz,
	-- Deleted at slskd, or given up; until then, since when slskd fails to
	-- delete it, and not tried again before.
	deleted_at      timestamptz,
	delete_failed_at timestamptz,
	delete_next_at  timestamptz,
	responses       integer,
	files           integer,
	locked_files    integer,
	-- {"reason": how many folders}.
	refused         jsonb       NOT NULL DEFAULT '{}',
	problem         text,
	-- Until when its answer stands for the album's next searches.
	kept_until      timestamptz,

	CONSTRAINT music_soulseek_search_state CHECK (state IN ('queued', 'posting', 'open', 'read', 'lost', 'unreadable',
		'not_made', 'dropped')
		AND (state IN ('queued', 'posting', 'open')) = (ended_at IS NULL)
		AND (state NOT IN ('posting', 'open', 'read', 'lost', 'unreadable', 'not_made')
			OR (slskd_id IS NOT NULL AND posted_at IS NOT NULL))
		AND (kept_until IS NULL OR state = 'read')),
	CONSTRAINT music_soulseek_search_cause CHECK (cause IN ('manual', 'list', 'scheduled', 'retry')
		AND person = (cause IN ('manual', 'list'))),
	CONSTRAINT music_soulseek_search_form CHECK (
		octet_length(query) BETWEEN 1 AND 200 AND query !~ '[\x01-\x1f\x7f]'
		AND (created_by IS NULL OR char_length(created_by) BETWEEN 1 AND 200)
		AND (waits IS NULL OR waits ~ '^[a-z_]{1,40}$')
		AND (responses IS NULL OR responses >= 0) AND (files IS NULL OR files >= 0)
		AND (locked_files IS NULL OR locked_files >= 0)
		AND jsonb_typeof(refused) = 'object' AND octet_length(refused::text) <= 2000
		AND (problem IS NULL OR char_length(problem) BETWEEN 1 AND 1000))
);
-- An album has at most one search waiting or open.
CREATE UNIQUE INDEX music_soulseek_search_one ON music_soulseek_search (album_id)
	WHERE state IN ('queued', 'posting', 'open') AND album_id IS NOT NULL;
CREATE UNIQUE INDEX music_soulseek_search_slskd ON music_soulseek_search (slskd_id) WHERE slskd_id IS NOT NULL;
CREATE INDEX music_soulseek_search_album ON music_soulseek_search (album_id, id DESC) WHERE album_id IS NOT NULL;
CREATE INDEX music_soulseek_search_client ON music_soulseek_search (client_id) WHERE client_id IS NOT NULL;
CREATE INDEX music_soulseek_search_live ON music_soulseek_search (id) WHERE state IN ('queued', 'posting', 'open');
CREATE INDEX music_soulseek_search_follow ON music_soulseek_search (id) WHERE for_list OR for_grab;
CREATE INDEX music_soulseek_search_undeleted ON music_soulseek_search (id)
	WHERE slskd_id IS NOT NULL AND deleted_at IS NULL;
CREATE INDEX music_soulseek_search_created ON music_soulseek_search (created_at);

CREATE TABLE music_soulseek_folder (
	id              bigint      GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
	search_id       bigint      NOT NULL REFERENCES music_soulseek_search (id) ON DELETE CASCADE,
	username        text        NOT NULL,
	folder          text        NOT NULL,
	-- "soulseek:" and the SHA-256 of the user name, a NUL and the folder.
	key             text        NOT NULL,
	-- Each disc folder with its number.
	discs           jsonb       NOT NULL DEFAULT '[]',
	-- Each audio file's name, size and its peer's claims.
	files           jsonb       NOT NULL,
	format          text        NOT NULL,
	-- In kbit/s: by the files' sizes, and the one that decided.
	rate_size       real,
	rate            real,
	fit             real,
	whole           boolean     NOT NULL DEFAULT false,
	free_slot       boolean     NOT NULL DEFAULT false,
	queue_length    bigint      NOT NULL DEFAULT 0,
	speed           bigint      NOT NULL DEFAULT 0,
	-- Why its own listing refused it.
	refused         text,
	kept_until      timestamptz NOT NULL,
	created_at      timestamptz NOT NULL DEFAULT now(),

	CONSTRAINT music_soulseek_folder_form CHECK (
		octet_length(username) BETWEEN 1 AND 100 AND username !~ '[\x01-\x1f\x7f/\\%?#]'
		AND octet_length(folder) BETWEEN 1 AND 1024 AND folder !~ '[\x01-\x1f\x7f]'
		AND key ~ '^soulseek:[0-9a-f]{64}$'
		AND jsonb_typeof(discs) = 'array' AND jsonb_array_length(discs) <= 6
		AND jsonb_typeof(files) = 'array' AND jsonb_array_length(files) BETWEEN 1 AND 200
		AND octet_length(discs::text) + octet_length(files::text) <= 131072
		AND format ~ '^[a-z0-9_]{1,40}$'
		AND (rate_size IS NULL OR rate_size >= 0) AND (rate IS NULL OR rate >= 0) AND (fit IS NULL OR fit >= 0)
		AND queue_length >= 0 AND speed >= 0
		AND (refused IS NULL OR char_length(refused) BETWEEN 1 AND 1000))
);
CREATE UNIQUE INDEX music_soulseek_folder_search ON music_soulseek_folder (search_id, key);
CREATE INDEX music_soulseek_folder_kept ON music_soulseek_folder (kept_until);

CREATE TABLE music_soulseek_use (
	id          bigint      GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
	kind        text        NOT NULL,
	album_id    bigint      REFERENCES music_album (id) ON DELETE SET NULL,
	search_id   bigint      REFERENCES music_soulseek_search (id) ON DELETE SET NULL,
	person      boolean     NOT NULL,
	at          timestamptz NOT NULL DEFAULT now(),
	-- false: slskd did not make it, and it counts for nothing.
	made        boolean     NOT NULL DEFAULT true,

	CONSTRAINT music_soulseek_use_kind CHECK (kind IN ('search', 'listing', 'fetch'))
);
CREATE INDEX music_soulseek_use_at ON music_soulseek_use (at);
CREATE INDEX music_soulseek_use_album ON music_soulseek_use (album_id) WHERE album_id IS NOT NULL;
CREATE INDEX music_soulseek_use_search ON music_soulseek_use (search_id) WHERE search_id IS NOT NULL;

CREATE TABLE music_soulseek_fetch (
	id             bigint      GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
	album_id       bigint      REFERENCES music_album (id) ON DELETE SET NULL,
	grab_id        bigint      REFERENCES music_grab (id) ON DELETE SET NULL,
	folder_id      bigint      REFERENCES music_soulseek_folder (id) ON DELETE SET NULL,
	search_id      bigint      REFERENCES music_soulseek_search (id) ON DELETE SET NULL,
	username       text        NOT NULL,
	folder_key     text        NOT NULL,
	person         boolean     NOT NULL,
	state          text        NOT NULL DEFAULT 'queued',
	-- The format that the folder's sizes gave.
	format         text        NOT NULL,
	created_at     timestamptz NOT NULL DEFAULT now(),
	next_at        timestamptz,
	waits          text,
	sent_at        timestamptz,
	ended_at       timestamptz,
	problem        text,
	-- Axis's own cancel of its transfers, written before it is sent.
	cancelled_at   timestamptz,
	cancel_why     text,
	cancelled      jsonb       NOT NULL DEFAULT '[]',

	CONSTRAINT music_soulseek_fetch_state CHECK (state IN ('queued', 'sending', 'sent', 'dropped')
		AND (state = 'dropped') <= (ended_at IS NOT NULL)),
	CONSTRAINT music_soulseek_fetch_cancel CHECK ((cancelled_at IS NULL) = (cancel_why IS NULL)
		AND (cancel_why IS NULL OR char_length(cancel_why) BETWEEN 1 AND 1000)
		AND jsonb_typeof(cancelled) = 'array' AND jsonb_array_length(cancelled) <= 200),
	CONSTRAINT music_soulseek_fetch_form CHECK (
		octet_length(username) BETWEEN 1 AND 100 AND username !~ '[\x01-\x1f\x7f/\\%?#]'
		AND folder_key ~ '^soulseek:[0-9a-f]{64}$' AND format ~ '^[a-z0-9_]{1,40}$'
		AND (waits IS NULL OR waits ~ '^[a-z_]{1,40}$')
		AND (problem IS NULL OR char_length(problem) BETWEEN 1 AND 1000))
);
CREATE UNIQUE INDEX music_soulseek_fetch_grab ON music_soulseek_fetch (grab_id) WHERE grab_id IS NOT NULL;
CREATE INDEX music_soulseek_fetch_album ON music_soulseek_fetch (album_id) WHERE album_id IS NOT NULL;
CREATE INDEX music_soulseek_fetch_folder ON music_soulseek_fetch (folder_id) WHERE folder_id IS NOT NULL;
CREATE INDEX music_soulseek_fetch_search ON music_soulseek_fetch (search_id) WHERE search_id IS NOT NULL;
CREATE INDEX music_soulseek_fetch_live ON music_soulseek_fetch (id) WHERE ended_at IS NULL;

CREATE TABLE music_soulseek_strike (
	id          bigint      GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
	album_id    bigint      REFERENCES music_album (id) ON DELETE SET NULL,
	folder_key  text        NOT NULL,
	username    text        NOT NULL,
	person      boolean     NOT NULL,
	fault       text        NOT NULL,
	at          timestamptz NOT NULL DEFAULT now(),

	CONSTRAINT music_soulseek_strike_form CHECK (
		folder_key ~ '^soulseek:[0-9a-f]{64}$'
		AND octet_length(username) BETWEEN 1 AND 100 AND username !~ '[\x01-\x1f\x7f/\\%?#]'
		AND fault IN ('banned', 'limit', 'peer', 'slskd', 'no_one', 'folder'))
);
CREATE INDEX music_soulseek_strike_album ON music_soulseek_strike (album_id) WHERE album_id IS NOT NULL;
CREATE INDEX music_soulseek_strike_folder ON music_soulseek_strike (folder_key, at);
CREATE INDEX music_soulseek_strike_user ON music_soulseek_strike (username, at);
CREATE INDEX music_soulseek_strike_at ON music_soulseek_strike (at);

CREATE TABLE music_soulseek_peer (
	username       text        PRIMARY KEY,
	rests_until    timestamptz,
	-- When it banned Axis; until a person allows it again.
	banned_at      timestamptz,
	-- Axis's words, and the peer's, cleaned.
	why            text,
	words          text,
	noted_at       timestamptz NOT NULL DEFAULT now(),
	allowed_at     timestamptz,
	allowed_by     text,

	CONSTRAINT music_soulseek_peer_form CHECK (
		octet_length(username) BETWEEN 1 AND 100 AND username !~ '[\x01-\x1f\x7f/\\%?#]'
		AND (why IS NULL OR char_length(why) BETWEEN 1 AND 500)
		AND (words IS NULL OR (char_length(words) BETWEEN 1 AND 200 AND words !~ '[\x01-\x1f\x7f]'))
		AND (allowed_at IS NULL) = (allowed_by IS NULL)
		AND (allowed_by IS NULL OR char_length(allowed_by) BETWEEN 1 AND 200))
);
CREATE INDEX music_soulseek_peer_banned ON music_soulseek_peer (banned_at) WHERE banned_at IS NOT NULL;

-- ── The album's history ──────────────────────────────────────────────

-- (The kinds the check has now and those its rows hold, with the new one, as
-- 20261230215922_music_moves.sql does it.)
DO $$
DECLARE
	kinds text;
BEGIN
	SELECT string_agg(quote_literal(k), ', ' ORDER BY k COLLATE "C") INTO kinds FROM (
		SELECT replace((regexp_matches(pg_get_constraintdef(c.oid), '''((?:[^'']|'''')*)''', 'g'))[1], '''''', '''')
			AS k
		FROM pg_constraint c WHERE c.conrelid = 'music_event'::regclass AND c.conname = 'music_event_kind'
		UNION SELECT DISTINCT kind FROM music_event
		UNION SELECT 'soulseek') x;
	ALTER TABLE music_event DROP CONSTRAINT music_event_kind;
	EXECUTE 'ALTER TABLE music_event ADD CONSTRAINT music_event_kind CHECK (kind IN (' || kinds || ')) NOT VALID';
END
$$;
ALTER TABLE music_event VALIDATE CONSTRAINT music_event_kind;
