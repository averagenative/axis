/*
 * axis-db-schema.c - the schema check: the live catalog against what the
 * migrations make
 * SPDX-License-Identifier: AGPL-3.0-or-later
 *
 * One statement reads every fact (axis-db-schema.h says what a fact is).
 * The comparison is by kind and name: a fact of the manifest that the
 * catalog lacks is missing, one whose fields differ is different (each
 * field that differs is named), and a fact the catalog has beyond the
 * manifest is extra.  An extra table, view, function, type, sequence or
 * extension, a plain index, and a column that allows NULL or has a default
 * change nothing Axis does: they are notes.  An extra unique index,
 * constraint or trigger on a table of Axis's, and an extra NOT NULL column
 * without a default there, can refuse or change what Axis writes: they are
 * differences.  What is on a table that is missing, or that Axis does not
 * make, is said with that table and not apart.
 */

#include "db/axis-db-schema.h"
#include "db/axis-db-error.h"
#include "db/axis-db-conn.h"
#include "db/axis-db-result.h"
#include "axis-schema-resource.h"

#include <stdlib.h>
#include <string.h>

#define MANIFEST_PATH "/axis/schema/schema-manifest.txt"

/* chr(9) separates the fields of a fact: a tab, which no name, type or
 * deparsed expression holds (white space in an expression is a space). */
#define T " || chr(9) || "

/* The names of a key's columns, in the key's order. */
#define KEY_COLUMNS(keys, rel) \
	"(SELECT string_agg(a.attname, ', ' ORDER BY k.n) FROM unnest(" keys ") WITH ORDINALITY k(attnum, n)" \
	" JOIN pg_attribute a ON a.attrelid = " rel " AND a.attnum = k.attnum)"

/* Deparsed text with each run of white space made one space:
 * pg_get_constraintdef() breaks a long expression over lines, and where
 * it breaks is not the schema. */
#define ONE_LINE(text) "regexp_replace(" text ", '[[:space:]]+', ' ', 'g')"

/* A check's deparsed text without its brackets.  PostgreSQL keeps the
 * nesting an expression was written with: "a BETWEEN 1 AND 2 AND b" is
 * stored as ((a >= 1) AND (a <= 2)) AND (b), and a database restored from
 * pg_dump, which reads the deparsed text again, stores it flat as (a >= 1)
 * AND (a <= 2) AND (b).  Both are the same check, so the brackets are not
 * compared (found on a restored copy: 54 checks differed in nothing else).
 * A check changed only in how its ANDs and ORs are grouped is therefore not
 * seen as a difference. */
#define NO_BRACKETS(text) "translate(" text ", '()', '')"

#define ACTION(column) \
	"CASE " column " WHEN 'a' THEN 'no action' WHEN 'r' THEN 'restrict' WHEN 'c' THEN 'cascade'" \
	" WHEN 'n' THEN 'set null' ELSE 'set default' END"

/*
 * Every fact, sorted.  Each part is one kind; ns is the session's schema,
 * ext what belongs to an extension (left out), rel the relations of the
 * schema that are no extension's.  Checked to read the same on PostgreSQL
 * 15, 16, 17 and 18 for the whole of data/migrations.
 */
