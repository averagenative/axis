/*
 * axis-db-schema.h - the schema check: the live catalog against what the
 * migrations make
 * SPDX-License-Identifier: AGPL-3.0-or-later
 *
 * What the migrations make is known from the schema manifest,
 * data/schema-manifest.txt, compiled into the binary.  It is not written by
 * hand: `make schema-manifest` applies every migration to an empty database
 * and reads its catalog with axis_db_schema_read(), the same statement the
 * check runs, and tests/test-db-schema.c fails when the file in the tree is
 * not what that reading gives (/db/schema/manifest).  So the migrations stay
 * the one source of the schema, and the manifest is their reading.
 *
 * A fact is one line, fields separated by tabs:
 *
 *   KIND NAME [FIELD=VALUE]...
 *
 * KIND is table, column, constraint, index, trigger, function, view, type,
 * sequence or extension.  NAME is the object's own name, prefixed with its
 * table and a '.' for a column, a constraint, an index and a trigger
 * ("movie.title_id"); a sequence that numbers a column is named as that
 * column; a function by its name and argument types ("f(path text)").  The
 * fields are what the catalog says of it, normalized so that every
 * supported PostgreSQL major version (15 to 18) says it the same way: types
 * by format_type(), keys and triggers from the catalog's own columns, an
 * index from USING onwards, a check constraint as pg_get_constraintdef()
 * writes it, a function's body by its SHA-256, a view by its columns and the
 * columns it reads (its deparsed text differs between 15 and 16).  Only the
 * schema the session works in (current_schema()) is read, and nothing that
 * belongs to an extension.  Storage options (autovacuum thresholds),
 * owners, privileges and comments are not facts: an administrator may tune
 * them.
 *
 * Read only, in a transaction of its own, with a lock timeout of
 * AXIS_DB_SCHEMA_LOCK_TIMEOUT_MS: reading a column's default or a view
 * takes an ACCESS SHARE lock on its table, which waits only behind an
 * ACCESS EXCLUSIVE lock (a VACUUM FULL, an ALTER TABLE) of another session.
 */

#ifndef AXIS_DB_SCHEMA_H
#define AXIS_DB_SCHEMA_H

#include <glib.h>

#include "db/axis-db-pool.h"

G_BEGIN_DECLS

#define AXIS_DB_SCHEMA_LOCK_TIMEOUT_MS      2000
#define AXIS_DB_SCHEMA_STATEMENT_TIMEOUT_MS 30000

/* What /readyz says while the check holds readiness back. */
#define AXIS_DB_SCHEMA_NOT_READY "not ready: schema check"

/**
 * AxisDbSchemaMode:
 * @AXIS_DB_SCHEMA_STRICT: a difference keeps the daemon from reporting
 *   ready (the default)
 * @AXIS_DB_SCHEMA_WARN: differences are logged and shown, and the daemon
 *   reports ready all the same: for an administrator who changed the schema
 *   knowingly ([database] schema_check = warn, AXIS_DATABASE_SCHEMA_CHECK)
 */
typedef enum
{
	AXIS_DB_SCHEMA_STRICT = 0,
	AXIS_DB_SCHEMA_WARN
} AxisDbSchemaMode;

/**
 * AxisDbSchemaReport:
 * @differences: (element-type utf8): one sentence for each object of Axis's
 *   that is missing or differs, and for each object Axis does not make that
 *   can refuse or change what Axis writes (a unique index, a constraint, a
 *   trigger, or a NOT NULL column without a default, on a table of Axis's);
 *   in the order of the manifest
 * @notes: (element-type utf8): one sentence for each object Axis does not
 *   make that is left alone (a table, a plain index, a view, a function, a
 *   nullable column); what is on a table Axis does not make is not listed
 *   apart from that table
 * @checked: the facts the manifest holds
 * @found: the facts the catalog gave
 * @ms: how long the reading took, in milliseconds
 * @not_run: (nullable): why the check could not be made (a lock not had in
 *   time, a manifest that cannot be read); there are then no differences
 * @mode: as the check was made with
 */
typedef struct
{
	GPtrArray        *differences;
	GPtrArray        *notes;
	guint             checked;
	guint             found;
	gdouble           ms;
	gchar            *not_run;
	AxisDbSchemaMode  mode;
} AxisDbSchemaReport;

void
axis_db_schema_report_free(AxisDbSchemaReport *report);

G_DEFINE_AUTOPTR_CLEANUP_FUNC(AxisDbSchemaReport, axis_db_schema_report_free)

/**
 * axis_db_schema_report_blocks:
 * @report: (nullable): a report
 *
 * Returns: %TRUE when @report keeps the daemon from reporting ready: it has
 *   differences and was made in %AXIS_DB_SCHEMA_STRICT
 */
gboolean
axis_db_schema_report_blocks(const AxisDbSchemaReport *report);

/**
 * axis_db_schema_read:
 * @pool: the database
 * @facts: (out) (transfer full) (element-type utf8): the facts, one line
 *   each as above, sorted
 * @error: (nullable): return location for an error
 *
 * Reads the catalog: one statement, in a read-only transaction with the
 * lock and statement timeouts above.
 *
 * Returns: %TRUE when it was read
 */
gboolean
axis_db_schema_read(
	AxisDbPool  *pool,
	GPtrArray  **facts,
	GError     **error
);

/**
 * axis_db_schema_manifest:
 *
 * Returns: (transfer none): the manifest compiled into this binary
 *   (data/schema-manifest.txt)
 */
const gchar *
axis_db_schema_manifest(void);

/**
 * axis_db_schema_manifest_text:
 * @facts: (element-type utf8): facts as axis_db_schema_read() gives them
 *
 * Returns: (transfer full): the text of a manifest that holds @facts: the
 *   header that says where it comes from, then one line a fact
 */
gchar *
axis_db_schema_manifest_text(GPtrArray *facts);

/**
 * axis_db_schema_compare:
 * @manifest: a manifest's text (lines that begin with '#' and empty lines
 *   are not facts)
 * @facts: (element-type utf8): what the catalog gave
 * @mode: kept in the report
 *
 * Returns: (transfer full): what differs, and what is extra
 */
AxisDbSchemaReport *
axis_db_schema_compare(
	const gchar      *manifest,
	GPtrArray        *facts,
	AxisDbSchemaMode  mode
);

/**
 * axis_db_schema_check:
 * @pool: the database, migrated
 * @manifest: (nullable): the manifest to compare with; %NULL: the one
 *   compiled in
 * @mode: what a difference does
 *
 * Reads the catalog, compares it with @manifest and logs the outcome: a
 * warning for each difference, an info line for each note, and a summary
 * line (a warning when there are differences, saying whether the daemon
 * reports ready; else an info line with the time the check took).  A check
 * that cannot be made is a warning and keeps nothing back.
 *
 * Returns: (transfer full): the report, never %NULL
 */
AxisDbSchemaReport *
axis_db_schema_check(
	AxisDbPool       *pool,
	const gchar      *manifest,
	AxisDbSchemaMode  mode
);

G_END_DECLS

#endif /* AXIS_DB_SCHEMA_H */
