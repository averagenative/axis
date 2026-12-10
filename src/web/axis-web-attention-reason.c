/*
 * axis-web-attention-reason.c - the kinds of notice there are, and what an
 * ended notice says of why it ended
 * SPDX-License-Identifier: AGPL-3.0-or-later
 *
 * See web/axis-web-attention-reason.h.  Each kind has a function that makes
 * its sentence from an AxisAttentionEnd.  The words are those of the
 * notices and their pages.  A sentence that names a thing names it as the
 * probe read it now; without a probe, or when the probe did not answer, it
 * says "this disk" and the like, and the notice's own sentence, which the
 * event carries in "text", names it.
 */

#include "web/axis-web-attention-reason.h"

#include <string.h>

/* ── Probes ─────────────────────────────────────────────────────── */

/* A disk, by its id: its name and its state (online, read_only, offline,
 * mismatch). */
#define PROBE_DISK "SELECT name, state FROM volume WHERE id = $1::bigint"

/* A download client: its name, and "off" when it is switched off, else its
 * state (unchecked, ok, unreachable, refused, failing). */
#define PROBE_CLIENT "SELECT name, CASE WHEN NOT enabled THEN 'off' ELSE state END FROM download_client" \
	" WHERE id = $1::bigint"

/* An indexer, as a download client. */
#define PROBE_INDEXER "SELECT name, CASE WHEN NOT enabled THEN 'off' ELSE state END FROM indexer_source" \
	" WHERE id = $1::bigint"

/* An indexer and its key: "key" when one is set. */
#define PROBE_INDEXER_KEY "SELECT s.name, CASE WHEN NOT s.enabled THEN 'off' WHEN EXISTS (SELECT 1 FROM" \
	" indexer_source_secret k WHERE k.source_id = s.id) THEN 'key' ELSE s.state END FROM indexer_source s" \
	" WHERE s.id = $1::bigint"

/* An indexer and its capabilities: "read" when the last reading of them
 * found nothing wrong. */
#define PROBE_INDEXER_CAPS "SELECT name, CASE WHEN NOT enabled THEN 'off' WHEN caps_problem IS NULL THEN 'read'" \
	" ELSE 'unread' END FROM indexer_source WHERE id = $1::bigint"

/* A media server's connection: "ok" when its last check worked. */
#define PROBE_SERVER "SELECT coalesce(nullif(server_name, ''), server_kind), CASE WHEN last_error IS NULL THEN 'ok'" \
	" ELSE 'failing' END FROM compat_state WHERE id = $1::bigint"

/* A conversion run: its number, which names it ("the conversion run 12"),
 * and its state. */
#define PROBE_RUN "SELECT id::text, state FROM conversion_run WHERE id = $1::bigint"

/* A migration's connection. */
#define PROBE_CONNECTION "SELECT nullif(name, ''), app FROM arr_source WHERE id = $1::bigint"

/* A worker, by the name its notice's sentence gave, and $2 the second the
 * notice was told: "refused" and "paused" when it has that notice now,
 * "heard" when it was heard from in the last two minutes, "back" when it was
 * heard from after the notice was told (it was told only once the worker had
 * been silent for AXIS_ATTENTION_WORKER_WAIT_S, ten minutes, and more), and
 * "quiet" when it has not been heard from for a day (Axis takes it as
 * switched off for good, AXIS_ATTENTION_WORKER_GONE_S). */
#define PROBE_WORKER "SELECT name, CASE WHEN revoked_at IS NOT NULL THEN 'revoked'" \
	" WHEN refused_protocol IS NOT NULL THEN 'refused' WHEN paused_at IS NOT NULL THEN 'paused'" \
	" WHEN last_seen_at >= now() - interval '2 minutes' THEN 'heard'" \
	" WHEN last_seen_at > to_timestamp($2::bigint) - interval '10 minutes' THEN 'back'" \
	" WHEN last_seen_at < now() - interval '1 day' THEN 'quiet' ELSE 'other' END FROM worker WHERE name = $1"

/* ── Words ──────────────────────────────────────────────────────── */

/* "The disk Attic", or "This disk" when its name is not known.  @what is
 * the thing's word, lower case. */
