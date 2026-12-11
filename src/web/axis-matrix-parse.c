/*
 * axis-matrix-parse.c - what a Matrix homeserver answers, read as untrusted
 * data, and the checks of what a person types for one
 * SPDX-License-Identifier: AGPL-3.0-or-later
 */

#include "web/axis-matrix-parse.h"

#include <string.h>

#include "probe/axis-probe-json.h"

/* ── Checks ─────────────────────────────────────────────────────── */

const gchar *
axis_matrix_room_problem(const gchar *room)
{
	const gchar *p;

	if (room[0] != '!')
		return room[0] == '#' ? "The room must be a room id, which begins with !, such as !abc123:example.com. A room "
			"alias, which begins with #, is not taken." : "The room must be a room id, which begins with !, such as "
			"!abc123:example.com.";
	if (strlen(room) < 2 || strlen(room) > 255)
		return "The room id must have 2 to 255 characters.";
	for (p = room; *p != '\0'; p++) {
		if ((guchar)*p <= ' ' || *p == 0x7f || *p == '/')
			return "The room id must not have a space, a control character or a / in it.";
	}
	if (!g_utf8_validate(room, -1, NULL))
		return "The room id must be text.";
	return NULL;
}

const gchar *
axis_matrix_user_problem(const gchar *id)
{
	static const gchar *const form = "The person to invite must be a Matrix id, such as @ann:example.com.";
	const gchar *colon;
	const gchar *p;

	if (id == NULL || id[0] != '@' || strlen(id) > AXIS_MATRIX_MAX_ID_BYTES || !g_utf8_validate(id, -1, NULL))
		return form;
	for (p = id; *p != '\0'; p++) {
		if ((guchar)*p <= ' ' || *p == 0x7f)
			return form;
	}
	colon = strchr(id, ':');
	if (colon == NULL || colon == id + 1 || colon[1] == '\0')
		return form;
	return NULL;
}

gboolean
axis_matrix_token_ok(const gchar *token)
{
	const gchar *p;

	if (token == NULL || *token == '\0' || strlen(token) > AXIS_MATRIX_MAX_TOKEN)
		return FALSE;
	for (p = token; *p != '\0'; p++) {
		if ((guchar)*p <= ' ' || (guchar)*p >= 0x7f)
			return FALSE;
	}
	return TRUE;
}

gchar *
axis_matrix_homeserver(
	const gchar  *text,
	const gchar **problem
){
	static const gchar *const begin = "The homeserver's address must begin with https:// or http://, such as "
		"https://matrix.example.com.";
	static const gchar *const host_form = "The homeserver's address must name a host, such as "
		"https://matrix.example.com.";
	g_autofree gchar *address = g_strstrip(g_strdup(text != NULL ? text : ""));
	g_autoptr(GUri) uri = NULL;
	const gchar *host;
	const gchar *p;
	gsize length;

	*problem = NULL;
	if (*address == '\0') {
		*problem = "Enter the homeserver's address, such as https://matrix.example.com.";
		return NULL;
	}
	if (!g_str_has_prefix(address, "https://") && !g_str_has_prefix(address, "http://")) {
		*problem = begin;
		return NULL;
	}
	for (p = address; *p != '\0'; p++) {
		if (!g_ascii_isgraph(*p)) {
			*problem = "The homeserver's address must not have a space, a control character or a letter outside "
				"ASCII in it.";
			return NULL;
		}
	}
	if (strpbrk(address, "?#") != NULL) {
		*problem = "The homeserver's address must not have a ? or a #.";
		return NULL;
	}
	uri = g_uri_parse(address, G_URI_FLAGS_ENCODED, NULL);
	if (uri == NULL) {
		*problem = begin;
		return NULL;
	}
	if (g_uri_get_userinfo(uri) != NULL) {
		*problem = "The homeserver's address must not hold a user name or a password.";
		return NULL;
	}
	host = g_uri_get_host(uri);
	if (host == NULL || *host == '\0' || strchr(address, '%') != NULL ||
	    (strchr(host, ':') != NULL && !g_hostname_is_ip_address(host))) {
		*problem = host_form;
		return NULL;
	}
	for (p = host; *p != '\0'; p++) {
		if (!g_ascii_isalnum(*p) && strchr(".-_:", *p) == NULL) {
			*problem = host_form;
			return NULL;
		}
	}
	if (g_uri_get_port(uri) == 0) {
		*problem = "The homeserver's address must have a port from 1 to 65535, or none.";
		return NULL;
	}
	/* The path as it was typed, which is what is kept: the parsed one has
	 * its "." and ".." steps taken out, and whatever they stepped over with
	 * them.  The host has no / in it, so the path begins at the first / after
	 * the scheme's own two. */
	p = strstr(address, "://");
	p = p != NULL ? strchr(p + 3, '/') : NULL;
	for (; p != NULL && *p != '\0'; p++) {
		if (!g_ascii_isalnum(*p) && strchr("-._~/", *p) == NULL) {
			*problem = "The homeserver's address may have only letters, digits, -, ., _, ~ and / after its host.";
			return NULL;
		}
	}
	length = strlen(address);
	while (length > 0 && address[length - 1] == '/')
		length--;
	return g_strndup(address, length);
}

