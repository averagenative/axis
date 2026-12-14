/*
 * axis-web-logs-page.c - the Log files page, its downloads, and its notice
 * SPDX-License-Identifier: AGPL-3.0-or-later
 *
 * (log-files.)  The files Axis writes its log into (core/axis-log-files.h):
 * where they are, the settings in force, and each file with its size and
 * when it was last written, as the writing thread last saw them (so the page
 * touches no disk).  Each file can be downloaded, by administrators only:
 * the address names a file by its name alone, which must be one of the log
 * files' names, and it is opened in the folder without following a link, so
 * no other file can be reached.  There is no viewer: a log is read with
 * the tools of the reader's choice.  One notice, "Worth a look", while the
 * folder or a file cannot be written.
 */

#ifndef _GNU_SOURCE
#define _GNU_SOURCE
#endif

#include "web/axis-web-settings-private.h"

#include <errno.h>
#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>

#include "core/axis-log-files.h"
#include "core/axis-size.h"
#include "web/axis-access-log.h"
#include "web/axis-web-attention.h"
#include "web/axis-web-table.h"

#define ADD axis_web_settings_add

#define LOGS_PATH "/admin/logs"
#define FILE_PATH LOGS_PATH "/file/"

/* The largest file the page sends: one of log.max_size at most, which can
 * be set larger. */
#define MAX_DOWNLOAD (G_GUINT64_CONSTANT(256) * 1024 * 1024)

static HtmxNode *
paragraph(const gchar *text)
{
	HtmxP *p = htmx_p_new();

	htmx_node_set_text_content(HTMX_NODE(p), text);
	return HTMX_NODE(p);
}

static void
fact(
	HtmxDl      *facts,
	const gchar *term,
	const gchar *value
){
	HtmxDd *dd = htmx_dd_new();

	ADD(facts, htmx_dt_new_with_text(term));
	htmx_node_set_text_content(HTMX_NODE(dd), value);
	ADD(facts, dd);
}

static HtmxNode *
settings_card(const AxisLogFilesState *state)
{
	HtmxNode *card = axis_web_settings_card("Settings in force");
	HtmxDl *facts = htmx_dl_new();
	g_autofree gchar *size = NULL;
	g_autofree gchar *total = NULL;
	g_autofree gchar *keep = NULL;

	if (state->configured_off) {
		ADD(card, paragraph("Axis writes no log files: log.files (AXIS_LOG_FILES) is false. Its log goes to "
			"standard error only."));
		return card;
	}
	if (!state->installed) {
		g_autofree gchar *text = g_strdup_printf("Axis writes no log files since it started: %s. Its log goes to "
			"standard error only. Make the folder writable by Axis's user, or set log.dir (AXIS_LOG_DIR), and "
			"restart Axis.", state->problem != NULL ? state->problem : "the folder could not be used");

		ADD(card, paragraph(text));
		return card;
	}
	size = axis_size_format(state->max_bytes);
	total = axis_size_format(state->max_total);
	keep = g_strdup_printf("%u of each log, %u of audit.log", state->keep, state->keep_audit);
	fact(facts, "Folder (log.dir)", state->dir);
	fact(facts, "A file is rotated at (log.max_size)", size);
	fact(facts, "Rotated files kept (log.keep, log.keep_audit)", keep);
	fact(facts, "The folder's log files at most (log.max_total)", total);
	fact(facts, "Format (log.format)", axis_log_get_format() == AXIS_LOG_FORMAT_JSON ? "JSON lines" : "Text");
	fact(facts, "Static files, icons and probes in access.log (log.access_routine)",
		axis_access_log_logs_routine() ? "Yes" : "Only when they fail");
	ADD(card, facts);
	if (state->problem != NULL) {
		g_autofree gchar *when = axis_web_format_time(state->problem_us, "?");
		g_autofree gchar *text = g_strdup_printf("Since %s, lines are not written: %s. Axis tries again every %d "
			"seconds; its log still goes to standard error.", when, state->problem, AXIS_LOG_FILES_RETRY_S);

		ADD(card, paragraph(text));
	}
	if (state->lost > 0) {
		g_autofree gchar *text = g_strdup_printf("%" G_GUINT64_FORMAT " %s not written to the files since Axis "
			"started.", state->lost, state->lost == 1 ? "line was" : "lines were");

		ADD(card, paragraph(text));
	}
	ADD(card, paragraph("These are set in the configuration file or the environment, and read at start."));
	return card;
}

