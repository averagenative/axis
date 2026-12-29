-- 20261229234204_conversion_skipped_at_pickup.sql - conversion.skipped for
-- a file a standing run leaves out when it picks it up, and the file's id in
-- every conversion.skipped
-- SPDX-License-Identifier: AGPL-3.0-or-later
--
-- conversion.skipped was written only when a file of a run's list was
-- skipped at its turn (a conversion_run_entry turned 'skipped').  A standing
-- run decides each file that arrives later once, when it picks it up, and a
-- file it leaves out then is a row of conversion_run_excluded with added_at
-- set (a run's first list leaves its rows' added_at NULL, and writes no
-- event: a list of a whole library would be thousands).  Such a row now
-- writes conversion.skipped too, with the reason id as "reason" ("pinned",
-- "kept", "hdr_uncertain", "would_not_shrink" and the like: the reasons of
-- axis-estimate-eligibility.c and of the pick-up), and no "error".  A file it
-- left out as pinned is looked at again when its links drop, so a plugin
-- should not take "pinned" as final.
--
-- Both kinds of conversion.skipped now carry "file_id", so that a plugin can
-- tie the event to the file.linked of the same file.
--
-- Safe on a live database: it replaces one trigger function and adds one
-- statement trigger to conversion_run_excluded, under a brief lock of that
-- table; no row is read or written.

CREATE OR REPLACE FUNCTION plugin_on_run_entry() RETURNS trigger
	LANGUAGE plpgsql SET enable_nestloop = off AS $$
DECLARE
	v jsonb;
BEGIN
	IF NOT plugin_wants('{conversion.skipped}') THEN
		RETURN NULL;
	END IF;
	BEGIN
		IF TG_OP = 'UPDATE' THEN
			SELECT jsonb_agg(x.r ORDER BY x.o1, x.o2) INTO v FROM (
				SELECT jsonb_build_object('n', ev.name, 'e', 'run:' || n.run_id, 't', NULL::bigint, 'f', jsonb_build_object('run_id', n.run_id,
					'file_id', n.file_id,
					'file_path', plugin_root_path(n.root_id, n.rel_path), 'size_bytes', n.size,
					'library', (SELECT name FROM library_root WHERE id = n.root_id),
					'reason', n.reason_code, 'error', n.reason_text)) AS r,
					coalesce(n.id, o.id) AS o1, ev.k AS o2
				FROM new_rows n JOIN old_rows o ON o.id = n.id
				CROSS JOIN LATERAL (VALUES (CASE WHEN n.state = 'skipped' AND o.state IS DISTINCT FROM n.state THEN 'conversion.skipped' END, 0)) ev(name, k)
				WHERE ev.name IS NOT NULL AND (true)
			) x;
		END IF;
		IF v IS NOT NULL THEN
			PERFORM plugin_emit_rows(v);
		END IF;
	EXCEPTION WHEN OTHERS THEN
		RAISE WARNING 'axis: events of the files of a run were not recorded for the plugins: %', SQLERRM;
	END;
	RETURN NULL;
END $$;

-- Once for each statement (see the top of 0101_plugins.sql).
CREATE FUNCTION plugin_on_run_excluded() RETURNS trigger
	LANGUAGE plpgsql SET enable_nestloop = off AS $$
DECLARE
	v jsonb;
BEGIN
	IF NOT plugin_wants('{conversion.skipped}') THEN
		RETURN NULL;
	END IF;
	BEGIN
		SELECT jsonb_agg(x.r ORDER BY x.o1, x.o2) INTO v FROM (
			SELECT jsonb_build_object('n', 'conversion.skipped', 'e', 'run:' || n.run_id, 't', NULL::bigint, 'f', jsonb_build_object('run_id', n.run_id,
				'file_id', n.file_id,
				'file_path', plugin_root_path(f.root_id, f.rel_path), 'size_bytes', n.size,
				'library', (SELECT name FROM library_root WHERE id = f.root_id),
				'reason', n.reason, 'error', NULL::text)) AS r,
				n.file_id AS o1, 0 AS o2
			FROM new_rows n JOIN library_file f ON f.id = n.file_id
			WHERE n.added_at IS NOT NULL
		) x;
		IF v IS NOT NULL THEN
			PERFORM plugin_emit_rows(v);
		END IF;
	EXCEPTION WHEN OTHERS THEN
		RAISE WARNING 'axis: events of the files a run left out were not recorded for the plugins: %', SQLERRM;
	END;
	RETURN NULL;
END $$;

CREATE TRIGGER plugin_run_excluded_insert AFTER INSERT ON conversion_run_excluded REFERENCING NEW TABLE AS new_rows
	FOR EACH STATEMENT EXECUTE FUNCTION plugin_on_run_excluded();