gchar *
axis_matrix_clean(
	const gchar *text,
	guint        max_chars
){
	g_autofree gchar *valid = g_utf8_make_valid(text != NULL ? text : "", -1);
	g_autoptr(GString) line = g_string_new(NULL);
	gboolean space = FALSE;
	const gchar *p;

	for (p = valid; *p != '\0'; p = g_utf8_next_char(p)) {
		gunichar c = g_utf8_get_char(p);
		GUnicodeType type = g_unichar_type(c);

		if (type == G_UNICODE_CONTROL || type == G_UNICODE_FORMAT || type == G_UNICODE_LINE_SEPARATOR ||
		    type == G_UNICODE_PARAGRAPH_SEPARATOR || type == G_UNICODE_SURROGATE || g_unichar_isspace(c)) {
			space = line->len > 0;
			continue;
		}
		if (space)
			g_string_append_c(line, ' ');
		space = FALSE;
		g_string_append_unichar(line, c);
	}
	if (g_utf8_strlen(line->str, -1) > (glong)max_chars) {
		g_autofree gchar *cut = g_utf8_substring(line->str, 0, max_chars);

		g_string_assign(line, cut);
		g_strchomp(line->str);
		g_string_set_size(line, strlen(line->str));
	}
	return g_string_free(g_steal_pointer(&line), FALSE);
}

/* ── Answers ────────────────────────────────────────────────────── */

/* The root of @data when it is a JSON object, or %NULL. */
static const AxisJsonNode *
object_of(
	const gchar  *data,
	gsize         length,
	AxisJsonDoc **doc
){
	const AxisJsonNode *root;

	*doc = data != NULL ? axis_json_parse(data, length, NULL) : NULL;
	if (*doc == NULL)
		return NULL;
	root = axis_json_doc_get_root(*doc);
	return axis_json_type(root) == AXIS_JSON_OBJECT ? root : NULL;
}

/* A string member, or %NULL. */
static const gchar *
text_of(
	const AxisJsonNode *object,
	const gchar        *name
){
	return axis_json_string(axis_json_member(object, name));
}

AxisMatrixFlows
axis_matrix_parse_flows(
	const gchar *data,
	gsize        length
){
	g_autoptr(AxisJsonDoc) doc = NULL;
	const AxisJsonNode *root = object_of(data, length, &doc);
	const AxisJsonNode *flows = axis_json_member(root, "flows");
	guint i;

	if (axis_json_type(flows) != AXIS_JSON_ARRAY)
		return AXIS_MATRIX_FLOWS_UNREADABLE;
	for (i = 0; i < axis_json_length(flows); i++) {
		if (g_strcmp0(text_of(axis_json_element(flows, i), "type"), "m.login.password") == 0)
			return AXIS_MATRIX_FLOWS_PASSWORD;
	}
	return AXIS_MATRIX_FLOWS_OTHER;
}

/* @id when it is a Matrix id in form, as a copy; else %NULL. */
static gchar *
user_of(const gchar *id)
{
	return id != NULL && axis_matrix_user_problem(id) == NULL ? g_strdup(id) : NULL;
}

gboolean
axis_matrix_parse_login(
	const gchar  *data,
	gsize         length,
	gchar       **token,
	gchar       **user
){
	g_autoptr(AxisJsonDoc) doc = NULL;
	const AxisJsonNode *root = object_of(data, length, &doc);
	const gchar *got = text_of(root, "access_token");

	if (!axis_matrix_token_ok(got))
		return FALSE;
	*token = g_strdup(got);
	*user = user_of(text_of(root, "user_id"));
	return TRUE;
}