static gchar *
thing(
	const AxisAttentionEnd *end,
	const gchar            *what
){
	if (end->probed && !end->gone && end->name != NULL && *end->name != '\0')
		return g_strdup_printf("the %s %s", what, end->name);
	return g_strdup_printf("this %s", what);
}

/* @words with @what in the place of its one "%s" (not a format: a name may
 * hold a '%'), and its first letter in upper case. */
static gchar *
fill(
	const gchar *words,
	const gchar *what
){
	const gchar *at = strstr(words, "%s");
	gchar *text = at != NULL ? g_strdup_printf("%.*s%s%s", (gint)(at - words), words, what, at + 2) : g_strdup(words);

	text[0] = g_ascii_toupper(text[0]);
	return text;
}

static gchar *
say_thing(
	const AxisAttentionEnd *end,
	const gchar            *what,
	const gchar            *words
){
	g_autofree gchar *named = thing(end, what);

	return fill(words, named);
}

static gboolean
state_is(
	const AxisAttentionEnd *end,
	const gchar            *state
){
	return end->probed && !end->gone && g_strcmp0(end->state, state) == 0;
}

static gboolean
is_many(const AxisAttentionEnd *end)
{
	return end->subject == NULL || *end->subject == '\0';
}

/* ── The kinds ──────────────────────────────────────────────────── */

typedef gchar *(*ReasonFunc)(const AxisAttentionEnd *end);

/* The disks.  Each sentence is true however the disk's notice ended: a disk
 * that is no longer in Axis says so, and a state that does not tell why says
 * what the notice said, as no longer so. */
static gchar *
disk_gone(void)
{
	return g_strdup("The disk was removed from Axis.");
}

static gboolean
disk_usable(const AxisAttentionEnd *end)
{
	return state_is(end, "online") || state_is(end, "read_only");
}

static gchar *
volume_offline(const AxisAttentionEnd *end)
{
	if (end->probed && end->gone)
		return disk_gone();
	if (disk_usable(end))
		return say_thing(end, "disk", "%s is online again.");
	if (state_is(end, "mismatch"))
		return say_thing(end, "disk", "%s is no longer offline, but Axis does not recognise what is at its path.");
	return say_thing(end, "disk", "Axis no longer counts %s as offline for 10 minutes or more.");
}

static gchar *
volume_mismatch(const AxisAttentionEnd *end)
{
	if (end->probed && end->gone)
		return disk_gone();
	if (disk_usable(end))
		return say_thing(end, "disk", "Axis recognises %s at its path again.");
	if (state_is(end, "offline"))
		return say_thing(end, "disk", "%s is offline now.");
	return say_thing(end, "disk", "Axis no longer finds something it does not recognise at the path of %s.");
}

static gchar *
volume_low_space(const AxisAttentionEnd *end)
{
	if (end->probed && end->gone)
		return disk_gone();
	/* Not "no longer almost full": a smaller share in Settings ends it too. */
	if (disk_usable(end))
		return say_thing(end, "disk", "%s has at least the free space set in Settings now.");
	return say_thing(end, "disk", "Axis no longer counts %s as almost full.");
}

static gchar *
volume_read_only(const AxisAttentionEnd *end)
{
	if (end->probed && end->gone)
		return disk_gone();
	if (state_is(end, "online"))
		return say_thing(end, "disk", "%s is mounted read-write again.");
	return say_thing(end, "disk", "Axis no longer finds %s mounted read-only while it may write to it.");
}

static gchar *
volume_marker(const AxisAttentionEnd *end)
{
	if (end->probed && end->gone)
		return disk_gone();
	return say_thing(end, "disk", "Axis no longer reports that it could not write its marker file on %s.");
}

/* A download client, and an indexer: "ok" is the state of one whose last
 * contact worked. */
static gchar *
client_failing(const AxisAttentionEnd *end)
{
	if (end->probed && end->gone)
		return g_strdup("The download client was deleted.");
	if (state_is(end, "ok"))
		return say_thing(end, "download client", "%s answers again.");
	if (state_is(end, "off"))
		return say_thing(end, "download client", "%s is switched off.");
	return say_thing(end, "download client", "Axis no longer finds %s not working for long enough to need you.");
}

