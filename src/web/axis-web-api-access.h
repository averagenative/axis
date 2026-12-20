/*
 * axis-web-api-access.h - the page "API access": the API's tokens and its
 * listener
 * SPDX-License-Identifier: AGPL-3.0-or-later
 *
 * (add-automation-api, slice A1, task 1.10; design.md section 1, "The
 * page".)  Under System, Access and network, for administrators only.  An
 * administrator makes a token with a name, a scope and an expiry; it is
 * shown once, on the page that answers its making, with a curl line that
 * calls get_token, and stored only as a hash (api/axis-api-tokens.h).  The
 * page lists every token with its maker, scope, times, last use, its acting
 * calls of the last 24 hours and its last 50, and why a revoked one was
 * revoked.  A maker, or any administrator, revokes a token; "Revoke all of
 * mine" revokes every token of the person logged in.
 */

#ifndef AXIS_WEB_API_ACCESS_H
#define AXIS_WEB_API_ACCESS_H

#include <glib.h>

#include "api/axis-api-tokens.h"
#include "db/axis-db-pool.h"
#include "web/axis-web.h"

G_BEGIN_DECLS

#define AXIS_WEB_API_ACCESS_PATH "/admin/api"

typedef struct _AxisWebApiAccess AxisWebApiAccess;

/**
 * axis_web_api_access_register:
 * @pool: the database; must outlive the page
 * @tokens: the API's tokens; must outlive the page
 * @host: the API listener's host
 * @port: its port; 0 when the API is off
 */
AxisWebApiAccess *
axis_web_api_access_register(
	AxisWeb        *web,
	AxisDbPool     *pool,
	AxisApiTokens  *tokens,
	const gchar    *host,
	guint16         port
);

/* Answers the work in flight; main loop. */
void
axis_web_api_access_stop(AxisWebApiAccess *self);

void
axis_web_api_access_free(AxisWebApiAccess *self);

G_DEFINE_AUTOPTR_CLEANUP_FUNC(AxisWebApiAccess, axis_web_api_access_free)

G_END_DECLS

#endif /* AXIS_WEB_API_ACCESS_H */