gchar *
axis_matrix_parse_whoami(
	const gchar *data,
	gsize        length
){
	g_autoptr(AxisJsonDoc) doc = NULL;
	const AxisJsonNode *root = object_of(data, length, &doc);

	return user_of(text_of(root, "user_id"));
}

static void
room_free(AxisMatrixRoom *room)
{
	g_free(room->id);
	g_free(room->name);
	g_free(room);
}

void
axis_matrix_rooms_free(AxisMatrixRooms *rooms)
{
	if (rooms == NULL)
		return;
	g_ptr_array_unref(rooms->joined);
	g_ptr_array_unref(rooms->invited);
	g_free(rooms);
}

/* What the events of @list say of a room: its name and its alias, the later
 * event winning, and whether it is encrypted (which never ends). */
static void
read_events(
	const AxisJsonNode  *list,
	gchar              **name,
	gchar              **alias,
	gboolean            *encrypted
){
	const AxisJsonNode *events = axis_json_member(list, "events");
	guint i;

	for (i = 0; i < axis_json_length(events) && axis_json_type(events) == AXIS_JSON_ARRAY; i++) {
		const AxisJsonNode *event = axis_json_element(events, i);
		const AxisJsonNode *content = axis_json_member(event, "content");
		const gchar *type = text_of(event, "type");

		/* A state event of the room itself has the empty state key. */
		if (type == NULL || g_strcmp0(text_of(event, "state_key"), "") != 0 ||
		    axis_json_type(content) != AXIS_JSON_OBJECT)
			continue;
		if (strcmp(type, "m.room.encryption") == 0) {
			*encrypted = TRUE;
		} else if (strcmp(type, "m.room.name") == 0) {
			g_free(*name);
			*name = axis_matrix_clean(text_of(content, "name"), AXIS_MATRIX_NAME_CHARS);
		} else if (strcmp(type, "m.room.canonical_alias") == 0) {
			g_free(*alias);
			*alias = axis_matrix_clean(text_of(content, "alias"), AXIS_MATRIX_NAME_CHARS);
		}
	}
}

static AxisMatrixRoom *
room_new(
	const gchar        *id,
	const AxisJsonNode *value,
	gboolean            invited
){
	AxisMatrixRoom *room = g_new0(AxisMatrixRoom, 1);
	g_autofree gchar *name = NULL;
	g_autofree gchar *alias = NULL;

	if (invited) {
		read_events(axis_json_member(value, "invite_state"), &name, &alias, &room->encrypted);
	} else {
		read_events(axis_json_member(value, "state"), &name, &alias, &room->encrypted);
		read_events(axis_json_member(value, "timeline"), &name, &alias, &room->encrypted);
	}
	room->id = g_strdup(id);
	room->invited = invited;
	room->named = TRUE;
	if (name != NULL && *name != '\0')
		room->name = g_steal_pointer(&name);
	else if (alias != NULL && *alias != '\0')
		room->name = g_steal_pointer(&alias);
	else {
		room->name = axis_matrix_clean(id, AXIS_MATRIX_NAME_CHARS);
		room->named = FALSE;
	}
	return room;
}

static gint
by_name(
	gconstpointer a,
	gconstpointer b
){
	const AxisMatrixRoom *x = *(AxisMatrixRoom *const *)a;
	const AxisMatrixRoom *y = *(AxisMatrixRoom *const *)b;
	g_autofree gchar *fx = g_utf8_casefold(x->name, -1);
	g_autofree gchar *fy = g_utf8_casefold(y->name, -1);
	gint order;

	/* Those with a name before the ids alone. */
	if (x->named != y->named)
		return x->named ? -1 : 1;
	order = strcmp(fx, fy);
	return order != 0 ? order : strcmp(x->id, y->id);
}

/* The rooms of @object (rooms.join or rooms.invite), sorted, the first
 * @most kept and the rest counted in @more.  A room id in @seen already
 * (twice in the answer, or both joined and invited) is left out. */