static const gchar facts_sql[] =
	"WITH ns AS (SELECT oid FROM pg_namespace WHERE nspname = current_schema()),"
	" ext AS (SELECT classid, objid FROM pg_depend WHERE deptype = 'e'),"
	" rel AS (SELECT c.oid, c.relname, c.relkind FROM pg_class c JOIN ns ON c.relnamespace = ns.oid"
	"  WHERE c.relkind IN ('r', 'p', 'v', 'm', 'S')"
	"  AND NOT EXISTS (SELECT 1 FROM ext WHERE ext.classid = 'pg_class'::regclass AND ext.objid = c.oid)),"
	" tbl AS (SELECT * FROM rel WHERE relkind IN ('r', 'p'))"
	" SELECT kind, name, detail FROM ("
	/* Tables. */
	"  SELECT 'table' AS kind, t.relname::text AS name, '' AS detail FROM tbl t"
	/* Columns: the type, NULL or not, the default, identity, the
	 * generation expression, a collation that is not the type's. */
	"  UNION ALL SELECT 'column', t.relname || '.' || a.attname,"
	"   'type=' || format_type(a.atttypid, a.atttypmod)"
	T "'null=' || CASE WHEN a.attnotnull THEN 'no' ELSE 'yes' END"
	T "'default=' || CASE WHEN a.attgenerated = '' THEN coalesce(" ONE_LINE("pg_get_expr(d.adbin, d.adrelid)") ", '')"
	"    ELSE '' END"
	T "'identity=' || CASE a.attidentity WHEN 'a' THEN 'always' WHEN 'd' THEN 'by default' ELSE '' END"
	T "'generated=' || CASE WHEN a.attgenerated <> '' THEN coalesce(" ONE_LINE("pg_get_expr(d.adbin, d.adrelid)")
	" , '') ELSE '' END"
	"   || CASE WHEN a.attcollation <> 0 AND a.attcollation <> ty.typcollation THEN chr(9) || 'collation=' ||"
	"    (SELECT collname FROM pg_collation WHERE oid = a.attcollation) ELSE '' END"
	"  FROM tbl t JOIN pg_attribute a ON a.attrelid = t.oid AND a.attnum > 0 AND NOT a.attisdropped"
	"  JOIN pg_type ty ON ty.oid = a.atttypid"
	"  LEFT JOIN pg_attrdef d ON d.adrelid = a.attrelid AND d.adnum = a.attnum"
	/* Constraints (not the NOT NULL ones PostgreSQL 18 keeps here too:
	 * the columns say those). */
	"  UNION ALL SELECT 'constraint', t.relname || '.' || c.conname,"
	"   'type=' || CASE c.contype WHEN 'p' THEN 'primary key' WHEN 'u' THEN 'unique' WHEN 'f' THEN 'foreign key'"
	"    WHEN 'c' THEN 'check' ELSE 'exclusion' END"
	"   || CASE WHEN c.contype IN ('p', 'u', 'f') THEN chr(9) || 'columns=' || " KEY_COLUMNS("c.conkey", "c.conrelid")
	"    ELSE '' END"
	"   || CASE WHEN c.contype IN ('p', 'u') THEN chr(9) || 'nulls=' ||"
	"    CASE WHEN i.indnullsnotdistinct THEN 'not distinct' ELSE 'distinct' END ELSE '' END"
	"   || CASE WHEN c.contype = 'f' THEN chr(9) || 'references=' || f.relname || ' (' ||"
	"    " KEY_COLUMNS("c.confkey", "c.confrelid") " || ')'"
	T "'on update=' || " ACTION("c.confupdtype")
	T "'on delete=' || " ACTION("c.confdeltype")
	T "'match=' || CASE c.confmatchtype WHEN 'f' THEN 'full' WHEN 'p' THEN 'partial' ELSE 'simple' END"
	"    ELSE '' END"
	"   || CASE WHEN c.contype IN ('c', 'x') THEN chr(9) || 'definition=' ||"
	"    regexp_replace(" ONE_LINE(NO_BRACKETS("pg_get_constraintdef(c.oid)")) ", ' NOT VALID$', '') ELSE '' END"
	T "'deferrable=' || CASE WHEN NOT c.condeferrable THEN 'no' WHEN c.condeferred THEN 'initially deferred'"
	"    ELSE 'initially immediate' END"
	T "'valid=' || CASE WHEN c.convalidated THEN 'yes' ELSE 'no' END"
	"  FROM tbl t JOIN pg_constraint c ON c.conrelid = t.oid AND c.contype IN ('p', 'u', 'f', 'c', 'x')"
	"  LEFT JOIN pg_index i ON i.indexrelid = c.conindid"
	"  LEFT JOIN pg_class f ON f.oid = c.confrelid"
	/* Indexes that are not a constraint's: from USING on, as the table's
	 * name before it is written with its schema. */
	"  UNION ALL SELECT 'index', t.relname || '.' || x.relname,"
	"   'unique=' || CASE WHEN i.indisunique THEN 'yes' ELSE 'no' END"
	T "'definition=' || " ONE_LINE("substr(pg_get_indexdef(i.indexrelid), strpos(pg_get_indexdef(i.indexrelid),"
	"    ' USING ') + 1)")
	T "'valid=' || CASE WHEN i.indisvalid AND i.indisready THEN 'yes' ELSE 'no' END"
	"  FROM tbl t JOIN pg_index i ON i.indrelid = t.oid JOIN pg_class x ON x.oid = i.indexrelid"
	"  WHERE NOT EXISTS (SELECT 1 FROM pg_constraint c WHERE c.conindid = i.indexrelid AND c.conrelid = t.oid"
	"   AND c.contype IN ('p', 'u', 'x'))"
	/* Triggers, from the catalog's bits. */
	"  UNION ALL SELECT 'trigger', t.relname || '.' || g.tgname,"
	"   'timing=' || CASE WHEN g.tgtype & 2 <> 0 THEN 'before' WHEN g.tgtype & 64 <> 0 THEN 'instead of'"
	"    ELSE 'after' END"
	T "'events=' || concat_ws(', ', CASE WHEN g.tgtype & 4 <> 0 THEN 'insert' END,"
	"    CASE WHEN g.tgtype & 16 <> 0 THEN 'update' END, CASE WHEN g.tgtype & 8 <> 0 THEN 'delete' END,"
	"    CASE WHEN g.tgtype & 32 <> 0 THEN 'truncate' END)"
	T "'columns=' || coalesce(" KEY_COLUMNS("g.tgattr::int2[]", "g.tgrelid") ", '')"
	T "'level=' || CASE WHEN g.tgtype & 1 <> 0 THEN 'row' ELSE 'statement' END"
	T "'function=' || p.proname"
	T "'arguments=' || encode(g.tgargs, 'escape')"
	T "'when=' || coalesce(" ONE_LINE("substring(pg_get_triggerdef(g.oid) FROM ' WHEN [(](.*)[)] EXECUTE ')") ", '')"
	T "'enabled=' || CASE g.tgenabled WHEN 'O' THEN 'yes' WHEN 'D' THEN 'no' WHEN 'R' THEN 'replica only'"
	"    ELSE 'always' END"
	"  FROM tbl t JOIN pg_trigger g ON g.tgrelid = t.oid AND NOT g.tgisinternal JOIN pg_proc p ON p.oid = g.tgfoid"
	/* Functions: what they take and give, and a fingerprint of the body. */
	"  UNION ALL SELECT 'function', p.proname || '(' || pg_get_function_identity_arguments(p.oid) || ')',"
	"   'returns=' || coalesce(pg_get_function_result(p.oid), '')"
	T "'language=' || l.lanname"
	T "'volatility=' || CASE p.provolatile WHEN 'i' THEN 'immutable' WHEN 's' THEN 'stable' ELSE 'volatile' END"
	T "'strict=' || CASE WHEN p.proisstrict THEN 'yes' ELSE 'no' END"
	T "'security=' || CASE WHEN p.prosecdef THEN 'definer' ELSE 'invoker' END"
	T "'body=' || encode(sha256(convert_to(coalesce(p.prosrc, ''), 'UTF8')), 'hex')"
	"  FROM pg_proc p JOIN ns ON p.pronamespace = ns.oid JOIN pg_language l ON l.oid = p.prolang"
	"  WHERE NOT EXISTS (SELECT 1 FROM ext WHERE ext.classid = 'pg_proc'::regclass AND ext.objid = p.oid)"
	/* Views: their columns, and the columns they read. */
	"  UNION ALL SELECT 'view', v.relname,"
	"   'columns=' || coalesce((SELECT string_agg(a.attname || ' ' || format_type(a.atttypid, a.atttypmod), ', '"
	"    ORDER BY a.attnum) FROM pg_attribute a WHERE a.attrelid = v.oid AND a.attnum > 0 AND NOT a.attisdropped), '')"
	T "'uses=' || coalesce((SELECT string_agg(DISTINCT u.relname || CASE WHEN d.refobjsubid > 0 THEN '.' ||"
	"    ua.attname ELSE '' END, ', ') FROM pg_rewrite r JOIN pg_depend d ON d.classid = 'pg_rewrite'::regclass"
	"    AND d.objid = r.oid AND d.refclassid = 'pg_class'::regclass AND d.refobjid <> v.oid"
	"    JOIN pg_class u ON u.oid = d.refobjid"
	"    LEFT JOIN pg_attribute ua ON ua.attrelid = d.refobjid AND ua.attnum = d.refobjsubid"
	"    WHERE r.ev_class = v.oid), '')"
	"  FROM rel v WHERE v.relkind IN ('v', 'm')"
	/* Enumerated types, by their values in order. */
	"  UNION ALL SELECT 'type', y.typname, 'labels=' || coalesce((SELECT string_agg(e.enumlabel, ', '"
	"   ORDER BY e.enumsortorder) FROM pg_enum e WHERE e.enumtypid = y.oid), '')"
	"  FROM pg_type y JOIN ns ON y.typnamespace = ns.oid WHERE y.typtype = 'e'"
	"  AND NOT EXISTS (SELECT 1 FROM ext WHERE ext.classid = 'pg_type'::regclass AND ext.objid = y.oid)"
	/* Sequences, named as the column they number when they number one. */
	"  UNION ALL SELECT 'sequence', coalesce((SELECT o.relname || '.' || a.attname FROM pg_depend d"
	"   JOIN pg_class o ON o.oid = d.refobjid"
	"   JOIN pg_attribute a ON a.attrelid = d.refobjid AND a.attnum = d.refobjsubid"
	"   WHERE d.classid = 'pg_class'::regclass AND d.objid = s.oid AND d.refclassid = 'pg_class'::regclass"
	"   AND d.deptype IN ('i', 'a') LIMIT 1), s.relname),"
	"   'type=' || format_type(q.seqtypid, NULL)"
	T "'increment=' || q.seqincrement"
	T "'minimum=' || q.seqmin"
	T "'maximum=' || q.seqmax"
	T "'cycle=' || CASE WHEN q.seqcycle THEN 'yes' ELSE 'no' END"
	"  FROM rel s JOIN pg_sequence q ON q.seqrelid = s.oid WHERE s.relkind = 'S'"
	/* Extensions, without their version (the server's). */
	"  UNION ALL SELECT 'extension', e.extname::text, '' FROM pg_extension e WHERE e.extname <> 'plpgsql'"
	" ) facts ORDER BY kind COLLATE \"C\", name COLLATE \"C\"";