static HtmxNode *
files_card(void)
{
	static const AxisWebColumn columns[] = {
		{ "File", AXIS_WEB_COL_NAME },
		{ "Size", AXIS_WEB_COL_SIZE },
		{ "Last written", AXIS_WEB_COL_DATE },
		{ NULL, 0 }
	};
	g_autoptr(GPtrArray) files = axis_log_files_list_installed();
	HtmxNode *card = axis_web_settings_card("Files");
	HtmxNode *table;
	HtmxTbody *body;
	guint i;

	if (files == NULL)
		return NULL;
	if (files->len == 0) {
		ADD(card, paragraph("The folder has no log file yet."));
		return card;
	}
	table = axis_web_table_new("log-files", columns);
	body = htmx_tbody_new();
	for (i = 0; i < files->len; i++) {
		const AxisLogFileInfo *info = g_ptr_array_index(files, i);
		g_autofree gchar *href = g_strconcat(FILE_PATH, info->name, NULL);
		g_autofree gchar *size = axis_size_format(info->size);
		g_autofree gchar *when = axis_web_format_time(info->modified_us, "-");
		g_autofree gchar *label = g_strdup_printf("Download %s", info->name);
		HtmxTr *row = htmx_tr_new();
		HtmxTd *name = htmx_td_new();
		HtmxA *link = htmx_a_new_with_href(href);

		htmx_node_set_text_content(HTMX_NODE(link), info->name);
		htmx_element_set_attribute(HTMX_ELEMENT(link), "download", info->name);
		htmx_element_set_attribute(HTMX_ELEMENT(link), "aria-label", label);
		ADD(name, link);
		ADD(row, name);
		ADD(row, htmx_td_new_with_text(size));
		ADD(row, htmx_td_new_with_text(when));
		ADD(body, row);
	}
	ADD(table, body);
	ADD(card, table);
	ADD(card, paragraph("A file downloads as plain text. The newest rotated file is .1. Before you share a log, "
		"read it: it names the accounts that signed in and the addresses they came from."));
	return card;
}

static HtmxResponse *
handle_logs(
	HtmxRequest *request,
	GHashTable  *params,
	gpointer     user_data
){
	g_autoptr(HtmxDiv) content = htmx_div_new();
	g_autoptr(HtmxHeading) title = htmx_h1_new();
	AxisLogFilesState state;
	HtmxNode *files;

	axis_log_files_get_state(&state);
	htmx_node_set_text_content(HTMX_NODE(title), "Log files");
	htmx_node_add_child(HTMX_NODE(content), HTMX_NODE(title));
	axis_web_auth_add(content, axis_web_page_intro("Beside standard error, Axis writes its log into files of its own "
		"and rotates them itself: axis.log has every line of the log, access.log a line for each request to the "
		"web interface, api.log a line for each request of a worker or the request portal, and audit.log what "
		"accounts did. No line holds a password, a cookie, a key or a query string."));
	axis_web_auth_add(content, settings_card(&state));
	files = files_card();
	if (files != NULL)
		axis_web_auth_add(content, files);
	/* The portal is another program, often in another container: its
	 * files are where it writes them, out of this daemon's reach. */
	axis_web_auth_add(content, paragraph("The request portal (axis-portal) writes its own log files, axis.log and "
		"access.log, in a folder of its own when its log_dir (AXIS_PORTAL_LOG_DIR) is set. Axis cannot read that "
		"folder, so they are not listed here: read them where the portal writes them."));
	axis_log_files_state_clear(&state);
	return axis_web_page_respond(request, "Log files", HTMX_NODE(content));
}

/* ── The download ───────────────────────────────────────────────── */

typedef struct
{
	gchar *dir;
	gchar *name;
} Download;

static void
download_free(gpointer data)
{
	Download *download = data;

	g_free(download->dir);
	g_free(download->name);
	g_free(download);
}

static HtmxResponse *
plain(
	guint        status,
	const gchar *text
){
	HtmxResponse *response = htmx_response_new();

	htmx_response_set_status(response, status);
	htmx_response_set_content(response, text);
	htmx_response_set_content_type(response, "text/plain; charset=utf-8");
	htmx_response_add_header(response, "Cache-Control", "no-store");
	return response;
}

/* Read whole into memory: a mapping would bring the process down if
 * something outside Axis cut the file short while it was sent. */
static GBytes *
read_all(
	gint  fd,
	gsize size
){
	gchar *buf = g_malloc(MAX(size, 1));
	gsize done = 0;

	while (done < size) {
		gssize n = read(fd, buf + done, size - done);

		if (n < 0 && (errno == EINTR || errno == EAGAIN))
			continue;
		if (n < 0) {
			g_free(buf);
			return NULL;
		}
		if (n == 0)
			break;
		done += (gsize)n;
	}
	return g_bytes_new_take(buf, done);
}

/*
 * In a thread of the pool: the folder, then the file in it, each opened
 * without following a link, non-blocking until the file is seen to be a
 * regular file.  The file is sent as it is at this moment.
 */
