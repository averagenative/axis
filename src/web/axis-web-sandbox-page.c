/*
 * axis-web-sandbox-page.c - the Helper programs page, and its notices
 * SPDX-License-Identifier: AGPL-3.0-or-later
 *
 * (sandbox-helper-programs.)  What the sandbox of ffprobe, ffmpeg and yt-dlp
 * applies on this machine (probe/axis-sandbox.h), layer by layer, as the
 * daemon read it at start; what each kind of helper may do; and the runs it
 * refused.  The setting is sandbox.mode, on the Settings page; the page
 * changes nothing.  Two notices: "Not working" while the sandbox is enforced
 * and a required layer is missing, or a run was refused in the last hour;
 * "Worth a look" while it is best effort and a required layer is missing.
 */

#include "web/axis-web-settings-private.h"
#include "probe/axis-sandbox.h"
#include "web/axis-web-attention.h"
#include "web/axis-web-table.h"

#define ADD axis_web_settings_add

#define HELPERS_PATH "/admin/helpers"

/* A refusal is a notice for this long after it. */
#define REFUSAL_NOTICE_S 3600

static HtmxNode *
badge(
	const gchar *text,
	const gchar *variant
){
	HtmxSpan *span = htmx_span_new();

	htmx_element_add_class(HTMX_ELEMENT(span), "badge");
	if (variant != NULL)
		htmx_element_add_class(HTMX_ELEMENT(span), variant);
	htmx_node_set_text_content(HTMX_NODE(span), text);
	return HTMX_NODE(span);
}

static HtmxNode *
text_node(const gchar *text)
{
	HtmxSpan *span = htmx_span_new();

	htmx_node_set_text_content(HTMX_NODE(span), text);
	return HTMX_NODE(span);
}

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
	HtmxNode    *value
){
	HtmxDd *dd = htmx_dd_new();

	ADD(facts, htmx_dt_new_with_text(term));
	ADD(dd, value);
	ADD(facts, dd);
}

/* "the file system rules (Landlock) and the system-call filter
 * (seccomp)": the layers named in a sentence. */
static gchar *
layers_sentence(guint layers)
{
	GString *out = g_string_new(NULL);
	guint n = 0;
	guint seen = 0;
	guint i;

	for (i = 0; i < AXIS_SANDBOX_N_LAYERS; i++) {
		if ((layers & (1u << i)) != 0)
			n++;
	}
	for (i = 0; i < AXIS_SANDBOX_N_LAYERS; i++) {
		guint layer = 1u << i;

		if ((layers & layer) == 0)
			continue;
		seen++;
		if (seen > 1)
			g_string_append(out, seen == n ? " and " : ", ");
		g_string_append(out, axis_sandbox_layer_describe(layer));
	}
	return g_string_free(out, FALSE);
}

/* Why the machine lacks a layer, from what was read at start. */
static const gchar *
reason_for(
	const AxisSandboxSupport *s,
	guint                     layer
){
	if (layer == AXIS_SANDBOX_LAYER_SYSCALLS)
		return s->seccomp_problem != NULL ? s->seccomp_problem : "not usable here";
	if (layer == AXIS_SANDBOX_LAYER_NO_NEW_PRIVS)
		return "the kernel refused it";
	if (s->landlock_abi == 0)
		return s->landlock_problem != NULL ? s->landlock_problem : "not usable here";
	return "this kernel's Landlock is older";
}