/* ── The manifest ───────────────────────────────────────────────── */

const gchar *
axis_db_schema_manifest(void)
{
	static gsize once = 0;
	static GBytes *bytes;

	if (g_once_init_enter(&once)) {
		axis_schema_register_resource();
		bytes = g_resource_lookup_data(axis_schema_get_resource(), MANIFEST_PATH, G_RESOURCE_LOOKUP_FLAGS_NONE,
			NULL);
		g_once_init_leave(&once, 1);
	}
	/* The resource's data ends with a NUL that its size does not count. */
	return bytes != NULL ? g_bytes_get_data(bytes, NULL) : NULL;
}

static const gchar manifest_header[] =
	"# data/schema-manifest.txt - what the migrations make, as the schema check reads it\n"
	"# SPDX-License-Identifier: AGPL-3.0-or-later\n"
	"#\n"
	"# Generated: do not edit.  `make schema-manifest` applies data/migrations to an\n"
	"# empty database and writes what axis_db_schema_read() (src/db/axis-db-schema.c)\n"
	"# reads of its catalog, one fact a line: KIND, NAME and FIELD=VALUE, separated\n"
	"# by tabs.  tests/test-db-schema.c fails when this file is not that reading.\n";

gchar *
axis_db_schema_manifest_text(GPtrArray *facts)
{
	GString *text = g_string_new(manifest_header);
	guint i;

	g_return_val_if_fail(facts != NULL, NULL);

	for (i = 0; i < facts->len; i++) {
		g_string_append(text, g_ptr_array_index(facts, i));
		g_string_append_c(text, '\n');
	}
	return g_string_free(text, FALSE);
}

