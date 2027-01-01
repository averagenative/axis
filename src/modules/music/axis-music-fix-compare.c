/*
 * axis-music-fix-compare.c - Fix tags: the tags of an album's files compared
 * with what Axis would write into them
 * SPDX-License-Identifier: AGPL-3.0-or-later
 *
 * (add-music-module, stage 6, task 8.4; design.md section 13, Which files Fix
 * tags writes, Which release, and when its facts are written, and The
 * comparison and the plan.)  One album at a time: its songs are read from the
 * database, each file is looked at (axis-music-fix-file.c), and then
 *
 *  - whether the album's release is certain, and by which rule, is decided
 *    from what a person chose, what recognition recorded and what the files
 *    themselves say now;
 *  - for each file, the fields that a write leaves alone: those a person
 *    keeps, those of the release where it is not certain, those on which the
 *    releases that the files may be differ, a song's own identity where its
 *    length is not its track's, and what Axis would only make poorer: a date
 *    more precise than Axis's, several artists, a value Axis has cut;
 *  - what the writer would do with the rest is listed by the writer's own
 *    rule (axis_music_tag_would_change()).
 *
 * The outcome is rows of the database (music_tag_file, music_tag_change) and
 * nothing else: no file is opened for writing.  The values stored are the
 * ones the changes were worked out from, so that a run writes what a person
 * was shown.  The job that walks a plan's albums calls this
 * (axis-music-fix-walk.c), after each file with a pause for the disk's other
 * readers.
 */

#include "modules/music/axis-music-fix-private.h"

#include <json-glib/json-glib.h>
#include <string.h>

#include "library/axis-library-name.h"
#include "modules/music/axis-music-assign.h"
#include "modules/music/axis-music-words.h"

#define BIT(name) AXIS_MUSIC_TAG_BIT(AXIS_MUSIC_TAG_FIELD_##name)

/* The most releases that an album's files may be (the check of
 * music_tag_album has it too): those recognition records, and the matched
 * one. */
#define CANDIDATES_MAX (AXIS_MUSIC_ASSIGN_MAX_CANDIDATES + 1)
/* The most bytes that an undo by the values keeps of a file. */
#define UNDO_FILE_MAX (256 * 1024)
/* A value that a write leaves alone is only shown: cut to so many bytes. */
#define SHOWN_BYTES 4096
/* The fewest files of a folder whose only fit is certain. */
#define ONLY_FIT_FILES 3
/* How often an album is compared before it is given up as one that changes
 * all the time. */
#define COMPARE_TRIES 3

/* The facts of a release: kept as they are where it is not certain.  (The
 * release's group is the same for every release of the album.  So is the
 * date, the album's first year; it stays among these, so that a file of an
 * edition that is not certain keeps the date that it has.) */
#define RELEASE_FACTS (BIT(RELEASE_ID) | BIT(RELEASE_TRACK_ID) | BIT(RELEASE_TYPE) | BIT(RELEASE_STATUS) | BIT(MEDIA) | \
	BIT(BARCODE) | BIT(CATALOGUE) | BIT(LABEL) | BIT(RELEASE_COUNTRY) | BIT(ASIN) | BIT(SCRIPT) | BIT(DISC_ID) | \
	BIT(DATE) | BIT(TRACK_TOTAL) | BIT(DISC_TOTAL))
/* What is written whichever release of the album the files are. */
#define GROUP_FACTS (BIT(GROUP_ID) | BIT(ORIGINAL))
/* What a write takes from the song's track, which is only as true as the
 * song's place on it (design.md section 13, A song that is on its track by
 * its file). */
#define TRACK_FACTS (OWN_IDENTITY | BIT(TRACK) | BIT(DISC))
#define ALL_FIELDS (AXIS_MUSIC_TAG_BIT(AXIS_MUSIC_TAG_N_FIELDS) - 1)
/* A song's identity, kept where its length is not its track's. */
#define OWN_IDENTITY (BIT(RECORDING_ID) | BIT(RELEASE_TRACK_ID) | BIT(TITLE) | BIT(ARTIST) | BIT(ARTIST_ID))

/* A folder of recognition's that holds songs of the album. */
typedef struct
{
	gint64    id;
	gint64    release;
	gchar    *how;		/* nullable */
	gchar    *apart;	/* nullable */
	gchar    *code;		/* nullable */
	gboolean  whole;
	GArray   *fits;		/* gint64 */
	gint64    files;	/* that the folder has */
	gint64    known;	/* of them, those read as they are in the index */
	gint64    others;	/* of them, those that name another release than its */
	gboolean  found;	/* it holds songs that Axis's import did not file */
	gint64    lacking;	/* of them, those that name a release Axis does not have */
} Unit;

/* A track of the album's release. */
typedef struct
{
	gint64              id;
	AxisMusicTitleForm *title;	/* nullable */
	AxisMusicTitleForm *whole;	/* with nothing left out; nullable */
	gchar              *recording;	/* its MusicBrainz id */
} Track;

typedef struct
{
	gint64       id;
	gint64       tag_album;
	gint64       plan;
	gint64       undoes;	/* the row of the run whose old values go back; 0: a comparison with Axis's */
	gboolean     alone;	/* the plan is of this album by itself */
	gint64       title;
	gint64       chosen;
	guint32      keep_groups;	/* bit 1 << AxisMusicFixGroup */
	gboolean     skipped;
	gboolean     importing;
	gboolean     replacing;	/* with the files of a download, on a person's word */
	gboolean     written;	/* Fix tags wrote its files before */
	gboolean     again;	/* looked at for a run: nothing is stored */
	gchar       *state;	/* what was read of it, as state_of() sums it */
	GPtrArray   *files;	/* AxisMusicFixFile */
	GPtrArray   *units;	/* Unit */
	GPtrArray   *tracks;	/* Track, of its release */
	const gchar *reason;	/* why it is left out: a code */
	gint64       release;
	gchar       *release_mbid;
	const gchar *certain;	/* by which rule, or %NULL */
	GArray      *candidates;	/* gint64, the matched release first */
	gboolean     candidates_whole;
} Album;

/* ── Small pieces ───────────────────────────────────────────────── */

static gchar *
int_text(gint64 value)
{
	return g_strdup_printf("%" G_GINT64_FORMAT, value);
}

static gint64
row_int(
	AxisDbResult *result,
	guint         row,
	guint         column
){
	gint64 value = 0;

	return axis_db_result_get_int64(result, row, column, &value) ? value : 0;
}

static gboolean
row_bool(
	AxisDbResult *result,
	guint         row,
	guint         column
){
	gboolean value = FALSE;

	return axis_db_result_get_boolean(result, row, column, &value) && value;
}

static void
unit_free(gpointer data)
{
	Unit *unit = data;

	g_free(unit->how);
	g_free(unit->apart);
	g_free(unit->code);
	g_array_unref(unit->fits);
	g_free(unit);
}

static void
track_free(gpointer data)
{
	Track *track = data;

	g_clear_pointer(&track->title, axis_music_title_form_free);
	g_clear_pointer(&track->whole, axis_music_title_form_free);
	g_free(track->recording);
	g_free(track);
}

static void
album_free(Album *album)
{
	g_ptr_array_unref(album->files);
	g_ptr_array_unref(album->units);
	g_ptr_array_unref(album->tracks);
	g_array_unref(album->candidates);
	g_free(album->state);
	g_free(album->release_mbid);
	g_free(album);
}

G_DEFINE_AUTOPTR_CLEANUP_FUNC(Album, album_free)

/* A bigint[] of PostgreSQL, as text and back. */
static gchar *
ids_text(GArray *ids)
{
	GString *out = g_string_new("{");
	guint i;

	for (i = 0; i < ids->len; i++)
		g_string_append_printf(out, "%s%" G_GINT64_FORMAT, i > 0 ? "," : "", g_array_index(ids, gint64, i));
	g_string_append_c(out, '}');
	return g_string_free(out, FALSE);
}

static GArray *
ids_of(const gchar *text)
{
	GArray *ids = g_array_new(FALSE, FALSE, sizeof(gint64));

	while (text != NULL && *text != '\0') {
		gchar *end = NULL;
		gint64 id;

		if (!g_ascii_isdigit(*text)) {
			text++;
			continue;
		}
		id = g_ascii_strtoll(text, &end, 10);
		g_array_append_val(ids, id);
		text = end;
	}
	return ids;
}

static void
add_candidate(
	Album  *album,
	gint64  release
){
	guint i;

	for (i = 0; i < album->candidates->len; i++) {
		if (g_array_index(album->candidates, gint64, i) == release)
			return;
	}
	if (album->candidates->len >= CANDIDATES_MAX)
		album->candidates_whole = FALSE;
	else
		g_array_append_val(album->candidates, release);
}

void
axis_music_fix_set_hooks(
	AxisMusic               *self,
	const AxisMusicFixHooks *hooks
){
	g_return_if_fail(self != NULL);

	self->fix_hooks = hooks;
}

/* ── The fields as they are stored ──────────────────────────────── */

#define NAME_CHARS AXIS_META_MUSIC_NAME_MAX_CHARS
#define CODE_CHARS AXIS_META_MUSIC_CODE_MAX_CHARS

/* The texts, the numbers and the lists of AxisMusicTagFields, by the name of
 * each in the stored object.  @bit and @chars: of a text that may have been
 * cut, its field and the most characters that the catalogue keeps of it. */
static const struct
{
	const gchar *name;
	gsize        at;
	guint32      bit;
	glong        chars;
} texts[] = {
	{ "title", G_STRUCT_OFFSET(AxisMusicTagFields, title), BIT(TITLE), NAME_CHARS },
	{ "artist", G_STRUCT_OFFSET(AxisMusicTagFields, artist), BIT(ARTIST), NAME_CHARS },
	{ "album_artist", G_STRUCT_OFFSET(AxisMusicTagFields, album_artist), BIT(ALBUM_ARTIST), NAME_CHARS },
	{ "album", G_STRUCT_OFFSET(AxisMusicTagFields, album), BIT(ALBUM), NAME_CHARS },
	{ "date", G_STRUCT_OFFSET(AxisMusicTagFields, date), 0, 0 },
	{ "original_date", G_STRUCT_OFFSET(AxisMusicTagFields, original_date), 0, 0 },
	{ "release_id", G_STRUCT_OFFSET(AxisMusicTagFields, release_id), 0, 0 },
	{ "group_id", G_STRUCT_OFFSET(AxisMusicTagFields, group_id), 0, 0 },
	{ "recording_id", G_STRUCT_OFFSET(AxisMusicTagFields, recording_id), 0, 0 },
	{ "release_track_id", G_STRUCT_OFFSET(AxisMusicTagFields, release_track_id), 0, 0 },
	{ "release_status", G_STRUCT_OFFSET(AxisMusicTagFields, release_status), 0, 0 },
	{ "media", G_STRUCT_OFFSET(AxisMusicTagFields, media), BIT(MEDIA), CODE_CHARS },
	{ "barcode", G_STRUCT_OFFSET(AxisMusicTagFields, barcode), BIT(BARCODE), CODE_CHARS },
	{ "catalogue", G_STRUCT_OFFSET(AxisMusicTagFields, catalogue), BIT(CATALOGUE), CODE_CHARS },
	{ "label", G_STRUCT_OFFSET(AxisMusicTagFields, label), BIT(LABEL), NAME_CHARS }
}, numbers[] = {
	{ "track", G_STRUCT_OFFSET(AxisMusicTagFields, track), 0, 0 },
	{ "track_total", G_STRUCT_OFFSET(AxisMusicTagFields, track_total), 0, 0 },
	{ "disc", G_STRUCT_OFFSET(AxisMusicTagFields, disc), 0, 0 },
	{ "disc_total", G_STRUCT_OFFSET(AxisMusicTagFields, disc_total), 0, 0 }
}, lists[] = {
	{ "artist_ids", G_STRUCT_OFFSET(AxisMusicTagFields, artist_ids), 0, 0 },
	{ "album_artist_ids", G_STRUCT_OFFSET(AxisMusicTagFields, album_artist_ids), 0, 0 },
	{ "release_types", G_STRUCT_OFFSET(AxisMusicTagFields, release_types), 0, 0 }
};

gchar *
axis_music_fix_builder_text(JsonBuilder *builder)
{
	g_autoptr(JsonGenerator) generator = json_generator_new();
	g_autoptr(JsonNode) root = json_builder_get_root(builder);

	json_generator_set_root(generator, root);
	return json_generator_to_data(generator, NULL);
}

gchar *
axis_music_fix_fields_to_json(const AxisMusicTagFields *fields)
{
	g_autoptr(JsonBuilder) builder = json_builder_new();
	guint i;
	guint k;

	json_builder_begin_object(builder);
	for (i = 0; i < G_N_ELEMENTS(texts); i++) {
		g_autofree gchar *value = axis_music_tag_clean(G_STRUCT_MEMBER(gchar *, fields, texts[i].at));

		if (value == NULL)
			continue;
		json_builder_set_member_name(builder, texts[i].name);
		json_builder_add_string_value(builder, value);
	}
	for (i = 0; i < G_N_ELEMENTS(numbers); i++) {
		const gint value = G_STRUCT_MEMBER(gint, fields, numbers[i].at);

		if (value <= 0)
			continue;
		json_builder_set_member_name(builder, numbers[i].name);
		json_builder_add_int_value(builder, value);
	}
	for (i = 0; i < G_N_ELEMENTS(lists); i++) {
		gchar **list = G_STRUCT_MEMBER(gchar **, fields, lists[i].at);

		if (list == NULL)
			continue;
		json_builder_set_member_name(builder, lists[i].name);
		json_builder_begin_array(builder);
		for (k = 0; list[k] != NULL; k++) {
			g_autofree gchar *value = axis_music_tag_clean(list[k]);

			if (value != NULL)
				json_builder_add_string_value(builder, value);
		}
		json_builder_end_array(builder);
	}
	if (fields->compilation) {
		json_builder_set_member_name(builder, "compilation");
		json_builder_add_boolean_value(builder, TRUE);
	}
	json_builder_end_object(builder);
	return axis_music_fix_builder_text(builder);
}

static const gchar *
node_text(JsonNode *node)
{
	return node != NULL && JSON_NODE_HOLDS_VALUE(node) && json_node_get_value_type(node) == G_TYPE_STRING ?
		json_node_get_string(node) : NULL;
}

