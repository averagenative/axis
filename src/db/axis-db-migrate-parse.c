/*
 * axis-db-migrate-parse.c - migration file names and markers
 * SPDX-License-Identifier: AGPL-3.0-or-later
 *
 * Pure functions with no database behind them, kept apart so the fuzz
 * target can build them alone (tests/fuzz/fuzz-migration-name.c).
 */

#include "db/axis-db-migrate.h"

#include <string.h>

static gboolean
is_name_start(gchar c)
{
	return c >= 'a' && c <= 'z';
}

static gboolean
is_name_char(gchar c)
{
	return (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '_';
}

/* The digits of @text's first @n characters as a number, or -1. */
static gint64
digits(
	const gchar *text,
	gsize        n
){
	gint64 value = 0;
	gsize i;

	for (i = 0; i < n; i++) {
		if (text[i] < '0' || text[i] > '9')
			return -1;
		value = value * 10 + (text[i] - '0');
	}
	return value;
}

/* Whether @v, fourteen digits, is a UTC date and time YYYYMMDDHHMMSS from
 * the year 2000 on (so that its first digit is at least '2', after every
 * numbered name's '0'). */
static gboolean
valid_time(gint64 v)
{
	gint64 year = v / G_GINT64_CONSTANT(10000000000);
	gint64 month = v / G_GINT64_CONSTANT(100000000) % 100;
	gint64 day = v / 1000000 % 100;
	gint64 hour = v / 10000 % 100;
	gint64 minute = v / 100 % 100;
	gint64 second = v % 100;

	if (year < 2000 || year > 9999 || month < 1 || month > 12 || day < 1 || day > 31)
		return FALSE;
	if (!g_date_valid_dmy((GDateDay)day, (GDateMonth)month, (GDateYear)year))
		return FALSE;
	return hour <= 23 && minute <= 59 && second <= 59;
}

gboolean
axis_db_migration_parse_filename(
	const gchar  *filename,
	gint64       *version,
	gchar       **name
){
	static const gchar suffix[] = ".sql";
	gsize suffix_len = sizeof(suffix) - 1;
	gsize len;
	gsize width;
	gsize name_len;
	gint64 value;
	gsize i;

	if (filename == NULL)
		return FALSE;

	/* The digits: four (numbered) or fourteen (timed), then '_'. */
	for (width = 0; filename[width] >= '0' && filename[width] <= '9'; width++)
		;
	if (filename[width] != '_')
		return FALSE;
	if (width == 4) {
		value = digits(filename, 4);
		if (value < 1 || value > AXIS_DB_MIGRATION_MAX_NUMBERED)
			return FALSE;
	} else if (width == 14) {
		value = digits(filename, 14);
		if (!valid_time(value))
			return FALSE;
	} else {
		return FALSE;
	}

	/* "_" name ".sql" */
	len = strlen(filename);
	if (len < width + 1 + 1 + suffix_len)
		return FALSE;
	if (memcmp(filename + len - suffix_len, suffix, suffix_len) != 0)
		return FALSE;

	name_len = len - width - 1 - suffix_len;
	if (name_len < 1 || name_len > AXIS_DB_MIGRATION_NAME_MAX_LEN)
		return FALSE;
	if (!is_name_start(filename[width + 1]))
		return FALSE;
	for (i = width + 1; i < width + 1 + name_len; i++) {
		if (!is_name_char(filename[i]))
			return FALSE;
	}

	if (version != NULL)
		*version = value;
	if (name != NULL)
		*name = g_strndup(filename + width + 1, name_len);

	return TRUE;
}

gchar *
axis_db_migration_format_version(gint64 version)
{
	/* Four digits for every version a numbered name could spell, whatever
	 * the last numbered migration: a database may record one this build
	 * does not have. */
	if (version < 10000)
		return g_strdup_printf("%04" G_GINT64_FORMAT, MAX(version, 0));
	return g_strdup_printf("%" G_GINT64_FORMAT, version);
}

gboolean
axis_db_migration_has_no_transaction_marker(const gchar *sql)
{
	static const gchar marker[] = AXIS_DB_NO_TRANSACTION_MARKER;
	gsize marker_len = sizeof(marker) - 1;
	const gchar *end;
	const gchar *p;

	if (sql == NULL)
		return FALSE;

	if (strncmp(sql, marker, marker_len) != 0)
		return FALSE;

	/* Only trailing blanks, then an optional '\r', then the end of the
	 * line or of the text. */
	end = strchr(sql, '\n');
	if (end == NULL)
		end = sql + strlen(sql);

	for (p = sql + marker_len; p < end; p++) {
		if (*p == ' ' || *p == '\t')
			continue;
		if (*p == '\r' && p + 1 == end)
			continue;
		return FALSE;
	}

	return TRUE;
}

gchar *
axis_db_migration_checksum(const gchar *sql)
{
	g_return_val_if_fail(sql != NULL, NULL);

	return g_compute_checksum_for_data(G_CHECKSUM_SHA256,
		(const guchar *)sql, strlen(sql));
}
