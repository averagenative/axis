/*
 * test-all.c - the plugin the tests of plugins load, in many shapes
 * SPDX-License-Identifier: AGPL-3.0-or-later
 *
 * Compiled once for each shape (Makefile), with ID its id and SHAPE what it
 * does.  What it does at run time is told by its setting "do", so one build
 * serves many tests.
 */

#ifndef _GNU_SOURCE
#define _GNU_SOURCE
#endif

#include <signal.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include "axis-plugin.h"

#define SHAPE_PLAIN       0
#define SHAPE_CTOR_CRASH  1
#define SHAPE_CTOR_HANG   2
#define SHAPE_ABI         3
#define SHAPE_SIZE        4
#define SHAPE_NULLS       5
#define SHAPE_NO_SYMBOL   6
#define SHAPE_TWICE       7
#define SHAPE_BAD_EVENT   8
#define SHAPE_BAD_DEFAULT 9
#define SHAPE_DEPENDS     10
#define SHAPE_CONFLICTS   11
#define SHAPE_WILD        12
#define SHAPE_MARKUP      19
#define MARKUP "<script>alert(1)</script>\"'><img src=x onerror=alert(1)>"
#define SHAPE_HANDLERS    13
#define SHAPE_BAD_HOOK    14
#define SHAPE_UTF8        15
#define SHAPE_MANY        16
#define SHAPE_UNDEFINED   17
#define SHAPE_CYCLE       18
#define SHAPE_CTOR_EXIT   20
#define SHAPE_DTOR_HANG   21
#define SHAPE_LONGER      22

static gboolean
crash_later(gpointer data)
{
	*(volatile gint *)NULL = 1;
	return G_SOURCE_REMOVE;
}

static int * volatile null_pointer;

#if SHAPE == SHAPE_DTOR_HANG
static void __attribute__((destructor)) at_unload(void) { for (;;) pause(); }
#endif
#if SHAPE == SHAPE_CTOR_EXIT
static void __attribute__((constructor)) at_load(void) { _exit(0); }
#endif
#if SHAPE == SHAPE_CTOR_CRASH
static void __attribute__((constructor)) at_load(void) { *null_pointer = 1; }
#elif SHAPE == SHAPE_CTOR_HANG
static void __attribute__((constructor)) at_load(void) { for (;;) pause(); }
#elif SHAPE == SHAPE_HANDLERS
static void __attribute__((constructor)) at_load(void) { signal(SIGSEGV, SIG_DFL); }
#elif SHAPE == SHAPE_UNDEFINED
extern void axis_no_such_function(void);
void axis_calls_it(void);
void axis_calls_it(void) { axis_no_such_function(); }
#endif

static void
misbehave(const AxisPluginHost *host, const gchar *what)
{
	if (strcmp(what, "segv") == 0)
		*null_pointer = 1;
	else if (strcmp(what, "abort") == 0)
		abort();
	else if (strcmp(what, "trap") == 0)
		__builtin_trap();
	else if (strcmp(what, "quark") == 0)
		(void)g_intern_string((const gchar *)0x10);
	else if (strcmp(what, "fork") == 0)
		(void)fork();
	else if (strcmp(what, "mask") == 0) {
		sigset_t all;

		sigfillset(&all);
		sigprocmask(SIG_BLOCK, &all, NULL);
	} else if (strcmp(what, "nulls") == 0) {
		AxisPluginScriptResult result;
		AxisPluginScript script;

		AXIS_PLUGIN_INIT(script);
		AXIS_PLUGIN_INIT(result);
		g_free(host->setting(host, NULL));
		g_free(host->data_get(host, NULL));
		(void)host->data_set(host, NULL, NULL);
		(void)host->field(host, NULL, NULL);
		g_free(host->call_json(host, NULL));
		host->log(host, G_LOG_LEVEL_MESSAGE, NULL);
		(void)host->request(host, NULL, NULL);
		g_free(host->query(host, NULL, 1));
		(void)host->run_script(host, &script, &result);
		host->answer_reason(NULL, NULL);
		host->answer_set(NULL, NULL, NULL);
		host->answer_row(NULL);
		host->answer_delay(NULL, 1);
		host->answer_block(NULL, NULL, NULL, NULL);
	} else if (strcmp(what, "data") == 0) {
		g_free(host->data_get(host, "x"));
	} else if (strcmp(what, "async-source") == 0) {
		/* As a GIO asynchronous call attaches its callback: to the thread's
		 * default context.  Run on Axis's main loop, it would end Axis. */
		GSource *source = g_timeout_source_new(0);

		g_source_set_callback(source, crash_later, NULL, NULL);
		g_source_attach(source, g_main_context_get_thread_default());
		g_source_unref(source);
	} else if (strcmp(what, "db-loop") == 0) {
		for (;;)
			g_free(host->data_get(host, "x"));
	} else if (strcmp(what, "late-write") == 0) {
		/* Past its deadline, then tries to act. */
		sleep(4);
		(void)host->data_set(host, "late", "yes");
	} else if (strcmp(what, "exit") == 0)
		_exit(0);
	else if (strcmp(what, "late-segv") == 0) {
		sleep(8);
		*null_pointer = 1;
	} else if (strcmp(what, "slow-1") == 0)
		sleep(1);
	else if (strcmp(what, "error") == 0)
		g_error("on purpose");
	else if (strcmp(what, "hang") == 0)
		for (;;)
			pause();
	else if (strcmp(what, "handlers") == 0)
		signal(SIGSEGV, SIG_DFL);
	else if (strcmp(what, "bad-host-argument") == 0)
		host->log(host, G_LOG_LEVEL_MESSAGE, (const gchar *)0x10);
	else if (strcmp(what, "double-free") == 0) {
		void * volatile p = malloc(4000);
		void * volatile q = p;

		free(p);
		free(q);
	}
}

