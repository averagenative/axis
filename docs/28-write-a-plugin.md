# Write a plugin

This page takes you from an empty file to a plugin that runs. You need to
know C. Allow about 30 minutes. [The plugin interface](PLUGIN-API.md) is the
reference, and [Plugin events and decisions](PLUGIN-EVENTS.md) lists what a
plugin can hear and have a say in. `examples/plugins` has more to start from.

If a script would do, [run a script](25-run-scripts-on-events.md) instead.

## Know what you are writing

A plugin is one shared object that Axis loads. It calls Axis through a table
of functions that it is given, and links nothing of Axis.

- Every function of it runs on a thread that Axis chose, maybe on two at
  once. What you keep in a `static` variable needs a lock.
- What it is given is valid until it returns, and is not to be freed. What it
  gets from a function that says so is freed with `g_free()`.
- It has a deadline: 2 seconds to decide, 30 seconds for an event, unless its
  description asks for more. Time it spends waiting for the database (in
  `data_get()`, `data_set()`, `query()`) is given on top, up to 10 seconds. A
  call that takes longer is left behind, the plugin is taken out of service,
  nothing the call returns is used, and what it asks of Axis from then on is
  refused: it cannot store, send, run a script or ask for work any more. Its
  other calls are refused too, and its scripts ended. When the call was left
  behind waiting for one answer of the database that had taken two seconds or
  more, the database stalled: the call is left behind all the same, and the
  plugin stays in service.
- If it crashes in its own code, Axis takes it out of service and goes on. What
  it had allocated, and a lock of its own that it held, are lost until Axis is
  restarted. Its own code is its functions; a call through a NULL or wild
  function pointer that one of them makes and returns from (not a tail call of
  the function Axis called: that would return into Axis); and these functions
  of the C library, called directly: `strlen()`, `strnlen()`, `strcmp()`,
  `strncmp()`, `strcasecmp()`, `strncasecmp()`, `strchr()`, `strrchr()`,
  `strchrnul()`, `strstr()`, `strcpy()`, `strncpy()`, `stpcpy()`, `strcat()`,
  `memcpy()`, `memmove()`, `memset()`, `memcmp()`, `memchr()`, `rawmemchr()`,
  and the checked forms that `_FORTIFY_SOURCE` makes of the copying ones. A
  crash in any other function ends Axis, whether of the C library (`strdup()`,
  `strspn()`, a plain `strncat()`, `printf()` and the like), of GLib, of another
  library or of Axis's table; and so do an `abort()`, a failed assertion,
  `g_error()`, and a damaged heap: the library may hold a lock that nobody
  would let go. Axis is then started again without the plugin.
- It may include the system's headers and `axis-plugin.h`. Another file is not
  a part of what is approved, and is refused.
- A thread that it starts itself is not guarded. A crash there ends Axis.
- Nothing of it may run on Axis's main loop. `g_idle_add()`, `g_timeout_add()`
  and `g_child_watch_add()` put it there, unguarded and with no deadline: do not
  use them. GIO's asynchronous calls attach to a context of the call's own
  thread that nobody runs, so they never finish: use the synchronous ones, or
  `host->http()`.
- It loads the system's libraries by their names. One named by a path, or
  folders to find them in (`-rpath`), are not a part of what is approved, and
  the plugin is refused.
- A structure that it hands to Axis and that has a `size` field
  (`AxisPluginScript`, `AxisPluginScriptResult`, `AxisPluginRequest`) is made
  with `AXIS_PLUGIN_INIT()`. A function of the table that a later Axis added is
  called only when `AXIS_PLUGIN_HOST_HAS()` says it is there.

Do not change signal handlers, do not `fork()`, and do not call `exit()`.

## Write it

`hello.c` writes a line to Axis's log when a download has finished:

```c
/* sample: hello.c */
#include "axis-plugin.h"

static gboolean
event(
	const AxisPluginHost  *host,
	const AxisPluginCall  *call,
	gchar                **reason
){
	g_autofree gchar *greeting = host->setting(host, "greeting");
	g_autofree gchar *line = g_strdup_printf("%s: %s", greeting, host->field(host, call, "release"));

	host->log(host, G_LOG_LEVEL_MESSAGE, line);
	return TRUE;
}

static const AxisPluginSetting settings[] = {
	{ "greeting", AXIS_PLUGIN_SETTING_TEXT, "Greeting", "What the line begins with.", "Hello", 0, 0, NULL },
	{ NULL, 0, NULL, NULL, NULL, 0, 0, NULL }
};

static const gchar *const events[] = { "download.finished", NULL };

AXIS_PLUGIN_DEFINE({
	AXIS_PLUGIN_HEAD,
	"hello", "Hello", "1.0", "AGPL-3.0-or-later",
	"Greets every download that has finished, in the log.",
	settings, events, NULL, NULL, NULL, 0,
	NULL, NULL, event, NULL, NULL, NULL, 0, 0, 0, NULL
});
```

The id, `hello`, is the file's name without its ending.

## Build and load it

There are two ways.

### Build it yourself

You need a C compiler, GLib's development files, and `axis-plugin.h` from
Axis's source (`src/plugin/include`).

```sh
gcc -shared -fPIC -O2 -fno-omit-frame-pointer -I src/plugin/include \
    $(pkg-config --cflags gmodule-no-export-2.0) hello.c -o hello.so \
    $(pkg-config --libs gmodule-no-export-2.0)
```

Build it against a GLib that is not newer than the one Axis runs with. Axis's
image is Debian 13.

Put `hello.so` in the plugin folder, choose **Read the folders again** under
**System**, then **General**, then **Plugins**, and switch it on ([Use plugins](24-use-plugins.md)).

### Let Axis compile it