static HtmxResponse *
download_run(
	GCancellable *cancellable,
	gpointer      user_data
){
	Download *download = user_data;
	g_autoptr(GBytes) bytes = NULL;
	g_autofree gchar *disposition = NULL;
	HtmxResponse *response;
	struct stat st;
	gint dirfd;
	gint fd;
	gint flags;

	dirfd = open(download->dir, O_RDONLY | O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC);
	if (dirfd < 0)
		return plain(404, "This log file is not there.");
	fd = openat(dirfd, download->name, O_RDONLY | O_NOFOLLOW | O_CLOEXEC | O_NOCTTY | O_NONBLOCK);
	close(dirfd);
	if (fd < 0)
		return plain(404, "This log file is not there.");
	if (fstat(fd, &st) != 0 || !S_ISREG(st.st_mode)) {
		close(fd);
		return plain(404, "This log file is not there.");
	}
	if ((guint64)st.st_size > MAX_DOWNLOAD) {
		close(fd);
		return plain(500, "This log file is larger than this page sends (256 MiB). Copy it from the log folder.");
	}
	flags = fcntl(fd, F_GETFL);
	if (flags >= 0)
		(void)fcntl(fd, F_SETFL, flags & ~O_NONBLOCK);
	bytes = read_all(fd, (gsize)st.st_size);
	close(fd);
	if (bytes == NULL)
		return plain(500, "This log file cannot be read.");

	response = htmx_response_new();
	htmx_response_set_bytes(response, bytes);
	htmx_response_set_content_type(response, "text/plain; charset=utf-8");
	/* The name is one of the log files' names: no quote, no control
	 * character. */
	disposition = g_strdup_printf("attachment; filename=\"%s\"", download->name);
	htmx_response_add_header(response, "Content-Disposition", disposition);
	htmx_response_add_header(response, "Cache-Control", "no-store");
	htmx_response_add_header(response, "X-Content-Type-Options", "nosniff");
	return response;
}

static HtmxResponse *
handle_file(
	HtmxRequest *request,
	GHashTable  *params,
	gpointer     user_data
){
	const gchar *name = g_hash_table_lookup(params, "name");
	AxisLogFilesState state;
	Download *download;

	axis_log_files_get_state(&state);
	/* A name of a log file, and nothing else: no "/", no "..", no other
	 * file of the folder. */
	if (!state.installed || state.dir == NULL || !axis_log_files_name_is_log(name, MAX(state.keep, state.keep_audit),
		NULL, NULL)) {
		axis_log_files_state_clear(&state);
		return axis_web_error_respond(request, 404, "Not found", "There is no such log file.");
	}
	download = g_new0(Download, 1);
	download->dir = g_steal_pointer(&state.dir);
	download->name = g_strdup(name);
	axis_log_files_state_clear(&state);
	return htmx_response_new_threaded(download_run, download, download_free);
}

/* ── The notice ─────────────────────────────────────────────────── */

/* "Worth a look" while the folder or a file cannot be written, or could not
 * be at start: the log is still on standard error, so nothing is lost but
 * the files. */
static gboolean
attention_source(
	const AxisAttentionReading  *reading,
	GPtrArray                   *items,
	gpointer                     user_data,
	GError                     **error
){
	AxisLogFilesState state;
	AxisAttentionItem *item;
	g_autofree gchar *text = NULL;

	axis_log_files_get_state(&state);
	if (state.configured_off || state.problem == NULL) {
		axis_log_files_state_clear(&state);
		return TRUE;
	}
	text = state.installed ?
		g_strdup_printf("Axis cannot write its log files: %s. Its log still goes to standard error.", state.problem) :
		g_strdup_printf("Axis writes no log files since it started: %s. Its log still goes to standard error.",
			state.problem);
	item = axis_attention_item_new("logs.unwritable", "", AXIS_ATTENTION_LOOK, 1, 0);
	axis_attention_item_say(item, text, NULL, NULL);
	axis_attention_item_link(item, LOGS_PATH, "Open Log files");
	if (state.problem_us > 0)
		item->since_us = state.problem_us;
	g_ptr_array_add(items, item);
	axis_log_files_state_clear(&state);
	return TRUE;
}

void
axis_web_logs_register_page(
	AxisWebSettings *self,
	AxisWeb         *web
){
	axis_web_route_full(web, HTMX_METHOD_GET, LOGS_PATH, AXIS_WEB_ROUTE_ADMIN, handle_logs, self);
	axis_web_route_full(web, HTMX_METHOD_GET, FILE_PATH ":name", AXIS_WEB_ROUTE_ADMIN, handle_file, self);
	axis_web_add_attention_source(web, "the log files", attention_source, self);
}