static gboolean
activate(const AxisPluginHost *host, gchar **reason)
{
	gchar *what = host->setting(host, "do-activate");
	gboolean ok = strcmp(what, "refuse") != 0;

	if (strcmp(what, "slow") == 0)
		g_usleep(1000000);
	misbehave(host, what);
	if (!ok)
		*reason = "It was told to refuse.";
	/* A text that is no allocation's: copied, never freed. */
	if (strcmp(what, "literal-reason") == 0) {
		static gchar buffer[] = "A reason in the plugin's own memory.";

		*reason = buffer;
		ok = FALSE;
	}
	if (strcmp(what, "bad-reason") == 0) {
		*reason = (gchar *)0x10;
		ok = FALSE;
	}
	g_free(what);
	host->data_set(host, "activated", "yes");
	return ok;
}

static void
deactivate(const AxisPluginHost *host)
{
	gchar *what = host->setting(host, "do-deactivate");

	misbehave(host, what);
	g_free(what);
	host->data_set(host, "activated", NULL);
}

static gboolean
event(const AxisPluginHost *host, const AxisPluginCall *call, gchar **reason)
{
	gchar *what = host->setting(host, "do-event");
	gchar *seen = host->data_get(host, "seen");
	gchar *next = g_strdup_printf("%s%s#%s/%u;", seen != NULL ? seen : "", call->name, call->id, call->attempt);
	gchar *json = host->call_json(host, call);
	gboolean ok = TRUE;

	/* "do-event" for events alone, else "do". */
	if (what[0] == '\0') {
		g_free(what);
		what = host->setting(host, "do");
	}
	host->data_set(host, "seen", strlen(next) < 60000 ? next : "");
	host->data_set(host, "last", json);
	/* (Of an event alone: what it is asked, it answers.) */
	if (strcmp(what, "event-hang") == 0) {
		for (;;)
			pause();
	} else if (strcmp(what, "retry") == 0) {
		*reason = "Not now.";
		ok = FALSE;
	} else if (strcmp(what, "script") == 0) {
		AxisPluginScript script;
		AxisPluginScriptResult result;
		gchar *name = host->setting(host, "script");
		gchar *argument = host->setting(host, "argument");
		const gchar *arguments[2];

		arguments[0] = argument;
		arguments[1] = NULL;
		AXIS_PLUGIN_INIT(script);
		AXIS_PLUGIN_INIT(result);
		script.script = name;
		script.arguments = arguments;
		script.timeout_s = (guint)host->setting_integer(host, "timeout");
		/* An argument that is a folder: one it may write in, too. */
		if (argument[0] == '/')
			script.folders = arguments;
		script.call = call;
		ok = host->run_script(host, &script, &result) && result.exit_status == 0;
		{
			gchar *said = g_strdup_printf("%d|%s|%s|%s", result.exit_status, result.first_line, result.problem != NULL ?
				result.problem : "", result.output);

			host->reason(host, said);
			host->data_set(host, "script", said);
			g_free(said);
		}
		g_free(result.output);
		g_free(result.first_line);
		g_free(result.problem);
		g_free(name);
		g_free(argument);
	} else if (g_str_has_prefix(what, "http")) {
		/* What is handed out is this plugin's: all four combinations. */
		g_autofree gchar *url = host->setting(host, "argument");
		g_autofree gchar *reply = NULL;
		g_autofree gchar *problem = NULL;
		gboolean want_reply = strcmp(what, "http-problem") != 0 && strcmp(what, "http-none") != 0;
		gboolean want_problem = strcmp(what, "http-reply") != 0 && strcmp(what, "http-none") != 0;
		AxisPluginRequest request;
		guint status;

		AXIS_PLUGIN_INIT(request);
		request.method = "GET";
		/* "http-method:PUT": that method, with a body and a header. */
		if (g_str_has_prefix(what, "http-method:")) {
			request.method = what + strlen("http-method:");
			request.content_type = "text/plain";
			request.body = "a body";
			request.auth_header = "X-Test-Key";
			request.auth_value = "the-value";
		}
		request.url = url;
		request.timeout_s = 5;
		status = host->http(host, &request, want_reply ? &reply : NULL, want_problem ? &problem : NULL);
		{
			gchar *said = g_strdup_printf("%u|%s|%s", status, reply != NULL ? reply : "-", problem != NULL ? problem : "-");

			host->reason(host, said);
			g_free(said);
		}
	} else if (g_str_has_prefix(what, "data-set:")) {
		/* "data-set:KEY=VALUE": one write, and whether it was taken. */
		gchar *eq = strchr(what, '=');

		if (eq != NULL) {
			g_autofree gchar *key = g_strndup(what + strlen("data-set:"), (gsize)(eq - what) - strlen("data-set:"));
			gboolean taken = host->data_set(host, key, eq + 1);

			host->reason(host, taken ? "taken" : "refused");
		}
	} else if (strcmp(what, "slow") == 0) {
		g_usleep(300000);
	} else {
		misbehave(host, what);
	}
	g_free(json);
	g_free(next);
	g_free(seen);
	g_free(what);
	return ok;
}