gboolean
axis_music_fix_fields_from_json(
	const gchar        *json,
	AxisMusicTagFields *fields
){
	g_autoptr(JsonParser) parser = json_parser_new();
	JsonObject *object;
	JsonNode *root;
	guint i;
	guint k;

	memset(fields, 0, sizeof(*fields));
	if (json == NULL || !json_parser_load_from_data(parser, json, -1, NULL))
		return FALSE;
	root = json_parser_get_root(parser);
	if (root == NULL || !JSON_NODE_HOLDS_OBJECT(root))
		return FALSE;
	object = json_node_get_object(root);
	for (i = 0; i < G_N_ELEMENTS(texts); i++)
		G_STRUCT_MEMBER(gchar *, fields, texts[i].at) = g_strdup(node_text(json_object_get_member(object, texts[i].name)));
	for (i = 0; i < G_N_ELEMENTS(numbers); i++) {
		JsonNode *node = json_object_get_member(object, numbers[i].name);

		if (node != NULL && JSON_NODE_HOLDS_VALUE(node) && json_node_get_value_type(node) == G_TYPE_INT64)
			G_STRUCT_MEMBER(gint, fields, numbers[i].at) = (gint)CLAMP(json_node_get_int(node), 0, G_MAXINT);
	}
	for (i = 0; i < G_N_ELEMENTS(lists); i++) {
		JsonNode *node = json_object_get_member(object, lists[i].name);
		g_autoptr(GPtrArray) list = NULL;
		JsonArray *array;

		if (node == NULL || !JSON_NODE_HOLDS_ARRAY(node))
			continue;
		array = json_node_get_array(node);
		list = g_ptr_array_new();
		for (k = 0; k < json_array_get_length(array); k++) {
			const gchar *value = node_text(json_array_get_element(array, k));

			if (value != NULL)
				g_ptr_array_add(list, g_strdup(value));
		}
		g_ptr_array_add(list, NULL);
		G_STRUCT_MEMBER(gchar **, fields, lists[i].at) = (gchar **)g_ptr_array_free(g_steal_pointer(&list), FALSE);
	}
	{
		JsonNode *node = json_object_get_member(object, "compilation");

		fields->compilation = node != NULL && JSON_NODE_HOLDS_VALUE(node) &&
			json_node_get_value_type(node) == G_TYPE_BOOLEAN && json_node_get_boolean(node);
	}
	return TRUE;
}

/* ── The album, from the database ───────────────────────────────── */

/* The groups named in a text[] of the database, as a mask. */
static guint32
groups_of(const gchar *list)
{
	g_auto(GStrv) names = g_strsplit(list != NULL ? list : "", ",", -1);
	guint32 groups = 0;
	guint i;
	guint g;

	for (i = 0; names[i] != NULL; i++) {
		for (g = 0; g < AXIS_MUSIC_FIX_N_GROUPS; g++) {
			if (strcmp(names[i], axis_music_fix_group_name((AxisMusicFixGroup)g)) == 0)
				groups |= 1u << g;
		}
	}
	return groups;
}

/* Whether a file is being converted, of the library_file "lf". */
#define CONVERTING_SQL "EXISTS (SELECT 1 FROM conversion c WHERE c.file_id = lf.id" \
	" AND c.state IN ('queued', 'encoding', 'verifying', 'placing'))"
/* Whether an import of the album "a" runs, and whether Fix tags wrote its
 * files. */
#define IMPORTING_SQL "EXISTS (SELECT 1 FROM import i WHERE i.module = '" AXIS_MUSIC_MODULE_ID "' AND i.owner_id = a.id" \
	" AND i.state = 'running')"
/* Whether a person is having its files replaced (axis_music_replacing()). */
#define REPLACING_SQL "EXISTS (SELECT 1 FROM music_replace p JOIN import i ON i.id = p.import_id" \
	" AND i.state IN ('waiting', 'running', 'blocked', 'partial') WHERE p.album_id = a.id)"
#define WRITTEN_SQL "EXISTS (SELECT 1 FROM music_event e WHERE e.album_id = a.id AND e.kind = 'tags_written')"

/* The values of the song f's own identity that a person lets Axis write, each
 * with the length that the person was shown: "title 185000,artist 185000". */
#define LET_SQL "coalesce((SELECT string_agg(l.field || ' ' || l.length_ms, ',' ORDER BY l.field) FROM music_tag_let l" \
	" WHERE l.music_file_id = f.id AND l.track_id = f.track_id), '')"
/* The fields of the song f in which a person wants the old value back, though
 * they changed since the run, each with what the person was shown. */
#define BACK_SQL "coalesce((SELECT string_agg(concat_ws(' ', b.tag_file_id, b.field, b.seen), ',' ORDER BY b.tag_file_id," \
	" b.field) FROM music_tag_file bf JOIN music_tag_back b ON b.tag_file_id = bf.id AND b.back WHERE bf.music_file_id = f.id), '')"

/* What a comparison of the album $1 goes by, summed: what a person keeps,
 * skips and chose, its songs, their tracks and their files as they are
 * indexed, and its folders.  Read before anything else of the album, and
 * again under its lock: another sum means that the plan is of an album as it
 * was. */
static const gchar state_sql[] = "SELECT md5(concat_ws('|', a.title_id, coalesce(a.chosen_release_id, 0),"
	" a.tags_keep::text, a.tags_skipped, " IMPORTING_SQL ", " REPLACING_SQL ", " WRITTEN_SQL ","
	" coalesce((SELECT string_agg(concat_ws(',', f.id, coalesce(f.track_id, 0), f.came, f.tags, coalesce(f.track_by, '-'), lf.id, lf.root_id,"
	"   lf.rel_path, lf.state, lf.size, lf.inode, lf.mtime_sec, lf.mtime_nsec, lf.pinned_downloads, r.mode,"
	"   " CONVERTING_SQL ", " LET_SQL ", " BACK_SQL "), ';' ORDER BY f.id)"
	"  FROM music_file f JOIN library_file lf ON lf.id = f.file_id JOIN library_root r ON r.id = lf.root_id"
	"  WHERE f.album_id = a.id), '-'),"
	" coalesce((SELECT string_agg(concat_ws(',', u.id, u.title_id, u.kind, u.state, u.gone_at IS NULL,"
	"   coalesce(u.release_id, 0), coalesce(u.release_how, '-'), coalesce(u.release_apart, '-'), coalesce(u.code, '-'),"
	"   u.release_fits_whole, u.release_fits::text, u.file_ids::text), ';' ORDER BY u.id)"
	"  FROM music_disk_unit u WHERE u.album_id = a.id), '-')))"
	" FROM music_album a WHERE a.id = $1::bigint";

/* The fields of @text (LET_SQL) that were let for the length @length_ms. */
static guint32
let_of(
	const gchar *text,
	gint64       length_ms
){
	g_auto(GStrv) all = g_strsplit(text != NULL ? text : "", ",", -1);
	guint32 let = 0;
	guint i;

	for (i = 0; all[i] != NULL; i++) {
		gchar *length = strchr(all[i], ' ');

		if (length == NULL)
			continue;
		*length++ = '\0';
		if (g_ascii_strtoll(length, NULL, 10) == MAX(length_ms, -1))
			let |= axis_music_fix_own_field(all[i]);
	}
	return let;
}

/* What music_file.track_by says that the file itself said, before Axis wrote
 * its tags. */
static const gchar *
track_by_of(const gchar *text)
{
	return g_strcmp0(text, "recording_id") == 0 ? "recording_id" : g_strcmp0(text, "title") == 0 ? "title" : NULL;
}

/* A run writes the files of the album now. */
static void
say_written_now(GError **error)
{
	g_set_error_literal(error, AXIS_MUSIC_ERROR, AXIS_MUSIC_ERROR_FAILED,
		"Fix tags is writing this album. Compare it again once that is done.");
}

/* Whether the album of the plan's row @tag_album is not being written, under
 * the lock of its row. */
static gboolean
not_written_now(
	AxisMusic    *self,
	gint64        album_id,
	GError      **error
){
	AxisDbConn *conn = axis_db_pool_acquire(self->pool, error);
	gboolean writes = FALSE;
	gboolean ok;

	if (conn == NULL)
		return FALSE;
	ok = axis_db_conn_begin(conn, error) && axis_music_fix_album_written(conn, album_id, &writes, error);
	axis_db_conn_rollback(conn, NULL);
	axis_db_pool_release(self->pool, conn);
	if (ok && writes)
		say_written_now(error);
	return ok && !writes;
}

/* The album of the plan's row @tag_album with its songs, or %NULL without an
 * error when it is not to be compared any more. */
static Album *
load_album(
	AxisMusic    *self,
	gint64        tag_album,
	const gchar  *in_state,
	GError      **error
){
	g_autoptr(AxisDbResult) row = NULL;
	g_autoptr(AxisDbResult) songs = NULL;
	g_autoptr(AxisDbResult) units = NULL;
	g_autoptr(AxisDbResult) state = NULL;
	g_autoptr(Album) album = NULL;
	g_autofree gchar *id = int_text(tag_album);
	g_autofree gchar *album_id = NULL;
	const gchar *params[2] = { id, in_state };
	guint i;

	if (!axis_db_pool_exec(self->pool, "SELECT album_id FROM music_tag_album WHERE id = $1::bigint"
	        " AND state = $2", 2, params, &row, error))
		return NULL;
	if (axis_db_result_get_n_rows(row) == 0)
		return NULL;
	album_id = int_text(row_int(row, 0, 0));
	if (!not_written_now(self, row_int(row, 0, 0), error))
		return NULL;
	params[0] = album_id;
	if (!axis_db_pool_exec(self->pool, state_sql, 1, params, &state, error))
		return NULL;
	g_clear_pointer(&row, axis_db_result_free);
	params[0] = id;
	if (!axis_db_pool_exec(self->pool, "SELECT a.id, ta.plan_id, a.title_id, coalesce(a.chosen_release_id, 0),"
	        " array_to_string(a.tags_keep || p.keep, ','), a.tags_skipped, " IMPORTING_SQL ", " WRITTEN_SQL
	        ", p.scope = 'album', " REPLACING_SQL ", coalesce(ta.undoes, 0) FROM music_tag_album ta"
	        " JOIN music_tag_plan p ON p.id = ta.plan_id JOIN music_album a ON a.id = ta.album_id"
	        " WHERE ta.id = $1::bigint AND ta.state = $2", 2, params, &row, error))
		return NULL;
	if (axis_db_result_get_n_rows(row) == 0 || axis_db_result_get_n_rows(state) == 0)
		return NULL;
	album = g_new0(Album, 1);
	album->state = g_strdup(axis_db_result_get_text(state, 0, 0));
	album->tracks = g_ptr_array_new_with_free_func(track_free);
	album->files = g_ptr_array_new_with_free_func((GDestroyNotify)axis_music_fix_file_free);
	album->units = g_ptr_array_new_with_free_func(unit_free);
	album->candidates = g_array_new(FALSE, FALSE, sizeof(gint64));
	album->tag_album = tag_album;
	album->id = row_int(row, 0, 0);
	album->plan = row_int(row, 0, 1);
	album->title = row_int(row, 0, 2);
	album->chosen = row_int(row, 0, 3);
	album->keep_groups = groups_of(axis_db_result_get_text(row, 0, 4));
	album->skipped = row_bool(row, 0, 5);
	album->importing = row_bool(row, 0, 6);
	album->written = row_bool(row, 0, 7);
	album->alone = row_bool(row, 0, 8);
	album->replacing = row_bool(row, 0, 9);
	album->undoes = row_int(row, 0, 10);
	/* (What a person keeps is kept from Axis's values: an undo writes the
	 * song's own.) */
	if (album->undoes > 0)
		album->keep_groups = 0;

	params[0] = album_id;
	/* (A folder counts only while recognition is sure that it is this album:
	 * any other state, one that comes later too, and songs on their own are
	 * outside of what Fix tags writes: R8.)  The length is that of a probe of
	 * the file as it is indexed, recognition's or else the library's:
	 * music_file.length_ms is of the file as it was when it was filed, and
	 * nothing reads it again when another takes its place. */
	if (!axis_db_pool_exec(self->pool, "SELECT f.id, coalesce(f.track_id, 0), coalesce(t.release_id, 0), lf.id,"
	        " lf.root_id, lf.volume_id, r.rel_path, lf.rel_path, f.codec, lf.state = 'present', r.mode = 'keep',"
	        " lf.pinned_downloads, " CONVERTING_SQL ", f.came <> 'identify',"
	        " coalesce(CASE WHEN m.ok AND m.size = lf.size AND m.inode = lf.inode AND m.mtime_sec = lf.mtime_sec"
	        "  AND m.mtime_nsec = lf.mtime_nsec THEN m.duration_ms END, p.duration_ms, -1),"
	        " coalesce(t.length_ms, -1), coalesce((SELECT max(u.id) FROM music_disk_unit u"
	        "  WHERE u.album_id = f.album_id AND u.title_id = a.title_id AND u.root_id = lf.root_id"
	        "  AND lf.id = ANY (u.file_ids) AND u.state = 'sure' AND u.kind = 'album' AND u.gone_at IS NULL), 0),"
	        " m.file_id IS NOT NULL, coalesce(m.ok, false), coalesce(m.size, -1), coalesce(m.inode, 0),"
	        " coalesce(m.mtime_sec, -1), coalesce(m.mtime_nsec, -1), m.release_id, f.tags = 'axis', lf.size, lf.inode,"
	        " lf.mtime_sec, lf.mtime_nsec, " LET_SQL ", f.track_by"
	        " FROM music_file f JOIN music_album a ON a.id = f.album_id JOIN library_file lf ON lf.id = f.file_id"
	        " JOIN library_root r ON r.id = lf.root_id LEFT JOIN meta_music_track t ON t.id = f.track_id"
	        " LEFT JOIN music_disk_file m ON m.file_id = lf.id"
	        " LEFT JOIN media_info p ON p.file_id = lf.id AND p.status = 'ok' AND p.file_size = lf.size"
	        "  AND p.inode = lf.inode AND p.mtime_sec = lf.mtime_sec AND p.mtime_nsec = lf.mtime_nsec"
	        "  AND p.duration_ms BETWEEN 0 AND 86399999"
	        " WHERE f.album_id = $1::bigint"
	        " ORDER BY lf.volume_id, lf.root_id, lf.rel_path", 1, params, &songs, error))
		return NULL;
	for (i = 0; i < axis_db_result_get_n_rows(songs); i++) {
		AxisMusicFixFile *file = g_new0(AxisMusicFixFile, 1);

		g_ptr_array_add(album->files, file);
		file->song = row_int(songs, i, 0);
		file->track = row_int(songs, i, 1);
		file->release = row_int(songs, i, 2);
		file->library_file = row_int(songs, i, 3);
		file->root = row_int(songs, i, 4);
		file->volume = row_int(songs, i, 5);
		file->root_path = g_strdup(axis_db_result_get_text(songs, i, 6));
		file->rel_path = g_strdup(axis_db_result_get_text(songs, i, 7));
		file->codec = g_strdup(axis_db_result_get_text(songs, i, 8));
		file->present = row_bool(songs, i, 9);
		file->keep = row_bool(songs, i, 10);
		file->downloads = row_bool(songs, i, 11);
		file->converting = row_bool(songs, i, 12);
		file->by_axis = row_bool(songs, i, 13);
		file->length_ms = row_int(songs, i, 14);
		file->track_length_ms = row_int(songs, i, 15);
		file->unit = row_int(songs, i, 16);
		file->recorded = row_bool(songs, i, 17);
		file->recorded_ok = row_bool(songs, i, 18);
		file->recorded_size = row_int(songs, i, 19);
		file->recorded_inode = row_int(songs, i, 20);
		file->recorded_sec = row_int(songs, i, 21);
		file->recorded_nsec = row_int(songs, i, 22);
		file->recorded_release = g_strdup(axis_db_result_get_text(songs, i, 23));
		file->axis_tags = row_bool(songs, i, 24);
		file->indexed_size = row_int(songs, i, 25);
		file->indexed_inode = row_int(songs, i, 26);
		file->indexed_sec = row_int(songs, i, 27);
		file->indexed_nsec = row_int(songs, i, 28);
		file->track_by = track_by_of(axis_db_result_get_text(songs, i, 30));
		/* (Never in a plan of many albums, where nobody looks at each.) */
		if (album->alone)
			file->let = let_of(axis_db_result_get_text(songs, i, 29), file->length_ms);
	}

	/* (The songs that the run wrote, and no other: also those that are in
	 * another album now, which say so.) */
	if (album->undoes > 0 && !axis_music_fix_old_load(self, album->undoes, album->files, error))
		return NULL;

	/* What recognition recorded of those folders, and of all their files. */
	{
		g_autoptr(GArray) ids = g_array_new(FALSE, FALSE, sizeof(gint64));
		g_autofree gchar *list = NULL;

		for (i = 0; i < album->files->len; i++) {
			const AxisMusicFixFile *file = g_ptr_array_index(album->files, i);

			if (file->unit > 0)
				g_array_append_val(ids, file->unit);
		}
		list = ids_text(ids);
		params[0] = list;
		if (!axis_db_pool_exec(self->pool, "SELECT u.id, coalesce(u.release_id, 0), u.release_how, u.release_apart,"
		        " u.code, u.release_fits_whole, u.release_fits::text, cardinality(u.file_ids), x.known, x.others,"
		        " x.lacking"
		        " FROM music_disk_unit u LEFT JOIN meta_music_release rel ON rel.id = u.release_id, LATERAL ("
		        "SELECT count(*) FILTER (WHERE m.ok) AS known,"
		        " count(*) FILTER (WHERE m.release_id IS DISTINCT FROM rel.mbid AND m.release_id IS NOT NULL) AS others,"
		        " count(*) FILTER (WHERE m.release_id IS NOT NULL AND NOT EXISTS (SELECT 1 FROM meta_music_release k"
		        "  WHERE k.mbid = m.release_id)) AS lacking"
		        " FROM library_file f JOIN music_disk_file m ON m.file_id = f.id AND m.size = f.size AND m.inode = f.inode"
		        " AND m.mtime_sec IS NOT DISTINCT FROM f.mtime_sec AND m.mtime_nsec IS NOT DISTINCT FROM f.mtime_nsec"
		        " WHERE f.id = ANY (u.file_ids) AND f.state = 'present') x WHERE u.id = ANY ($1::bigint[]) ORDER BY u.id",
		        1, params, &units, error))
			return NULL;
	}
	for (i = 0; i < axis_db_result_get_n_rows(units); i++) {
		Unit *unit = g_new0(Unit, 1);

		g_ptr_array_add(album->units, unit);
		unit->id = row_int(units, i, 0);
		unit->release = row_int(units, i, 1);
		unit->how = g_strdup(axis_db_result_get_text(units, i, 2));
		unit->apart = g_strdup(axis_db_result_get_text(units, i, 3));
		unit->code = g_strdup(axis_db_result_get_text(units, i, 4));
		unit->whole = row_bool(units, i, 5);
		unit->fits = ids_of(axis_db_result_get_text(units, i, 6));
		unit->files = row_int(units, i, 7);
		unit->known = row_int(units, i, 8);
		unit->others = row_int(units, i, 9);
		unit->lacking = row_int(units, i, 10);
	}
	return g_steal_pointer(&album);
}

