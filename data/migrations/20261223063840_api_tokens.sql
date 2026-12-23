-- 20261223063840_api_tokens.sql - the API's tokens, and what each acting
-- call of a token did
-- SPDX-License-Identifier: AGPL-3.0-or-later
--
-- (add-automation-api, slice A1, task 1.1; design.md section 1.)
--
--   api_token      the tokens an agent or a script presents to the API, by
--                  their SHA-256 only (the token is shown once, when it is
--                  made).  A token acts as the administrator who made it:
--                  made_by is that account, kept as NULL when the account is
--                  deleted (the token is revoked first, by the daemon, in the
--                  same transaction), and made_by_name the account's name at
--                  the time, which the page shows after a deletion.  scopes
--                  is a list ({read} or {read,act}), so that a later scope
--                  adds a value and not a column.  A revoked token stays as a
--                  row, so that the page can say when, by whom and why.
--                  last_used_at and last_address are written at most once a
--                  minute.
--
--   api_token_use  one row for each acting call, written before the engine
--                  is called and finished afterwards: the page shows what a
--                  token did, and the 24-hour ceilings are counted from these
--                  rows, so that a restart does not reset them.
--
-- Only creates two tables and their indexes, which nothing reads yet: no
-- lock on a table that exists but the share lock of app_user's key for the
-- foreign key, held for the moment of the CREATE.  Safe on a live database.

CREATE TABLE api_token (
	id              bigint      GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
	token_hash      text        NOT NULL,
	name            text        NOT NULL,
	scopes          text[]      NOT NULL,
	made_by         bigint      REFERENCES app_user (id) ON DELETE SET NULL,
	made_by_name    text        NOT NULL,
	created_at      timestamptz NOT NULL DEFAULT now(),
	expires_at      timestamptz,
	revoked_at      timestamptz,
	revoked_by      text,
	revoked_reason  text,
	last_used_at    timestamptz,
	last_address    text,
	CONSTRAINT api_token_hash_unique UNIQUE (token_hash),
	CONSTRAINT api_token_hash_form CHECK (token_hash ~ '^[0-9a-f]{64}$'),
	CONSTRAINT api_token_name_form CHECK (name ~ '^[a-z][a-z0-9-]{0,31}$'),
	CONSTRAINT api_token_scopes_known
		CHECK (scopes = ARRAY['read']::text[] OR scopes = ARRAY['read', 'act']::text[]),
	CONSTRAINT api_token_maker_name_form
		CHECK (char_length(made_by_name) BETWEEN 1 AND 64 AND made_by_name !~ '[\x01-\x1f\x7f]'),
	CONSTRAINT api_token_ends_after_made CHECK (expires_at IS NULL OR expires_at > created_at),
	CONSTRAINT api_token_revoked_complete
		CHECK ((revoked_at IS NULL) = (revoked_by IS NULL) AND (revoked_at IS NULL) = (revoked_reason IS NULL)),
	CONSTRAINT api_token_revoked_reason_known
		CHECK (revoked_reason IS NULL OR revoked_reason IN
			('by-hand', 'maker-disabled', 'maker-demoted', 'maker-deleted', 'seen-in-address')),
	CONSTRAINT api_token_revoked_by_form
		CHECK (revoked_by IS NULL OR (char_length(revoked_by) BETWEEN 1 AND 64 AND revoked_by !~ '[\x01-\x1f\x7f]')),
	CONSTRAINT api_token_address_form
		CHECK (last_address IS NULL OR (char_length(last_address) BETWEEN 1 AND 64 AND last_address !~ '[\x01-\x1f\x7f]'))
);

-- A name is unique among the tokens that are active: a revoked token's name
-- may be given again.
CREATE UNIQUE INDEX api_token_active_name_idx ON api_token (name) WHERE revoked_at IS NULL;
CREATE INDEX api_token_made_by_idx ON api_token (made_by) WHERE revoked_at IS NULL;

CREATE TABLE api_token_use (
	id          bigint      GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
	token_id    bigint      NOT NULL REFERENCES api_token (id) ON DELETE CASCADE,
	operation   text        NOT NULL,
	target      text,
	address     text,
	started_at  timestamptz NOT NULL DEFAULT now(),
	ended_at    timestamptz,
	outcome     text,
	CONSTRAINT api_token_use_operation_form CHECK (operation ~ '^[a-z][a-z0-9_]{0,63}$'),
	CONSTRAINT api_token_use_target_form
		CHECK (target IS NULL OR (char_length(target) BETWEEN 1 AND 200 AND target !~ '[\x01-\x1f\x7f]')),
	CONSTRAINT api_token_use_address_form
		CHECK (address IS NULL OR (char_length(address) BETWEEN 1 AND 64 AND address !~ '[\x01-\x1f\x7f]')),
	CONSTRAINT api_token_use_outcome_form
		CHECK (outcome IS NULL OR outcome ~ '^[a-z][a-z0-9-]{0,39}$'),
	CONSTRAINT api_token_use_ended_complete CHECK ((ended_at IS NULL) = (outcome IS NULL))
);

-- The ceilings count a token's calls of the last 24 hours; the page lists
-- its last 50.
CREATE INDEX api_token_use_token_started_idx ON api_token_use (token_id, started_at);