static gchar *
download_stuck(const AxisAttentionEnd *end)
{
	if (end->probed && end->gone)
		return g_strdup("The download client was deleted.");
	return say_thing(end, "download client", "No finished download at %s has been unable to be imported for 10 "
		"minutes or more.");
}

static gchar *
compat_failing(const AxisAttentionEnd *end)
{
	if (end->probed && end->gone)
		return g_strdup("The media server is no longer in Axis.");
	if (state_is(end, "ok"))
		return say_thing(end, "media server", "Axis reaches %s again.");
	return say_thing(end, "media server", "Axis no longer finds %s unreached for 30 minutes or more.");
}

/*
 * The kinds whose notices are one each, up to five, and one for them all
 * beyond (AXIS_ATTENTION_MAX_OF_A_KIND).  A notice for many that ended
 * because the notices are one each again says so (@split).  A notice about
 * one thing that ended while the board has the one for many (@grouped) may
 * have been counted into it, or may have mended: what the probe read says
 * which, where there is one; otherwise the sentence says only what is true
 * either way, that one notice counts them all now, never that this one's
 * thing is among them.
 */

#define INDEXERS_FAILING_FEWER "Five or fewer indexers are not working now, and each has a notice of its own."
#define INDEXERS_FAILING_MORE "More than five indexers are not working now, and one notice counts them all."

static gchar *
indexer_failing(const AxisAttentionEnd *end)
{
	if (is_many(end))
		return g_strdup(end->split ? INDEXERS_FAILING_FEWER : "No indexer is counted as not working any more.");
	if (end->probed && end->gone)
		return g_strdup("The indexer was deleted.");
	if (state_is(end, "ok"))
		return say_thing(end, "indexer", "%s answers again.");
	if (state_is(end, "off"))
		return say_thing(end, "indexer", "%s is switched off.");
	if (end->grouped)
		return g_strdup(INDEXERS_FAILING_MORE);
	return say_thing(end, "indexer", "Axis no longer counts %s among the indexers that are not working.");
}

static gchar *
indexer_held(const AxisAttentionEnd *end)
{
	if (end->probed && end->gone)
		return g_strdup("The indexer was deleted.");
	if (state_is(end, "off"))
		return say_thing(end, "indexer", "%s is switched off.");
	if (end->probed)
		return say_thing(end, "indexer", "Axis asks %s again.");
	return say_thing(end, "indexer", "Axis no longer holds back %s.");
}

#define INDEXERS_NO_KEY_FEWER "Five or fewer indexers lack their API key now, and each has a notice of its own."
#define INDEXERS_NO_KEY_MORE "More than five indexers lack their API key now, and one notice counts them all."

static gchar *
indexer_no_key(const AxisAttentionEnd *end)
{
	if (is_many(end))
		return g_strdup(end->split ? INDEXERS_NO_KEY_FEWER : "No indexer lacks an API key that it needs any more.");
	if (end->probed && end->gone)
		return g_strdup("The indexer was deleted.");
	if (state_is(end, "off"))
		return say_thing(end, "indexer", "%s is switched off.");
	if (state_is(end, "key"))
		return say_thing(end, "indexer", "%s has its API key now.");
	if (state_is(end, "ok"))
		return say_thing(end, "indexer", "%s works without an API key.");
	if (end->grouped)
		return g_strdup(INDEXERS_NO_KEY_MORE);
	return say_thing(end, "indexer", "%s no longer lacks an API key that it needs.");
}

#define INDEXERS_CAPS_FEWER "Five or fewer indexers have capabilities that Axis could not read now, and each has a " \
	"notice of its own."
#define INDEXERS_CAPS_MORE "More than five indexers have capabilities that Axis could not read now, and one notice " \
	"counts them all."

static gchar *
indexer_caps(const AxisAttentionEnd *end)
{
	if (is_many(end))
		return g_strdup(end->split ? INDEXERS_CAPS_FEWER :
			"Axis no longer counts an indexer whose capabilities it could not read.");
	if (end->probed && end->gone)
		return g_strdup("The indexer was deleted.");
	if (state_is(end, "off"))
		return say_thing(end, "indexer", "%s is switched off.");
	if (state_is(end, "read"))
		return say_thing(end, "indexer", "Axis reads what %s can be searched by now.");
	if (end->grouped)
		return g_strdup(INDEXERS_CAPS_MORE);
	return say_thing(end, "indexer", "Axis no longer counts %s among the indexers whose capabilities it could not "
		"read.");
}