/* Whether the album is one that Fix tags writes, before any file is read:
 * its reason is set when it is not, and its release when it is. */
static gboolean
in_scope(
	AxisMusic  *self,
	Album      *album,
	GError    **error
){
	g_autoptr(AxisDbResult) row = NULL;
	g_autoptr(AxisDbResult) tracks = NULL;
	g_autofree gchar *release = NULL;
	const gchar *params[1];
	gboolean present = FALSE;
	guint i;

	if (album->files->len == 0)
		album->reason = "no_songs";
	else if (album->importing)
		album->reason = "import_running";
	else if (album->replacing)
		album->reason = AXIS_MUSIC_REPLACING_CODE;
	for (i = 0; i < album->files->len; i++)
		present = present || ((const AxisMusicFixFile *)g_ptr_array_index(album->files, i))->present;
	/* (An undo has nothing to do with which release the album is.) */
	if (album->undoes > 0) {
		if (album->importing || album->replacing)
			return TRUE;
		if (!axis_music_fix_values_why(self, album->undoes, &album->reason, error))
			return FALSE;
		if (album->reason == NULL && album->files->len == 0)
			album->reason = "undo_nothing_left";
		return TRUE;
	}
	for (i = 0; album->reason == NULL && i < album->files->len; i++) {
		const AxisMusicFixFile *file = g_ptr_array_index(album->files, i);

		/* (A song whose file is not there says nothing of the release: it is
		 * left by itself, and a choice of the release did not match it.) */
		if (!file->by_axis && file->unit == 0)
			album->reason = "folder_not_sure";
		else if (present && !file->present)
			continue;
		else if (file->track > 0 && album->release > 0 && file->release != album->release)
			album->reason = "several_releases";
		else if (file->track > 0)
			album->release = file->release;
	}
	if (album->reason == NULL && album->release == 0)
		album->reason = "no_track";
	if (album->reason == NULL && album->chosen > 0 && album->chosen != album->release)
		album->reason = "chosen_not_matched";
	if (album->reason != NULL)
		return TRUE;
	release = int_text(album->release);
	params[0] = release;
	if (!axis_db_pool_exec(self->pool, "SELECT mbid FROM meta_music_release WHERE id = $1::bigint", 1, params, &row,
	        error))
		return FALSE;
	if (axis_db_result_get_n_rows(row) == 0) {
		g_set_error_literal(error, AXIS_MUSIC_ERROR, AXIS_MUSIC_ERROR_FAILED, "The album's release went meanwhile.");
		return FALSE;
	}
	album->release_mbid = g_strdup(axis_db_result_get_text(row, 0, 0));
	if (!axis_db_pool_exec(self->pool, "SELECT t.id, t.title, c.mbid FROM meta_music_track t JOIN meta_music_recording c"
	        " ON c.id = t.recording_id WHERE t.release_id = $1::bigint ORDER BY t.id", 1, params, &tracks, error))
		return FALSE;
	for (i = 0; i < axis_db_result_get_n_rows(tracks); i++) {
		Track *track = g_new0(Track, 1);

		g_ptr_array_add(album->tracks, track);
		track->id = row_int(tracks, i, 0);
		track->title = axis_music_title_form_new(axis_db_result_get_text(tracks, i, 1));
		track->whole = axis_music_title_form_whole(axis_db_result_get_text(tracks, i, 1));
		track->recording = g_strdup(axis_db_result_get_text(tracks, i, 2));
	}
	return TRUE;
}

/* ── The files ──────────────────────────────────────────────────── */

/* A read guard of @file's disk in *@guard, kept from one file to the next. */
static gboolean
guard_for(
	AxisMusic               *self,
	const AxisMusicFixFile  *file,
	AxisVolumeGuard        **guard,
	GError                 **error
){
	if (*guard != NULL && axis_volume_guard_get_volume_id(*guard) == file->volume)
		return TRUE;
	g_clear_pointer(guard, axis_volume_guard_release);
	*guard = axis_volume_guard_acquire(self->storage, file->volume, AXIS_VOLUME_INTENT_READ, error);
	return *guard != NULL;
}

/* The rest after a file that took @took_us to look at, of which @bytes were
 * read: as long as it took, so that Axis has a disk for half of the time at
 * most, and long enough to stay under AXIS_MUSIC_FIX_COMPARE_RATE; at least
 * AXIS_MUSIC_FIX_COMPARE_REST_MS the first time (the second mostly reads what
 * the system still holds). */
static gint64
rest_us(
	gint64   took_us,
	guint64  bytes,
	gboolean again
){
	const gint64 paced = (gint64)(bytes * G_USEC_PER_SEC / AXIS_MUSIC_FIX_COMPARE_RATE) - took_us;

	return CLAMP(MAX(took_us, paced), again ? 0 : (gint64)AXIS_MUSIC_FIX_COMPARE_REST_MS * 1000,
		(gint64)AXIS_MUSIC_FIX_COMPARE_REST_MAX_S * G_USEC_PER_SEC);
}

/* Rests, or until @cancellable: whoever goes on sees the stop. */
static void
rest(
	AxisMusic     *self,
	gint64         us,
	GCancellable  *cancellable
){
	const gint64 end = g_get_monotonic_time() + us;
	gint64 left;

	if (self->fix_hooks != NULL && self->fix_hooks->rest != NULL) {
		self->fix_hooks->rest(self->fix_hooks->read_data, us);
		return;
	}
	while (!g_cancellable_is_cancelled(cancellable) && (left = end - g_get_monotonic_time()) > 0)
		g_usleep((gulong)MIN(left, 100000));
}

/* Looks at the @place-th file, the first or (@times 1) the second time, and
 * rests after it; after a look that failed too, since a disk that does not
 * read well is the busiest of all with it. */
static gboolean
look(
	AxisMusic         *self,
	Album             *album,
	guint              place,
	guint              times,
	AxisVolumeGuard  **guard,
	AxisMusicTagFile **tags,
	GCancellable      *cancellable,
	GError           **error
){
	AxisMusicFixFile *file = g_ptr_array_index(album->files, place);
	gint64 began;
	gboolean ok;

	*tags = NULL;
	if (g_cancellable_set_error_if_cancelled(cancellable, error))
		return FALSE;
	if (self->fix_hooks != NULL && self->fix_hooks->read != NULL)
		self->fix_hooks->read(self->fix_hooks->read_data, place, times);
	began = g_get_monotonic_time();
	ok = guard_for(self, file, guard, error);
	if (ok && !axis_music_fix_file_look(self, *guard, file, tags, cancellable, error)) {
		g_autofree gchar *name = axis_library_name_display(file->rel_path);

		g_prefix_error(error, "%s: ", name != NULL ? name : file->rel_path);
		ok = FALSE;
	}
	/* (A run looks at an album that it is about to read whole.) */
	if (!album->again)
		rest(self, rest_us(g_get_monotonic_time() - began, (*tags != NULL ? (*tags)->audio : 0) + (times > 0 ?
			file->audio_read : 0), ok && times > 0),
			cancellable);
	return ok;
}

/* Whether @file is the one that the last scan indexed: its song, its track
 * and its length are known of that one alone. */
static gboolean
as_indexed(const AxisMusicFixFile *file)
{
	return file->indexed_size == (gint64)file->st.st_size && file->indexed_inode == (gint64)file->st.st_ino &&
		file->indexed_sec == (gint64)file->st.st_mtim.tv_sec && file->indexed_nsec == (gint64)file->st.st_mtim.tv_nsec;
}

/* Each file looked at once: what it is, whether it can be written, and which
 * release its tags name.  An album with a file that is not the one indexed is
 * left for a scan. */
static gboolean
look_at_all(
	AxisMusic        *self,
	Album            *album,
	AxisVolumeGuard **guard,
	GCancellable     *cancellable,
	GError          **error
){
	guint i;

	for (i = 0; i < album->files->len; i++) {
		AxisMusicFixFile *file = g_ptr_array_index(album->files, i);
		g_autoptr(AxisMusicTagFile) tags = NULL;

		if (file->track == 0)
			axis_music_fix_file_leave(file, "no_track");
		if (!file->present)
			axis_music_fix_file_leave(file, "not_there");
		if (!file->keep)
			axis_music_fix_file_leave(file, "library_mode");
		if (file->downloads)
			axis_music_fix_file_leave(file, "downloads");
		if (file->converting)
			axis_music_fix_file_leave(file, "converting");
		if (file->present && !look(self, album, i, 0, guard, &tags, cancellable, error))
			return FALSE;
		if (file->looked && !as_indexed(file)) {
			album->reason = "changed_since_scan";
			return TRUE;
		}
	}
	return TRUE;
}

/* ── The release: certain or not ────────────────────────────────── */

typedef enum
{
	NAMES_NONE,	/* none, or the release's id that Axis's own import wrote */
	NAMES_IT,
	NAMES_OTHER	/* another release, several, or an id that cannot be read */
} Names;

/* What the tags of @file say of the release @mbid: as they are now, or, where
 * Axis's reader refuses the file, as recognition read them. */
static Names
names(
	const AxisMusicFixFile *file,
	const gchar            *mbid
){
	/* (What the import took for the release is its choice, no word of the
	 * file's.  Another id is not what it wrote of this release.) */
	const Names it = file->axis_tags ? NAMES_NONE : NAMES_IT;
	guint i;

	if (!file->read) {
		if (file->recorded_release == NULL)
			return NAMES_NONE;
		return g_ascii_strcasecmp(file->recorded_release, mbid) == 0 ? it : NAMES_OTHER;
	}
	for (i = 0; i < file->release_ids->len; i++) {
		if (g_ascii_strcasecmp(g_ptr_array_index(file->release_ids, i), mbid) != 0)
			return NAMES_OTHER;
	}
	return file->release_ids->len > 0 ? it : NAMES_NONE;
}

/* Whether @file is the one that recognition read: its record says nothing of
 * another. */