Where Axis finds `/usr/bin/gcc` and `/usr/bin/pkg-config`, a `.c` file in the
plugin folder is a plugin too. The compiler runs in the helper programs'
sandbox: it writes only a private folder of its own, reads the system's files
and `axis-plugin.h`, and has no network. The usual image has no compiler. Build the one
that has:

```sh
make container-plugins
```

It is `localhost/axis:plugins`. Use it to write a plugin, and not for an Axis
that other people can reach. Axis compiles the file with
[crispy](https://git.podbielniak.com/zachpodbielniak/crispy) when you approve
it, keeps the result, and shows the compiler's words if it fails. The file's
SHA-256 is what is approved: after each change, read the folders again and
approve it again.

To compile against a library besides GLib, name it in a comment. Only
`glib-2.0`, `gobject-2.0`, `gio-2.0`, `gmodule-2.0`, `json-glib-1.0` and
`libsoup-3.0` can be named:

```c
/* sample: title-words.c */
/* AXIS_PLUGIN_PKGS: json-glib-1.0 */
#include <json-glib/json-glib.h>

#include "axis-plugin.h"

static gboolean
event(
	const AxisPluginHost  *host,
	const AxisPluginCall  *call,
	gchar                **reason
){
	gint64 id = g_ascii_strtoll(host->field(host, call, "title_id"), NULL, 10);
	g_autofree gchar *json = id > 0 ? host->query(host, "title", id) : NULL;
	g_autoptr(JsonNode) node = json != NULL ? json_from_string(json, NULL) : NULL;

	if (node != NULL && JSON_NODE_HOLDS_OBJECT(node))
		host->data_set(host, "last-title", json_object_get_string_member_with_default(json_node_get_object(node), "title", ""));
	return TRUE;
}

static const gchar *const events[] = { "import.finished", NULL };

AXIS_PLUGIN_DEFINE({
	AXIS_PLUGIN_HEAD,
	"title-words", "Title words", "1.0", "AGPL-3.0-or-later",
	"Remembers the title that was imported last.",
	NULL, events, NULL, NULL, NULL, 0,
	NULL, NULL, event, NULL, NULL, NULL, 0, 0, 0, NULL
});
```

`CRISPY_PARAMS`, which crispy has elsewhere, is refused: it runs a shell.

## Have a say

`decide()` is called for the hooks that the plugin lists. Answer with a
verdict, and a reason when it is no:

```c
/* sample: small-only.c */
#include <string.h>

#include "axis-plugin.h"

static AxisPluginVerdict
decide(
	const AxisPluginHost *host,
	const AxisPluginCall *call,
	AxisPluginAnswer     *answer
){
	gint64 size = g_ascii_strtoll(host->field(host, call, "size_bytes"), NULL, 10);
	gint64 limit = host->setting_integer(host, "limit") * 1024 * 1024 * 1024;

	if (strcmp(call->name, "release.judge") != 0 || size <= limit)
		return AXIS_PLUGIN_ABSTAIN;
	host->answer_reason(answer, "It is too large.");
	return AXIS_PLUGIN_DENY;
}

static const AxisPluginSetting settings[] = {
	{ "limit", AXIS_PLUGIN_SETTING_INTEGER, "Largest size (GiB)", NULL, "10", 1, 1000, NULL },
	{ NULL, 0, NULL, NULL, NULL, 0, 0, NULL }
};

static const gchar *const hooks[] = { "release.judge", NULL };

AXIS_PLUGIN_DEFINE({
	AXIS_PLUGIN_HEAD,
	"small-only", "Small only", "1.0", "AGPL-3.0-or-later",
	"Refuses releases over a size.",
	settings, NULL, hooks, NULL, NULL, 0,
	NULL, NULL, NULL, decide, NULL, NULL, 0, 0, 0, NULL
});
```

Return `AXIS_PLUGIN_ABSTAIN` when you have nothing to say; `AXIS_PLUGIN_ALLOW`
means the same. Return `AXIS_PLUGIN_CANNOT_SAY` when you should have something
to say and cannot (your server does not answer): what could lose a file is
then held for a person. For `request.decide` only, `AXIS_PLUGIN_APPROVE`
approves the request, and only where an administrator switched on **Let
plugins approve requests**.

An event or `activate()` that cannot go on returns `FALSE` and says why with
`host->reason()`, which copies the text. (The `reason` argument works too, and
Axis frees it with `g_free()`: give it nothing but a string from `g_malloc()`
or `g_strdup()`.)

## Find out what is wrong

- **It is not listed.** See [What can go wrong](24-use-plugins.md#what-can-go-wrong).
- **It does not compile.** Its page has the compiler's words.
- **It crashes.** Its page has the signal and what was called. For the place,
  run Axis with a debugger: `gdb --args axisd ...`, and `handle SIGSEGV stop`.
- **It says nothing.** `host->log()` goes to Axis's log, with the plugin's id.
  **Send a test event** calls it now; `call->test` is set.

## Give it to others

- Say under which licence it is. A plugin runs in one program with Axis,
  which is under the AGPL-3.0-or-later: its licence must allow that.
- Publish the `.so` with its SHA-256, and the source.
- Raise the version with each change. The id stays.
- Keep to `AXIS_PLUGIN_HEAD`. A plugin for another version of the interface is
  refused, with a message that names both.

## Verified

- Every C sample on this page is taken from this page, compiled by Axis's own
  compiler code, loaded and called by the test suite
  (`tests/test-plugin-docs.c`). So is the command under
  [Build it yourself](#build-it-yourself).
- The plugins in `examples/plugins` are built and called by the test suite
  (`tests/test-plugin-builtins.c`).
- The image with a compiler was built and run in a throwaway container: two of
  the examples were compiled and used. No test does that.
