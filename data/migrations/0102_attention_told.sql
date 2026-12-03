-- 0102_attention_told.sql - what was told outside Axis of the notices of the
-- page "Needs attention", and the function that tells it
-- SPDX-License-Identifier: AGPL-3.0-or-later
--
-- (notices-outside-axis, slice 1.)  While plugins are on, the board of the
-- notices (web/axis-web-attention.c) calls attention_tell() with what a
-- reading found: every notice on the board, what its sources could not know
-- yet, and whether every source was read.  The function compares that with
-- attention_told, changes the table, and writes the plugin events
-- attention.raised and attention.ended through plugin_emit(), in one
-- statement and so in one transaction: the record and the event are both
-- there, or neither is.  Unlike the triggers of 0101_plugins.sql it lets an
-- error through to its caller, which tries again at a later reading; the
-- table is the truth.
--
--   attention_told  one row for each notice that was told raised and not yet
--                   told ended: its kind and subject (as attention_dismissal
--                   has them), the level, number, sentence and page it was
--                   last seen with, when it began, when it was last told
--                   raised, and since when a whole reading has found it gone.
--                   attention_dismissal holds no sentence on purpose; this
--                   one does, because "ended" must say what ended also after
--                   a restart, when the board has nothing of the notice.  The
--                   sentence names a disk, a client or a title, as the
--                   plugins' events already do.  The row goes when its end is
--                   told.
--
-- What is told:
--
--   raised  a notice on the board with no row, and one whose level rose
--           above the level its row was last seen with.  A level that drops,
--           a number, a sentence or a "since" that changes changes the row
--           and tells nothing.
--   ended   a notice whose row a whole reading (p_whole) first found gone at
--           least p_quiet ago, and found gone at every whole reading since;
--           one told before this daemon started (p_started) not before
--           p_started + p_settle, since some waits begin again with the
--           daemon.  A notice whose source cannot know yet (p_unknown) is
--           not gone.
--
-- Safe on a live database: a new table and new functions; nothing that
-- exists is changed.  An older daemon reads none of this.

CREATE TABLE attention_told (
	kind       text        NOT NULL,
	subject    text        NOT NULL DEFAULT '',
	severity   smallint    NOT NULL,
	count      bigint      NOT NULL,
	text       text        NOT NULL,
	link       text        NOT NULL,
	since      bigint,
	told_at    timestamptz NOT NULL,
	gone_since timestamptz,

	PRIMARY KEY (kind, subject),
	CONSTRAINT attention_told_form CHECK (
		kind ~ '^[a-z][a-z0-9_.]{0,62}$'
		AND char_length(subject) <= 64
		AND severity BETWEEN 1 AND 3
		AND count >= 0
		AND char_length(text) <= 1000
		AND char_length(link) BETWEEN 1 AND 300 AND left(link, 1) = '/'
		AND (since IS NULL OR since >= 0))
);

-- A level by its name in the events (AxisAttentionLevel).
CREATE FUNCTION attention_level_name(p_severity integer) RETURNS text
	LANGUAGE sql IMMUTABLE AS $$
	SELECT CASE p_severity WHEN 3 THEN 'not-working' WHEN 2 THEN 'waiting-for-you' WHEN 1 THEN 'worth-a-look' END
$$;

-- The board's notices: each element {"kind", "subject", "severity", "count",
-- "since" (seconds since 1970, or null), "text", "link"}.  One for each
-- thing, the most serious when the board had two; what does not fit the
-- table is left out, or cut to fit.
CREATE FUNCTION attention_items(p_items jsonb)
	RETURNS TABLE (kind text, subject text, severity smallint, count bigint, since bigint, text text, link text)
	LANGUAGE sql IMMUTABLE AS $$
	SELECT DISTINCT ON (i.kind, coalesce(i.subject, '')) i.kind, coalesce(i.subject, ''), i.severity,
		greatest(coalesce(i.count, 0), 0), CASE WHEN i.since > 0 THEN i.since END, left(coalesce(i.text, ''), 1000),
		CASE WHEN char_length(i.link) BETWEEN 1 AND 300 AND left(i.link, 1) = '/' THEN i.link ELSE '/attention' END
	FROM jsonb_to_recordset(coalesce(p_items, '[]')) AS i(kind text, subject text, severity smallint, count bigint,
		since bigint, text text, link text)
	WHERE i.kind ~ '^[a-z][a-z0-9_.]{0,62}$' AND char_length(coalesce(i.subject, '')) <= 64
		AND i.severity BETWEEN 1 AND 3
	ORDER BY i.kind, coalesce(i.subject, ''), i.severity DESC
$$;

-- Whether a source said it cannot know yet of the notice @p_kind about
-- @p_subject: each element of @p_unknown {"kind", "subject"}, a subject of
-- null for every subject of the kind.
CREATE FUNCTION attention_unknown(p_unknown jsonb, p_kind text, p_subject text) RETURNS boolean
	LANGUAGE sql IMMUTABLE AS $$
	SELECT EXISTS (SELECT 1 FROM jsonb_to_recordset(coalesce(p_unknown, '[]')) AS u(kind text, subject text)
		WHERE u.kind = p_kind AND (u.subject IS NULL OR u.subject = p_subject))