static gboolean
as_recorded(const AxisMusicFixFile *file)
{
	return file->looked && file->recorded && file->recorded_ok && file->recorded_size == (gint64)file->st.st_size &&
		file->recorded_inode == (gint64)file->st.st_ino && file->recorded_sec == (gint64)file->st.st_mtim.tv_sec &&
		file->recorded_nsec == (gint64)file->st.st_mtim.tv_nsec;
}

/* A release id of a file, added to @named when it is another than the
 * album's.  %FALSE for one that cannot be read. */
static gboolean
add_named(
	const Album *album,
	GHashTable  *named,
	const gchar *text
){
	g_autofree gchar *id = g_ascii_strdown(text, -1);

	if (!axis_music_tag_uuid_valid(id))
		return FALSE;
	if (strcmp(id, album->release_mbid) != 0)
		g_hash_table_add(named, g_steal_pointer(&id));
	return TRUE;
}

/*
 * Whether the album's release is certain (design.md section 13, Which
 * release, and when its facts are written), and the releases that its files
 * may be.  What recognition recorded is what it saw on one day: it counts only
 * for files that are still the ones it read, by the rules for whoever reads
 * its columns.
 */
static gboolean
judge_release(
	AxisMusic  *self,
	Album      *album,
	GError    **error
){
	const guint n_files = album->files->len;
	g_autoptr(GHashTable) named = g_hash_table_new_full(g_str_hash, g_str_equal, g_free, NULL);
	gboolean in_units = TRUE;	/* every song is in a folder recognition is sure of */
	gboolean recorded = TRUE;	/* and those folders are as it read them, and of this release */
	gboolean all_read = TRUE;
	/* (Of a song that Axis's import filed, the import is the record of its
	 * release, and its folder's is not asked for.) */
	gboolean by_id = TRUE;
	gboolean by_fit = TRUE;
	gboolean by_edition = TRUE;
	gboolean others = FALSE;
	gboolean axis_tags = FALSE;	/* Axis's import wrote the tags of one */
	gboolean unknown = FALSE;	/* a release named that Axis lacks, or cannot read */
	gint64 of_folders = 0;
	guint naming = 0;
	guint i;
	guint k;

	album->candidates_whole = TRUE;
	add_candidate(album, album->release);
	for (i = 0; i < n_files; i++) {
		const AxisMusicFixFile *file = g_ptr_array_index(album->files, i);
		const Names says = names(file, album->release_mbid);

		in_units = in_units && file->unit > 0;
		if (file->unit > 0 && !as_recorded(file)) {
			recorded = FALSE;
			by_id = by_id && file->by_axis;
		}
		for (k = 0; !file->by_axis && k < album->units->len; k++) {
			Unit *unit = g_ptr_array_index(album->units, k);

			unit->found = unit->found || unit->id == file->unit;
		}
		all_read = all_read && (file->read || (file->unit > 0 && file->recorded_ok));
		naming += says == NAMES_IT ? 1 : 0;
		others = others || says == NAMES_OTHER;
		axis_tags = axis_tags || file->axis_tags;
		for (k = 0; file->release_ids != NULL && k < file->release_ids->len; k++)
			unknown = !add_named(album, named, g_ptr_array_index(file->release_ids, k)) || unknown;
		if (!file->read && file->recorded_release != NULL)
			unknown = !add_named(album, named, file->recorded_release) || unknown;
	}
	for (i = 0; i < album->units->len; i++) {
		const Unit *unit = g_ptr_array_index(album->units, i);

		of_folders += unit->files;
		recorded = recorded && unit->release == album->release;
		all_read = all_read && unit->known == unit->files;
		others = others || unit->others > 0;
		unknown = unknown || unit->lacking > 0;
		by_id = by_id && (!unit->found || (unit->release == album->release && g_strcmp0(unit->how, "release_id") == 0));
		by_fit = by_fit && g_strcmp0(unit->how, "only_fit") == 0 && unit->whole && unit->files >= ONLY_FIT_FILES &&
			g_strcmp0(unit->apart, "year") != 0 && g_strcmp0(unit->apart, "length") != 0;
		by_edition = by_edition && g_strcmp0(unit->code, "edition_other") == 0;
		album->candidates_whole = album->candidates_whole && unit->how != NULL && unit->whole;
		for (k = 0; k < unit->fits->len; k++)
			add_candidate(album, g_array_index(unit->fits, gint64, k));
	}

	if (album->chosen == album->release) {
		album->certain = "person";
	} else if (by_id && all_read && !others && !album->written &&
	           (naming >= 2 || (naming == 1 && MAX((gint64)n_files, of_folders) == 1))) {
		album->certain = "files";
	} else if (recorded && in_units && by_edition && all_read) {
		album->certain = "edition_other";
	} else if (recorded && in_units && by_fit && all_read && !others && !album->written && !axis_tags) {
		/* (Tags that Axis's import wrote fit the release it chose.) */
		gboolean still = TRUE;

		for (i = 0; still && i < album->units->len; i++) {
			if (!axis_music_identify_only_fit_now(self, ((const Unit *)g_ptr_array_index(album->units, i))->id, &still,
			        error))
				return FALSE;
		}
		if (still)
			album->certain = "only_fit";
	}

	/* The releases of the album that the files name as they are now.  One
	 * that Axis does not know may be of this album, also where its list is
	 * whole: that was so on the day it was fetched. */
	album->candidates_whole = album->candidates_whole && in_units && recorded;
	if (g_hash_table_size(named) > 0) {
		g_autoptr(AxisDbResult) rows = NULL;
		g_autofree gchar *title = int_text(album->title);
		g_autofree gchar **ids = (gchar **)g_hash_table_get_keys_as_array(named, NULL);
		g_autofree gchar *joined = g_strjoinv(",", ids);
		g_autofree gchar *list = g_strdup_printf("{%s}", joined);
		const gchar *params[2] = { list, title };

		if (!axis_db_pool_exec(self->pool, "SELECT id, title_id = $2::bigint FROM meta_music_release"
		        " WHERE mbid = ANY ($1::text[]) ORDER BY id", 2, params, &rows, error))
			return FALSE;
		for (i = 0; i < axis_db_result_get_n_rows(rows); i++) {
			if (row_bool(rows, i, 1))
				add_candidate(album, row_int(rows, i, 0));
		}
		unknown = unknown || axis_db_result_get_n_rows(rows) < g_hash_table_size(named);
	}
	album->candidates_whole = album->candidates_whole && !unknown;
	return TRUE;
}

/*
 * The fields of @file on which the releases that the album's files may be
 * agree (where the album's release is not certain): each has one track of
 * the file's recording, and gives the field the same value there.
 */
static gboolean
agreed_fields(
	AxisMusic               *self,
	const Album             *album,
	const AxisMusicFixFile  *file,
	guint32                 *agreed,
	GError                 **error
){
	static const struct
	{
		guint   column;
		guint32 fields;
	} compared[] = {
		{ 2, BIT(ALBUM) }, { 3, BIT(ALBUM_ARTIST) | BIT(ALBUM_ARTIST_ID) | BIT(COMPILATION) },
		{ 4, BIT(ALBUM_ARTIST) | BIT(ALBUM_ARTIST_ID) | BIT(COMPILATION) }, { 5, BIT(TITLE) }, { 6, BIT(DISC) },
		{ 7, BIT(TRACK) }, { 8, BIT(ARTIST) | BIT(ARTIST_ID) }, { 9, BIT(ARTIST) | BIT(ARTIST_ID) }
	};
	g_autoptr(AxisDbResult) rows = NULL;
	g_autofree gchar *releases = ids_text(album->candidates);
	g_autofree gchar *track = int_text(file->track);
	const gchar *params[2] = { releases, track };
	guint i;
	guint k;

	*agreed = 0;
	/* (The matched release first, and the album's own credit, which is what
	 * would be written, as a row beside those of the releases.) */
	if (!axis_db_pool_exec(self->pool, "SELECT r.id, (SELECT count(*) FROM meta_music_track n WHERE n.release_id = r.id"
	        " AND n.recording_id = o.recording_id), r.title,"
	        " coalesce(rc.credit, gc.credit) IS NOT DISTINCT FROM gc.credit,"
	        " coalesce(rc.mbids, gc.mbids) IS NOT DISTINCT FROM gc.mbids, t.title, t.medium, t.position,"
	        " coalesce(tc.credit, oc.credit, gc.credit), coalesce(tc.mbids, oc.mbids, gc.mbids)"
	        " FROM meta_music_track o CROSS JOIN unnest($1::bigint[]) WITH ORDINALITY c(id, n)"
	        " JOIN meta_music_release r ON r.id = c.id LEFT JOIN meta_music_track t ON t.release_id = r.id"
	        "  AND t.recording_id = o.recording_id"
	        " LEFT JOIN LATERAL " AXIS_MUSIC_CREDIT_SQL("release_id = r.id") " rc ON true"
	        " LEFT JOIN LATERAL " AXIS_MUSIC_CREDIT_SQL("title_id = r.title_id") " gc ON true"
	        " LEFT JOIN LATERAL " AXIS_MUSIC_CREDIT_SQL("track_id = t.id") " tc ON true"
	        " LEFT JOIN LATERAL " AXIS_MUSIC_CREDIT_SQL("recording_id = o.recording_id") " oc ON true"
	        " WHERE o.id = $2::bigint ORDER BY c.n", 2, params, &rows, error))
		return FALSE;
	/* (One row for each release: with none, or two tracks of the recording,
	 * nothing of the file is the same.) */
	if (axis_db_result_get_n_rows(rows) != album->candidates->len)
		return TRUE;
	for (i = 0; i < axis_db_result_get_n_rows(rows); i++) {
		if (row_int(rows, i, 1) != 1)
			return TRUE;
	}
	*agreed = BIT(RECORDING_ID);
	for (k = 0; k < G_N_ELEMENTS(compared); k++)
		*agreed |= compared[k].fields;
	for (k = 0; k < G_N_ELEMENTS(compared); k++) {
		const guint column = compared[k].column;

		for (i = 0; i < axis_db_result_get_n_rows(rows); i++) {
			const gboolean same = column == 3 || column == 4 ? row_bool(rows, i, column) :
				g_strcmp0(axis_db_result_get_text(rows, i, column), axis_db_result_get_text(rows, 0, column)) == 0;

			if (!same)
				*agreed &= ~compared[k].fields;
		}
	}
	return TRUE;
}

/* ── What a write leaves alone in a file ────────────────────────── */

/* Why a field is kept, the first that holds. */
typedef enum
{
	WHY_PERSON,
	WHY_SEVERAL,	/* the file gives several artists, and Axis one text */
	WHY_PRECISE,	/* the file's date says as much as a write could, or more */
	WHY_TOO_LONG,	/* Axis has the value cut */
	WHY_NO_TOTAL,	/* Axis has no total, and the file's cannot be written again */
	WHY_DIFFER,	/* the editions differ */
	WHY_UNCERTAIN,	/* Axis is not sure of the edition */
	WHY_OUTLIER,	/* last: it is given where it is the only one, which a person can answer (axis_music_fix_let()) */
	N_WHYS
} Why;

/* The fields kept of a file, by why. */
typedef struct
{
	guint32 by[N_WHYS];
} Kept;

static guint32
kept_all(const Kept *kept)
{
	guint32 all = 0;
	guint i;

	for (i = 0; i < N_WHYS; i++)
		all |= kept->by[i];
	return all;
}

/* The total that an MP3's one frame @id ("TRCK", "TPOS") gives beside its
 * number, 0 for none or without a frame.  %FALSE when it cannot be told, or
 * would not be written again beside @number. */
static gboolean
own_total(
	const AxisMusicTagFile *tags,
	const gchar            *id,
	gint                    number,
	gint                   *total
){
	gboolean seen = FALSE;
	guint i;

	*total = 0;
	for (i = 0; tags->frames != NULL && i < tags->frames->len; i++) {
		const AxisMusicTagItem *item = &g_array_index(tags->frames, AxisMusicTagItem, i);
		g_autofree gchar *value = NULL;
		gsize length = 0;
		gint64 had = 0;
		gint64 of = -1;

		if (strcmp(item->id, id) != 0)
			continue;
		value = axis_music_tag_item_value(tags, item, &length);
		if (seen || value == NULL || !axis_music_tag_position_read(value, length, &had, &of))
			return FALSE;
		seen = TRUE;
		if (of >= 0 && (of < number || of > 999))
			return FALSE;
		*total = of > 0 ? (gint)of : 0;
	}
	return TRUE;
}

/* Whether a comment @name of a FLAC file gives a total beside its number. */
static gboolean
total_beside(
	const AxisMusicTagFile *tags,
	const gchar            *name
){
	guint i;

	for (i = 0; tags->comments != NULL && i < tags->comments->len; i++) {
		const AxisMusicTagItem *item = &g_array_index(tags->comments, AxisMusicTagItem, i);
		g_autofree gchar *value = NULL;
		gsize length = 0;
		gint64 had = 0;
		gint64 of = -1;

		if (item->desc == NULL || g_ascii_strcasecmp(item->desc, name) != 0)
			continue;
		value = axis_music_tag_item_value(tags, item, &length);
		if (value != NULL && axis_music_tag_position_read(value, length, &had, &of) && of >= 0)
			return TRUE;
	}
	return FALSE;
}

/* Keeps the total of @tags beside the number @number that is written, where
 * the release is not certain or Axis has no total: in an MP3 both are one
 * frame, so the file's own total is the value to write; where that cannot be,
 * the number stays too, for @why. */
static void
keep_total(
	const AxisMusicTagFile *tags,
	const gchar            *frame,
	const gchar            *comment,
	guint32                 number_bit,
	guint32                 total_bit,
	gint                    number,
	gint                   *total,
	Why                     why,
	Kept                   *kept
){
	gint own = 0;

	if ((kept_all(kept) & number_bit) != 0)
		return;
	if (tags->kind == AXIS_MUSIC_TAG_MP3 && own_total(tags, frame, number, &own)) {
		kept->by[why] &= ~total_bit;
		*total = own;
	} else if (tags->kind == AXIS_MUSIC_TAG_MP3 || total_beside(tags, comment)) {
		kept->by[why] |= number_bit;
	}
}

/* The next of the values, separated by NUL bytes, in the @length bytes of
 * @value: from *@at, which is moved past it.  %NULL after the last. */
static const gchar *
next_value(
	const gchar *value,
	gsize        length,
	gsize       *at
){
	const gchar *one;

	if (value == NULL || *at >= length)
		return NULL;
	one = value + *at;
	*at += strlen(one) + 1;
	return one;
}