static AxisPluginVerdict
decide(const AxisPluginHost *host, const AxisPluginCall *call, AxisPluginAnswer *answer)
{
	gchar *what = host->setting(host, "do");
	AxisPluginVerdict verdict = AXIS_PLUGIN_ABSTAIN;
	gchar *json = host->call_json(host, call);

	/* What the last decision was asked, for the tests to read. */
	host->data_set(host, "asked", json);
	g_free(json);

	/* "HOOK=what": at that hook alone. */
	if (strchr(what, '=') != NULL) {
		gchar *at = strchr(what, '=');
		gboolean here = strncmp(what, call->name, (gsize)(at - what)) == 0 && call->name[at - what] == '\0';
		gchar *rest = g_strdup(here ? at + 1 : "");

		g_free(what);
		what = rest;
	}
	if (strcmp(what, "allow") == 0) {
		verdict = AXIS_PLUGIN_ALLOW;
	} else if (strcmp(what, "approve") == 0) {
		verdict = AXIS_PLUGIN_APPROVE;
	} else if (strncmp(what, "deny-release-", 13) == 0) {
		if (strstr(host->field(host, call, "release"), what + 13) != NULL) {
			host->answer_reason(answer, "Not that one.");
			verdict = AXIS_PLUGIN_DENY;
		}
	} else if (strncmp(what, "deny-path-", 10) == 0) {
		if (strstr(host->field(host, call, "file_path"), what + 10) != NULL)
			verdict = AXIS_PLUGIN_DENY;
	} else if (strncmp(what, "prefer-", 7) == 0) {
		if (strstr(host->field(host, call, "release"), what + 7) != NULL)
			host->answer_set(answer, "rank", "5");
	} else if (strncmp(what, "name-", 5) == 0) {
		host->answer_set(answer, "name", what + 5);
	} else if (strncmp(what, "overview-", 9) == 0) {
		host->answer_set(answer, "overview", what + 9);
	} else if (strncmp(what, "words-", 6) == 0) {
		host->answer_set(answer, "query", what + 6);
	} else if (strcmp(what, "slow-ok") == 0) {
		g_usleep(1500000);
	} else if (strcmp(what, "deny") == 0) {
		host->answer_reason(answer, "Because\n it can\x01.");
		verdict = AXIS_PLUGIN_DENY;
	} else if (strncmp(what, "deny-from-", 10) == 0) {
		/* Yes the first N - 1 times it is asked, no from the Nth on. */
		gchar *asked = host->data_get(host, "asked-count");
		gint64 n = asked != NULL ? g_ascii_strtoll(asked, NULL, 10) + 1 : 1;
		gchar *now = g_strdup_printf("%" G_GINT64_FORMAT, n);

		if (n >= g_ascii_strtoll(what + 10, NULL, 10)) {
			host->answer_reason(answer, "Not any more.");
			verdict = AXIS_PLUGIN_DENY;
		}
		(void)host->data_set(host, "asked-count", now);
		g_free(asked);
		g_free(now);
	} else if (strcmp(what, "deny-again") == 0) {
		/* Yes when first asked, no from then on: a "no" that comes late. */
		gchar *asked = host->data_get(host, "asked");

		if (asked != NULL) {
			host->answer_reason(answer, "Not now that it is ready.");
			verdict = AXIS_PLUGIN_DENY;
		}
		g_free(asked);
		(void)host->data_set(host, "asked", "yes");
	} else if (strcmp(what, "delay") == 0) {
		host->answer_delay(answer, 120);
		verdict = AXIS_PLUGIN_DELAY;
	} else if (strcmp(what, "nonsense") == 0) {
		verdict = (AxisPluginVerdict)99;
	} else if (strcmp(what, "set") == 0) {
		gchar *more = g_strconcat(host->field(host, call, "query"), "+" ID, NULL);

		host->answer_set(answer, "query", more);
		host->answer_set(answer, "name", "Another Name (2031)");
		host->answer_set(answer, "rank", "7");
		host->answer_set(answer, "not-settable", "x");
		g_free(more);
	} else if (strcmp(what, "blocks") == 0) {
		gint i;

		host->answer_block(answer, "text", "<b>bold</b>", NULL);
		host->answer_block(answer, "text", MARKUP, MARKUP);
		host->answer_block(answer, "fact", MARKUP, MARKUP);
		host->answer_block(answer, "link", MARKUP, "javascript:alert(1)");
		host->answer_block(answer, "link", MARKUP, "/a\" onclick=\"alert(1)");
		host->answer_block(answer, "link", "away", "https://example.com/");
		host->answer_block(answer, "link", "away too", "//example.com/");
		host->answer_block(answer, "link", "inside", "/movies");
		host->answer_block(answer, "script", "alert(1)", NULL);
		for (i = 0; i < 100; i++)
			host->answer_block(answer, "fact", "n", "1");
	} else {
		misbehave(host, what);
	}
	if (strncmp(what, "set-then-", 9) == 0) {
		host->answer_set(answer, "query", "half");
		misbehave(host, what + 9);
	}
	g_free(what);
	return verdict;
}