$$;

-- Returns the number of rows that are gone and not yet told ended: the board
-- calls it again at its next reading while there are any.
CREATE FUNCTION attention_tell(p_items jsonb, p_unknown jsonb, p_whole boolean, p_now timestamptz,
	p_started timestamptz, p_quiet interval, p_settle interval) RETURNS integer
	LANGUAGE plpgsql AS $$
DECLARE
	r      record;
	v_gone integer;
BEGIN
	-- One caller at a time, so that two daemons that tell at once do not both
	-- write attention.raised for a notice that has no row yet.
	PERFORM pg_advisory_xact_lock(hashtext('axis.attention.tell'), 0);

	-- Raised, in one order whatever the board's: the events of one notice
	-- reach a plugin in order through their entity.
	FOR r IN
		SELECT i.kind, i.subject, i.severity, i.count, i.since, i.text, i.link, t.severity AS before
		FROM attention_items(p_items) i
		LEFT JOIN attention_told t ON t.kind = i.kind AND t.subject = i.subject
		WHERE t.kind IS NULL OR i.severity > t.severity
		ORDER BY i.kind, i.subject
	LOOP
		PERFORM plugin_emit('attention.raised', 'attention:' || r.kind || '/' || r.subject, NULL,
			jsonb_build_object('notice', r.kind, 'subject', r.subject, 'text', r.text, 'link', r.link, 'count', r.count,
				'since', r.since, 'state', attention_level_name(r.severity), 'old_state',
				attention_level_name(r.before)));
	END LOOP;

	-- Every notice on the board as it was seen, and not gone, with the highest
	-- level told for it (a drop and a rise to the same level is told once); a row that is
	-- as it was is not written again.
	INSERT INTO attention_told AS t (kind, subject, severity, count, text, link, since, told_at)
	SELECT i.kind, i.subject, i.severity, i.count, i.text, i.link, i.since, p_now FROM attention_items(p_items) i
	ON CONFLICT (kind, subject) DO UPDATE SET
		told_at = CASE WHEN EXCLUDED.severity > t.severity THEN EXCLUDED.told_at ELSE t.told_at END,
		severity = GREATEST(t.severity, EXCLUDED.severity), count = EXCLUDED.count, text = EXCLUDED.text, link = EXCLUDED.link,
		since = EXCLUDED.since, gone_since = NULL
	WHERE (t.severity, t.count, t.text, t.link, t.since) IS DISTINCT FROM
		(GREATEST(t.severity, EXCLUDED.severity), EXCLUDED.count, EXCLUDED.text, EXCLUDED.link, EXCLUDED.since) OR t.gone_since IS NOT NULL;

	-- What a source cannot know yet is not gone: its quiet time begins again
	-- once the source knows.
	UPDATE attention_told t SET gone_since = NULL
	WHERE t.gone_since IS NOT NULL AND attention_unknown(p_unknown, t.kind, t.subject)
		AND NOT EXISTS (SELECT 1 FROM attention_items(p_items) i WHERE i.kind = t.kind AND i.subject = t.subject);

	-- Only a reading in which every source was read finds a notice gone, and
	-- ends one.
	IF p_whole THEN
		UPDATE attention_told t SET gone_since = p_now
		WHERE t.gone_since IS NULL
			AND NOT EXISTS (SELECT 1 FROM attention_items(p_items) i WHERE i.kind = t.kind AND i.subject = t.subject)
			AND NOT attention_unknown(p_unknown, t.kind, t.subject);

		FOR r IN
			WITH ended AS (
				DELETE FROM attention_told t
				WHERE t.gone_since IS NOT NULL AND t.gone_since <= p_now - p_quiet
					AND (t.told_at >= p_started OR p_now >= p_started + p_settle)
				RETURNING t.kind, t.subject, t.severity, t.count, t.since, t.text, t.link)
			SELECT * FROM ended ORDER BY kind, subject
		LOOP
			PERFORM plugin_emit('attention.ended', 'attention:' || r.kind || '/' || r.subject, NULL,
				jsonb_build_object('notice', r.kind, 'subject', r.subject, 'text', r.text, 'link', r.link,
					'count', r.count, 'since', r.since, 'state', 'ended', 'old_state',
					attention_level_name(r.severity)));
		END LOOP;
	END IF;

	SELECT count(*) INTO v_gone FROM attention_told WHERE gone_since IS NOT NULL;
	RETURN v_gone;
END $$;

-- Found whatever the search path of who calls them is.
ALTER FUNCTION attention_level_name(integer) SET search_path FROM CURRENT;
ALTER FUNCTION attention_items(jsonb) SET search_path FROM CURRENT;
ALTER FUNCTION attention_unknown(jsonb, text, text) SET search_path FROM CURRENT;
ALTER FUNCTION attention_tell(jsonb, jsonb, boolean, timestamptz, timestamptz, interval, interval)
	SET search_path FROM CURRENT;