/* The frame @id (of the description or owner @desc) or the comment @id. */
static gboolean
is_key(
	const AxisMusicTagFile *tags,
	const AxisMusicTagItem *item,
	const gchar            *id,
	const gchar            *desc
){
	if (tags->kind != AXIS_MUSIC_TAG_MP3)
		return desc == NULL && item->desc != NULL && g_ascii_strcasecmp(item->desc, id) == 0;
	return strcmp(item->id, id) == 0 && (desc == NULL || (item->desc != NULL &&
		g_ascii_strcasecmp(item->desc, desc) == 0));
}

static GArray *
items_of(const AxisMusicTagFile *tags)
{
	return tags->kind == AXIS_MUSIC_TAG_MP3 ? tags->frames : tags->comments;
}

/* Whether the file gives several values under the one key @id. */
static gboolean
several(
	const AxisMusicTagFile *tags,
	const gchar            *id
){
	GArray *items = items_of(tags);
	guint values = 0;
	guint i;

	for (i = 0; items != NULL && i < items->len; i++) {
		const AxisMusicTagItem *item = &g_array_index(items, AxisMusicTagItem, i);
		g_autofree gchar *value = NULL;
		const gchar *one;
		gsize length = 0;
		gsize at = 0;

		if (!is_key(tags, item, id, NULL))
			continue;
		value = axis_music_tag_item_value(tags, item, &length);
		while ((one = next_value(value, length, &at)) != NULL)
			values += one[0] != '\0' ? 1 : 0;
	}
	return values > 1;
}

/* A date as a tag gives it. */
typedef struct
{
	gchar    text[11];	/* YYYY, YYYY-MM or YYYY-MM-DD, as far as it is read */
	gboolean timed;		/* a time of the day follows */
	gboolean odd;		/* something follows that cannot be read */
} Dated;

/* Reads @text as a date: a year, then a month and a day of one or two digits
 * after "-", "/" or ".", or of eight digits in all; "00" is none.  %FALSE
 * when it does not begin with a year. */
static gboolean
date_read(
	const gchar *text,
	Dated       *date
){
	const gchar *p = text;
	guint parts[2] = { 0, 0 };
	guint limits[2] = { 12, 31 };
	guint n;
	guint i;

	memset(date, 0, sizeof(*date));
	while (*p == ' ')
		p++;
	for (n = 0; n < 4; n++) {
		if (!g_ascii_isdigit(p[n]))
			return FALSE;
	}
	if (p[0] == '0')
		return FALSE;
	memcpy(date->text, p, 4);
	p += 4;
	for (n = 0; g_ascii_isdigit(p[n]); n++)
		;
	if (n == 4) {
		for (i = 0; i < 2; i++, p += 2)
			parts[i] = (guint)(p[0] - '0') * 10 + (guint)(p[1] - '0');
	} else if (n == 0) {
		const gchar mark = *p;

		for (i = 0; i < 2 && (mark == '-' || mark == '/' || mark == '.') && *p == mark && g_ascii_isdigit(p[1]); i++) {
			for (p++, n = 0; n < 2 && g_ascii_isdigit(*p); n++, p++)
				parts[i] = parts[i] * 10 + (guint)(*p - '0');
		}
	}
	if (parts[0] > limits[0] || parts[1] > limits[1] || (parts[0] == 0 && parts[1] > 0)) {
		date->odd = TRUE;
		return TRUE;
	}
	if (parts[0] > 0)
		g_snprintf(date->text + 4, 4, "-%02u", parts[0] % 100);
	if (parts[1] > 0)
		g_snprintf(date->text + 7, 4, "-%02u", parts[1] % 100);
	while (*p == ' ' && p[1] == ' ')
		p++;
	if ((*p == 'T' || *p == ' ') && g_ascii_isdigit(p[1]) && parts[1] > 0)
		date->timed = TRUE;
	else if (*p != '\0' && !(*p == ' ' && p[1] == '\0'))
		date->odd = TRUE;
	return TRUE;
}

/* The keys of the dates of the file, the parts of ID3v2.3's date apart. */
static const struct
{
	guint32          bit;
	AxisMusicTagKind kind;
	const gchar     *id;
	const gchar     *desc;
} date_keys[] = {
	{ BIT(DATE), AXIS_MUSIC_TAG_MP3, "TDRC", NULL },
	{ BIT(DATE), AXIS_MUSIC_TAG_MP3, "TYER", NULL },
	{ BIT(DATE), AXIS_MUSIC_TAG_FLAC, "DATE", NULL },
	{ BIT(DATE), AXIS_MUSIC_TAG_FLAC, "YEAR", NULL },
	{ BIT(ORIGINAL), AXIS_MUSIC_TAG_MP3, "TDOR", NULL },
	{ BIT(ORIGINAL), AXIS_MUSIC_TAG_MP3, "TORY", NULL },
	{ BIT(ORIGINAL), AXIS_MUSIC_TAG_MP3, "TXXX", "originalyear" },
	{ BIT(ORIGINAL), AXIS_MUSIC_TAG_FLAC, "ORIGINALDATE", NULL },
	{ BIT(ORIGINAL), AXIS_MUSIC_TAG_FLAC, "ORIGINALYEAR", NULL }
};

/* The first value of the frame @id of an MP3, or %NULL. */
static gchar *
frame_value(
	const AxisMusicTagFile *tags,
	const gchar            *id
){
	guint i;

	for (i = 0; tags->kind == AXIS_MUSIC_TAG_MP3 && tags->frames != NULL && i < tags->frames->len; i++) {
		const AxisMusicTagItem *item = &g_array_index(tags->frames, AxisMusicTagItem, i);
		gsize length = 0;

		if (strcmp(item->id, id) == 0)
			return axis_music_tag_item_value(tags, item, &length);
	}
	return NULL;
}

/*
 * Keeps what the file's date of @bit says beyond Axis's *@value (section 13,
 * A date keeps its precision): a date of the file that agrees with Axis's as
 * far as the shorter goes and is the longer is the value to write; where a
 * write could not give all of what the file has (a time of the day; a month
 * alone, or an original date's month and day, in ID3v2.3), the field stays.
 * A date that contradicts Axis's is no reason for either.
 *
 * The date is the year of the album's first release: a file whose own key of
 * the date says that year, alone or in a fuller date, stays as it is in every
 * key of it and in whatever form, unless another of them says otherwise.
 */
static void
keep_date(
	const AxisMusicTagFile *tags,
	guint32                 bit,
	gchar                 **value,
	Kept                   *kept
){
	GArray *items = items_of(tags);
	g_autofree gchar *best = NULL;
	g_autofree gchar *ddmm = NULL;
	g_autofree gchar *time = NULL;
	gsize longest = 0;
	gsize holds;
	gboolean timed = FALSE;
	gboolean odd = FALSE;
	gboolean says = FALSE;
	gboolean against = FALSE;
	const gchar *own = tags->kind != AXIS_MUSIC_TAG_MP3 ? "DATE" : tags->version == 4 ? "TDRC" : "TYER";
	guint i;
	guint k;

	if ((kept_all(kept) & bit) != 0 || !axis_music_tag_date_valid(*value))
		return;
	best = g_strdup(*value);
	if (bit == BIT(DATE)) {
		ddmm = frame_value(tags, "TDAT");
		time = frame_value(tags, "TIME");
	}
	for (i = 0; items != NULL && i < items->len; i++) {
		const AxisMusicTagItem *item = &g_array_index(items, AxisMusicTagItem, i);

		for (k = 0; k < G_N_ELEMENTS(date_keys); k++) {
			g_autofree gchar *held = NULL;
			const gchar *one;
			gsize length = 0;
			gsize at = 0;

			if (date_keys[k].bit != bit || date_keys[k].kind != tags->kind ||
			    !is_key(tags, item, date_keys[k].id, date_keys[k].desc))
				continue;
			held = axis_music_tag_item_value(tags, item, &length);
			while ((one = next_value(held, length, &at)) != NULL) {
				Dated date;
				gsize n;

				if (!date_read(one, &date)) {
					/* ("March 2019") */
					g_autofree gchar *year = g_strndup(*value, 4);

					if (strstr(one, year) != NULL)
						odd = TRUE;
					else
						against = TRUE;
					continue;
				}
				/* The day and the month of ID3v2.3 are a frame of their own. */
				if (strcmp(item->id, "TYER") == 0 && strlen(date.text) == 4 && !date.odd && ddmm != NULL &&
				    strlen(ddmm) == 4) {
					g_autofree gchar *full = g_strdup_printf("%s-%.2s-%.2s", date.text, ddmm + 2, ddmm);

					if (axis_music_tag_date_valid(full) && strstr(full, "-00") == NULL) {
						g_strlcpy(date.text, full, sizeof(date.text));
						date.timed = time != NULL && time[0] != '\0';
					}
				}
				n = strlen(date.text);
				if (strncmp(date.text, *value, MIN(n, strlen(*value))) != 0) {
					against = TRUE;
					continue;
				}
				says = says || is_key(tags, item, own, NULL);
				timed = timed || date.timed;
				odd = odd || date.odd;
				longest = MAX(longest, n);
				if (n > strlen(best)) {
					g_free(best);
					best = g_strdup(date.text);
				}
			}
		}
	}
	if (tags->kind != AXIS_MUSIC_TAG_MP3 || tags->version == 4)
		holds = 10;
	else
		holds = bit == BIT(DATE) && strlen(best) == 10 ? 10 : 4;
	if (timed || longest > holds || (odd && strlen(best) < 10)) {
		kept->by[WHY_PRECISE] |= bit;
		return;
	}
	if (bit == BIT(DATE) && says && !against)
		kept->by[WHY_PRECISE] |= bit;
	if (strlen(best) > strlen(*value)) {
		g_free(*value);
		*value = g_steal_pointer(&best);
	}
}

/* The fields whose value Axis does not have whole, or may not: longer than a
 * tag of Axis's holds, or as long as the catalogue keeps a text (which cuts
 * one at its limit, and one character before it at a space). */
static guint32
cut_fields(const AxisMusicTagFields *fields)
{
	guint32 cut = 0;
	guint i;

	for (i = 0; i < G_N_ELEMENTS(texts); i++) {
		const gchar *value = G_STRUCT_MEMBER(gchar *, fields, texts[i].at);

		if (texts[i].bit != 0 && value != NULL && (axis_music_tag_clean_cuts(value) ||
		    g_utf8_strlen(value, -1) >= texts[i].chars - 1))
			cut |= texts[i].bit;
	}
	/* (A list of more types than Axis writes is not written at all.) */
	if (fields->release_types != NULL && g_strv_length(fields->release_types) > AXIS_MUSIC_TAG_TYPES_MAX)
		cut |= BIT(RELEASE_TYPE);
	return cut;
}

/* Whether the file's length is not its track's (section 13, A file within the
 * grace of its track): by the lengths alone, never by a grace stretched for
 * what agrees besides. */
static gboolean
outlier(const AxisMusicFixFile *file)
{
	return file->length_ms <= 0 || file->track_length_ms <= 0 ||
		ABS(file->length_ms - file->track_length_ms) > axis_music_grace_ms(AXIS_MUSIC_SOURCE_NONE);
}

/* Whether the file's own title or recording id is that of another track of
 * the album's release, and not that of the track it is matched to. */
static gboolean
of_another_track(
	const Album             *album,
	const AxisMusicFixFile  *file,
	const AxisMusicTagFile  *tags
){
	static const struct
	{
		AxisMusicTagKind kind;
		const gchar     *id;
		const gchar     *desc;
		gboolean         title;
	} keys[] = {
		{ AXIS_MUSIC_TAG_MP3, "TIT2", NULL, TRUE },
		{ AXIS_MUSIC_TAG_MP3, "UFID", "http://musicbrainz.org", FALSE },
		{ AXIS_MUSIC_TAG_MP3, "TXXX", "MusicBrainz Track Id", FALSE },
		{ AXIS_MUSIC_TAG_MP3, "TXXX", "MUSICBRAINZ_TRACKID", FALSE },
		{ AXIS_MUSIC_TAG_FLAC, "TITLE", NULL, TRUE },
		{ AXIS_MUSIC_TAG_FLAC, "MUSICBRAINZ_TRACKID", NULL, FALSE },
		{ AXIS_MUSIC_TAG_FLAC, "MUSICBRAINZ TRACK ID", NULL, FALSE }
	};
	GArray *items = items_of(tags);
	/* (By the title, and by the id.) */
	gboolean own[2] = { FALSE, FALSE };
	gboolean other[2] = { FALSE, FALSE };
	guint i;
	guint k;
	guint t;

	for (i = 0; items != NULL && i < items->len; i++) {
		const AxisMusicTagItem *item = &g_array_index(items, AxisMusicTagItem, i);

		for (k = 0; k < G_N_ELEMENTS(keys); k++) {
			g_autofree gchar *value = NULL;
			const gchar *one;
			gsize length = 0;
			gsize at = 0;

			if (keys[k].kind != tags->kind || !is_key(tags, item, keys[k].id, keys[k].desc))
				continue;
			value = axis_music_tag_item_value(tags, item, &length);
			while ((one = next_value(value, length, &at)) != NULL) {
				g_autoptr(AxisMusicTitleForm) form = keys[k].title ? axis_music_title_form_new(one) : NULL;
				const guint by = keys[k].title ? 0 : 1;

				for (t = 0; t < album->tracks->len; t++) {
					const Track *track = g_ptr_array_index(album->tracks, t);
					const gboolean same = keys[k].title ? axis_music_title_forms_same(form, track->title) :
						g_ascii_strcasecmp(one, track->recording) == 0;

					if (same && track->id == file->track)
						own[by] = TRUE;
					else if (same)
						other[by] = TRUE;
				}
			}
		}
	}
	return (other[0] && !own[0]) || (other[1] && !own[1]);
}

/* What of @file itself says that it is the song of the track it is matched to:
 * "recording_id", its own recording id, or "title", a title that is the
 * track's with nothing left out; %NULL when neither does.  Only where no other
 * track of the release may be it by the same: one of the same recording, or
 * one whose title is the same in any version, or this one with more to it.  A
 * title counts only with the track's length (outlier()): it may be another
 * recording of the song.
 *
 * The tags of a file that Axis wrote say what Axis wrote: they count only
 * where the file said it by itself before (music_file.track_by). */
