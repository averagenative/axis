/*
 * axis-matrix.h - the calls the Notices page makes to a Matrix homeserver to
 * set up a destination: sign in, list the rooms, join one, create one, find
 * a person
 * SPDX-License-Identifier: AGPL-3.0-or-later
 *
 * Every call goes out through axis_plugin_http_send(), the request the
 * Webhook notifier's messages go out by (the same outbound binding, origin
 * rule, redirects, size cap), with the token after "Bearer " and @timeout_s
 * for each call.  What the homeserver answers is read by
 * web/axis-matrix-parse.h.  A failure is said in Axis's own words, from the
 * status of the answer, with the cleaned reason of axis-http when there was
 * no answer: never with the password, the token, the address's path or the
 * homeserver's own error text.
 *
 * Blocking: call from a worker thread.
 */

#ifndef AXIS_MATRIX_H
#define AXIS_MATRIX_H

#include <glib.h>

#include "web/axis-matrix-parse.h"

G_BEGIN_DECLS

/* The device name a sign-in asks for. */
#define AXIS_MATRIX_DEVICE_NAME "Axis notices"
/* The topic of a room Axis creates. */
#define AXIS_MATRIX_ROOM_TOPIC  "Notices from Axis"

typedef struct
{
	const gchar *homeserver;  /* as axis_matrix_homeserver() gives it */
	const gchar *token;       /* a secret */
	guint        timeout_s;
} AxisMatrixLink;

/**
 * axis_matrix_sign_in:
 * @homeserver: as axis_matrix_homeserver() gives it
 * @user: the user name or the Matrix id, as typed
 * @password: the password: only in the body of POST /login, which is wiped
 * @token: (out) (transfer full): the access token; free it with
 *   axis_secret_free()
 * @account: (out) (transfer full) (nullable): the account's Matrix id
 * @problem: (out) (transfer full): what went wrong, a sentence
 *
 * Asks GET /login whether a password is taken, and then POST /login with
 * the device name %AXIS_MATRIX_DEVICE_NAME.  No password is sent to a
 * homeserver that does not offer the password login.
 */
gboolean
axis_matrix_sign_in(
	const gchar  *homeserver,
	guint         timeout_s,
	const gchar  *user,
	const gchar  *password,
	gchar       **token,
	gchar       **account,
	gchar       **problem
);

/* GET /account/whoami: whether the homeserver takes @link's token, and the
 * account's Matrix id. */
gboolean
axis_matrix_check_token(
	const AxisMatrixLink  *link,
	gchar                **account,
	gchar                **problem
);

/* One filtered GET /sync: the rooms the account is in and is invited to. */
AxisMatrixRooms *
axis_matrix_rooms(
	const AxisMatrixLink  *link,
	gchar                **problem
);

/**
 * axis_matrix_enter:
 * @joined: (out): the account joined the room now (it was invited)
 *
 * Makes sure the account is in @room: GET /joined_rooms, and for a room not
 * in it POST /join/<room>.  Then the room's encryption is read: an encrypted
 * room is a problem, the account staying in it when it joined it now.
 */
gboolean
axis_matrix_enter(
	const AxisMatrixLink  *link,
	const gchar           *room,
	gboolean              *joined,
	gchar                **problem
);

/**
 * axis_matrix_create:
 * @name: the room's name
 * @invite: (nullable): the Matrix id of the one person to invite
 *
 * POST /createRoom: a private room, preset trusted_private_chat (the person
 * invited has the account's power), topic %AXIS_MATRIX_ROOM_TOPIC; then
 * its encryption is read, and a room that the homeserver encrypted on its
 * own is a problem that names it.
 *
 * Returns: (transfer full) (nullable): the new room's id
 */
gchar *
axis_matrix_create(
	const AxisMatrixLink  *link,
	const gchar           *name,
	const gchar           *invite,
	gchar                **problem
);

/* POST /user_directory/search: AxisMatrixPerson, at most
 * %AXIS_MATRIX_MAX_PEOPLE; %NULL with @problem when the homeserver did not
 * search. */
GPtrArray *
axis_matrix_find(
	const AxisMatrixLink  *link,
	const gchar           *term,
	gchar                **problem
);

/* POST /logout: the token no longer works.  Best effort. */
void
axis_matrix_sign_out(const AxisMatrixLink *link);

G_END_DECLS

#endif /* AXIS_MATRIX_H */