/* What each layer does, in a sentence. */
static const struct
{
	guint        layer;
	const gchar *what;
} layer_texts[] = {
	{ AXIS_SANDBOX_LAYER_NO_NEW_PRIVS,
	  "Nothing a helper runs gains a privilege, and the layers below need none." },
	{ AXIS_SANDBOX_LAYER_FILES,
	  "A helper opens only the system's programs and libraries, a few files of /etc and /dev, its own /proc "
	  "entry, and what its kind adds below. Media reach it as files Axis opened, never by name." },
	{ AXIS_SANDBOX_LAYER_SYSCALLS,
	  "A helper cannot debug other processes, mount, load kernel modules, use keys, BPF, performance counters or "
	  "io_uring, make namespaces, change a file's mode, owner, attributes or times, change the limits or priority "
	  "of another process, leave its process group, signal Axis, make a memory file it could run, or use a system "
	  "call newer than the filter. ffprobe and ffmpeg signal no other process and make no socket; yt-dlp makes "
	  "only TCP and UDP sockets over IP." },
	{ AXIS_SANDBOX_LAYER_TCP,
	  "yt-dlp connects only to the TCP ports it needs (DNS, and YouTube's or the proxy's); the others none." },
	{ AXIS_SANDBOX_LAYER_UDP,
	  "yt-dlp sends UDP to DNS alone (from a port the kernel picks); the others none." },
	{ AXIS_SANDBOX_LAYER_DEVICE_CALLS,
	  "A helper sends control calls only to the GPU's devices, and only when it converts on the GPU." },
	{ AXIS_SANDBOX_LAYER_SCOPES,
	  "A helper cannot signal a process outside its sandbox or reach an abstract socket. Without it, the "
	  "system-call filter still keeps every helper from signalling Axis, and ffprobe and ffmpeg from signalling "
	  "anything but themselves; yt-dlp could signal other programs of Axis's user." },
	{ AXIS_SANDBOX_LAYER_UNIX_SOCKETS,
	  "A helper cannot connect to a local socket made outside its sandbox (such as a container runtime's)." }
};

static HtmxNode *
mode_card(
	AxisSandboxMode           mode,
	const AxisSandboxSupport *s
){
	static const AxisWebColumn columns[] = {
		{ "Layer", AXIS_WEB_COL_NAME },
		{ "Now", AXIS_WEB_COL_STATE },
		{ "What it does", AXIS_WEB_COL_WIDE },
		{ NULL, 0 }
	};
	HtmxNode *card = axis_web_settings_card("How the helper programs are contained");
	HtmxDl *facts = htmx_dl_new();
	HtmxNode *table = axis_web_table_new("sandbox-layers", columns);
	HtmxTbody *body = htmx_tbody_new();
	HtmxSpan *value = htmx_span_new();
	guint missing = AXIS_SANDBOX_REQUIRED & ~s->layers;
	g_autofree gchar *kernel = NULL;
	guint i;

	htmx_element_add_class(HTMX_ELEMENT(facts), "facts");
	switch (mode) {
	case AXIS_SANDBOX_ENFORCE:
		ADD(value, badge("Enforce", missing == 0 ? "badge-succeeded" : "badge-failed"));
		ADD(value, text_node(missing == 0 ?
			" A helper is run only inside its sandbox; every required layer is here." :
			" A helper is run only inside its sandbox, and a required layer is missing: no helper program is "
			"run, so nothing is probed, converted or fetched from YouTube."));
		break;
	case AXIS_SANDBOX_OFF:
		ADD(value, badge("Off", "badge-warn"));
		ADD(value, text_node(" The helpers run without a sandbox: they can open every file the daemon's user can "
			"read and use the network, yt-dlp too, which runs YouTube's JavaScript. The limits on time, memory, "
			"files and output stay."));
		break;
	case AXIS_SANDBOX_BEST_EFFORT:
	default:
		ADD(value, badge("Best effort", missing == 0 ? "badge-succeeded" : "badge-warn"));
		ADD(value, text_node(missing == 0 ?
			" Every layer this machine offers is applied, and every required layer is here." :
			(s->layers & AXIS_SANDBOX_LAYER_FILES) == 0 ?
			" Every layer this machine offers is applied, and a helper runs whatever is missing, but yt-dlp, which "
			"is not run without the file system rules: YouTube is held until they are here or the setting is off." :
			" Every layer this machine offers is applied, and a helper runs whatever is missing."));
		break;
	}
	fact(facts, "Setting (sandbox.mode)", HTMX_NODE(value));
	kernel = s->landlock_abi > 0 ?
		g_strdup_printf("Landlock version %d, the system-call filter %s", s->landlock_abi,
			s->seccomp ? "available" : "missing") :
		g_strdup_printf("No Landlock: %s. The system-call filter %s", s->landlock_problem != NULL ?
			s->landlock_problem : "not usable here", s->seccomp ? "available" : "missing");
	fact(facts, "This machine", text_node(kernel));
	fact(facts, "Already without new privileges", text_node(s->no_new_privs_inherited ?
		"Yes: the container or the service manager set it for Axis itself." :
		"No: Axis sets it for each helper."));
	ADD(card, facts);

	for (i = 0; i < G_N_ELEMENTS(layer_texts); i++) {
		HtmxTr *row = htmx_tr_new();
		HtmxTd *state = htmx_td_new();
		guint layer = layer_texts[i].layer;
		gboolean here = (s->layers & layer) != 0;
		gboolean required = (AXIS_SANDBOX_REQUIRED & layer) != 0;
		g_autofree gchar *what = here ? g_strdup(layer_texts[i].what) :
			g_strdup_printf("%s Missing here: %s.", layer_texts[i].what, reason_for(s, layer));

		ADD(row, htmx_td_new_with_text(axis_sandbox_layer_describe(layer)));
		if (mode == AXIS_SANDBOX_OFF)
			ADD(state, badge("Off", "badge-note"));
		else if (here)
			ADD(state, badge("Applied", "badge-succeeded"));
		else
			ADD(state, badge(required ? "Missing (required)" : "Missing", required ? "badge-failed" : "badge-note"));
		ADD(row, state);
		ADD(row, htmx_td_new_with_text(what));
		ADD(body, row);
	}
	{
		HtmxTr *row = htmx_tr_new();
		HtmxTd *state = htmx_td_new();

		ADD(row, htmx_td_new_with_text("limits, environment and process group"));
		ADD(state, badge("Applied", "badge-succeeded"));
		ADD(row, state);
		ADD(row, htmx_td_new_with_text("Always, whatever the setting: a time limit that stops the helper and "
			"everything it started, limits on memory, files, file size and processor time, no core dump, an "
			"environment of Axis's making, and no descriptor of Axis's but the ones it is given."));
		ADD(body, row);
	}
	ADD(table, body);
	ADD(card, table);
	ADD(card, paragraph("Required are no new privileges, the file system rules and the system-call filter. The "
		"others add to them where this machine's Landlock has them. yt-dlp is never run without the file system "
		"rules, in best effort too. Where Landlock is older than version 3, the filter refuses opening a file to "
		"read with truncation, which Landlock does not see there. Read when Axis started."));
	return card;
}