static gboolean
provide(const AxisPluginHost *host, const AxisPluginCall *call, AxisPluginAnswer *answer)
{
	gchar *what = host->setting(host, "do");
	gint i;

	if (strcmp(what, "refuse") == 0) {
		host->answer_reason(answer, "It does not want to.");
		g_free(what);
		return FALSE;
	}
	misbehave(host, what);
	if (*host->field(host, call, "title_kind") != '\0' || strcmp(call->name, "season") == 0) {
		gboolean hostile = strcmp(what, "hostile") == 0;

		if (strcmp(call->name, "search") == 0 || strcmp(call->name, "find") == 0 || strcmp(call->name, "season") == 0)
			host->answer_row(answer);
		if (strcmp(what, "empty") != 0) {
			host->answer_set(answer, "id", hostile ? "../../etc" : "77");
			host->answer_set(answer, "title", hostile ? "\xff<b>" : "The Lantern Keepers");
			host->answer_set(answer, "year", hostile ? "99999999999999999999" : "2031");
			host->answer_set(answer, "overview", "Keepers of lanterns.");
			host->answer_set(answer, "episode", hostile ? "-4" : "1");
			host->answer_set(answer, "name", "The First Lamp");
			host->answer_set(answer, "date", hostile ? "yesterday" : "2031-04-05");
		}
	} else if (strcmp(call->name, "fetch") == 0) {
		if (strcmp(what, "fetch-torrent") == 0) {
			const gchar *torrent = "d4:infod6:lengthi5e4:name5:a.mkv12:piece lengthi16384e6:pieces20:aaaaaaaaaaaaaaaaaaaaee";
			gchar *text = g_base64_encode((const guchar *)torrent, strlen(torrent));

			host->answer_set(answer, "file", text);
			g_free(text);
		} else if (strcmp(what, "fetch-html") == 0) {
			host->answer_set(answer, "file", "PGh0bWw+PGJvZHk+bG9nIGluPC9ib2R5PjwvaHRtbD4=");
		} else if (strcmp(what, "fetch-empty") != 0) {
			host->answer_set(answer, "link", strcmp(what, "fetch-link") == 0 ? "http://192.168.1.1/admin" :
				"magnet:?xt=urn:btih:bbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbb");
		}
	} else if (strcmp(call->name, "search") == 0 && g_str_has_prefix(what, "fetch-")) {
		host->answer_row(answer);
		host->answer_set(answer, "name", "The.Lantern.Keepers.2031.720p.WEB-DL.x264-TEST");
		host->answer_set(answer, "id", "a/../b c?d#\xc3\xa9");
		host->answer_set(answer, "size", "1073741824");
	} else if (strcmp(call->name, "add") == 0 && g_str_has_prefix(what, "no-ref")) {
		host->answer_set(answer, "ref", strcmp(what, "no-ref") == 0 ? "" : "two\nlines");
	} else if (strcmp(call->name, "list") == 0 && strcmp(what, "bad-state") == 0) {
		host->answer_row(answer);
		host->answer_set(answer, "ref", "ref-1");
		host->answer_set(answer, "state", "half done");
	} else if (strcmp(call->name, "search") == 0) {
		for (i = 0; i < (strcmp(what, "many") == 0 ? 5000 : 2); i++) {
			host->answer_row(answer);
			host->answer_set(answer, "name", strcmp(what, "hostile") == 0 ? "\xff\xfe<script>" :
				"The.Lantern.Keepers.2031.1080p.WEB-DL.x264-TEST");
			host->answer_set(answer, "id", i == 0 ? "a1" : "a2");
			host->answer_set(answer, "link", strcmp(what, "hostile") == 0 ? "file:///etc/passwd" :
				"magnet:?xt=urn:btih:aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa");
			host->answer_set(answer, "size", strcmp(what, "hostile") == 0 ? "-5" : "4294967296");
		}
	} else if (strcmp(call->name, "add") == 0) {
		host->answer_set(answer, "ref", "ref-1");
	} else if (strcmp(call->name, "list") == 0) {
		host->answer_row(answer);
		host->answer_set(answer, "ref", "ref-1");
		host->answer_set(answer, "name", "The.Lantern.Keepers.2031.1080p.WEB-DL.x264-TEST");
		host->answer_set(answer, "state", "downloading");
		host->answer_set(answer, "size", "1000");
		host->answer_set(answer, "done", "500");
	}
	g_free(what);
	return TRUE;
}

