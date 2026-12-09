/*
 * fuzz-matrix-parse.c - libFuzzer target for the Notices page's reading of
 * what a Matrix homeserver answers, and of what a person types for one
 * (web/axis-matrix-parse.h)
 * SPDX-License-Identifier: AGPL-3.0-or-later
 *
 * The first byte chooses what is read ('0' the answer to GET /login, POST
 * /login and GET /account/whoami; '1' the answer to GET /sync; '2' the
 * answer to GET /joined_rooms, POST /createRoom and POST /join, with the
 * first line as the room to look for; '3' the answer to POST
 * /user_directory/search; '4' text typed for the homeserver, a room, a
 * person and a token, and text to show); the rest is the input.  Whatever
 * it is, the reader returns without crashing or allocating without bound,
 * and what it returns is of the forms the page relies on:
 *
 *  - a token is 1 to AXIS_MATRIX_MAX_TOKEN printable ASCII characters
 *    without a space; a Matrix id is one in form;
 *  - at most AXIS_MATRIX_MAX_ROOMS rooms and AXIS_MATRIX_MAX_INVITES
 *    invitations, each once, each with an id that the Webhook notifier
 *    takes, a name of one line of at most AXIS_MATRIX_NAME_CHARS characters,
 *    and the right list; some are left out only when the list is full;
 *  - a room id from an answer is one the notifier takes;
 *  - at most AXIS_MATRIX_MAX_PEOPLE people, each once, each with an id in
 *    form and a clean name;
 *  - an address that is taken begins with https:// or http://, has no space,
 *    ?, #, % or "@", no "/" at its end, and is taken again unchanged; one
 *    that is refused says why;
 *  - text to show is one line of valid UTF-8 within its length, and cleaning
 *    it again changes nothing.
 */

#include <glib.h>
#include <stddef.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#include "web/axis-matrix-parse.h"

int
LLVMFuzzerTestOneInput(const uint8_t *data, size_t size);

/* One line within @max characters, without a control, format or separator
 * character, and without spaces around it. */
static void
check_shown(
	const gchar *text,
	guint        max
){
	g_autofree gchar *again = NULL;
	const gchar *p;

	if (text == NULL || !g_utf8_validate(text, -1, NULL) || g_utf8_strlen(text, -1) > max)
		abort();
	for (p = text; *p != '\0'; p = g_utf8_next_char(p)) {
		gunichar c = g_utf8_get_char(p);
		GUnicodeType type = g_unichar_type(c);

		if (type == G_UNICODE_CONTROL || type == G_UNICODE_FORMAT || type == G_UNICODE_LINE_SEPARATOR ||
		    type == G_UNICODE_PARAGRAPH_SEPARATOR || (g_unichar_isspace(c) && c != ' '))
			abort();
	}
	if (*text == ' ' || (*text != '\0' && text[strlen(text) - 1] == ' '))
		abort();
	again = axis_matrix_clean(text, max);
	if (strcmp(again, text) != 0)
		abort();
}

static void
check_user(const gchar *id)
{
	if (id != NULL && axis_matrix_user_problem(id) != NULL)
		abort();
}

static void
check_rooms(
	GPtrArray  *rooms,
	gboolean    invited,
	guint       most,
	GHashTable *seen
){
	guint i;

	if (rooms == NULL || rooms->len > most)
		abort();
	for (i = 0; i < rooms->len; i++) {
		const AxisMatrixRoom *room = g_ptr_array_index(rooms, i);

		if (room->id == NULL || axis_matrix_room_problem(room->id) != NULL || room->invited != invited)
			abort();
		if (g_hash_table_contains(seen, room->id))
			abort();
		g_hash_table_add(seen, room->id);
		check_shown(room->name, AXIS_MATRIX_NAME_CHARS);
		if (*room->name == '\0')
			abort();
	}
}

static void
read_login(
	const gchar *text,
	gsize        length
){
	gchar *token = NULL;
	g_autofree gchar *user = NULL;
	g_autofree gchar *who = NULL;

	(void)axis_matrix_parse_flows(text, length);
	if (axis_matrix_parse_login(text, length, &token, &user)) {
		if (token == NULL || !axis_matrix_token_ok(token))
			abort();
		check_user(user);
		g_free(token);
	} else if (token != NULL || user != NULL) {
		abort();
	}
	who = axis_matrix_parse_whoami(text, length);
	check_user(who);
}