static GPtrArray *
rooms_of(
	const AxisJsonNode *object,
	gboolean            invited,
	guint               most,
	guint              *more,
	GHashTable         *seen
){
	GPtrArray *rooms = g_ptr_array_new_with_free_func((GDestroyNotify)room_free);
	guint i;

	*more = 0;
	for (i = 0; i < axis_json_length(object) && axis_json_type(object) == AXIS_JSON_OBJECT; i++) {
		const gchar *id = axis_json_member_name(object, i);
		const AxisJsonNode *value = axis_json_member_value(object, i);

		if (id == NULL || axis_matrix_room_problem(id) != NULL || axis_json_type(value) != AXIS_JSON_OBJECT ||
		    g_hash_table_contains(seen, id))
			continue;
		if (rooms->len >= AXIS_MATRIX_READ_ROOMS) {
			(*more)++;
			continue;
		}
		g_hash_table_add(seen, g_strdup(id));
		g_ptr_array_add(rooms, room_new(id, value, invited));
	}
	g_ptr_array_sort(rooms, by_name);
	if (rooms->len > most) {
		*more += rooms->len - most;
		g_ptr_array_set_size(rooms, most);
	}
	return rooms;
}

AxisMatrixRooms *
axis_matrix_parse_sync(
	const gchar *data,
	gsize        length
){
	g_autoptr(AxisJsonDoc) doc = NULL;
	const AxisJsonNode *root = object_of(data, length, &doc);
	g_autoptr(GHashTable) seen = NULL;
	const AxisJsonNode *rooms;
	AxisMatrixRooms *found;

	if (root == NULL)
		return NULL;
	rooms = axis_json_member(root, "rooms");
	seen = g_hash_table_new_full(g_str_hash, g_str_equal, g_free, NULL);
	found = g_new0(AxisMatrixRooms, 1);
	found->joined = rooms_of(axis_json_member(rooms, "join"), FALSE, AXIS_MATRIX_MAX_ROOMS, &found->more_joined,
		seen);
	found->invited = rooms_of(axis_json_member(rooms, "invite"), TRUE, AXIS_MATRIX_MAX_INVITES,
		&found->more_invited, seen);
	return found;
}

gboolean
axis_matrix_parse_joined(
	const gchar *data,
	gsize        length,
	const gchar *room,
	gboolean    *readable
){
	g_autoptr(AxisJsonDoc) doc = NULL;
	const AxisJsonNode *root = object_of(data, length, &doc);
	const AxisJsonNode *list = axis_json_member(root, "joined_rooms");
	guint i;

	*readable = axis_json_type(list) == AXIS_JSON_ARRAY;
	/* A room whose id is not in form is in no list, whatever the server
	 * writes in its own. */
	if (room == NULL || axis_matrix_room_problem(room) != NULL)
		return FALSE;
	for (i = 0; *readable && i < axis_json_length(list); i++) {
		if (g_strcmp0(axis_json_string(axis_json_element(list, i)), room) == 0)
			return TRUE;
	}
	return FALSE;
}

gchar *
axis_matrix_parse_room_id(
	const gchar *data,
	gsize        length
){
	g_autoptr(AxisJsonDoc) doc = NULL;
	const AxisJsonNode *root = object_of(data, length, &doc);
	const gchar *id = text_of(root, "room_id");

	return id != NULL && axis_matrix_room_problem(id) == NULL ? g_strdup(id) : NULL;
}

void
axis_matrix_person_free(AxisMatrixPerson *person)
{
	if (person == NULL)
		return;
	g_free(person->id);
	g_free(person->name);
	g_free(person);
}

GPtrArray *
axis_matrix_parse_people(
	const gchar *data,
	gsize        length
){
	g_autoptr(AxisJsonDoc) doc = NULL;
	const AxisJsonNode *root = object_of(data, length, &doc);
	const AxisJsonNode *results = axis_json_member(root, "results");
	GPtrArray *people;
	guint i;

	if (axis_json_type(results) != AXIS_JSON_ARRAY)
		return NULL;
	people = g_ptr_array_new_with_free_func((GDestroyNotify)axis_matrix_person_free);
	for (i = 0; i < axis_json_length(results) && people->len < AXIS_MATRIX_MAX_PEOPLE; i++) {
		const AxisJsonNode *result = axis_json_element(results, i);
		g_autofree gchar *id = user_of(text_of(result, "user_id"));
		AxisMatrixPerson *person;
		gboolean seen = FALSE;
		guint k;

		for (k = 0; id != NULL && k < people->len; k++)
			seen = seen || strcmp(((AxisMatrixPerson *)g_ptr_array_index(people, k))->id, id) == 0;
		if (id == NULL || seen)
			continue;
		person = g_new0(AxisMatrixPerson, 1);
		person->id = g_steal_pointer(&id);
		person->name = axis_matrix_clean(text_of(result, "display_name"), AXIS_MATRIX_NAME_CHARS);
		g_ptr_array_add(people, person);
	}
	return people;
}
