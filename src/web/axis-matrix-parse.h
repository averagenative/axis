/*
 * axis-matrix-parse.h - what a Matrix homeserver answers, read as untrusted
 * data, and the checks of what a person types for one
 * SPDX-License-Identifier: AGPL-3.0-or-later
 *
 * For the Notices page's Matrix sign-in (src/web/axis-web-notify.c, through
 * src/web/axis-matrix.c).  Every answer is read with the bounded reader of
 * probe/axis-probe-json.h and taken only in the form it should have: a room
 * id only when it passes the plugin's own rule for one, a Matrix id only in
 * its form, a token only as printable ASCII, and every name cleaned to one
 * line of at most %AXIS_MATRIX_NAME_CHARS characters.  What is out of form is
 * left out.  Nothing here is ever put in an address, a header or a log line
 * by this file.
 *
 * GLib only, no I/O: the fuzz target tests/fuzz/fuzz-matrix-parse.c reads
 * through it.
 */

#ifndef AXIS_MATRIX_PARSE_H
#define AXIS_MATRIX_PARSE_H

#include <glib.h>

G_BEGIN_DECLS

/* A name, an alias or a display name, as shown. */
#define AXIS_MATRIX_NAME_CHARS   80
/* Rooms the account is in, listed; invitations, listed; of each, read. */
#define AXIS_MATRIX_MAX_ROOMS    100
#define AXIS_MATRIX_MAX_INVITES  20
#define AXIS_MATRIX_READ_ROOMS   1000
/* People a search shows. */
#define AXIS_MATRIX_MAX_PEOPLE   10
/* The longest Matrix id and room id, in bytes, as the specification has
 * them. */
#define AXIS_MATRIX_MAX_ID_BYTES 255
#define AXIS_MATRIX_MAX_TOKEN    1024

/* Why @room (without spaces around it) is not a room id that the Webhook
 * notifier takes, or %NULL: matrix_problem() of plugins/webhook.c, word for
 * word (the page holds the two to the same verdicts: /web-notify/checks-agree).
 * A room id begins with "!"; since room version 12 it may have no ":server"
 * part. */
const gchar *
axis_matrix_room_problem(const gchar *room);

/* Why @id is not a Matrix id of a person ("@ann:example.com"), or %NULL: it
 * begins with "@", has a ":" with something on each side, at most
 * %AXIS_MATRIX_MAX_ID_BYTES bytes, valid UTF-8, and no space, control
 * character or "/". */
const gchar *
axis_matrix_user_problem(const gchar *id);

/* Whether @token can be an access token: 1 to %AXIS_MATRIX_MAX_TOKEN
 * printable ASCII characters without a space. */
gboolean
axis_matrix_token_ok(const gchar *token);

/**
 * axis_matrix_homeserver:
 * @text: the address a person typed, spaces around it allowed
 * @problem: (out): why it is not taken, a sentence; %NULL when it is
 *
 * Returns: (transfer full) (nullable): the address as the plugin keeps it, an
 *   http or https address of a host, with no user name, password, query or
 *   fragment, and no "/" at its end; %NULL when it is not taken
 */
gchar *
axis_matrix_homeserver(
	const gchar  *text,
	const gchar **problem
);

/* @text as one line to show: valid UTF-8, each control, format and separator
 * character a space, spaces around it gone, cut to @max_chars.  "" for
 * %NULL. */
gchar *
axis_matrix_clean(
	const gchar *text,
	guint        max_chars
);

/* ── Answers ───────────────────────────────────────────────────── */

typedef enum
{
	AXIS_MATRIX_FLOWS_UNREADABLE,	/* not the answer of a homeserver */
	AXIS_MATRIX_FLOWS_PASSWORD,	/* m.login.password is offered */
	AXIS_MATRIX_FLOWS_OTHER		/* only other ways, such as single sign-on */
} AxisMatrixFlows;

/* The answer to GET /login. */
AxisMatrixFlows
axis_matrix_parse_flows(
	const gchar *data,
	gsize        length
);

/**
 * axis_matrix_parse_login:
 * @token: (out) (transfer full): the access token, a secret: free it with
 *   axis_secret_free()
 * @user: (out) (transfer full) (nullable): the account's Matrix id, %NULL
 *   when the answer has none in form
 *
 * The answer to POST /login.
 *
 * Returns: %FALSE, setting neither, when it holds no token in form
 */
gboolean
axis_matrix_parse_login(
	const gchar  *data,
	gsize         length,
	gchar       **token,
	gchar       **user
);

/* The Matrix id of the answer to GET /account/whoami, or %NULL. */
gchar *
axis_matrix_parse_whoami(
	const gchar *data,
	gsize        length
);

typedef struct
{
	gchar    *id;
	gchar    *name;      /* what is shown: its name, else its alias, else its id; cleaned */
	gboolean  named;     /* a name or an alias, not the id alone */
	gboolean  encrypted;
	gboolean  invited;   /* an invitation, not a room the account is in */
} AxisMatrixRoom;

typedef struct
{
	GPtrArray *joined;        /* AxisMatrixRoom, by name, at most AXIS_MATRIX_MAX_ROOMS */
	guint      more_joined;   /* in form but not listed */
	GPtrArray *invited;       /* the same, at most AXIS_MATRIX_MAX_INVITES */
	guint      more_invited;
} AxisMatrixRooms;

void
axis_matrix_rooms_free(AxisMatrixRooms *rooms);

G_DEFINE_AUTOPTR_CLEANUP_FUNC(AxisMatrixRooms, axis_matrix_rooms_free)

/* The rooms of the answer to GET /sync: those the account is in (each room's
 * state, then its timeline, the later event winning) and those it is invited
 * to (the invitation's state).  A room whose id is not in form is left out
 * and not counted.  %NULL when the answer cannot be read. */
AxisMatrixRooms *
axis_matrix_parse_sync(
	const gchar *data,
	gsize        length
);

/* Whether the answer to GET /joined_rooms lists @room; %FALSE in @readable
 * when it cannot be read.  A @room whose id is not in form
 * (axis_matrix_room_problem()) is never listed, even when the answer holds
 * the same text. */
gboolean
axis_matrix_parse_joined(
	const gchar *data,
	gsize        length,
	const gchar *room,
	gboolean    *readable
);

/* The room id of the answer to POST /createRoom or POST /join, in form, or
 * %NULL. */
gchar *
axis_matrix_parse_room_id(
	const gchar *data,
	gsize        length
);

typedef struct
{
	gchar *id;
	gchar *name;   /* the display name, cleaned; "" when it has none */
} AxisMatrixPerson;

void
axis_matrix_person_free(AxisMatrixPerson *person);

/* The people of the answer to POST /user_directory/search, at most
 * %AXIS_MATRIX_MAX_PEOPLE, each with an id in form, once.  %NULL when the
 * answer cannot be read. */
GPtrArray *
axis_matrix_parse_people(
	const gchar *data,
	gsize        length
);

G_END_DECLS

#endif /* AXIS_MATRIX_PARSE_H */