/* ── Reading ────────────────────────────────────────────────────── */

gboolean
axis_db_schema_read(
	AxisDbPool  *pool,
	GPtrArray  **facts,
	GError     **error
){
	g_autoptr(AxisDbResult) result = NULL;
	g_autoptr(GPtrArray) lines = NULL;
	g_autofree gchar *lock = g_strdup_printf("SET LOCAL lock_timeout = %u", AXIS_DB_SCHEMA_LOCK_TIMEOUT_MS);
	g_autofree gchar *statement = g_strdup_printf("SET LOCAL statement_timeout = %u",
		AXIS_DB_SCHEMA_STATEMENT_TIMEOUT_MS);
	AxisDbConn *conn;
	gboolean ok;
	guint i;

	g_return_val_if_fail(pool != NULL && facts != NULL, FALSE);

	conn = axis_db_pool_acquire(pool, error);
	if (conn == NULL)
		return FALSE;
	/* Read only, and never waiting long behind another session's lock. */
	ok = axis_db_conn_begin(conn, error) &&
	     axis_db_conn_exec(conn, "SET TRANSACTION READ ONLY", 0, NULL, NULL, error) &&
	     axis_db_conn_exec(conn, lock, 0, NULL, NULL, error) &&
	     axis_db_conn_exec(conn, statement, 0, NULL, NULL, error) &&
	     axis_db_conn_exec(conn, facts_sql, 0, NULL, &result, error);
	axis_db_conn_rollback(conn, NULL);
	axis_db_pool_release(pool, conn);
	if (!ok)
		return FALSE;

	lines = g_ptr_array_new_with_free_func(g_free);
	for (i = 0; i < axis_db_result_get_n_rows(result); i++) {
		const gchar *kind = axis_db_result_get_text(result, i, 0);
		const gchar *name = axis_db_result_get_text(result, i, 1);
		const gchar *detail = axis_db_result_get_text(result, i, 2);
		gchar *line;

		if (kind == NULL || name == NULL)
			continue;
		line = detail != NULL && *detail != '\0' ? g_strdup_printf("%s\t%s\t%s", kind, name, detail) :
			g_strdup_printf("%s\t%s", kind, name);
		/* One fact, one line, whatever a name holds. */
		g_strdelimit(line, "\r\n", ' ');
		g_ptr_array_add(lines, line);
	}
	*facts = g_steal_pointer(&lines);
	return TRUE;
}