static gchar *
conversion_provable(const AxisAttentionEnd *end)
{
	if (is_many(end))
		return g_strdup(end->split ? "Five or fewer conversion profile versions wait to be proved now, and each has a "
			"notice of its own." : "No conversion profile version waits for you to prove it any more.");
	if (end->grouped)
		return g_strdup("More than five conversion profile versions wait to be proved now, and one notice counts them "
			"all.");
	return g_strdup("The conversion profile version no longer waits for you to prove it.");
}

static gchar *
conversion_trial_rejected(const AxisAttentionEnd *end)
{
	if (is_many(end))
		return g_strdup(end->split ? "Five or fewer conversion profile versions have rejected trials now, and each has "
			"a notice of its own." : "No conversion profile version has a rejected trial that holds it back any more.");
	if (end->grouped)
		return g_strdup("More than five conversion profile versions have rejected trials now, and one notice counts "
			"them all.");
	return g_strdup("No rejected trial holds the conversion profile version back any more.");
}

#define RUNS_FEWER "Five or fewer conversion runs are paused or ready now, and each has a notice of its own."
#define RUNS_MORE "More than five conversion runs are paused or ready now, and one notice counts them all."

static gchar *
conversion_run(const AxisAttentionEnd *end)
{
	if (end->split)
		return g_strdup(RUNS_FEWER);
	return g_strdup("No conversion run is paused, or ready and not started, any more.");
}

static gboolean
run_ended(const AxisAttentionEnd *end)
{
	return state_is(end, "finished") || state_is(end, "cancelled") || state_is(end, "failed");
}

/* A run's notice that ended while the run is still paused, or ready: it is
 * counted with the others, or no longer waits for a person in a way Axis
 * tells (its notice of one, or none). */
static gchar *
run_still_waits(const AxisAttentionEnd *end)
{
	if (end->grouped)
		return g_strdup(RUNS_MORE);
	return say_thing(end, "conversion run", "Axis no longer counts %s among the runs that wait for you.");
}

static gchar *
conversion_paused(const AxisAttentionEnd *end)
{
	if (end->probed && end->gone)
		return g_strdup("The conversion run is no longer in Axis.");
	if (state_is(end, "running") || state_is(end, "idle"))
		return say_thing(end, "conversion run", "%s was resumed.");
	if (run_ended(end))
		return say_thing(end, "conversion run", "%s has ended.");
	if (state_is(end, "paused") || !end->probed)
		return run_still_waits(end);
	return say_thing(end, "conversion run", "%s is no longer paused.");
}

static gchar *
conversion_ready(const AxisAttentionEnd *end)
{
	if (end->probed && end->gone)
		return g_strdup("The conversion run is no longer in Axis.");
	if (state_is(end, "running") || state_is(end, "idle"))
		return say_thing(end, "conversion run", "%s was started.");
	if (state_is(end, "paused"))
		return say_thing(end, "conversion run", "%s was started, and is paused now.");
	if (run_ended(end))
		return say_thing(end, "conversion run", "%s has ended.");
	if (state_is(end, "ready") || !end->probed)
		return run_still_waits(end);
	return say_thing(end, "conversion run", "%s no longer waits to be started.");
}

/* A details provider's subject is its name: TMDb's and TheTVDB's, as their
 * pages call them. */
static const gchar *
provider_label(const gchar *subject)
{
	if (g_strcmp0(subject, "tmdb") == 0)
		return "TMDb";
	if (g_strcmp0(subject, "tvdb") == 0)
		return "TheTVDB";
	return "this details provider";
}

static gchar *
meta_refused(const AxisAttentionEnd *end)
{
	return g_strdup_printf("Axis no longer finds that %s refuses its key.", provider_label(end->subject));
}

static gchar *
meta_no_key(const AxisAttentionEnd *end)
{
	return g_strdup_printf("Axis no longer lacks a key that it needs for %s.", provider_label(end->subject));
}