static const gchar *
said_track(
	const Album             *album,
	const AxisMusicFixFile  *file,
	const AxisMusicTagFile  *tags
){
	const gboolean mp3 = tags->kind == AXIS_MUSIC_TAG_MP3;
	GArray *items = items_of(tags);
	const Track *own = NULL;
	gboolean by_id = FALSE;
	gboolean by_title = FALSE;
	guint ids = 0;
	guint titles = 0;
	guint i;
	guint t;

	for (t = 0; t < album->tracks->len; t++) {
		const Track *track = g_ptr_array_index(album->tracks, t);

		if (track->id == file->track)
			own = track;
	}
	if (own == NULL)
		return NULL;
	/* (Every value that the file has of the two must be the track's: a file
	 * that names two songs says neither.) */
	for (i = 0; items != NULL && i < items->len; i++) {
		const AxisMusicTagItem *item = &g_array_index(items, AxisMusicTagItem, i);
		const gboolean title = is_key(tags, item, mp3 ? "TIT2" : "TITLE", NULL);
		const gboolean id = mp3 ? is_key(tags, item, "UFID", "http://musicbrainz.org") ||
			is_key(tags, item, "TXXX", "MusicBrainz Track Id") || is_key(tags, item, "TXXX", "MUSICBRAINZ_TRACKID") :
			is_key(tags, item, "MUSICBRAINZ_TRACKID", NULL) || is_key(tags, item, "MUSICBRAINZ TRACK ID", NULL);
		g_autofree gchar *value = NULL;
		const gchar *one;
		gsize length = 0;
		gsize at = 0;

		if (!title && !id)
			continue;
		value = axis_music_tag_item_value(tags, item, &length);
		while ((one = next_value(value, length, &at)) != NULL) {
			g_autoptr(AxisMusicTitleForm) form = title ? axis_music_title_form_whole(one) : NULL;

			if (id) {
				by_id = (ids++ == 0 || by_id) && g_ascii_strcasecmp(one, own->recording) == 0;
				continue;
			}
			by_title = (titles++ == 0 || by_title) && axis_music_title_forms_exact(form, own->whole);
			for (t = 0; by_title && t < album->tracks->len; t++) {
				const Track *track = g_ptr_array_index(album->tracks, t);

				if (track != own && (axis_music_title_forms_exact(form, track->whole) ||
				    axis_music_title_forms_alike(form, track->whole) ||
				    axis_music_title_forms_more(form, track->whole) ||
				    axis_music_title_forms_more(track->whole, form) ||
				    axis_music_title_forms_other_note(form, track->whole)))
					by_title = FALSE;
			}
		}
	}
	for (t = 0; by_id && t < album->tracks->len; t++) {
		const Track *track = g_ptr_array_index(album->tracks, t);

		if (track != own && g_ascii_strcasecmp(track->recording, own->recording) == 0)
			by_id = FALSE;
	}
	/* (An id that is another song's is against the title.) */
	if (!by_id && (!by_title || ids > 0 || outlier(file)))
		return NULL;
	return file->axis_tags ? file->track_by : by_id ? "recording_id" : "title";
}

static gboolean
kept_of(
	AxisMusic               *self,
	const Album             *album,
	const AxisMusicFixFile  *file,
	const AxisMusicTagFile  *tags,
	AxisMusicTagFields      *fields,
	Kept                    *kept,
	GError                 **error
){
	const gboolean mp3 = tags->kind == AXIS_MUSIC_TAG_MP3;
	guint32 agreed = 0;
	guint i;

	memset(kept, 0, sizeof(*kept));
	for (i = 0; i < AXIS_MUSIC_FIX_N_GROUPS; i++) {
		if ((album->keep_groups & (1u << i)) != 0)
			kept->by[WHY_PERSON] |= axis_music_fix_group_fields((AxisMusicFixGroup)i);
	}
	if (outlier(file))
		kept->by[WHY_OUTLIER] = OWN_IDENTITY & ~file->let;
	/* (One text in the place of several would lose all but what it says.) */
	if (several(tags, mp3 ? "TPE1" : "ARTIST"))
		kept->by[WHY_SEVERAL] |= BIT(ARTIST);
	if (several(tags, mp3 ? "TPE2" : "ALBUMARTIST") || (!mp3 && (several(tags, "ALBUM ARTIST") ||
	    several(tags, "ALBUM_ARTIST"))))
		kept->by[WHY_SEVERAL] |= BIT(ALBUM_ARTIST);
	kept->by[WHY_TOO_LONG] = cut_fields(fields);
	if (album->certain == NULL) {
		kept->by[WHY_UNCERTAIN] = RELEASE_FACTS;
		if (album->candidates_whole && album->candidates->len > 1) {
			if (!agreed_fields(self, album, file, &agreed, error))
				return FALSE;
			kept->by[WHY_DIFFER] = ALL_FIELDS & ~(RELEASE_FACTS | GROUP_FACTS | agreed);
		} else {
			kept->by[WHY_UNCERTAIN] = ALL_FIELDS & ~GROUP_FACTS;
		}
	}
	if (album->certain == NULL || fields->track_total < fields->track || fields->track_total > 999)
		keep_total(tags, "TRCK", "TRACKNUMBER", BIT(TRACK), BIT(TRACK_TOTAL), fields->track, &fields->track_total,
			album->certain == NULL ? WHY_UNCERTAIN : WHY_NO_TOTAL, kept);
	if (album->certain == NULL || fields->disc_total < fields->disc || fields->disc_total > 999)
		keep_total(tags, "TPOS", "DISCNUMBER", BIT(DISC), BIT(DISC_TOTAL), fields->disc, &fields->disc_total,
			album->certain == NULL ? WHY_UNCERTAIN : WHY_NO_TOTAL, kept);
	keep_date(tags, BIT(DATE), &fields->date, kept);
	keep_date(tags, BIT(ORIGINAL), &fields->original_date, kept);
	return TRUE;
}

/* Why @field is kept, or %NULL when it is not.  (In an MP3, a number and its
 * total are one frame.) */
static const gchar *
why_kept(
	const Kept       *kept,
	AxisMusicTagKind  kind,
	AxisMusicTagField field
){
	static const gchar *const why_names[N_WHYS] = { "person", "several_values", "more_precise", "too_long",
		"no_total", "editions_differ", "not_sure", "outlier" };
	guint32 bits = AXIS_MUSIC_TAG_BIT(field);
	guint i;

	if (kind == AXIS_MUSIC_TAG_MP3 && field == AXIS_MUSIC_TAG_FIELD_TRACK)
		bits |= BIT(TRACK_TOTAL);
	if (kind == AXIS_MUSIC_TAG_MP3 && field == AXIS_MUSIC_TAG_FIELD_DISC)
		bits |= BIT(DISC_TOTAL);
	for (i = 0; i < N_WHYS; i++) {
		if ((kept->by[i] & bits) != 0)
			return why_names[i];
	}
	return NULL;
}

/* ── The changes ────────────────────────────────────────────────── */

const gchar *
axis_music_fix_field_name(AxisMusicTagField field)
{
	static const gchar *const field_names[AXIS_MUSIC_TAG_N_FIELDS] = { "title", "artist", "album_artist", "album",
		"track", "track_total", "disc", "disc_total", "date", "original_date", "release_id", "group_id", "recording_id",
		"release_track_id", "artist_id", "album_artist_id", "release_type", "release_status", "media", "barcode",
		"catalogue", "label", "compilation", "release_country", "asin", "script", "disc_id" };

	return field_names[field];
}

const gchar *
axis_music_fix_field_group(AxisMusicTagField field)
{
	guint i;

	for (i = 0; i < AXIS_MUSIC_FIX_N_GROUPS; i++) {
		if ((axis_music_fix_group_fields((AxisMusicFixGroup)i) & AXIS_MUSIC_TAG_BIT(field)) != 0)
			return axis_music_fix_group_name((AxisMusicFixGroup)i);
	}
	g_assert_not_reached();
	return NULL;
}

gchar *
axis_music_fix_shown(
	const gchar *value,
	gsize        length
){
	GString *out;
	gsize i;

	if (value == NULL)
		return NULL;
	out = g_string_sized_new(length + 1);
	for (i = 0; i < length; i++) {
		if (value[i] == '\0')
			g_string_append(out, "; ");
		else
			g_string_append_c(out, value[i]);
	}
	if (!g_utf8_validate(out->str, (gssize)out->len, NULL)) {
		g_string_free(out, TRUE);
		return NULL;
	}
	return g_string_free(out, FALSE);
}

/* @text as two texts are compared for a change in style only: NFKC, one case,
 * white space at its ends removed and one space for each run inside, U+2019 as
 * the apostrophe and U+2010 to U+2015 as the hyphen-minus. */
static gchar *
style_key(const gchar *text)
{
	g_autofree gchar *form = g_utf8_normalize(text, -1, G_NORMALIZE_NFKC);
	g_autofree gchar *folded = form != NULL ? g_utf8_casefold(form, -1) : NULL;
	g_autofree gchar *again = folded != NULL ? g_utf8_normalize(folded, -1, G_NORMALIZE_NFKC) : NULL;
	GString *out;
	const gchar *p;
	gboolean space = FALSE;

	if (again == NULL)
		return NULL;
	out = g_string_new(NULL);
	for (p = again; *p != '\0'; p = g_utf8_next_char(p)) {
		gunichar c = g_utf8_get_char(p);

		if (g_unichar_isspace(c)) {
			space = out->len > 0;
			continue;
		}
		if (space)
			g_string_append_c(out, ' ');
		space = FALSE;
		g_string_append_unichar(out, c == 0x2019 ? '\'' : c >= 0x2010 && c <= 0x2015 ? '-' : c);
	}
	return g_string_free(out, FALSE);
}

static gboolean
style_only(
	const gchar *before,
	const gchar *after
){
	g_autofree gchar *a = before != NULL ? style_key(before) : NULL;
	g_autofree gchar *b = after != NULL ? style_key(after) : NULL;

	return a != NULL && b != NULL && strcmp(a, b) == 0;
}

void
axis_music_fix_add_text(
	JsonBuilder *builder,
	const gchar *name,
	const gchar *value
){
	if (value == NULL)
		return;
	json_builder_set_member_name(builder, name);
	json_builder_add_string_value(builder, value);
}

const gchar *
axis_music_fix_changed_how(
	const AxisMusicTagHeld  *held,
	const AxisMusicTagValue *value,
	const gchar             *before,
	const gchar             *after
){
	if (value->raw != NULL && g_bytes_equal(held->bytes, value->raw))
		return "same";
	if (value->value == NULL)
		return "changed";
	if (held->value != NULL && held->length == value->length && memcmp(held->value, value->value, held->length) == 0)
		return "same";
	/* (Two values and one are never one text in another style.) */
	if (held->value == NULL || memchr(held->value, 0, held->length) != NULL ||
	    memchr(value->value, 0, value->length) != NULL)
		return "changed";
	return style_only(before, after) ? "style" : "changed";
}

/* The rows of @change, each a frame or comment of its key: @kept is why the
 * write leaves it alone, or %NULL.  @written: the fields that the write gives
 * a value; a field without one goes, since the file names another release.
 * @changed: those that it changes, of which each frame has its bytes: also
 * one that is the same, since the write makes it anew.
 * @cut: Axis's value is not whole, and is not shown. */
static void
add_rows(
	JsonBuilder              *builder,
	const AxisMusicTagChange *change,
	const gchar              *kept,
	guint32                   written,
	guint32                   changed,
	gboolean                  cut
){
	const guint rows = MAX(change->before->len, change->after->len);
	g_autofree gchar *key = change->desc != NULL ? g_strdup_printf("%s:%s", change->id, change->desc) :
		g_strdup(change->id);
	guint i;

	for (i = 0; i < rows; i++) {
		const AxisMusicTagHeld *held = i < change->before->len ? g_ptr_array_index(change->before, i) : NULL;
		const AxisMusicTagValue *value = i < change->after->len ? g_ptr_array_index(change->after, i) : NULL;
		g_autofree gchar *before = held != NULL ? axis_music_fix_shown(held->value, held->length) : NULL;
		g_autofree gchar *after = value != NULL && !cut ? axis_music_fix_shown(value->value, value->length) : NULL;
		const gchar *why = NULL;
		const gchar *action;
		gboolean bytes = FALSE;

		if (change->effect == AXIS_MUSIC_TAG_SAME && !cut) {
			action = "same";
			bytes = held != NULL && (changed & AXIS_MUSIC_TAG_BIT(change->field)) != 0;
		} else if (kept != NULL) {
			action = "kept";
			why = kept;
		} else if (held == NULL) {
			action = "added";
		} else if (value == NULL) {
			/* (Another release's fact, or a second frame or name of a field
			 * that Axis writes once.) */
			action = "removed";
			why = (written & AXIS_MUSIC_TAG_BIT(change->field)) != 0 ? "written_once" : "other_release";
			bytes = TRUE;
		} else {
			action = axis_music_fix_changed_how(held, value, before, after);
			bytes = TRUE;
		}
		if (!bytes && before != NULL && strlen(before) > SHOWN_BYTES) {
			gchar *last = g_utf8_find_prev_char(before, before + SHOWN_BYTES);

			*(last != NULL ? last : before) = '\0';
		}
		json_builder_begin_object(builder);
		axis_music_fix_add_text(builder, "field", axis_music_fix_field_name(change->field));
		axis_music_fix_add_text(builder, "field_group", axis_music_fix_field_group(change->field));
		axis_music_fix_add_text(builder, "key", key);
		json_builder_set_member_name(builder, "place");
		json_builder_add_int_value(builder, i);
		axis_music_fix_add_text(builder, "action", action);
		axis_music_fix_add_text(builder, "why", why);
		axis_music_fix_add_text(builder, "before", before);
		if (bytes)
			axis_music_fix_add_bytes(builder, "bytes", held->bytes);
		axis_music_fix_add_text(builder, "after", after);
		json_builder_end_object(builder);
	}
}

void
axis_music_fix_add_bytes(
	JsonBuilder *builder,
	const gchar *name,
	GBytes      *bytes
){
	gsize length = 0;
	const guint8 *data = g_bytes_get_data(bytes, &length);
	g_autoptr(GString) hex = g_string_sized_new(length * 2 + 1);
	gsize i;

	for (i = 0; i < length; i++)
		g_string_append_printf(hex, "%02x", data[i]);
	axis_music_fix_add_text(builder, name, hex->str);
}