/* ── Comparing ──────────────────────────────────────────────────── */

/* One fact, split: its kind, its name, the table it is on ("" for one that
 * is on none), and its fields (the rest of the line). */
typedef struct
{
	gchar *kind;
	gchar *name;
	gchar *table;
	gchar *fields;
} Fact;

static void
fact_free(Fact *fact)
{
	g_free(fact->kind);
	g_free(fact->name);
	g_free(fact->table);
	g_free(fact->fields);
	g_free(fact);
}

static gboolean
on_a_table(const gchar *kind)
{
	return strcmp(kind, "column") == 0 || strcmp(kind, "constraint") == 0 || strcmp(kind, "index") == 0 ||
	       strcmp(kind, "trigger") == 0 || strcmp(kind, "sequence") == 0;
}

static Fact *
fact_parse(const gchar *line)
{
	const gchar *tab = strchr(line, '\t');
	const gchar *rest;
	Fact *fact;

	if (tab == NULL || tab == line)
		return NULL;
	fact = g_new0(Fact, 1);
	fact->kind = g_strndup(line, (gsize)(tab - line));
	rest = tab + 1;
	tab = strchr(rest, '\t');
	fact->name = tab != NULL ? g_strndup(rest, (gsize)(tab - rest)) : g_strdup(rest);
	fact->fields = g_strdup(tab != NULL ? tab + 1 : "");
	if (on_a_table(fact->kind) && strchr(fact->name, '.') != NULL)
		fact->table = g_strndup(fact->name, (gsize)(strchr(fact->name, '.') - fact->name));
	else
		fact->table = g_strdup("");
	if (*fact->name == '\0') {
		fact_free(fact);
		return NULL;
	}
	return fact;
}

static gchar *
fact_key(const Fact *fact)
{
	return g_strdup_printf("%s\t%s", fact->kind, fact->name);
}

/* Facts by "kind\tname", and in their order. */
typedef struct
{
	GHashTable *by_key;	/* key -> Fact* (owned by @order) */
	GPtrArray  *order;	/* of Fact* */
} Facts;

static void
facts_clear(Facts *facts)
{
	g_hash_table_unref(facts->by_key);
	g_ptr_array_unref(facts->order);
}

static void
facts_add(
	Facts       *facts,
	const gchar *line
){
	Fact *fact;
	gchar *key;

	if (*line == '\0' || *line == '#')
		return;
	fact = fact_parse(line);
	if (fact == NULL)
		return;
	key = fact_key(fact);
	if (g_hash_table_contains(facts->by_key, key)) {
		g_free(key);
		fact_free(fact);
		return;
	}
	g_hash_table_insert(facts->by_key, key, fact);
	g_ptr_array_add(facts->order, fact);
}

static void
facts_init(Facts *facts)
{
	facts->by_key = g_hash_table_new_full(g_str_hash, g_str_equal, g_free, NULL);
	facts->order = g_ptr_array_new_with_free_func((GDestroyNotify)fact_free);
}

/* "field=value" of @fields (tab-separated); NULL when absent. */
static gchar *
field_of(
	const gchar *fields,
	const gchar *field
){
	g_auto(GStrv) parts = g_strsplit(fields, "\t", -1);
	gsize length = strlen(field);
	guint i;

	for (i = 0; parts[i] != NULL; i++)
		if (strncmp(parts[i], field, length) == 0 && parts[i][length] == '=')
			return g_strdup(parts[i] + length + 1);
	return NULL;
}

