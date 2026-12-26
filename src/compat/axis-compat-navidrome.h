/*
 * axis-compat-navidrome.h - the parsers for Navidrome's Subsonic answers
 * SPDX-License-Identifier: AGPL-3.0-or-later
 *
 * Navidrome speaks the Subsonic API (version 1.16.1) with the OpenSubsonic
 * extensions.  Every answer is a JSON object whose one member,
 * "subsonic-response", holds a "status" ("ok" or "failed"), an optional
 * "error" (a code and a message), and the answer's own members.  The server
 * is untrusted: every field is optional, every text is cleaned and cut, every
 * list is cut, and a word the daemon does not know is unknown.
 *
 * Nothing that the server says is put in a message: an error is told by its
 * code (axis_compat_navidrome_error_text()), so that a server that echoes the
 * credential back shows it nowhere.
 *
 * GLib only, no I/O.
 */

#ifndef AXIS_COMPAT_NAVIDROME_H
#define AXIS_COMPAT_NAVIDROME_H

#include <glib.h>

G_BEGIN_DECLS

/* The longest library list and text kept. */
#define AXIS_COMPAT_NAVIDROME_MAX_FOLDERS 64
#define AXIS_COMPAT_NAVIDROME_MAX_EXTENSIONS 64
#define AXIS_COMPAT_NAVIDROME_TEXT_CHARS 128

/**
 * AxisCompatNavidromeReply:
 * @ok: the answer's status is "ok"
 * @error_code: the code of its error, or 0 for none or an unreadable one
 * @server_type: (nullable): "navidrome" (the name the server gives itself)
 * @server_version: (nullable): the server's own version
 * @api_version: (nullable): the API's version it speaks
 * @open_subsonic: it says that it speaks OpenSubsonic
 */
typedef struct
{
	gboolean  ok;
	gint      error_code;
	gchar    *server_type;
	gchar    *server_version;
	gchar    *api_version;
	gboolean  open_subsonic;
} AxisCompatNavidromeReply;

void
axis_compat_navidrome_reply_clear(AxisCompatNavidromeReply *reply);

/* Any answer of the API (the ping's, the folders', the scan's).  %FALSE,
 * with a short @problem, when it is not an answer of the API at all. */
gboolean
axis_compat_navidrome_parse_reply(
	const gchar              *data,
	gsize                     length,
	AxisCompatNavidromeReply *reply,
	gchar                   **problem
);

typedef struct
{
	gchar *id;	/* valid in a target: letters, digits, "-" and "_" */
	gchar *name;
} AxisCompatNavidromeFolder;

void
axis_compat_navidrome_folder_free(AxisCompatNavidromeFolder *folder);

G_DEFINE_AUTOPTR_CLEANUP_FUNC(AxisCompatNavidromeFolder, axis_compat_navidrome_folder_free)

/* getMusicFolders: (element-type AxisCompatNavidromeFolder), or %NULL.  A
 * folder whose id cannot be used in a target is left out.  An answer with no
 * list (or a list that is not an array, or one of which no folder can be
 * used) is %NULL too, with the problem "Navidrome answered without its
 * libraries": a caller never takes it for a server that has none. */
GPtrArray *
axis_compat_navidrome_parse_folders(
	const gchar  *data,
	gsize         length,
	gchar       **problem
);

/* getScanStatus: whether Navidrome is scanning now.  %FALSE, with a problem,
 * for an answer that does not say. */
gboolean
axis_compat_navidrome_parse_scan_status(
	const gchar  *data,
	gsize         length,
	gboolean     *scanning,
	gchar       **problem
);

/* getUser: whether the user is an administrator ("adminRole").  %FALSE, with
 * a problem, for an answer that does not say. */
gboolean
axis_compat_navidrome_parse_user(
	const gchar  *data,
	gsize         length,
	gboolean     *admin,
	gchar       **problem
);

/* tokenInfo (OpenSubsonic's API keys): the name of the user the key belongs
 * to, cleaned and cut.  %FALSE, with a problem, for an answer without one. */
gboolean
axis_compat_navidrome_parse_token_info(
	const gchar  *data,
	gsize         length,
	gchar       **username,
	gchar       **problem
);

/* The first version of Navidrome whose startScan takes "target": an older one
 * ignores it and scans every library (measured: 0.58.0 does, 0.66.0 does
 * not; its source reads "target" from 0.59.0). */
#define AXIS_COMPAT_NAVIDROME_MIN_MAJOR 0
#define AXIS_COMPAT_NAVIDROME_MIN_MINOR 59
#define AXIS_COMPAT_NAVIDROME_MIN_VERSION "0.59.0"

/**
 * axis_compat_navidrome_version_parse:
 * @version: (nullable): a "serverVersion", such as "0.66.0 (759695ae)"
 * @numbers: (out): its major, minor and patch numbers (patch 0 when absent)
 *
 * Returns: %TRUE when @version begins with "MAJOR.MINOR"
 */
gboolean
axis_compat_navidrome_version_parse(
	const gchar *version,
	guint        numbers[3]
);

/* Whether a server that names itself @type at @version takes a scan of one
 * folder: "navidrome", at %AXIS_COMPAT_NAVIDROME_MIN_VERSION or later. */
gboolean
axis_compat_navidrome_version_ok(
	const gchar *type,
	const gchar *version
);

/* Whether @id may be used in "<library id>:<folder>". */
gboolean
axis_compat_navidrome_id_valid(const gchar *id);

/**
 * AxisCompatNavidromeExtensions:
 * @api_key: it offers OpenSubsonic's API key extension ("apiKeyAuthentication")
 * @form_post: it offers "formPost"
 */
typedef struct
{
	gboolean api_key;
	gboolean form_post;
} AxisCompatNavidromeExtensions;

/* getOpenSubsonicExtensions */
gboolean
axis_compat_navidrome_parse_extensions(
	const gchar                   *data,
	gsize                          length,
	AxisCompatNavidromeExtensions *extensions,
	gchar                        **problem
);

/**
 * axis_compat_navidrome_error_text:
 * @code: a Subsonic error code
 *
 * What to tell a person, in one sentence ending in a full stop: the
 * credential was refused (40 to 44), the user may not do it (50), or only the
 * code.  Written here from fixed text.
 *
 * Returns: (transfer full)
 */
gchar *
axis_compat_navidrome_error_text(gint code);

/* Whether the code says that the credential was refused. */
gboolean
axis_compat_navidrome_error_is_credential(gint code);

G_END_DECLS

#endif /* AXIS_COMPAT_NAVIDROME_H */