static const AxisPluginSetting settings[] = {
	{ "do", AXIS_PLUGIN_SETTING_TEXT, "What to do", "For the tests.", "", 0, 0, NULL },
	{ "do-event", AXIS_PLUGIN_SETTING_TEXT, "What to do at an event, if not what \"do\" says", NULL, "", 0, 0, NULL },
	{ "do-activate", AXIS_PLUGIN_SETTING_TEXT, "What to do when it starts", NULL, "", 0, 0, NULL },
	{ "do-deactivate", AXIS_PLUGIN_SETTING_TEXT, "What to do when it stops", NULL, "", 0, 0, NULL },
	{ "lines", AXIS_PLUGIN_SETTING_LINES, "Lines", NULL, "one\ntwo", 0, 0, NULL },
	{ "secret", AXIS_PLUGIN_SETTING_SECRET, "A secret", NULL, NULL, 0, 0, NULL },
	{ "on", AXIS_PLUGIN_SETTING_BOOLEAN, "A switch", NULL, "true", 0, 0, NULL },
	{ "timeout", AXIS_PLUGIN_SETTING_INTEGER, "Seconds", NULL, "5", 1, 60, NULL },
	{ "choice", AXIS_PLUGIN_SETTING_CHOICE, "A choice", NULL, "a", 0, 0, "a|b|c" },
	{ "events", AXIS_PLUGIN_SETTING_EVENTS, "Events", NULL, "*", 0, 0, NULL },
	{ "script", AXIS_PLUGIN_SETTING_SCRIPT, "Script", NULL, "", 0, 0, NULL },
	{ "argument", AXIS_PLUGIN_SETTING_TEXT, "Argument", NULL, "", 0, 0, NULL },
#if SHAPE == SHAPE_MARKUP
	{ "marked", AXIS_PLUGIN_SETTING_TEXT, MARKUP, MARKUP, MARKUP, 0, 0, NULL },
	{ "chosen", AXIS_PLUGIN_SETTING_CHOICE, MARKUP, MARKUP, MARKUP, 0, 0, MARKUP "|b" },
#endif
#if SHAPE == SHAPE_TWICE
	{ "do", AXIS_PLUGIN_SETTING_TEXT, "Again", NULL, "", 0, 0, NULL },
#elif SHAPE == SHAPE_BAD_DEFAULT
	{ "wrong", AXIS_PLUGIN_SETTING_INTEGER, "Wrong", NULL, "100", 1, 10, NULL },
#endif
	{ NULL, 0, NULL, NULL, NULL, 0, 0, NULL }
};