/* How a field is named in a sentence. */
static const gchar *
field_words(const gchar *field)
{
	static const struct { const gchar *field; const gchar *words; } names[] = {
		{ "type", "its type" }, { "null", "NULL allowed" }, { "default", "its default" },
		{ "identity", "its identity" }, { "generated", "its generation expression" },
		{ "collation", "its collation" }, { "columns", "its columns" }, { "nulls", "NULLs" },
		{ "references", "what it references" }, { "on update", "ON UPDATE" }, { "on delete", "ON DELETE" },
		{ "match", "MATCH" }, { "definition", "its definition" }, { "deferrable", "DEFERRABLE" },
		{ "valid", "valid" }, { "unique", "unique" }, { "timing", "when it fires" }, { "events", "its events" },
		{ "level", "FOR EACH" }, { "function", "the function it runs" }, { "arguments", "its arguments" },
		{ "when", "its WHEN condition" }, { "enabled", "enabled" }, { "returns", "what it returns" },
		{ "language", "its language" }, { "volatility", "its volatility" }, { "strict", "STRICT" },
		{ "security", "SECURITY" }, { "uses", "the columns it reads" }, { "labels", "its values" },
		{ "increment", "its increment" }, { "minimum", "its minimum" }, { "maximum", "its maximum" },
		{ "cycle", "CYCLE" }
	};
	guint i;

	for (i = 0; i < G_N_ELEMENTS(names); i++)
		if (strcmp(names[i].field, field) == 0)
			return names[i].words;
	return field;
}

/* "the index x of table t", "the column t.c", "the function f(a)". */
static gchar *
object_words(
	const Fact  *fact,
	const gchar *fields
){
	const gchar *own = *fact->table != '\0' ? fact->name + strlen(fact->table) + 1 : fact->name;

	if (strcmp(fact->kind, "column") == 0)
		return g_strdup_printf("the column %s", fact->name);
	if (strcmp(fact->kind, "sequence") == 0)
		return *fact->table != '\0' ? g_strdup_printf("the sequence that numbers %s", fact->name) :
			g_strdup_printf("the sequence %s", fact->name);
	if (strcmp(fact->kind, "constraint") == 0) {
		g_autofree gchar *type = field_of(fields, "type");

		return g_strdup_printf("the %s constraint %s of table %s", type != NULL ? type : "", own, fact->table);
	}
	if (strcmp(fact->kind, "index") == 0 || strcmp(fact->kind, "trigger") == 0)
		return g_strdup_printf("the %s %s of table %s", fact->kind, own, fact->table);
	return g_strdup_printf("the %s %s", fact->kind, fact->name);
}

/* "its type is "text" where the migrations make "bigint"; ..." */
static gchar *
how_it_differs(
	const Fact *want,
	const Fact *have
){
	g_auto(GStrv) wanted = g_strsplit(want->fields, "\t", -1);
	g_auto(GStrv) had = g_strsplit(have->fields, "\t", -1);
	GString *text = g_string_new(NULL);
	guint i;

	/* Each field of either, once: the manifest's first, then any the
	 * catalog has beyond them. */
	for (i = 0; wanted[i] != NULL; i++) {
		const gchar *eq = strchr(wanted[i], '=');
		g_autofree gchar *field = eq != NULL ? g_strndup(wanted[i], (gsize)(eq - wanted[i])) : g_strdup(wanted[i]);
		g_autofree gchar *now = field_of(have->fields, field);
		const gchar *was = eq != NULL ? eq + 1 : "";

		if (now != NULL && strcmp(now, was) == 0)
			continue;
		if (text->len > 0)
			g_string_append(text, "; ");
		if (strcmp(field, "body") == 0)
			g_string_append(text, "its body is not the one the migrations make");
		else
			g_string_append_printf(text, "%s is \"%s\" where the migrations make \"%s\"", field_words(field),
				now != NULL ? now : "", was);
	}
	for (i = 0; had[i] != NULL; i++) {
		const gchar *eq = strchr(had[i], '=');
		g_autofree gchar *field = eq != NULL ? g_strndup(had[i], (gsize)(eq - had[i])) : g_strdup(had[i]);
		g_autofree gchar *was = field_of(want->fields, field);

		if (was != NULL)
			continue;
		if (text->len > 0)
			g_string_append(text, "; ");
		g_string_append_printf(text, "%s is \"%s\" where the migrations make none", field_words(field),
			eq != NULL ? eq + 1 : "");
	}
	return g_string_free(text, FALSE);
}

/* Whether an extra fact on a table of Axis's can refuse or change what
 * Axis writes there. */