gboolean
axis_music_fix_undo_fits(const AxisMusicTagChanges *changes)
{
	gsize all = 0;
	guint i;
	guint k;

	for (i = 0; i < changes->keys->len; i++) {
		const AxisMusicTagChange *change = g_ptr_array_index(changes->keys, i);

		for (k = 0; (changes->changed & AXIS_MUSIC_TAG_BIT(change->field)) != 0 && k < change->before->len; k++) {
			const gsize length = g_bytes_get_size(((const AxisMusicTagHeld *)g_ptr_array_index(change->before, k))->bytes);

			if (length > AXIS_MUSIC_FIX_UNDO_ITEM_MAX)
				return FALSE;
			all += length;
		}
	}
	return all <= UNDO_FILE_MAX;
}

static void
outcome_free(gpointer data)
{
	AxisMusicFixOutcome *outcome = data;

	if (outcome == NULL)
		return;
	g_free(outcome->fields);
	g_free(outcome->rows);
	g_free(outcome);
}

/* What a write would change in @file, whose tags are @tags. */
static gboolean
work_out(
	AxisMusic               *self,
	const Album             *album,
	AxisMusicFixFile        *file,
	const AxisMusicTagFile  *tags,
	AxisMusicFixOutcome                 *outcome,
	GError                 **error
){
	g_autoptr(AxisMusicTagPlan) all_plan = NULL;
	g_autoptr(AxisMusicTagPlan) plan = NULL;
	g_autoptr(AxisMusicTagPlan) final_plan = NULL;
	g_autoptr(AxisMusicTagChanges) all = NULL;
	g_autoptr(AxisMusicTagChanges) changes = NULL;
	g_autoptr(AxisMusicTagChanges) final = NULL;
	g_autoptr(JsonBuilder) builder = NULL;
	g_autofree gchar *why = NULL;
	g_autoptr(GError) fault = NULL;
	AxisMusicTagKeep keep = { 0, TRUE };
	AxisMusicTagRefusal refusal = AXIS_MUSIC_TAG_REFUSAL_NONE;
	AxisMusicTagFields known;
	AxisMusicTagFields fields;
	Kept kept;
	gchar *cut[G_N_ELEMENTS(texts)] = { NULL };
	guint32 written = 0;
	gboolean ok = FALSE;
	guint i;

	memset(&fields, 0, sizeof(fields));
	/* (Its tags and its place contradict each other: a person's to say.) */
	if (of_another_track(album, file, tags)) {
		axis_music_fix_file_leave(file, "another_track");
		return TRUE;
	}
	/* (The track was there when the album was read: this is the store's
	 * fault, or the song changed meanwhile, never the file's; and the
	 * database's error stays one, or its absence would be the album's.) */
	if (!axis_music_file_tag_fields(self, file->song, &known, &why, &fault)) {
		if (fault != NULL) {
			g_propagate_error(error, g_steal_pointer(&fault));
			return FALSE;
		}
		g_set_error(error, AXIS_MUSIC_ERROR, AXIS_MUSIC_ERROR_FAILED, "A song's tags cannot be compared: %s.", why);
		return FALSE;
	}
	if (!kept_of(self, album, file, tags, &known, &kept, error))
		goto out;
	/* From here on by the values as they are stored, so that a run, which
	 * has nothing else, plans what is worked out here.  A value that Axis
	 * does not have whole is not stored. */
	for (i = 0; i < G_N_ELEMENTS(texts); i++) {
		if ((kept.by[WHY_TOO_LONG] & texts[i].bit) != 0)
			cut[i] = g_steal_pointer(&G_STRUCT_MEMBER(gchar *, &known, texts[i].at));
	}
	outcome->fields = axis_music_fix_fields_to_json(&known);
	for (i = 0; i < G_N_ELEMENTS(texts); i++) {
		if (cut[i] != NULL)
			G_STRUCT_MEMBER(gchar *, &known, texts[i].at) = g_steal_pointer(&cut[i]);
	}
	if (!axis_music_fix_fields_from_json(outcome->fields, &fields)) {
		g_set_error_literal(error, AXIS_MUSIC_ERROR, AXIS_MUSIC_ERROR_FAILED, "A song's fields cannot be read back.");
		goto out;
	}
	ok = TRUE;
	keep.fields = kept_all(&kept);
	plan = axis_music_tag_plan_for_file(tags, &fields, &keep);
	changes = axis_music_tag_would_change(tags, plan, &refusal, &why);
	if (changes == NULL)
		goto refused;
	/* What is the same already is not Axis's to write either: its frames stay
	 * byte for byte.  What the writer would refuse is asked with that. */
	keep.fields |= changes->same;
	outcome->kept = keep.fields;
	final_plan = axis_music_tag_plan_for_file(tags, &fields, &keep);
	g_clear_pointer(&why, g_free);
	final = axis_music_tag_would_change(tags, final_plan, &refusal, &why);
	if (final == NULL)
		goto refused;
	if (final->changed != changes->changed) {
		g_set_error_literal(error, AXIS_MUSIC_ERROR, AXIS_MUSIC_ERROR_FAILED,
			"What a write would change in a song is not the same when it is worked out twice.");
		ok = FALSE;
		goto out;
	}
	if (changes->changed != 0 && !file->audio_begins) {
		axis_music_fix_file_leave(file, axis_music_tag_refusal_name(AXIS_MUSIC_TAG_REFUSAL_PROOF_AUDIO_START));
		goto out;
	}
	if (!axis_music_fix_undo_fits(changes)) {
		axis_music_fix_file_leave(file, "undo_too_large");
		goto out;
	}

	builder = json_builder_new();
	json_builder_begin_array(builder);
	for (i = 0; i < changes->keys->len; i++) {
		const AxisMusicTagChange *change = g_ptr_array_index(changes->keys, i);

		written |= change->after->len > 0 ? AXIS_MUSIC_TAG_BIT(change->field) : 0;
	}
	for (i = 0; i < changes->keys->len; i++)
		add_rows(builder, g_ptr_array_index(changes->keys, i), NULL, written, changes->changed, FALSE);
	/* And what it leaves alone, beside what Axis would have written.  (Shown
	 * only: nothing is lost when the writer could not make all of it.) */
	keep.fields = 0;
	all_plan = axis_music_tag_plan_for_file(tags, &known, &keep);
	g_clear_pointer(&why, g_free);
	all = axis_music_tag_would_change(tags, all_plan, &refusal, &why);
	for (i = 0; all != NULL && i < all->keys->len; i++) {
		const AxisMusicTagChange *change = g_ptr_array_index(all->keys, i);
		const gchar *because = why_kept(&kept, tags->kind, change->field);

		if (because != NULL)
			add_rows(builder, change, because, 0, 0,
				(kept.by[WHY_TOO_LONG] & AXIS_MUSIC_TAG_BIT(change->field)) != 0);
	}
	json_builder_end_array(builder);
	outcome->rows = axis_music_fix_builder_text(builder);
	outcome->verdict = changes->changed != 0 ? "changes" : "matches";
	outcome->track_by = said_track(album, file, tags);
	outcome->track_writes = (changes->changed & TRACK_FACTS) != 0;
	goto out;

refused:
	axis_music_fix_file_leave(file, axis_music_tag_refusal_name(refusal));

out:
	axis_music_tag_fields_clear(&known);
	axis_music_tag_fields_clear(&fields);
	return ok;
}

/* ── Storing ────────────────────────────────────────────────────── */

/* A list of texts as a JSON array, which array_agg() of the query below makes
 * a text[] of: no quoting of PostgreSQL's arrays is made here. */
static gchar *
names_json(GPtrArray *list)
{
	g_autoptr(JsonBuilder) builder = json_builder_new();
	guint i;

	json_builder_begin_array(builder);
	for (i = 0; list != NULL && i < list->len; i++)
		json_builder_add_string_value(builder, g_ptr_array_index(list, i));
	json_builder_end_array(builder);
	return axis_music_fix_builder_text(builder);
}

static gboolean
store_file(
	AxisDbConn              *conn,
	const Album             *album,
	const AxisMusicFixFile  *file,
	const AxisMusicFixOutcome           *outcome,
	GError                 **error
){
	const gboolean left = file->reason != NULL;
	g_autoptr(GPtrArray) kept = g_ptr_array_new();
	g_autoptr(GPtrArray) own = g_ptr_array_new_with_free_func(g_free);
	g_autoptr(AxisDbResult) row = NULL;
	g_autofree gchar *kept_json = NULL;
	g_autofree gchar *ape_json = names_json(file->ape_keys);
	gchar *label = file->selinux != NULL && file->selinux[0] != '\0' ? g_utf8_substring(file->selinux, 0,
		MIN(g_utf8_strlen(file->selinux, -1), 1000)) : NULL;
	const gchar *params[36];
	const gchar *change[2];
	guint n = 0;
	guint i;

#define NUMBER(value) (g_ptr_array_add(own, int_text((gint64)(value))), (const gchar *)g_ptr_array_index(own, own->len - 1))
	if (label != NULL)
		g_ptr_array_add(own, label);
	for (i = 0; !left && i < AXIS_MUSIC_TAG_N_FIELDS; i++) {
		if ((outcome->kept & AXIS_MUSIC_TAG_BIT(i)) != 0)
			g_ptr_array_add(kept, (gpointer)axis_music_fix_field_name((AxisMusicTagField)i));
	}
	kept_json = names_json(kept);
	params[n++] = NUMBER(album->tag_album);
	params[n++] = NUMBER(file->song);
	params[n++] = file->track > 0 ? NUMBER(file->track) : NULL;
	params[n++] = NUMBER(file->library_file);
	params[n++] = NUMBER(file->root);
	params[n++] = file->rel_path;
	params[n++] = left ? "left" : outcome->verdict;
	params[n++] = file->reason;
	params[n++] = file->looked ? NUMBER(file->st.st_ino) : NULL;
	params[n++] = file->looked ? NUMBER(file->st.st_size) : NULL;
	params[n++] = file->looked ? NUMBER(file->st.st_mtim.tv_sec) : NULL;
	params[n++] = file->looked ? NUMBER(file->st.st_mtim.tv_nsec) : NULL;
	params[n++] = file->looked ? NUMBER(file->st.st_ctim.tv_sec) : NULL;
	params[n++] = file->looked ? NUMBER(file->st.st_ctim.tv_nsec) : NULL;
	params[n++] = file->looked ? NUMBER(file->st.st_nlink) : NULL;
	params[n++] = file->looked ? NUMBER(file->st.st_mode & 07777) : NULL;
	params[n++] = file->looked ? NUMBER(file->st.st_uid) : NULL;
	params[n++] = file->looked ? NUMBER(file->st.st_gid) : NULL;
	params[n++] = file->region_sum;
	params[n++] = file->audio;
	params[n++] = file->id3_version;
	params[n++] = file->id3v1 ? "true" : "false";
	params[n++] = file->apev2 ? "true" : "false";
	params[n++] = ape_json;
	params[n++] = label;
	params[n++] = file->selinux_differs ? "true" : "false";
	params[n++] = file->length_ms >= 0 ? NUMBER(file->length_ms) : NULL;
	params[n++] = file->track_length_ms >= 0 ? NUMBER(file->track_length_ms) : NULL;
	params[n++] = file->track > 0 && outlier(file) ? "true" : "false";
	params[n++] = kept_json;
	params[n++] = left ? NULL : outcome->fields;
	params[n++] = left ? NULL : outcome->track_by;
	params[n++] = left ? NULL : outcome->track_writes ? "true" : "false";
	if (!axis_db_conn_exec(conn, "INSERT INTO music_tag_file (tag_album_id, music_file_id, track_id, library_file_id,"
	        " root_id, rel_path, verdict, reason, inode, size, mtime_sec, mtime_nsec, ctime_sec, ctime_nsec, nlink, mode,"
	        " uid, gid, region_sum, audio, id3_version, id3v1, apev2, apev2_keys, selinux, selinux_differs, length_ms,"
	        " track_length_ms, outlier, kept, fields, track_by, track_writes) VALUES ($1::bigint, $2::bigint, $3::bigint, $4::bigint, $5::bigint,"
	        " $6, $7, $8, $9::bigint, $10::bigint, $11::bigint, $12::integer, $13::bigint, $14::integer, $15::bigint,"
	        " $16::integer, $17::bigint, $18::bigint, $19, $20, $21, $22::boolean, $23::boolean,"
	        " ARRAY(SELECT jsonb_array_elements_text($24::jsonb)), $25, $26::boolean, $27::integer, $28::integer,"
	        " $29::boolean, ARRAY(SELECT jsonb_array_elements_text($30::jsonb)), $31::jsonb, $32, $33::boolean) RETURNING id", n, params, &row,
	        error))
		return FALSE;
	if (left || outcome->rows == NULL)
		return TRUE;
	change[0] = NUMBER(row_int(row, 0, 0));
	change[1] = outcome->rows;
#undef NUMBER
	return axis_db_conn_exec(conn, "INSERT INTO music_tag_change (tag_file_id, field, field_group, key, place, action,"
		" why, before, before_bytes, after, after_bytes) SELECT $1::bigint, x.field, x.field_group, x.key, x.place, x.action, x.why,"
		" x.before, decode(x.bytes, 'hex'), x.after, decode(x.after_bytes, 'hex') FROM jsonb_to_recordset($2::jsonb) AS x(field text, field_group text,"
		" key text, place integer, action text, why text, before text, bytes text, after text, after_bytes text)", 2, change, NULL, error);
}

/* What becomes of a comparison that was to be stored. */
typedef enum
{
	STORE_FAILED,
	STORE_DONE,	/* stored, or not wanted any more */
	STORE_AGAIN	/* the album changed since it was read: nothing is stored */
} Stored;

/* The album's comparison in one transaction: its files, itself, its rows in
 * older plans gone, and its plan ready when it was the last.  Under
 * the album's lock it is seen first whether the album is still as it was
 * read, and whether a newer plan of it was compared meanwhile: that one then
 * stays, and this one's row goes with nothing stored. */
