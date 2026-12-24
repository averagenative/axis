-- 20261224020458_books_mail.sql - Send to Kindle: each person's device
-- addresses, the sends and their states, the wishes to send a book when it
-- arrives, the mail server's state, and the history's four kinds of a send
-- SPDX-License-Identifier: AGPL-3.0-or-later
--
-- (add-books-module, stage 2b, design.md section 6c, "What is stored", with
-- the second reading's findings.)  The reader's part of the same stage,
-- app_user.books_in_hand and book_place, is 20261217025830_books_in_hand.
--
--  - book_device: a person's device address with a name of their own, which
--    an administrator approves.  The address passes the rule of
--    mail/axis-mail-address.h (the CHECK holds its form: no CR, LF, quote,
--    "<", ">", "," or "%" can be in it), in lower case.  UNIQUE (id, user_id)
--    is what the keys from a send and from a wish that tie a device to its
--    person name.
--  - book_send: one send of one book's file to one device, which is the job
--    books.send with the send's id as its payload.  Its states and the four
--    statements that change them are design.md's, "The send".  A send keeps
--    the names it shows as they were, and the SHA-256 of the device's address
--    (address_key), never the address.  One open send of a file to an
--    address for each person (book_send_open).  book_send_device_owner ties
--    a send's device to its person at the commit (deferred), so that the
--    columns' own keys, which set them to null, may run in either order.
--    conversion_id: the EPUB copy that was sent in place of a file of the
--    MOBI family (section 6e).
--  - book_send_wish: "Send to <device> when it arrives", for a book or for a
--    followed series or author: exactly one of the two.
--  - book_mail_status: one row, from which the notice of the mail server is
--    worked out, the last check of the server, and the SIZE last seen with
--    when it was seen (forgotten after a day).
--  - book_event_kind: four kinds more (sent_to_device, send_failed,
--    send_not_known, send_not_made).
--
-- Safe on a live database: four new tables, empty, and one CHECK of
-- book_event replaced NOT VALID and then validated, which reads the table
-- under a SHARE UPDATE EXCLUSIVE lock that lets reads and writes go on.

CREATE TABLE book_device (
	id              bigint      GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
	user_id         bigint      NOT NULL REFERENCES app_user (id) ON DELETE CASCADE,
	name            text        NOT NULL,
	address         text        NOT NULL,
	state           text        NOT NULL DEFAULT 'waiting',
	added_at        timestamptz NOT NULL DEFAULT now(),
	decided_by      bigint      REFERENCES app_user (id) ON DELETE SET NULL,
	decided_by_name text,
	decided_at      timestamptz,

	CONSTRAINT book_device_owner UNIQUE (id, user_id),
	CONSTRAINT book_device_unique UNIQUE (user_id, address),
	CONSTRAINT book_device_form CHECK (
		char_length(name) BETWEEN 1 AND 60 AND name !~ '[[:cntrl:]]'
		AND char_length(address) <= 254 AND address = lower(address)
		AND char_length(split_part(address, '@', 1)) BETWEEN 1 AND 64
		AND address ~ '^[a-z0-9_+-]+(\.[a-z0-9_+-]+)*@([a-z0-9]([a-z0-9-]*[a-z0-9])?\.)+[a-z0-9]([a-z0-9-]*[a-z0-9])?$'
		AND state IN ('waiting', 'approved', 'refused', 'revoked')
		AND (decided_by_name IS NULL OR char_length(decided_by_name) BETWEEN 1 AND 200)
		AND ((state = 'waiting') = (decided_at IS NULL)))
);

CREATE UNIQUE INDEX book_device_name ON book_device (user_id, lower(name));
CREATE INDEX book_device_decided_by ON book_device (decided_by);
CREATE INDEX book_device_address ON book_device (address);
CREATE INDEX book_device_waiting ON book_device (added_at) WHERE state = 'waiting';

CREATE TABLE book_send (
	id               bigint      GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
	book_id          bigint      REFERENCES book (id) ON DELETE SET NULL,
	book_file_id     bigint      REFERENCES book_file (id) ON DELETE SET NULL,
	conversion_id    bigint      REFERENCES book_conversion (id) ON DELETE SET NULL,
	user_id          bigint      REFERENCES app_user (id) ON DELETE SET NULL,
	device_id        bigint      REFERENCES book_device (id) ON DELETE SET NULL,
	address_key      bytea       NOT NULL,
	message_token    text        NOT NULL DEFAULT replace(gen_random_uuid()::text, '-', ''),
	job_id           bigint      REFERENCES job (id) ON DELETE SET NULL,
	book_label       text        NOT NULL,
	user_label       text        NOT NULL,
	device_label     text        NOT NULL,
	why              text        NOT NULL,
	way              text        NOT NULL DEFAULT 'smtp',
	state            text        NOT NULL DEFAULT 'queued',
	lease            uuid,
	tries            integer     NOT NULL DEFAULT 0,
	reason           text,
	server_code      smallint,
	server_status    text,
	server_text      text,
	hash_checked     boolean,
	fix_declarations integer     NOT NULL DEFAULT 0,
	fix_links        integer     NOT NULL DEFAULT 0,
	fix_images       integer     NOT NULL DEFAULT 0,
	unchecked        integer     NOT NULL DEFAULT 0,
	fix_language     text,
	copy_bytes       bigint,
	message_bytes    bigint,
	created_at       timestamptz NOT NULL DEFAULT now(),
	started_at       timestamptz,
	ending_at        timestamptz,
	ended_at         timestamptz,

	CONSTRAINT book_send_device_owner FOREIGN KEY (device_id, user_id) REFERENCES book_device (id, user_id)
		ON DELETE NO ACTION DEFERRABLE INITIALLY DEFERRED,
	CONSTRAINT book_send_form CHECK (
		octet_length(address_key) = 32
		AND message_token ~ '^[0-9a-f]{32}$'
		AND char_length(book_label) BETWEEN 1 AND 600
		AND char_length(user_label) BETWEEN 1 AND 200
		AND char_length(device_label) BETWEEN 1 AND 60
		AND why IN ('by_hand', 'arrived')
		AND way IN ('smtp')
		AND state IN ('queued', 'preparing', 'sending', 'ending', 'sent', 'not_known', 'failed', 'not_sent')
		AND (state NOT IN ('preparing', 'sending', 'ending') OR lease IS NOT NULL)
		AND tries >= 0
		AND (reason IS NULL OR reason ~ '^[a-z_]{1,40}$')
		AND (server_code IS NULL OR (server_code BETWEEN 200 AND 559 AND server_code % 100 < 60))
		AND (server_status IS NULL OR server_status ~ '^[245]\.[0-9]{1,3}\.[0-9]{1,3}$')
		AND (server_text IS NULL OR char_length(server_text) BETWEEN 1 AND 200)
		AND fix_declarations >= 0 AND fix_links >= 0 AND fix_images >= 0 AND unchecked >= 0
		AND (fix_language IS NULL OR char_length(fix_language) BETWEEN 1 AND 35)
		AND (copy_bytes IS NULL OR copy_bytes >= 0) AND (message_bytes IS NULL OR message_bytes >= 0)
		AND ((state IN ('sent', 'not_known', 'failed', 'not_sent')) = (ended_at IS NOT NULL))
		AND (state NOT IN ('ending', 'sent', 'not_known') OR ending_at IS NOT NULL))
);

-- One open send of a file to an address for each person.
CREATE UNIQUE INDEX book_send_open ON book_send (book_file_id, user_id, address_key)
	WHERE state IN ('queued', 'preparing', 'sending', 'ending');
CREATE INDEX book_send_book ON book_send (book_id, created_at DESC);
CREATE INDEX book_send_again ON book_send (book_id, user_id, address_key, created_at);
CREATE INDEX book_send_person ON book_send (user_id, created_at);
CREATE INDEX book_send_made ON book_send (created_at);
CREATE INDEX book_send_not_final ON book_send (state) WHERE state IN ('queued', 'preparing', 'sending', 'ending');
CREATE INDEX book_send_file ON book_send (book_file_id);
CREATE INDEX book_send_device ON book_send (device_id, user_id);
CREATE INDEX book_send_job ON book_send (job_id);
CREATE INDEX book_send_conversion ON book_send (conversion_id);

CREATE TABLE book_send_wish (
	id         bigint      GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
	user_id    bigint      NOT NULL REFERENCES app_user (id) ON DELETE CASCADE,
	device_id  bigint      NOT NULL,
	book_id    bigint      REFERENCES book (id) ON DELETE CASCADE,
	follow_id  bigint      REFERENCES book_follow (id) ON DELETE CASCADE,
	created_at timestamptz NOT NULL DEFAULT now(),

	CONSTRAINT book_send_wish_device FOREIGN KEY (device_id, user_id) REFERENCES book_device (id, user_id)
		ON DELETE CASCADE,
	CONSTRAINT book_send_wish_of CHECK ((book_id IS NULL) <> (follow_id IS NULL))
);

CREATE UNIQUE INDEX book_send_wish_book ON book_send_wish (user_id, device_id, book_id) WHERE book_id IS NOT NULL;
CREATE UNIQUE INDEX book_send_wish_follow ON book_send_wish (user_id, device_id, follow_id) WHERE follow_id IS NOT NULL;
CREATE INDEX book_send_wish_person ON book_send_wish (user_id);
CREATE INDEX book_send_wish_of_book ON book_send_wish (book_id);
CREATE INDEX book_send_wish_of_follow ON book_send_wish (follow_id);
CREATE INDEX book_send_wish_device_ref ON book_send_wish (device_id, user_id);

CREATE TABLE book_mail_status (
	id            smallint    PRIMARY KEY,
	failing_since timestamptz,
	reason        text,
	checked_at    timestamptz,
	size_seen     bigint,
	size_seen_at  timestamptz,

	CONSTRAINT book_mail_status_one CHECK (id = 1),
	CONSTRAINT book_mail_status_form CHECK ((reason IS NULL OR reason ~ '^[a-z_]{1,40}$')
		AND ((failing_since IS NULL) = (reason IS NULL))
		AND (size_seen IS NULL OR size_seen >= 0)
		AND ((size_seen IS NULL) = (size_seen_at IS NULL)))
);

INSERT INTO book_mail_status (id) VALUES (1);

ALTER TABLE book_event DROP CONSTRAINT book_event_kind;
ALTER TABLE book_event ADD CONSTRAINT book_event_kind CHECK (kind IN ('added', 'removed', 'changed', 'searched',
	'skipped', 'grabbed', 'not_sent', 'failed', 'blocklisted', 'unblocked', 'removal', 'completed', 'abandoned',
	'attention', 'imported', 'import_blocked', 'import_waiting', 'import_action', 'upgraded', 'hand_link',
	'handed_over', 'handover_taken', 'handover_not_taken', 'taken_back', 'converted', 'convert_failed',
	'identified', 'unlinked', 'in_calibre', 'handover_imported', 'copy_removed', 'followed', 'unfollowed',
	'sent_to_device', 'send_failed', 'send_not_known', 'send_not_made')) NOT VALID;
ALTER TABLE book_event VALIDATE CONSTRAINT book_event_kind;