static void
read_sync(
	const gchar *text,
	gsize        length
){
	g_autoptr(AxisMatrixRooms) rooms = axis_matrix_parse_sync(text, length);
	g_autoptr(GHashTable) seen = g_hash_table_new(g_str_hash, g_str_equal);

	if (rooms == NULL)
		return;
	check_rooms(rooms->joined, FALSE, AXIS_MATRIX_MAX_ROOMS, seen);
	check_rooms(rooms->invited, TRUE, AXIS_MATRIX_MAX_INVITES, seen);
	if (rooms->more_joined > 0 && rooms->joined->len < AXIS_MATRIX_MAX_ROOMS)
		abort();
	if (rooms->more_invited > 0 && rooms->invited->len < AXIS_MATRIX_MAX_INVITES)
		abort();
}

static void
read_room_answers(
	const gchar *text,
	gsize        length
){
	const gchar *end = memchr(text, '\n', length);
	g_autofree gchar *room = g_strndup(text, end != NULL ? (gsize)(end - text) : length);
	const gchar *rest = end != NULL ? end + 1 : text + length;
	gsize left = length - (gsize)(rest - text);
	g_autofree gchar *id = NULL;
	gboolean readable = TRUE;
	gboolean listed;

	listed = axis_matrix_parse_joined(rest, left, room, &readable);
	if (listed && (!readable || axis_matrix_room_problem(room) != NULL))
		abort();
	id = axis_matrix_parse_room_id(rest, left);
	if (id != NULL && axis_matrix_room_problem(id) != NULL)
		abort();
}

static void
read_people(
	const gchar *text,
	gsize        length
){
	g_autoptr(GPtrArray) people = axis_matrix_parse_people(text, length);
	g_autoptr(GHashTable) seen = g_hash_table_new(g_str_hash, g_str_equal);
	guint i;

	if (people == NULL)
		return;
	if (people->len > AXIS_MATRIX_MAX_PEOPLE)
		abort();
	for (i = 0; i < people->len; i++) {
		const AxisMatrixPerson *person = g_ptr_array_index(people, i);

		if (person->id == NULL || axis_matrix_user_problem(person->id) != NULL)
			abort();
		if (g_hash_table_contains(seen, person->id))
			abort();
		g_hash_table_add(seen, person->id);
		check_shown(person->name, AXIS_MATRIX_NAME_CHARS);
	}
}

static void
read_typed(const gchar *text)
{
	const gchar *problem = NULL;
	g_autofree gchar *address = axis_matrix_homeserver(text, &problem);
	g_autofree gchar *shown = axis_matrix_clean(text, 40);
	const gchar *p;

	if ((address == NULL) == (problem == NULL))
		abort();
	if (address != NULL) {
		const gchar *again_problem = NULL;
		g_autofree gchar *again = axis_matrix_homeserver(address, &again_problem);

		if (!g_str_has_prefix(address, "https://") && !g_str_has_prefix(address, "http://"))
			abort();
		for (p = address; *p != '\0'; p++) {
			if (!g_ascii_isgraph(*p) || strchr("?#%@", *p) != NULL)
				abort();
		}
		if (address[strlen(address) - 1] == '/')
			abort();
		if (again == NULL || strcmp(again, address) != 0)
			abort();
	}
	check_shown(shown, 40);
	if (axis_matrix_token_ok(text)) {
		gsize length = strlen(text);

		if (length == 0 || length > AXIS_MATRIX_MAX_TOKEN)
			abort();
		for (p = text; *p != '\0'; p++) {
			if (!g_ascii_isgraph(*p))
				abort();
		}
	}
	if (axis_matrix_room_problem(text) == NULL && (text[0] != '!' || strchr(text, '/') != NULL))
		abort();
	if (axis_matrix_user_problem(text) == NULL && (text[0] != '@' || strchr(text, ':') == NULL))
		abort();
}

int
LLVMFuzzerTestOneInput(const uint8_t *data, size_t size)
{
	g_autofree gchar *text = NULL;
	gsize length;

	if (size < 1)
		return 0;
	length = size - 1;
	/* As a homeserver's answer comes: bytes with a NUL after them, which
	 * may hold NULs of their own. */
	text = g_malloc(length + 1);
	memcpy(text, data + 1, length);
	text[length] = '\0';
	switch (data[0]) {
	case '0':
		read_login(text, length);
		break;
	case '1':
		read_sync(text, length);
		break;
	case '2':
		read_room_answers(text, length);
		break;
	case '3':
		read_people(text, length);
		break;
	case '4':
		read_typed(text);
		break;
	default:
		break;
	}
	return 0;
}