#if SHAPE == SHAPE_BAD_EVENT
static const gchar *const events[] = { "no.such-event", NULL };
#else
static const gchar *const events[] = { "*", "download.progress", NULL };
#endif

static const gchar *const hooks[] = {
#if SHAPE == SHAPE_BAD_HOOK
	"no.such-hook",
#endif
	"convert.before", "grab.before", "import.decide", "import.name", "metadata.title", "page.block", "purge.before",
	"release.judge", "replace.before", "request.decide", "search.query", "search.sources", NULL
};

static const AxisPluginProvider providers[] = {
	{ "indexer", "testindexer", "Test indexer", "torrent", "Any address", "Key" },
	{ "download-client", "testclient", "Test client", "torrent", "Any address", "Password" },
	{ "metadata", "testmeta", "Test details", NULL, NULL, NULL },
	{ NULL, NULL, NULL, NULL, NULL, NULL }
};

#if SHAPE == SHAPE_DEPENDS
static const gchar *const depends[] = { "test-plain", NULL };
#elif SHAPE == SHAPE_CYCLE
static const gchar *const depends[] = { ID, NULL };
#endif
#if SHAPE == SHAPE_CONFLICTS
static const gchar *const conflicts[] = { "test-plain", NULL };
#endif

#if SHAPE == SHAPE_MANY
static gchar keys[300][8];
static AxisPluginSetting many[300];

static void __attribute__((constructor))
fill(void)
{
	gint i;

	for (i = 0; i < 299; i++) {
		g_snprintf(keys[i], 8, "k%d", i);
		many[i].key = keys[i];
		many[i].label = "One of many";
	}
}
#endif

#if SHAPE != SHAPE_NO_SYMBOL
AXIS_PLUGIN_DEFINE({
#if SHAPE == SHAPE_ABI
	AXIS_PLUGIN_ABI + 1, sizeof(AxisPluginInfo),
#elif SHAPE == SHAPE_SIZE
	/* Shorter than the first version's: it ends before parallel. */
	AXIS_PLUGIN_ABI, G_STRUCT_OFFSET(AxisPluginInfo, parallel),
#elif SHAPE == SHAPE_LONGER
	/* As one built against a later header, with fields this Axis lacks. */
	AXIS_PLUGIN_ABI, sizeof(AxisPluginInfo) + 64,
#else
	AXIS_PLUGIN_HEAD,
#endif
#if SHAPE == SHAPE_NULLS
	NULL, NULL, NULL, NULL, NULL,
#elif SHAPE == SHAPE_WILD
	(const gchar *)0x20, "Wild", "1", "AGPL-3.0-or-later", "",
#elif SHAPE == SHAPE_MARKUP
	ID, MARKUP, MARKUP, MARKUP, MARKUP,
#elif SHAPE == SHAPE_UTF8
	ID, "Bad \xff\xfe text\x01", "1.0\n", "AGPL-3.0-or-later", "\xe2\x80\xae" "reversed",
#else
	ID, "Test " ID, "1.0", "AGPL-3.0-or-later", "For the tests.",
#endif
#if SHAPE == SHAPE_MANY
	many,
#else
	settings,
#endif
	events, hooks,
#if SHAPE == SHAPE_DEPENDS || SHAPE == SHAPE_CYCLE
	depends,
#else
	NULL,
#endif
#if SHAPE == SHAPE_CONFLICTS
	conflicts,
#else
	NULL,
#endif
	0, activate, deactivate, event, decide,
#ifdef PROVIDES
	providers,
#else
	NULL,
#endif
	provide, 10, 2, 2
});
#endif

const gpointer axis_test_unused[] = { (gpointer)providers };