static void
profile_row(
	HtmxTbody   *body,
	const gchar *helper,
	const gchar *reads,
	const gchar *writes,
	const gchar *network
){
	HtmxTr *row = htmx_tr_new();

	ADD(row, htmx_td_new_with_text(helper));
	ADD(row, htmx_td_new_with_text(reads));
	ADD(row, htmx_td_new_with_text(writes));
	ADD(row, htmx_td_new_with_text(network));
	ADD(body, row);
}

static HtmxNode *
profiles_card(void)
{
	static const AxisWebColumn columns[] = {
		{ "Helper", AXIS_WEB_COL_NAME },
		{ "Reads", AXIS_WEB_COL_WIDE },
		{ "Writes", AXIS_WEB_COL_WIDE },
		{ "Network", AXIS_WEB_COL_WIDE },
		{ NULL, 0 }
	};
	HtmxNode *card = axis_web_settings_card("What each helper may do");
	HtmxNode *table = axis_web_table_new("sandbox-profiles", columns);
	HtmxTbody *body = htmx_tbody_new();

	profile_row(body, "ffprobe, and ffmpeg when it measures, lists or assembles a DVD title",
		"The file it is given, open (a DVD's parts, which it may open again, and nothing beside them); the system's "
		"programs and libraries. To assemble a DVD title, also its own scratch folder.",
		"Nothing by name: it prints what it finds, or writes the assembled title into the file it is given, open.",
		"None.");
	profile_row(body, "ffmpeg when it converts (on a worker, and in the checks)",
		"The source, open; the system's programs and libraries. With a hardware encoder or decoder, also the "
		"GPU's render nodes (not its card nodes) and the NVIDIA devices, the GPU's own folders of /sys, and what "
		"the drivers read: NVIDIA's entries of /proc and /sys, the lists of devices, modules and PCI devices. Not "
		"/proc or /sys whole.",
		"The converted file, open; its own scratch folder.",
		"None.");
	profile_row(body, "yt-dlp, and the ffmpeg and JavaScript runtime it starts",
		"The system's programs and libraries; the name lookup settings and certificates of /etc; /proc (not other "
		"programs' memory or environment); its home and settings folder, which Axis keeps empty.",
		"The video's folder while it is fetched; its cache, which holds its temporary files too.",
		"TCP to ports 443 and 80, or to the proxy's port alone when a proxy is set, and DNS over TCP and UDP, on "
		"any address. Where this machine's Landlock is older than version 4, any TCP port, and older than 10, any "
		"UDP port. Never run without the file system rules.");
	profile_row(body, "axis-book-convert and axis-book-normalise, which make the EPUB copy of a MOBI, AZW or AZW3 book",
		"The file it is given, open; its own folder of programs and libraries (books.converter_dir), and the "
		"system's libraries.",
		"Nothing by name: it writes what it makes into the file it is given, open, within a size limit.",
		"None.");
	profile_row(body, "A plugin's trial load, before it is loaded into Axis",
		"The plugin's file, open; the system's programs and libraries.",
		"Nothing by name: it says on its pipes whether the plugin loaded.",
		"None.");
	profile_row(body, "The C compiler, compiling a plugin's source (the image for plugin authors)",
		"The system's programs, libraries and headers; Axis's plugin header.",
		"Its own private folder: the copy of the source, the object and its temporary files.",
		"None.");
	profile_row(body, "A script of Run scripts, confined (its default)",
		"The system's programs and libraries; the name lookup settings and certificates of /etc; /proc (not other "
		"programs' memory or environment). Not the media, Axis's data folder or the plugin folder.",
		"Its home, emptied after each run; the folders listed under Folders scripts may write. It cannot change a "
		"file's mode, owner or times anywhere.",
		"TCP and UDP over IP, to any address and port.");
	profile_row(body, "A script of Run scripts, unconfined (an administrator's choice)",
		"Whatever Axis's user may.", "Whatever Axis's user may.", "Any.");
	ADD(table, body);
	ADD(card, table);
	ADD(card, paragraph("Each worker has its own setting, AXIS_WORKER_SANDBOX, and the Conversion workers page shows "
		"what it applies."));
	return card;
}