/* A worker's notice is for many (its subject is ""), and names the worker
 * when there is one: the probe reads it by that name. */
static gchar *worker_name(const gchar *text);

static gchar *
worker_silent(const AxisAttentionEnd *end)
{
	if (end->probed && end->gone) {
		g_autofree gchar *name = worker_name(end->text);

		if (name != NULL)
			return g_strdup_printf("The worker %s is no longer in Axis.", name);
		return g_strdup("The worker is no longer in Axis.");
	}
	if (state_is(end, "revoked"))
		return say_thing(end, "worker", "%s was revoked.");
	/* Each of these is a notice of its own. */
	if (state_is(end, "refused"))
		return say_thing(end, "worker", "%s is refused now: it runs another version of Axis than this server.");
	if (state_is(end, "paused"))
		return say_thing(end, "worker", "%s is paused now, after its encoder crashed.");
	if (state_is(end, "heard"))
		return say_thing(end, "worker", "%s is heard from again.");
	if (state_is(end, "back"))
		return say_thing(end, "worker", "%s was heard from again.");
	if (state_is(end, "quiet"))
		return say_thing(end, "worker", "%s has not been heard from for more than a day, so Axis takes it as switched "
			"off for good.");
	if (end->probed && !end->gone)
		return say_thing(end, "worker", "Axis no longer counts %s as not heard from.");
	return g_strdup("Axis no longer counts any worker as not heard from.");
}

static gchar *
arr_waiting(const AxisAttentionEnd *end)
{
	if (end->probed && end->gone)
		return g_strdup("The connection of this migration was forgotten.");
	return say_thing(end, "connection", "No title migrated through %s waits for you to start searching any more.");
}

/* ── The catalogue ──────────────────────────────────────────────── */

typedef struct
{
	AxisAttentionKind  info;
	ReasonFunc         reason;	/* or */
	const gchar       *sentence;
} Kind;