static gboolean
extra_interferes(const Fact *fact)
{
	if (strcmp(fact->kind, "constraint") == 0 || strcmp(fact->kind, "trigger") == 0)
		return TRUE;
	if (strcmp(fact->kind, "index") == 0) {
		g_autofree gchar *unique = field_of(fact->fields, "unique");

		return g_strcmp0(unique, "yes") == 0;
	}
	if (strcmp(fact->kind, "column") == 0) {
		g_autofree gchar *nullable = field_of(fact->fields, "null");
		g_autofree gchar *fallback = field_of(fact->fields, "default");
		g_autofree gchar *identity = field_of(fact->fields, "identity");
		g_autofree gchar *generated = field_of(fact->fields, "generated");

		return g_strcmp0(nullable, "no") == 0 && (fallback == NULL || *fallback == '\0') &&
		       (identity == NULL || *identity == '\0') && (generated == NULL || *generated == '\0');
	}
	return FALSE;
}

static gchar *
extra_words(const Fact *fact)
{
	g_autofree gchar *what = object_words(fact, fact->fields);

	if (strcmp(fact->kind, "column") == 0)
		return extra_interferes(fact) ?
			g_strdup_printf("%s is not one the migrations make, and it is NOT NULL without a default: Axis's "
				"inserts into %s fail", what, fact->table) :
			g_strdup_printf("%s is not one the migrations make; it allows NULL or has a default, so it is left "
				"alone", what);
	if (strcmp(fact->kind, "trigger") == 0)
		return g_strdup_printf("%s is not one the migrations make: it can change or refuse what Axis writes",
			what);
	if (extra_interferes(fact))
		return g_strdup_printf("%s is not one the migrations make: it can refuse what Axis writes", what);
	return g_strdup_printf("%s is not one the migrations make; it is left alone", what);
}

/* How many facts of each kind are on @table in @facts, in words: "15
 * columns, 3 indexes". */
static gchar *
count_on(
	const Facts *facts,
	const gchar *table
){
	static const struct { const gchar *kind; const gchar *one; const gchar *many; } kinds[] = {
		{ "column", "column", "columns" }, { "constraint", "constraint", "constraints" },
		{ "index", "index", "indexes" }, { "trigger", "trigger", "triggers" },
		{ "sequence", "sequence", "sequences" }
	};
	GString *text = g_string_new(NULL);
	guint k;

	for (k = 0; k < G_N_ELEMENTS(kinds); k++) {
		guint n = 0;
		guint i;

		for (i = 0; i < facts->order->len; i++) {
			const Fact *fact = g_ptr_array_index(facts->order, i);

			if (strcmp(fact->kind, kinds[k].kind) == 0 && strcmp(fact->table, table) == 0)
				n++;
		}
		if (n > 0)
			g_string_append_printf(text, "%s%u %s", text->len > 0 ? ", " : "", n, n == 1 ? kinds[k].one :
				kinds[k].many);
	}
	return g_string_free(text, FALSE);
}

/* Whether @table is a table in @facts. */
static gboolean
has_table(
	const Facts *facts,
	const gchar *table
){
	g_autofree gchar *key = g_strdup_printf("table\t%s", table);

	return g_hash_table_contains(facts->by_key, key);
}

static AxisDbSchemaReport *
report_new(AxisDbSchemaMode mode)
{
	AxisDbSchemaReport *report = g_new0(AxisDbSchemaReport, 1);

	report->differences = g_ptr_array_new_with_free_func(g_free);
	report->notes = g_ptr_array_new_with_free_func(g_free);
	report->mode = mode;
	return report;
}