static HtmxNode *
refusals_card(void)
{
	HtmxNode *card;
	g_autofree gchar *reason = NULL;
	g_autofree gchar *when = NULL;
	g_autofree gchar *text = NULL;
	guint64 count = 0;
	gint64 last_us = 0;

	axis_sandbox_get_refusals(&count, &last_us, &reason);
	if (count == 0)
		return NULL;
	card = axis_web_settings_card("Programs not run");
	when = axis_web_format_time(last_us, "?");
	text = g_strdup_printf("%" G_GUINT64_FORMAT " helper %s not run since the setting was last changed. The last, at "
		"%s: %s.", count, count == 1 ? "program was" : "programs were", when, reason != NULL ? reason : "?");
	ADD(card, paragraph(text));
	return card;
}

static HtmxResponse *
handle_helpers(
	HtmxRequest *request,
	GHashTable  *params,
	gpointer     user_data
){
	g_autoptr(HtmxDiv) content = htmx_div_new();
	g_autoptr(HtmxHeading) title = htmx_h1_new();
	AxisSandboxSupport support;
	HtmxNode *refused;

	axis_sandbox_get_support(&support);
	htmx_node_set_text_content(HTMX_NODE(title), "Helper programs");
	htmx_node_add_child(HTMX_NODE(content), HTMX_NODE(title));
	axis_web_auth_add(content, axis_web_page_intro("Axis runs ffprobe on every file it finds, ffmpeg for checks and "
		"conversions, and yt-dlp for YouTube, on files and addresses that someone else made. Each runs in a sandbox "
		"that decides what it may open, which system calls it may make and whether it may use the network, so that "
		"a file made to break one of them reaches no further than that program. Change the setting under Settings "
		"(sandbox.mode)."));
	axis_web_auth_add(content, mode_card(axis_sandbox_get_mode(), &support));
	refused = refusals_card();
	if (refused != NULL)
		axis_web_auth_add(content, refused);
	axis_web_auth_add(content, profiles_card());
	/* The modules' own helpers (the book converter). */
	{
		AxisWebSettings *self = user_data;
		g_autoptr(GPtrArray) cards = axis_web_helper_cards(self->web);
		guint i;

		for (i = 0; i < cards->len; i++)
			htmx_node_add_child(HTMX_NODE(content), g_ptr_array_index(cards, i));
	}
	return axis_web_page_respond(request, "Helper programs", HTMX_NODE(content));
}