/* Sorted by kind.  The sources' names are as they register them. */
static const Kind catalogue[] = {
	{ { "arr.forgotten_movies", "the migrations", NULL }, NULL,
	  "No movie of a forgotten connection waits for you to start searching any more." },
	{ { "arr.forgotten_series", "the migrations", NULL }, NULL,
	  "No series of a forgotten connection waits for you to start searching any more." },
	{ { "arr.waiting", "the migrations", PROBE_CONNECTION }, arr_waiting, NULL },
	{ { "client.failing", "the download clients", PROBE_CLIENT }, client_failing, NULL },
	{ { "compat.failing", "the media servers", PROBE_SERVER }, compat_failing, NULL },
	{ { "conversion.held", "the conversion work that is held", NULL }, NULL,
	  "Nothing waits for paused conversion work any more." },
	{ { "conversion.paused", "the conversion runs", PROBE_RUN }, conversion_paused, NULL },
	{ { "conversion.provable", "the conversion profile versions' trials", NULL }, conversion_provable, NULL },
	{ { "conversion.ready", "the conversion runs", PROBE_RUN }, conversion_ready, NULL },
	{ { "conversion.run", "the conversion runs", NULL }, conversion_run, NULL },
	{ { "conversion.trial_rejected", "the conversion profile versions' trials", NULL }, conversion_trial_rejected,
	  NULL },
	{ { "database.schema", "the schema check", NULL }, NULL, "The schema check no longer reports a difference." },
	{ { "download.leftovers", "the download folders' leftovers", NULL }, NULL,
	  "Axis counts nothing left in the download folders any more." },
	{ { "download.stuck", "the finished downloads", PROBE_CLIENT }, download_stuck, NULL },
	{ { "identify.doubt", "the links Axis is no longer sure of", NULL }, NULL,
	  "No folder that Axis linked by itself is in doubt any more." },
	{ { "identify.review", "what waits in Identify", NULL }, NULL,
	  "No movie or series folder waits for you to say which title it is any more." },
	{ { "import.blocked", "the imports", NULL }, NULL, "No import is blocked or partly done any more." },
	{ { "import.duplicates", "the duplicates", NULL }, NULL,
	  "No movie or episode has more than one file any more, at the last hourly count." },
	{ { "import.read_only", "the imports that wait", NULL }, NULL, "No import waits for Read-only storage any more." },
	{ { "indexer.caps", "the indexers' keys and capabilities", PROBE_INDEXER_CAPS }, indexer_caps, NULL },
	{ { "indexer.failing", "the indexers", PROBE_INDEXER }, indexer_failing, NULL },
	{ { "indexer.held", "the indexers Axis holds", PROBE_INDEXER }, indexer_held, NULL },
	{ { "indexer.no_key", "the indexers' keys and capabilities", PROBE_INDEXER_KEY }, indexer_no_key, NULL },
	{ { "job.failed", "the jobs that failed", NULL }, NULL, "The Jobs page lists no job that failed for good any more." },
	{ { "library.incomplete", "the library folders' last scans", NULL }, NULL,
	  "No library folder's last scan ended incomplete any more." },
	{ { "library.missing", "the files that were not found", NULL }, NULL,
	  "Axis no longer lists a file as missing or not found." },
	{ { "library.unread", "the files Axis could not read", NULL }, NULL,
	  "Axis no longer lists a file that it could not read." },
	{ { "library.unscanned", "the library folders' scans", NULL }, NULL,
	  "Every library folder has been completely scanned now." },
	{ { "meta.no_key", "the details providers' keys", NULL }, meta_no_key, NULL },
	{ { "meta.refused", "the details providers", NULL }, meta_refused, NULL },
	{ { "movies.attention", "the movies", NULL }, NULL, "No movie needs attention any more, at the last count." },
	{ { "movies.hand_failed", "the movies' grabs by hand", NULL }, NULL,
	  "No movie waits for you to choose another release by hand any more." },
	{ { "outbound.down", "the outbound interface", NULL }, NULL,
	  "Axis no longer finds the outbound interface down for 10 minutes or more." },
	{ { "plugins.held", "the plugins", NULL }, NULL, "No action is held for a plugin's answer any more." },
	{ { "plugins.not_running", "the plugins", NULL }, NULL, "Every plugin that is switched on runs now." },
	{ { "plugins.parked", "the plugins", NULL }, NULL,
	  "No event of the last seven days is left undelivered to a plugin." },
	{ { "requests.not_added", "the approved requests", NULL }, NULL,
	  "No approved request is left that could not be added." },
	{ { "requests.portal_limit", "the request portal's limits", NULL }, NULL,
	  "Axis has not seen the request portal reach a limit in the last 24 hours." },
	{ { "requests.portal_peers_overlap", "the request portal's addresses", NULL }, NULL,
	  "The request portal and the trusted reverse proxies no longer share an address." },
	{ { "requests.waiting", "the requests", NULL }, NULL, "No request waits for approval any more." },
	{ { "sandbox.partial", "the helper programs' sandbox", NULL }, NULL,
	  "The sandbox is no longer in best effort with a required layer missing." },
	{ { "sandbox.refused", "the helper programs' sandbox", NULL }, NULL,
	  "Axis no longer finds helper programs held back by the sandbox." },
	{ { "tv.attention", "the series", NULL }, NULL, "No series needs attention any more, at the last count." },
	{ { "tv.hand_failed", "the series' grabs by hand", NULL }, NULL,
	  "No series waits for you to choose another release by hand any more." },
	{ { "tv.held", "the series", NULL }, NULL,
	  "No series has an episode that only a person can take any more, at the last count." },
	{ { "tv.new_source", "the numbering of new series", NULL }, NULL,
	  "New series no longer follow TMDb for want of a TheTVDB key." },
	{ { "volume.low_space", "the disks", PROBE_DISK }, volume_low_space, NULL },
	{ { "volume.marker", "the disks", PROBE_DISK }, volume_marker, NULL },
	{ { "volume.mismatch", "the disks", PROBE_DISK }, volume_mismatch, NULL },
	{ { "volume.offline", "the disks", PROBE_DISK }, volume_offline, NULL },
	{ { "volume.read_only", "the disks", PROBE_DISK }, volume_read_only, NULL },
	{ { "web.proxy", "the reverse proxies", NULL }, NULL, "Axis no longer suggests trusting a reverse proxy." },
	{ { "worker.built_in", "the workers", NULL }, NULL, "Axis no longer finds a problem with this server's own worker." },
	{ { "worker.paused", "the workers", NULL }, NULL, "No worker is paused after an encoder crash any more." },
	{ { "worker.refused", "the workers", NULL }, NULL,
	  "No worker is refused for running another version of Axis any more." },
	{ { "worker.silent", "the workers", PROBE_WORKER }, worker_silent, NULL },
	{ { "youtube.blocked", "what holds YouTube back", NULL }, NULL,
	  "Axis no longer finds YouTube switched on and unable to run." },
	{ { "youtube.failed", "the YouTube downloads", NULL }, NULL, "No failed YouTube download is left." }
};

