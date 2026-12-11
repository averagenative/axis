-- 20261211171710_attention_end_stands_alone.sql - an ended notice's reason
-- names what it was about, and says whether it stands alone
-- SPDX-License-Identifier: AGPL-3.0-or-later
--
-- (ended-notice-says-why, its wording.)  The reason of attention.ended
-- (20261210224900_attention_end_reason.sql) names the thing the notice was
-- about ("The indexer Gull was deleted."), so that a person can read it
-- without the notice's sentence.  The thing may be gone when the notice
-- ends, so its name is kept from when the notice was told:
--
--   attention_told.name  the name the notice's sentence drew as a name (a
--                        disk's, a download client's, an indexer's, a
--                        worker's), as the board last saw it; NULL for a
--                        notice that names none, and for a row told before
--                        this migration.  Cut to 200 characters.
--
-- attention_items() reads "name" from each element of the board's notices
-- (an element without it has none), and attention_tell() keeps it in the
-- row.  Each element of p_reasons may carry "stands_alone" (a boolean):
-- whether the reason names what the notice was about, so that the notice's
-- sentence adds nothing.  attention.ended carries it as
-- "reason_stands_alone", false when the element has none and when no reason
-- was given.  How long a problem lasted is worked out by the board from the
-- row's "since" and "gone_since", which it already has: nothing new is
-- stored for it.
--
-- Safe on a live database: a column added with no default (no rewrite of the
-- table, a brief lock of a table of a few rows), and two functions made
-- again.  attention_items() is dropped and made again, since the columns it
-- returns change; attention_tell() keeps its arguments and is replaced.  The
-- daemon that applies it is the only caller (the database lock).  An older
-- daemon still calls attention_tell() with the same arguments, and its
-- elements have no "name": its rows then have none.

ALTER TABLE attention_told ADD COLUMN name text;
ALTER TABLE attention_told ADD CONSTRAINT attention_told_name CHECK (name IS NULL OR char_length(name) <= 200);

DROP FUNCTION attention_items(jsonb);

-- The board's notices: each element {"kind", "subject", "severity", "count",
-- "since" (seconds since 1970, or null), "text", "name" (or null), "link"}.
-- One for each thing, the most serious when the board had two; what does
-- not fit the table is left out, or cut to fit.
CREATE FUNCTION attention_items(p_items jsonb)
	RETURNS TABLE (kind text, subject text, severity smallint, count bigint, since bigint, text text, name text,
		link text)
	LANGUAGE sql IMMUTABLE AS $$
	SELECT DISTINCT ON (i.kind, coalesce(i.subject, '')) i.kind, coalesce(i.subject, ''), i.severity,
		greatest(coalesce(i.count, 0), 0), CASE WHEN i.since > 0 THEN i.since END, left(coalesce(i.text, ''), 1000),
		left(nullif(i.name, ''), 200),
		CASE WHEN char_length(i.link) BETWEEN 1 AND 300 AND left(i.link, 1) = '/' THEN i.link ELSE '/attention' END
	FROM jsonb_to_recordset(coalesce(p_items, '[]')) AS i(kind text, subject text, severity smallint, count bigint,
		since bigint, text text, name text, link text)
	WHERE i.kind ~ '^[a-z][a-z0-9_.]{0,62}$' AND char_length(coalesce(i.subject, '')) <= 64
		AND i.severity BETWEEN 1 AND 3
	ORDER BY i.kind, coalesce(i.subject, ''), i.severity DESC
$$;

-- Returns the number of rows that are gone and not yet told ended: the board
-- calls it again at its next reading while there are any.
CREATE OR REPLACE FUNCTION attention_tell(p_items jsonb, p_unknown jsonb, p_whole boolean, p_now timestamptz,
	p_started timestamptz, p_quiet interval, p_settle interval, p_reasons jsonb) RETURNS integer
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
	INSERT INTO attention_told AS t (kind, subject, severity, count, text, name, link, since, told_at)
	SELECT i.kind, i.subject, i.severity, i.count, i.text, i.name, i.link, i.since, p_now FROM attention_items(p_items) i
	ON CONFLICT (kind, subject) DO UPDATE SET
		told_at = CASE WHEN EXCLUDED.severity > t.severity THEN EXCLUDED.told_at ELSE t.told_at END,
		severity = GREATEST(t.severity, EXCLUDED.severity), count = EXCLUDED.count, text = EXCLUDED.text,
		name = EXCLUDED.name, link = EXCLUDED.link, since = EXCLUDED.since, gone_since = NULL
	WHERE (t.severity, t.count, t.text, t.name, t.link, t.since) IS DISTINCT FROM
		(GREATEST(t.severity, EXCLUDED.severity), EXCLUDED.count, EXCLUDED.text, EXCLUDED.name, EXCLUDED.link,
		EXCLUDED.since) OR t.gone_since IS NOT NULL;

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
			SELECT e.*, left(coalesce(x.reason, ''), 1000) AS reason, coalesce(x.reason <> '' AND x.stands_alone, false)
				AS stands_alone
			FROM ended e
			LEFT JOIN LATERAL (SELECT y.reason, y.stands_alone FROM jsonb_to_recordset(coalesce(p_reasons, '[]'))
				AS y(kind text, subject text, reason text, stands_alone boolean)
				WHERE y.kind = e.kind AND coalesce(y.subject, '') = e.subject AND y.reason IS NOT NULL LIMIT 1) x ON true
			ORDER BY e.kind, e.subject
		LOOP
			PERFORM plugin_emit('attention.ended', 'attention:' || r.kind || '/' || r.subject, NULL,
				jsonb_build_object('notice', r.kind, 'subject', r.subject, 'text', r.text, 'reason', r.reason,
					'reason_stands_alone', r.stands_alone, 'link', r.link, 'count', r.count, 'since', r.since,
					'state', 'ended', 'old_state', attention_level_name(r.severity)));
		END LOOP;
	END IF;

	SELECT count(*) INTO v_gone FROM attention_told WHERE gone_since IS NOT NULL;
	RETURN v_gone;
END $$;

-- Found whatever the search path of who calls them is: a function made
-- again, or replaced, loses the setting.
ALTER FUNCTION attention_items(jsonb) SET search_path FROM CURRENT;
ALTER FUNCTION attention_tell(jsonb, jsonb, boolean, timestamptz, timestamptz, interval, interval, jsonb)
	SET search_path FROM CURRENT;