/*
 * The notices, from memory.  "Not working" while the sandbox is enforced
 * and a required layer is missing (every helper is refused), or while a
 * run was refused in the last hour for another reason; "Worth a look" while
 * it is best effort and a required layer is missing (the helpers run with
 * less).  Off is a choice and no notice.
 */
static gboolean
attention_source(
	const AxisAttentionReading  *reading,
	GPtrArray                   *items,
	gpointer                     user_data,
	GError                     **error
){
	AxisSandboxMode mode = axis_sandbox_get_mode();
	AxisSandboxSupport support;
	g_autofree gchar *names = NULL;
	g_autofree gchar *reason = NULL;
	AxisAttentionItem *item;
	guint missing;
	guint64 count = 0;
	gint64 last_us = 0;

	if (mode == AXIS_SANDBOX_OFF)
		return TRUE;
	axis_sandbox_get_support(&support);
	missing = AXIS_SANDBOX_REQUIRED & ~support.layers;
	names = layers_sentence(missing);
	if (mode == AXIS_SANDBOX_ENFORCE && missing != 0) {
		g_autofree gchar *text = g_strdup_printf("No helper program is run: the sandbox is enforced, and this "
			"machine lacks %s (%s). Nothing is probed, converted or fetched from YouTube until it has, or until "
			"the setting sandbox.mode is best effort.", names, reason_for(&support, missing & -missing));

		item = axis_attention_item_new("sandbox.refused", "", AXIS_ATTENTION_BROKEN, 1, 0);
		axis_attention_item_say(item, text, NULL, NULL);
		axis_attention_item_link(item, HELPERS_PATH, "Open Helper programs");
		g_ptr_array_add(items, item);
		return TRUE;
	}
	axis_sandbox_get_refusals(&count, &last_us, &reason);
	if (count > 0 && reading->now_us - last_us < (gint64)REFUSAL_NOTICE_S * G_USEC_PER_SEC) {
		g_autofree gchar *text = g_strdup_printf("A helper program was not run in the last hour: %s.", reason);

		item = axis_attention_item_new("sandbox.refused", "", AXIS_ATTENTION_BROKEN, count, last_us / G_USEC_PER_SEC);
		axis_attention_item_say(item, text, NULL, NULL);
		axis_attention_item_link(item, HELPERS_PATH, "Open Helper programs");
		item->since_us = last_us;
		g_ptr_array_add(items, item);
	}
	if (mode == AXIS_SANDBOX_BEST_EFFORT && missing != 0) {
		g_autofree gchar *text = g_strdup_printf("The helper programs run without %s (%s): a file made to break "
			"ffprobe or ffmpeg would reach further than the program.", names,
			reason_for(&support, missing & -missing));

		item = axis_attention_item_new("sandbox.partial", "", AXIS_ATTENTION_LOOK, 1, 0);
		axis_attention_item_say(item, text, NULL, NULL);
		axis_attention_item_link(item, HELPERS_PATH, "Open Helper programs");
		g_ptr_array_add(items, item);
	}
	return TRUE;
}

void
axis_web_sandbox_register_page(
	AxisWebSettings *self,
	AxisWeb         *web
){
	axis_web_route_full(web, HTMX_METHOD_GET, HELPERS_PATH, AXIS_WEB_ROUTE_ADMIN, handle_helpers, self);
	axis_web_add_attention_source(web, "the helper programs' sandbox", attention_source, self);
}