static const Kind *
find(const gchar *kind)
{
	guint i;

	if (kind == NULL)
		return NULL;
	for (i = 0; i < G_N_ELEMENTS(catalogue); i++) {
		if (strcmp(catalogue[i].info.kind, kind) == 0)
			return &catalogue[i];
	}
	return NULL;
}

const AxisAttentionKind *
axis_attention_kinds(guint *n)
{
	static AxisAttentionKind *kinds = NULL;

	if (g_once_init_enter(&kinds)) {
		AxisAttentionKind *made = g_new(AxisAttentionKind, G_N_ELEMENTS(catalogue));
		guint i;

		for (i = 0; i < G_N_ELEMENTS(catalogue); i++)
			made[i] = catalogue[i].info;
		g_once_init_leave(&kinds, made);
	}
	*n = G_N_ELEMENTS(catalogue);
	return kinds;
}

const AxisAttentionKind *
axis_attention_kind_find(const gchar *kind)
{
	const Kind *found = find(kind);

	return found != NULL ? &found->info : NULL;
}

const gchar *
axis_attention_kind_group(const gchar *kind)
{
	if (g_strcmp0(kind, "conversion.paused") == 0 || g_strcmp0(kind, "conversion.ready") == 0)
		return "conversion.run";
	return kind;
}

/* A worker's name as its notice says it: "The worker <name> has not been
 * heard from for ..." (web/axis-web-workers.c), and a name of the form the
 * table keeps. */
static gchar *
worker_name(const gchar *text)
{
	static const gchar prefix[] = "The worker ";
	const gchar *end;
	g_autofree gchar *name = NULL;
	gsize i;

	if (text == NULL || !g_str_has_prefix(text, prefix))
		return NULL;
	end = strstr(text + strlen(prefix), " has not been heard from for ");
	if (end == NULL)
		return NULL;
	name = g_strndup(text + strlen(prefix), (gsize)(end - (text + strlen(prefix))));
	if (name[0] == '\0' || strlen(name) > 48 || !g_ascii_islower(name[0]))
		return NULL;
	for (i = 1; name[i] != '\0'; i++) {
		if (!(g_ascii_islower(name[i]) || g_ascii_isdigit(name[i]) || name[i] == '-'))
			return NULL;
	}
	return g_steal_pointer(&name);
}

gchar *
axis_attention_probe_key(
	const AxisAttentionKind *info,
	const gchar             *subject,
	guint64                  count,
	const gchar             *text
){
	gsize i;

	if (info == NULL || info->probe == NULL)
		return NULL;
	if (strcmp(info->kind, "worker.silent") == 0)
		return count == 1 ? worker_name(text) : NULL;
	/* The others read a row by its id. */
	if (subject == NULL || subject[0] == '\0' || strlen(subject) > 18)
		return NULL;
	for (i = 0; subject[i] != '\0'; i++) {
		if (!g_ascii_isdigit(subject[i]))
			return NULL;
	}
	return g_strdup(subject);
}

gchar *
axis_attention_reason(const AxisAttentionEnd *end)
{
	const Kind *kind;

	g_return_val_if_fail(end != NULL, NULL);

	kind = find(end->kind);
	if (kind == NULL)
		return g_strdup(AXIS_ATTENTION_REASON_FALLBACK);
	if (end->off)
		return g_strdup(AXIS_ATTENTION_REASON_OFF);
	if (kind->reason != NULL)
		return kind->reason(end);
	return g_strdup(kind->sentence);
}