AxisDbSchemaReport *
axis_db_schema_compare(
	const gchar      *manifest,
	GPtrArray        *facts,
	AxisDbSchemaMode  mode
){
	AxisDbSchemaReport *report;
	g_auto(GStrv) lines = NULL;
	Facts want;
	Facts have;
	guint i;

	g_return_val_if_fail(manifest != NULL && facts != NULL, NULL);

	report = report_new(mode);
	facts_init(&want);
	facts_init(&have);
	lines = g_strsplit(manifest, "\n", -1);
	for (i = 0; lines[i] != NULL; i++)
		facts_add(&want, lines[i]);
	for (i = 0; i < facts->len; i++)
		facts_add(&have, g_ptr_array_index(facts, i));
	report->checked = want.order->len;
	report->found = have.order->len;

	for (i = 0; i < want.order->len; i++) {
		const Fact *fact = g_ptr_array_index(want.order, i);
		g_autofree gchar *key = fact_key(fact);
		const Fact *found = g_hash_table_lookup(have.by_key, key);
		g_autofree gchar *what = NULL;

		/* What is on a table that is missing is said with the table. */
		if (*fact->table != '\0' && !has_table(&have, fact->table))
			continue;
		what = object_words(fact, fact->fields);
		if (found == NULL) {
			if (strcmp(fact->kind, "table") == 0) {
				g_autofree gchar *with = count_on(&want, fact->name);

				g_ptr_array_add(report->differences, *with != '\0' ?
					g_strdup_printf("%s is missing, and with it its %s", what, with) :
					g_strdup_printf("%s is missing", what));
			} else {
				g_ptr_array_add(report->differences, g_strdup_printf("%s is missing", what));
			}
		} else if (strcmp(fact->fields, found->fields) != 0) {
			g_autofree gchar *how = how_it_differs(fact, found);

			g_ptr_array_add(report->differences, g_strdup_printf("%s differs: %s", what, how));
		}
	}

	for (i = 0; i < have.order->len; i++) {
		const Fact *fact = g_ptr_array_index(have.order, i);
		g_autofree gchar *key = fact_key(fact);

		if (g_hash_table_contains(want.by_key, key))
			continue;
		/* What is on a table Axis does not make is that table's. */
		if (*fact->table != '\0' && !has_table(&want, fact->table))
			continue;
		if (*fact->table != '\0' && extra_interferes(fact))
			g_ptr_array_add(report->differences, extra_words(fact));
		else
			g_ptr_array_add(report->notes, extra_words(fact));
	}

	facts_clear(&want);
	facts_clear(&have);
	return report;
}

/* ── The check ──────────────────────────────────────────────────── */

void
axis_db_schema_report_free(AxisDbSchemaReport *report)
{
	if (report == NULL)
		return;
	g_ptr_array_unref(report->differences);
	g_ptr_array_unref(report->notes);
	g_free(report->not_run);
	g_free(report);
}

gboolean
axis_db_schema_report_blocks(const AxisDbSchemaReport *report)
{
	return report != NULL && report->mode == AXIS_DB_SCHEMA_STRICT && report->differences->len > 0;
}

AxisDbSchemaReport *
axis_db_schema_check(
	AxisDbPool       *pool,
	const gchar      *manifest,
	AxisDbSchemaMode  mode
){
	g_autoptr(GPtrArray) facts = NULL;
	g_autoptr(GError) error = NULL;
	AxisDbSchemaReport *report;
	gint64 began = g_get_monotonic_time();
	gdouble ms;
	guint i;

	g_return_val_if_fail(pool != NULL, NULL);

	if (manifest == NULL)
		manifest = axis_db_schema_manifest();
	if (manifest == NULL) {
		report = report_new(mode);
		report->not_run = g_strdup("this build has no schema manifest");
		g_warning("schema check: not made: %s", report->not_run);
		return report;
	}
	if (!axis_db_schema_read(pool, &facts, &error)) {
		report = report_new(mode);
		report->not_run = g_strdup(error->message);
		g_warning("schema check: not made, so nothing is held back for it: the catalog could not be read: %s",
			error->message);
		return report;
	}
	ms = (g_get_monotonic_time() - began) / 1000.0;
	report = axis_db_schema_compare(manifest, facts, mode);
	report->ms = ms;

	for (i = 0; i < report->notes->len; i++)
		g_info("schema check: %s", (const gchar *)g_ptr_array_index(report->notes, i));
	for (i = 0; i < report->differences->len; i++)
		g_warning("schema check: %s", (const gchar *)g_ptr_array_index(report->differences, i));
	if (report->differences->len == 0) {
		g_info("schema check: the database has every object the migrations make, as they make it (%u checked in "
			"%.0f ms%s)", report->checked, report->ms, report->notes->len > 0 ? "; objects Axis does not make "
			"are left alone" : "");
	} else if (mode == AXIS_DB_SCHEMA_STRICT) {
		g_warning("schema check: %u difference%s from what the migrations make (%u objects checked in %.0f ms). "
			"Axis serves and works, but /readyz answers \"" AXIS_DB_SCHEMA_NOT_READY "\" until the schema is "
			"mended and Axis restarted, or until database.schema_check is warn (AXIS_DATABASE_SCHEMA_CHECK=warn)",
			report->differences->len, report->differences->len == 1 ? "" : "s", report->checked, report->ms);
	} else {
		g_warning("schema check: %u difference%s from what the migrations make (%u objects checked in %.0f ms); "
			"database.schema_check is warn, so Axis reports ready all the same", report->differences->len,
			report->differences->len == 1 ? "" : "s", report->checked, report->ms);
	}
	return report;
}