static Stored
store(
	AxisMusic    *self,
	const Album  *album,
	GPtrArray    *outcomes,
	GError      **error
){
	g_autoptr(AxisDbResult) row = NULL;
	g_autoptr(AxisDbResult) state = NULL;
	g_autoptr(AxisDbResult) newer = NULL;
	g_autoptr(AxisDbResult) olds = NULL;
	g_autofree gchar *id = int_text(album->id);
	g_autofree gchar *tag_album = int_text(album->tag_album);
	g_autofree gchar *plan = int_text(album->plan);
	g_autofree gchar *plans = g_strdup_printf("{%s}", plan);
	g_autofree gchar *release = int_text(album->release);
	g_autofree gchar *candidates = ids_text(album->candidates);
	g_autoptr(GString) keep = g_string_new("{");
	const gboolean compared = album->reason == NULL && !album->skipped;
	gboolean writes = FALSE;
	const gchar *params[8];
	AxisDbConn *conn;
	Stored stored = STORE_FAILED;
	guint i;

	for (i = 0; i < AXIS_MUSIC_FIX_N_GROUPS; i++) {
		if ((album->keep_groups & (1u << i)) != 0)
			g_string_append_printf(keep, "%s%s", keep->len > 1 ? "," : "", axis_music_fix_group_name((AxisMusicFixGroup)i));
	}
	g_string_append_c(keep, '}');
	conn = axis_db_pool_acquire(self->pool, error);
	if (conn == NULL)
		return STORE_FAILED;
	if (!axis_db_conn_begin(conn, error))
		goto out;
	params[0] = id;
	params[1] = tag_album;
	if (!axis_music_fix_album_written(conn, album->id, &writes, error))
		goto out;
	if (writes) {
		say_written_now(error);
		goto out;
	}
	if (!axis_db_conn_exec(conn, "SELECT 1 FROM music_tag_album WHERE album_id = $1::bigint AND id > $2::bigint"
	        " AND state NOT IN ('to_compare', 'failed') LIMIT 1", 2, params, &newer, error) ||
	    !axis_db_conn_exec(conn, state_sql, 1, params, &state, error))
		goto out;
	/* (An album that is gone took its rows with it.) */
	if (axis_db_result_get_n_rows(state) == 0) {
		stored = STORE_DONE;
		goto out;
	}
	if (axis_db_result_get_n_rows(newer) > 0) {
		params[0] = tag_album;
		if (!axis_db_conn_exec(conn, "DELETE FROM music_tag_album WHERE id = $1::bigint AND state = 'to_compare'", 1,
		        params, NULL, error))
			goto out;
		goto finish;
	}
	if (g_strcmp0(axis_db_result_get_text(state, 0, 0), album->state) != 0) {
		stored = STORE_AGAIN;
		goto out;
	}
	params[0] = tag_album;
	params[1] = album->skipped ? "skipped" : album->reason != NULL ? "left" : "planned";
	params[2] = album->skipped ? NULL : album->reason;
	params[3] = compared && album->release > 0 ? release : NULL;
	params[4] = album->certain;
	params[5] = candidates;
	params[6] = compared && album->candidates_whole ? "true" : "false";
	params[7] = keep->str;
	if (!axis_db_conn_exec(conn, "UPDATE music_tag_album SET state = $2, reason = $3, release_id = $4::bigint,"
	        " certain_by = $5, candidates = $6::bigint[], candidates_whole = $7::boolean, keep = $8::text[],"
	        " compared_at = now(), try_at = NULL, error = NULL, begun_at = NULL WHERE id = $1::bigint"
	        " AND state = 'to_compare' RETURNING id", 8, params, &row, error))
		goto out;
	/* (Compared meanwhile, or gone with its plan.) */
	if (axis_db_result_get_n_rows(row) == 0) {
		stored = STORE_DONE;
		goto out;
	}
	for (i = 0; compared && i < album->files->len; i++) {
		if (!store_file(conn, album, g_ptr_array_index(album->files, i), g_ptr_array_index(outcomes, i), error))
			goto out;
	}
	/* One that a run wrote from stays, for its undo and for the originals it
	 * names.  One that a run was still to write is not written from a plan
	 * that is no longer the newest, and its run says so. */
	params[0] = id;
	params[1] = tag_album;
	params[2] = plan;
	if (!axis_db_conn_exec(conn, "UPDATE music_tag_album SET state = 'not_written', reason = 'compared_again',"
	        " ended_at = now() WHERE album_id = $1::bigint AND id < $2::bigint AND state = 'planned'"
	        " AND run_id IS NOT NULL", 2, params, NULL, error) ||
	    !axis_db_conn_exec(conn, "WITH old AS (DELETE FROM music_tag_album WHERE album_id = $1::bigint"
	        " AND id < $2::bigint AND run_id IS NULL RETURNING plan_id, id), gone AS (UPDATE music_tag_plan p SET state = 'superseded'"
	        " WHERE p.id IN (SELECT plan_id FROM old) AND p.id <> $3::bigint AND NOT EXISTS (SELECT 1 FROM music_tag_album a"
	        " WHERE a.plan_id = p.id AND a.id NOT IN (SELECT id FROM old)))"
	        " SELECT '{' || string_agg(id::text, ',') || '}' FROM (SELECT plan_id AS id FROM old UNION SELECT $3::bigint) x",
	        3, params, &olds, error))
		goto out;
	g_free(plans);
	plans = g_strdup(axis_db_result_get_text(olds, 0, 0));

finish:
	/* (An older plan that was cancelled or stopped had the album still to be
	 * compared, and it may have been its last.) */
	if (!axis_music_fix_plan_settle(conn, plans, error))
		goto out;
	stored = axis_db_conn_commit(conn, error) ? STORE_DONE : STORE_FAILED;

out:
	axis_db_conn_rollback(conn, NULL);
	axis_db_pool_release(self->pool, conn);
	return stored;
}

/* ── The comparison ─────────────────────────────────────────────── */

/* The album's files read, and what a write would change in each worked out:
 * into @outcomes, for an album that is not left out or skipped. */
static gboolean
work_out_all(
	AxisMusic     *self,
	Album         *album,
	GPtrArray     *outcomes,
	GCancellable  *cancellable,
	GError       **error
){
	g_autoptr(AxisVolumeGuard) guard = NULL;
	guint i;

	if (album->skipped)
		return TRUE;
	if (!in_scope(self, album, error))
		return FALSE;
	if (album->reason != NULL)
		return TRUE;
	/* Twice, one file's tags in memory at a time: what the files say of their
	 * release decides what is written into each of them.  (The second time
	 * reads what the system still holds of the first.) */
	if (!look_at_all(self, album, &guard, cancellable, error))
		return FALSE;
	if (album->reason != NULL)
		return TRUE;
	if (album->undoes == 0 && !judge_release(self, album, error))
		return FALSE;
	for (i = 0; i < album->files->len; i++) {
		AxisMusicFixFile *file = g_ptr_array_index(album->files, i);
		AxisMusicFixOutcome *outcome = g_new0(AxisMusicFixOutcome, 1);
		g_autoptr(AxisMusicTagFile) tags = NULL;

		g_ptr_array_add(outcomes, outcome);
		if (file->reason != NULL)
			continue;
		if (!look(self, album, i, 1, &guard, &tags, cancellable, error))
			return FALSE;
		if (file->reason != NULL)
			continue;
		if (album->undoes > 0)
			axis_music_fix_values_work_out(file, tags, outcome);
		else if (!work_out(self, album, file, tags, outcome, error))
			return FALSE;
	}
	return TRUE;
}

/* One try at the album of @tag_album_id: its files read, and what they are
 * stored. */
static Stored
compare_once(
	AxisMusic     *self,
	gint64         tag_album_id,
	GCancellable  *cancellable,
	GError       **error
){
	g_autoptr(GPtrArray) outcomes = g_ptr_array_new_with_free_func(outcome_free);
	g_autoptr(GError) local = NULL;
	g_autoptr(Album) album = load_album(self, tag_album_id, "to_compare", &local);

	if (album == NULL) {
		if (local == NULL)
			return STORE_DONE;
		g_propagate_error(error, g_steal_pointer(&local));
		return STORE_FAILED;
	}
	return work_out_all(self, album, outcomes, cancellable, error) ? store(self, album, outcomes, error) : STORE_FAILED;
}

gboolean
axis_music_fix_compare(
	AxisMusic     *self,
	gint64         tag_album_id,
	GCancellable  *cancellable,
	GError       **error
){
	guint i;

	g_return_val_if_fail(self != NULL, FALSE);

	for (i = 0; i < COMPARE_TRIES; i++) {
		const Stored stored = compare_once(self, tag_album_id, cancellable, error);

		if (stored != STORE_AGAIN)
			return stored == STORE_DONE;
	}
	g_set_error_literal(error, AXIS_MUSIC_ERROR, AXIS_MUSIC_ERROR_FAILED,
		"The album kept changing while its tags were compared. Compare it again later.");
	return FALSE;
}

/* ── The same comparison, for a run ─────────────────────────────── */

guint32
axis_music_fix_field_bits(const gchar *names)
{
	g_auto(GStrv) all = g_strsplit(names != NULL ? names : "", ",", -1);
	guint32 bits = 0;
	guint i;
	guint k;

	for (i = 0; all[i] != NULL; i++) {
		for (k = 0; k < AXIS_MUSIC_TAG_N_FIELDS; k++) {
			if (strcmp(all[i], axis_music_fix_field_name((AxisMusicTagField)k)) == 0)
				bits |= AXIS_MUSIC_TAG_BIT(k);
		}
	}
	return bits;
}

guint32
axis_music_fix_track_facts(void)
{
	return TRACK_FACTS;
}

gboolean
axis_music_fix_album_as_read(
	AxisDbConn   *conn,
	gint64        album_id,
	const gchar  *state,
	gboolean     *same,
	GError      **error
){
	g_autoptr(AxisDbResult) row = NULL;
	g_autofree gchar *id = int_text(album_id);
	const gchar *params[1] = { id };

	*same = FALSE;
	if (!axis_db_conn_exec(conn, state_sql, 1, params, &row, error))
		return FALSE;
	*same = axis_db_result_get_n_rows(row) > 0 && state != NULL && strcmp(axis_db_result_get_text(row, 0, 0), state) == 0;
	return TRUE;
}

/* Whether the row @row of a plan's files says of @file what @outcome does. */
static gboolean
same_file(
	AxisDbResult            *rows,
	guint                    row,
	const AxisMusicFixFile  *file,
	const AxisMusicFixOutcome           *outcome
){
	g_autofree gchar *fields = NULL;
	AxisMusicTagFields stored;

	if (row_int(rows, row, 0) != file->song || row_int(rows, row, 1) != file->track ||
	    row_int(rows, row, 2) != file->library_file || row_int(rows, row, 3) != file->root ||
	    g_strcmp0(axis_db_result_get_text(rows, row, 4), file->rel_path) != 0 ||
	    g_strcmp0(axis_db_result_get_text(rows, row, 6), file->reason) != 0)
		return FALSE;
	/* (One left as it is, for the same reason as then.) */
	if (file->reason != NULL)
		return TRUE;
	if (g_strcmp0(axis_db_result_get_text(rows, row, 5), outcome->verdict) != 0 ||
	    row_int(rows, row, 7) != (gint64)file->st.st_ino || row_int(rows, row, 8) != (gint64)file->st.st_size ||
	    row_int(rows, row, 9) != (gint64)file->st.st_nlink || row_int(rows, row, 10) != (gint64)(file->st.st_mode & 07777) ||
	    row_int(rows, row, 11) != (gint64)file->st.st_uid || row_int(rows, row, 12) != (gint64)file->st.st_gid ||
	    g_strcmp0(axis_db_result_get_text(rows, row, 13), file->region_sum) != 0 ||
	    axis_music_fix_field_bits(axis_db_result_get_text(rows, row, 15)) != outcome->kept ||
	    g_strcmp0(axis_db_result_get_text(rows, row, 16), outcome->track_by) != 0 ||
	    row_bool(rows, row, 17) != outcome->track_writes || axis_db_result_get_text(rows, row, 17) == NULL)
		return FALSE;
	memset(&stored, 0, sizeof(stored));
	/* (By way of the fields: the database orders an object's names.) */
	if (axis_music_fix_fields_from_json(axis_db_result_get_text(rows, row, 14), &stored))
		fields = axis_music_fix_fields_to_json(&stored);
	axis_music_tag_fields_clear(&stored);
	return fields != NULL && g_strcmp0(fields, outcome->fields) == 0;
}

gboolean
axis_music_fix_compare_again(
	AxisMusic     *self,
	gint64         tag_album,
	GCancellable  *cancellable,
	gboolean      *same,
	gchar        **state,
	GError       **error
){
	g_autoptr(GPtrArray) outcomes = g_ptr_array_new_with_free_func(outcome_free);
	g_autoptr(AxisDbResult) row = NULL;
	g_autoptr(AxisDbResult) files = NULL;
	g_autoptr(GError) local = NULL;
	g_autoptr(Album) album = NULL;
	g_autofree gchar *id = int_text(tag_album);
	const gchar *params[1] = { id };
	guint i;
	guint k;

	g_return_val_if_fail(self != NULL && same != NULL && state != NULL, FALSE);

	*same = FALSE;
	*state = NULL;
	album = load_album(self, tag_album, "planned", &local);
	if (album == NULL) {
		if (local == NULL)
			return TRUE;
		g_propagate_error(error, g_steal_pointer(&local));
		return FALSE;
	}
	album->again = TRUE;
	if (!work_out_all(self, album, outcomes, cancellable, error))
		return FALSE;
	if (album->skipped || album->reason != NULL)
		return TRUE;
	if (!axis_db_pool_exec(self->pool, "SELECT coalesce(release_id, 0), certain_by, array_to_string(keep, ',')"
	        " FROM music_tag_album WHERE id = $1::bigint", 1, params, &row, error) ||
	    !axis_db_pool_exec(self->pool, "SELECT music_file_id, coalesce(track_id, 0), library_file_id, root_id, rel_path,"
	        " verdict, reason, inode, size, nlink, mode, uid, gid, region_sum, fields::text, array_to_string(kept, ','),"
	        " track_by, track_writes FROM music_tag_file WHERE tag_album_id = $1::bigint", 1, params, &files, error))
		return FALSE;
	if (axis_db_result_get_n_rows(row) == 0 || row_int(row, 0, 0) != album->release ||
	    g_strcmp0(axis_db_result_get_text(row, 0, 1), album->certain) != 0 ||
	    groups_of(axis_db_result_get_text(row, 0, 2)) != album->keep_groups ||
	    axis_db_result_get_n_rows(files) != album->files->len)
		return TRUE;
	for (i = 0; i < album->files->len; i++) {
		const AxisMusicFixFile *file = g_ptr_array_index(album->files, i);

		for (k = 0; k < axis_db_result_get_n_rows(files) && row_int(files, k, 0) != file->song; k++)
			;
		if (k == axis_db_result_get_n_rows(files) || !same_file(files, k, file, g_ptr_array_index(outcomes, i)))
			return TRUE;
	}
	*state = g_strdup(album->state);
	*same = TRUE;
	return TRUE;
}
