-- 20261210224900_attention_end_reason.sql - the event attention.ended says
-- why the notice ended (ended-notice-says-why)
-- SPDX-License-Identifier: AGPL-3.0-or-later
--
-- attention_tell() (0102_attention_told.sql) takes one more argument,
-- p_reasons: for the notices that the call is about to tell ended, the
-- sentence that says what is true now, such as "The disk Attic is online
-- again.".  The board of the notices (web/axis-web-attention.c) works the
-- sentences out on its reading's thread, from the notice's kind and from
-- what Axis can read at that moment, just before it calls this function.
-- Each element is {"kind", "subject", "reason"}.  The event attention.ended
-- carries it in the field "reason": empty for a notice that has none in
-- p_reasons, cut to 1000 characters.  Nothing else changes: what is told,
-- and when, and what attention_told holds are as before.
--
-- The function is dropped and made again, since its arguments change.  No
-- table is touched, so it is safe on a live database; the daemon that
-- applies it is the only caller (the database lock).

DROP FUNCTION attention_tell(jsonb, jsonb, boolean, timestamptz, timestamptz, interval, interval);

-- Returns the number of rows that are gone and not yet told ended: the board
-- calls it again at its next reading while there are any.
CREATE FUNCTION attention_tell(p_items jsonb, p_unknown jsonb, p_whole boolean, p_now timestamptz,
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
			SELECT e.*, left(coalesce((SELECT x.reason FROM jsonb_to_recordset(coalesce(p_reasons, '[]'))
				AS x(kind text, subject text, reason text)
				WHERE x.kind = e.kind AND coalesce(x.subject, '') = e.subject AND x.reason IS NOT NULL LIMIT 1), ''),
				1000) AS reason
			FROM ended e ORDER BY e.kind, e.subject
		LOOP
			PERFORM plugin_emit('attention.ended', 'attention:' || r.kind || '/' || r.subject, NULL,
				jsonb_build_object('notice', r.kind, 'subject', r.subject, 'text', r.text, 'reason', r.reason,
					'link', r.link, 'count', r.count, 'since', r.since, 'state', 'ended', 'old_state',
					attention_level_name(r.severity)));
		END LOOP;
	END IF;

	SELECT count(*) INTO v_gone FROM attention_told WHERE gone_since IS NOT NULL;
	RETURN v_gone;
END $$;

-- Found whatever the search path of who calls it is.
ALTER FUNCTION attention_tell(jsonb, jsonb, boolean, timestamptz, timestamptz, interval, interval, jsonb)
	SET search_path FROM CURRENT;
