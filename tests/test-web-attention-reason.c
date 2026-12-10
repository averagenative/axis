/*
 * test-web-attention-reason.c - what an ended notice says of why it ended,
 * and the catalogue of the kinds of notice (ended-notice-says-why)
 * SPDX-License-Identifier: AGPL-3.0-or-later
 *
 * Spec scenarios of attention:
 *   An ended notice says why it ended / Back again, Deleted, Not known
 *     which, Switched off, Counted into one, A worker heard from again,
 *     Every kind has its own
 * Pure: no database.  The probes' statements, and the reasons the board
 * gives attention_tell(), run against a database in
 * tests/test-web-attention.c (/web-attention/told/reasons...).
 */

#include <string.h>

#include <glib.h>
#include <glib/gstdio.h>

#include "web/axis-web-attention-reason.h"

/* What is known of an ended notice, in short:
 *   "-"            nothing read (no probe, or it failed)
 *   "gone"         the probe found nothing: no longer in Axis
 *   "<state>"      the probe found it, with that state and @name
 *   "off"          its source is switched off
 *   "grouped"      the board has the kind's notice for many now
 *   "grouped:<state>"  that, and the probe found it with that state
 *   "split"        the kind's notices are one each now */
typedef struct
{
	const gchar *kind;
	const gchar *subject;
	guint64      count;
	const gchar *how;
	const gchar *name;
	const gchar *want;
} Case;

#define ATTIC_TEXT "The disk Attic has been offline for 25 minutes. The directory is no longer a mount point: the disk is " \
	"not mounted."
#define WORKER_TEXT "The worker attic-gpu has not been heard from for 13 minutes."
#define WORKERS_TEXT "3 workers have not been heard from for 12 minutes or longer."

static const Case cases[] = {
	{ "arr.forgotten_movies", "", 2, "-", NULL,
	  "No movie of a forgotten connection waits for you to start searching any more." },
	{ "arr.forgotten_series", "", 2, "-", NULL,
	  "No series of a forgotten connection waits for you to start searching any more." },
	{ "arr.waiting", "2", 4, "radarr", "Harbor films",
	  "No title migrated through the connection Harbor films waits for you to start searching any more." },
	{ "arr.waiting", "2", 4, "radarr", NULL,
	  "No title migrated through this connection waits for you to start searching any more." },
	{ "arr.waiting", "2", 4, "gone", NULL, "The connection of this migration was forgotten." },
	{ "client.failing", "1", 1, "ok", "Harbor", "The download client Harbor answers again." },
	{ "client.failing", "1", 1, "off", "Harbor", "The download client Harbor is switched off." },
	{ "client.failing", "1", 1, "gone", NULL, "The download client was deleted." },
	{ "client.failing", "1", 1, "unreachable", "Harbor",
	  "Axis no longer finds the download client Harbor not working for long enough to need you." },
	{ "client.failing", "1", 1, "-", NULL,
	  "Axis no longer finds this download client not working for long enough to need you." },
	{ "compat.failing", "1", 1, "ok", "Den", "Axis reaches the media server Den again." },
	{ "compat.failing", "1", 1, "failing", "Den", "Axis no longer finds the media server Den unreached for 30 minutes or more." },
	{ "compat.failing", "1", 1, "gone", NULL, "The media server is no longer in Axis." },
	{ "conversion.held", "", 3, "-", NULL, "Nothing waits for paused conversion work any more." },
	{ "conversion.paused", "12", 1, "running", "12", "The conversion run 12 was resumed." },
	{ "conversion.paused", "12", 1, "idle", "12", "The conversion run 12 was resumed." },
	{ "conversion.paused", "12", 1, "finished", "12", "The conversion run 12 has ended." },
	{ "conversion.paused", "12", 1, "ready", "12", "The conversion run 12 is no longer paused." },
	{ "conversion.paused", "12", 1, "paused", "12",
	  "Axis no longer counts the conversion run 12 among the runs that wait for you." },
	{ "conversion.paused", "12", 1, "-", NULL, "Axis no longer counts this conversion run among the runs that wait for you." },
	{ "conversion.paused", "12", 1, "gone", NULL, "The conversion run is no longer in Axis." },
	{ "conversion.paused", "12", 1, "grouped", NULL,
	  "More than five conversion runs are paused or ready now, and one notice counts them all." },
	{ "conversion.paused", "12", 1, "grouped:paused", "12",
	  "More than five conversion runs are paused or ready now, and one notice counts them all." },
	{ "conversion.paused", "12", 1, "grouped:running", "12", "The conversion run 12 was resumed." },
	{ "conversion.provable", "", 6, "split", NULL,
	  "Five or fewer conversion profile versions wait to be proved now, and each has a notice of its own." },
	{ "conversion.provable", "", 6, "-", NULL, "No conversion profile version waits for you to prove it any more." },
	{ "conversion.provable", "7", 1, "grouped", NULL,
	  "More than five conversion profile versions wait to be proved now, and one notice counts them all." },
	{ "conversion.provable", "7", 1, "-", NULL, "The conversion profile version no longer waits for you to prove it." },
	{ "conversion.ready", "12", 1, "running", "12", "The conversion run 12 was started." },
	{ "conversion.ready", "12", 1, "paused", "12", "The conversion run 12 was started, and is paused now." },
	{ "conversion.ready", "12", 1, "ready", "12",
	  "Axis no longer counts the conversion run 12 among the runs that wait for you." },
	{ "conversion.ready", "12", 1, "grouped:ready", "12",
	  "More than five conversion runs are paused or ready now, and one notice counts them all." },
	{ "conversion.ready", "12", 1, "grouped:idle", "12", "The conversion run 12 was started." },
	{ "conversion.ready", "12", 1, "cancelled", "12", "The conversion run 12 has ended." },
	{ "conversion.ready", "12", 1, "listing", "12", "The conversion run 12 no longer waits to be started." },
	{ "conversion.ready", "12", 1, "gone", NULL, "The conversion run is no longer in Axis." },
	{ "conversion.run", "", 7, "grouped", NULL, "No conversion run is paused, or ready and not started, any more." },
	{ "conversion.run", "", 7, "split", NULL,
	  "Five or fewer conversion runs are paused or ready now, and each has a notice of its own." },
	{ "conversion.run", "", 7, "-", NULL, "No conversion run is paused, or ready and not started, any more." },
	{ "conversion.trial_rejected", "", 6, "split", NULL,
	  "Five or fewer conversion profile versions have rejected trials now, and each has a notice of its own." },
	{ "conversion.trial_rejected", "", 6, "-", NULL,
	  "No conversion profile version has a rejected trial that holds it back any more." },
	{ "conversion.trial_rejected", "7", 2, "grouped", NULL, "More than five conversion profile versions have rejected "
	  "trials now, and one notice counts them all." },
	{ "conversion.trial_rejected", "7", 2, "-", NULL,
	  "No rejected trial holds the conversion profile version back any more." },
	{ "database.schema", "", 2, "-", NULL, "The schema check no longer reports a difference." },
	{ "download.leftovers", "", 9, "-", NULL, "Axis counts nothing left in the download folders any more." },
	{ "download.stuck", "1", 2, "ok", "Harbor",
	  "No finished download at the download client Harbor has been unable to be imported for 10 minutes or more." },
	{ "download.stuck", "1", 2, "gone", NULL, "The download client was deleted." },
	{ "identify.doubt", "", 1, "-", NULL, "No folder that Axis linked by itself is in doubt any more." },
	{ "identify.review", "", 2, "-", NULL,
	  "No movie or series folder waits for you to say which title it is any more." },
	{ "import.blocked", "", 3, "-", NULL, "No import is blocked or partly done any more." },
	{ "import.duplicates", "", 4, "-", NULL,
	  "No movie or episode has more than one file any more, at the last hourly count." },
	{ "import.read_only", "", 1, "-", NULL, "No import waits for Read-only storage any more." },
	{ "indexer.caps", "3", 1, "read", "Gull", "Axis reads what the indexer Gull can be searched by now." },
	{ "indexer.caps", "3", 1, "unread", "Gull",
	  "Axis no longer counts the indexer Gull among the indexers whose capabilities it could not read." },
	{ "indexer.caps", "3", 1, "off", "Gull", "The indexer Gull is switched off." },
	{ "indexer.caps", "3", 1, "gone", NULL, "The indexer was deleted." },
	{ "indexer.caps", "3", 1, "grouped", NULL,
	  "More than five indexers have capabilities that Axis could not read now, and one notice counts them all." },
	{ "indexer.caps", "3", 1, "grouped:read", "Gull", "Axis reads what the indexer Gull can be searched by now." },
	{ "indexer.caps", "", 6, "split", NULL, "Five or fewer indexers have capabilities that Axis could not read now, and "
	  "each has a notice of its own." },
	{ "indexer.caps", "", 6, "-", NULL, "Axis no longer counts an indexer whose capabilities it could not read." },
	{ "indexer.failing", "3", 1, "ok", "Gull", "The indexer Gull answers again." },
	{ "indexer.failing", "3", 1, "off", "Gull", "The indexer Gull is switched off." },
	{ "indexer.failing", "3", 1, "gone", NULL, "The indexer was deleted." },
	{ "indexer.failing", "3", 1, "refused", "Gull",
	  "Axis no longer counts the indexer Gull among the indexers that are not working." },
	{ "indexer.failing", "3", 1, "grouped", NULL,
	  "More than five indexers are not working now, and one notice counts them all." },
	{ "indexer.failing", "3", 1, "grouped:refused", "Gull",
	  "More than five indexers are not working now, and one notice counts them all." },
	{ "indexer.failing", "3", 1, "grouped:ok", "Gull", "The indexer Gull answers again." },
	{ "indexer.failing", "3", 1, "grouped:off", "Gull", "The indexer Gull is switched off." },
	{ "indexer.failing", "", 6, "grouped", NULL, "No indexer is counted as not working any more." },
	{ "indexer.failing", "", 6, "split", NULL,
	  "Five or fewer indexers are not working now, and each has a notice of its own." },
	{ "indexer.failing", "", 6, "-", NULL, "No indexer is counted as not working any more." },
	{ "indexer.held", "3", 1, "ok", "Gull", "Axis asks the indexer Gull again." },
	{ "indexer.held", "3", 1, "off", "Gull", "The indexer Gull is switched off." },
	{ "indexer.held", "3", 1, "gone", NULL, "The indexer was deleted." },
	{ "indexer.held", "3", 1, "-", NULL, "Axis no longer holds back this indexer." },
	{ "indexer.no_key", "3", 1, "key", "Gull", "The indexer Gull has its API key now." },
	{ "indexer.no_key", "3", 1, "ok", "Gull", "The indexer Gull works without an API key." },
	{ "indexer.no_key", "3", 1, "off", "Gull", "The indexer Gull is switched off." },
	{ "indexer.no_key", "3", 1, "gone", NULL, "The indexer was deleted." },
	{ "indexer.no_key", "3", 1, "failing", "Gull", "The indexer Gull no longer lacks an API key that it needs." },
	{ "indexer.no_key", "3", 1, "grouped", NULL,
	  "More than five indexers lack their API key now, and one notice counts them all." },
	{ "indexer.no_key", "3", 1, "grouped:key", "Gull", "The indexer Gull has its API key now." },
	{ "indexer.no_key", "", 6, "split", NULL,
	  "Five or fewer indexers lack their API key now, and each has a notice of its own." },
	{ "indexer.no_key", "", 6, "-", NULL, "No indexer lacks an API key that it needs any more." },
	{ "job.failed", "", 2, "-", NULL, "The Jobs page lists no job that failed for good any more." },
	{ "library.incomplete", "", 1, "-", NULL, "No library folder's last scan ended incomplete any more." },
	{ "library.missing", "", 3, "-", NULL, "Axis no longer lists a file as missing or not found." },
	{ "library.unread", "", 3, "-", NULL, "Axis no longer lists a file that it could not read." },
	{ "library.unscanned", "", 1, "-", NULL, "Every library folder has been completely scanned now." },
	{ "meta.no_key", "tmdb", 1, "-", NULL, "Axis no longer lacks a key that it needs for TMDb." },
	{ "meta.no_key", "tvdb", 1, "-", NULL, "Axis no longer lacks a key that it needs for TheTVDB." },
	{ "meta.refused", "tvdb", 1, "-", NULL, "Axis no longer finds that TheTVDB refuses its key." },
	{ "meta.refused", "example", 1, "-", NULL, "Axis no longer finds that this details provider refuses its key." },
	{ "movies.attention", "", 4, "-", NULL, "No movie needs attention any more, at the last count." },
	{ "movies.hand_failed", "", 1, "-", NULL, "No movie waits for you to choose another release by hand any more." },
	{ "outbound.down", "", 1, "-", NULL, "Axis no longer finds the outbound interface down for 10 minutes or more." },
	{ "plugins.held", "", 1, "-", NULL, "No action is held for a plugin's answer any more." },
	{ "plugins.not_running", "", 1, "-", NULL, "Every plugin that is switched on runs now." },
	{ "plugins.parked", "", 2, "-", NULL, "No event of the last seven days is left undelivered to a plugin." },
	{ "requests.not_added", "", 1, "-", NULL, "No approved request is left that could not be added." },
	{ "requests.portal_limit", "", 2, "-", NULL,
	  "Axis has not seen the request portal reach a limit in the last 24 hours." },
	{ "requests.portal_peers_overlap", "", 1, "-", NULL,
	  "The request portal and the trusted reverse proxies no longer share an address." },
	{ "requests.waiting", "", 2, "-", NULL, "No request waits for approval any more." },
	{ "sandbox.partial", "", 1, "-", NULL, "The sandbox is no longer in best effort with a required layer missing." },
	{ "sandbox.refused", "", 1, "-", NULL, "Axis no longer finds helper programs held back by the sandbox." },
	{ "tv.attention", "", 4, "-", NULL, "No series needs attention any more, at the last count." },
	{ "tv.hand_failed", "", 1, "-", NULL, "No series waits for you to choose another release by hand any more." },
	{ "tv.held", "", 1, "-", NULL,
	  "No series has an episode that only a person can take any more, at the last count." },
	{ "tv.new_source", "", 1, "-", NULL, "New series no longer follow TMDb for want of a TheTVDB key." },
	{ "volume.low_space", "3", 1, "online", "Attic", "The disk Attic has at least the free space set in Settings now." },
	{ "volume.low_space", "3", 1, "offline", "Attic", "Axis no longer counts the disk Attic as almost full." },
	{ "volume.low_space", "3", 1, "gone", NULL, "The disk was removed from Axis." },
	{ "volume.marker", "3", 1, "online", "Attic",
	  "Axis no longer reports that it could not write its marker file on the disk Attic." },
	{ "volume.marker", "3", 1, "gone", NULL, "The disk was removed from Axis." },
	{ "volume.mismatch", "3", 1, "online", "Attic", "Axis recognises the disk Attic at its path again." },
	{ "volume.mismatch", "3", 1, "read_only", "Attic", "Axis recognises the disk Attic at its path again." },
	{ "volume.mismatch", "3", 1, "offline", "Attic", "The disk Attic is offline now." },
	{ "volume.mismatch", "3", 1, "gone", NULL, "The disk was removed from Axis." },
	{ "volume.mismatch", "3", 1, "-", NULL,
	  "Axis no longer finds something it does not recognise at the path of this disk." },
	{ "volume.offline", "3", 1, "online", "Attic", "The disk Attic is online again." },
	{ "volume.offline", "3", 1, "read_only", "Attic", "The disk Attic is online again." },
	{ "volume.offline", "3", 1, "mismatch", "Attic",
	  "The disk Attic is no longer offline, but Axis does not recognise what is at its path." },
	{ "volume.offline", "3", 1, "offline", "Attic", "Axis no longer counts the disk Attic as offline for 10 minutes or more." },
	{ "volume.offline", "3", 1, "gone", NULL, "The disk was removed from Axis." },
	{ "volume.offline", "3", 1, "-", NULL, "Axis no longer counts this disk as offline for 10 minutes or more." },
	{ "volume.read_only", "3", 1, "online", "Attic", "The disk Attic is mounted read-write again." },
	{ "volume.read_only", "3", 1, "read_only", "Attic",
	  "Axis no longer finds the disk Attic mounted read-only while it may write to it." },
	{ "volume.read_only", "3", 1, "gone", NULL, "The disk was removed from Axis." },
	{ "web.proxy", "", 1, "-", NULL, "Axis no longer suggests trusting a reverse proxy." },
	{ "worker.built_in", "", 1, "-", NULL, "Axis no longer finds a problem with this server's own worker." },
	{ "worker.paused", "", 1, "-", NULL, "No worker is paused after an encoder crash any more." },
	{ "worker.refused", "", 1, "-", NULL, "No worker is refused for running another version of Axis any more." },
	{ "worker.silent", "", 1, "heard", "attic-gpu", "The worker attic-gpu is heard from again." },
	{ "worker.silent", "", 1, "back", "attic-gpu", "The worker attic-gpu was heard from again." },
	{ "worker.silent", "", 1, "revoked", "attic-gpu", "The worker attic-gpu was revoked." },
	{ "worker.silent", "", 1, "refused", "attic-gpu",
	  "The worker attic-gpu is refused now: it runs another version of Axis than this server." },
	{ "worker.silent", "", 1, "paused", "attic-gpu", "The worker attic-gpu is paused now, after its encoder crashed." },
	{ "worker.silent", "", 1, "quiet", "attic-gpu", "The worker attic-gpu has not been heard from for more than a day, "
	  "so Axis takes it as switched off for good." },
	{ "worker.silent", "", 1, "other", "attic-gpu", "Axis no longer counts the worker attic-gpu as not heard from." },
	{ "worker.silent", "", 1, "gone", NULL, "The worker attic-gpu is no longer in Axis." },
	{ "worker.silent", "", 3, "-", NULL, "Axis no longer counts any worker as not heard from." },
	{ "youtube.blocked", "", 1, "-", NULL, "Axis no longer finds YouTube switched on and unable to run." },
	{ "youtube.failed", "", 2, "-", NULL, "No failed YouTube download is left." },
	/* Whatever the kind, a source switched off with its module. */
	{ "volume.offline", "3", 1, "off", NULL, AXIS_ATTENTION_REASON_OFF },
	{ "tv.attention", "", 4, "off", NULL, AXIS_ATTENTION_REASON_OFF },
	/* A kind that has no sentence of its own. */
	{ "podcast.stalled", "", 1, "-", NULL, AXIS_ATTENTION_REASON_FALLBACK }
};

/* @c as the board would give it. */
static void
end_of(
	const Case       *c,
	AxisAttentionEnd *end
){
	memset(end, 0, sizeof(*end));
	end->kind = c->kind;
	end->subject = c->subject;
	end->count = c->count;
	end->text = strcmp(c->kind, "worker.silent") == 0 ? (c->count == 1 ? WORKER_TEXT : WORKERS_TEXT) : ATTIC_TEXT;
	/* "off" is a probe's word of a download client or an indexer too: the
	 * module's is only for a kind whose probe never says it. */
	if (strcmp(c->how, "off") == 0 && c->name == NULL) {
		end->off = TRUE;
	} else if (strcmp(c->how, "grouped") == 0) {
		end->grouped = TRUE;
	} else if (g_str_has_prefix(c->how, "grouped:")) {
		end->grouped = TRUE;
		end->probed = TRUE;
		end->state = c->how + strlen("grouped:");
		end->name = c->name;
	} else if (strcmp(c->how, "split") == 0) {
		end->split = TRUE;
	} else if (strcmp(c->how, "gone") == 0) {
		end->probed = TRUE;
		end->gone = TRUE;
	} else if (strcmp(c->how, "-") != 0) {
		end->probed = TRUE;
		end->state = c->how;
		end->name = c->name;
	}
}

/* Spec (attention): the reason of each kind, in each way it can end that
 * Axis can tell. */
static void
test_every_kind(void)
{
	g_autoptr(GHashTable) tested = g_hash_table_new(g_str_hash, g_str_equal);
	const AxisAttentionKind *kinds;
	guint n;
	guint i;

	for (i = 0; i < G_N_ELEMENTS(cases); i++) {
		AxisAttentionEnd end;
		g_autofree gchar *got = NULL;

		end_of(&cases[i], &end);
		got = axis_attention_reason(&end);
		if (strcmp(got, cases[i].want) != 0)
			g_error("%s (%s, %s): \"%s\", not \"%s\"", cases[i].kind, cases[i].subject, cases[i].how, got,
				cases[i].want);
		g_hash_table_add(tested, (gpointer)cases[i].kind);
	}
	kinds = axis_attention_kinds(&n);
	for (i = 0; i < n; i++) {
		if (!g_hash_table_contains(tested, kinds[i].kind))
			g_error("the reason of %s is not tested", kinds[i].kind);
	}
}

/* Spec (attention): Every kind has its own.  However a notice of a kind in
 * the catalogue ended, as far as Axis can tell, its reason is its own and
 * never the fallback: a sentence, in plain words, with nothing left to fill
 * in. */
static void
test_own_sentence(void)
{
	static const gchar *const hows[] = { "-", "gone", "ok", "off", "online", "offline", "grouped", "split", "heard" };
	const AxisAttentionKind *kinds;
	guint n;
	guint i;
	guint k;

	kinds = axis_attention_kinds(&n);
	g_assert_cmpuint(n, >, 50);
	for (i = 0; i < n; i++) {
		for (k = 0; k < G_N_ELEMENTS(hows); k++) {
			static const gchar *const subjects[] = { "", "3" };
			guint s;

			for (s = 0; s < G_N_ELEMENTS(subjects); s++) {
				Case c = { kinds[i].kind, subjects[s], 1, hows[k], "Attic", NULL };
				AxisAttentionEnd end;
				g_autofree gchar *got = NULL;
				const gchar *p;

				end_of(&c, &end);
				got = axis_attention_reason(&end);
				if (strcmp(got, AXIS_ATTENTION_REASON_FALLBACK) == 0)
					g_error("%s (%s, %s) has no sentence of its own", kinds[i].kind, subjects[s], hows[k]);
				g_assert_true(g_ascii_isupper(got[0]));
				g_assert_true(g_str_has_suffix(got, "."));
				g_assert_null(strstr(got, "%"));
				g_assert_null(strstr(got, "  "));
				for (p = got; *p != '\0'; p++)
					g_assert_true(g_ascii_isprint(*p));
			}
		}
	}
}

/* A kind added later without a sentence ends with the fallback, and a source
 * switched off says so for any kind of the catalogue. */
static void
test_fallback(void)
{
	AxisAttentionEnd end;
	g_autofree gchar *unknown = NULL;
	g_autofree gchar *off = NULL;

	memset(&end, 0, sizeof(end));
	end.kind = "podcast.stalled";
	end.subject = "";
	end.count = 1;
	end.text = "A podcast stalled.";
	unknown = axis_attention_reason(&end);
	g_assert_cmpstr(unknown, ==, "This no longer applies.");
	end.kind = "import.blocked";
	end.off = TRUE;
	off = axis_attention_reason(&end);
	g_assert_cmpstr(off, ==, "Axis no longer looks for this: the module it belongs to is switched off.");
}

/* The conversion runs' notices of one run and for many are counted as one
 * kind; every other kind is its own. */
static void
test_kind_group(void)
{
	g_assert_cmpstr(axis_attention_kind_group("conversion.paused"), ==, "conversion.run");
	g_assert_cmpstr(axis_attention_kind_group("conversion.ready"), ==, "conversion.run");
	g_assert_cmpstr(axis_attention_kind_group("conversion.run"), ==, "conversion.run");
	g_assert_cmpstr(axis_attention_kind_group("indexer.failing"), ==, "indexer.failing");
	g_assert_cmpstr(axis_attention_kind_group("podcast.stalled"), ==, "podcast.stalled");
}

/* What a probe reads a thing by. */
static void
test_probe_key(void)
{
	static const struct
	{
		const gchar *kind;
		const gchar *subject;
		guint64      count;
		const gchar *text;
		const gchar *want;
	} keys[] = {
		{ "volume.offline", "3", 1, ATTIC_TEXT, "3" },
		{ "volume.offline", "", 1, ATTIC_TEXT, NULL },
		{ "volume.offline", "3a", 1, ATTIC_TEXT, NULL },
		{ "indexer.failing", "", 7, "7 indexers are not working. The others still answer.", NULL },
		{ "indexer.failing", "12", 1, "The indexer Gull refused its API key.", "12" },
		{ "worker.silent", "", 1, WORKER_TEXT, "attic-gpu" },
		{ "worker.silent", "", 3, WORKERS_TEXT, NULL },
		/* Not a name of the form the table keeps. */
		{ "worker.silent", "", 1, "The worker Attic has not been heard from for 13 minutes.", NULL },
		{ "worker.silent", "", 1, "The worker  has not been heard from for 13 minutes.", NULL },
		{ "worker.silent", "", 1, "The worker attic gpu has not been heard from for 13 minutes.", NULL },
		{ "worker.silent", "", 1, "A worker went quiet.", NULL },
		/* No probe. */
		{ "tv.attention", "", 1, "1 series needs attention.", NULL },
		{ "meta.refused", "tmdb", 1, "TMDb refused the key Axis has.", NULL },
		{ "podcast.stalled", "3", 1, "A podcast stalled.", NULL }
	};
	guint i;

	for (i = 0; i < G_N_ELEMENTS(keys); i++) {
		g_autofree gchar *got = axis_attention_probe_key(axis_attention_kind_find(keys[i].kind), keys[i].subject,
			keys[i].count, keys[i].text);

		if (g_strcmp0(got, keys[i].want) != 0)
			g_error("the key of %s (%s, \"%s\") is \"%s\", not \"%s\"", keys[i].kind, keys[i].subject, keys[i].text,
				got != NULL ? got : "(none)", keys[i].want != NULL ? keys[i].want : "(none)");
	}
}

/* The catalogue: in the order of the kinds, each once, of the form a kind
 * has, from a source, and a probe that reads by $1. */
static void
test_catalogue_form(void)
{
	g_autoptr(GRegex) form = g_regex_new("^[a-z][a-z0-9_]*\\.[a-z0-9_.]+$", 0, 0, NULL);
	const AxisAttentionKind *kinds;
	guint n;
	guint i;

	kinds = axis_attention_kinds(&n);
	for (i = 0; i < n; i++) {
		g_assert_true(g_regex_match(form, kinds[i].kind, 0, NULL));
		g_assert_cmpuint(strlen(kinds[i].kind), <=, 63);
		g_assert_true(g_str_has_prefix(kinds[i].source, "the ") || g_str_has_prefix(kinds[i].source, "what "));
		g_assert_true(kinds[i].probe == NULL || strstr(kinds[i].probe, "$1") != NULL);
		g_assert_cmpstr(axis_attention_kind_find(kinds[i].kind)->source, ==, kinds[i].source);
		if (i > 0 && strcmp(kinds[i - 1].kind, kinds[i].kind) >= 0)
			g_error("the catalogue has %s after %s", kinds[i].kind, kinds[i - 1].kind);
	}
	g_assert_null(axis_attention_kind_find("podcast.stalled"));
	g_assert_null(axis_attention_kind_find(NULL));
}

/* ── The catalogue against the code ─────────────────────────────── */

/* The calls that make a notice of a kind written in them: the item's
 * constructor, the answer "not known yet", and the two helpers that pass a
 * kind on to the constructor (the workers' and the indexers'). */
static const gchar *const makers[] = { "axis_attention_item_new(", "axis_attention_not_known(", "worker_item(",
	"add_named(" };

/* Each string written in the arguments of each call of @call in @text, into
 * @found (literal -> file), when it has the form of a kind (@form). */
static void
scan_calls(
	const gchar *text,
	const gchar *call,
	GRegex      *form,
	const gchar *file,
	GHashTable  *found,
	gboolean     first_only
){
	const gchar *p = text;

	while ((p = strstr(p, call)) != NULL) {
		const gchar *q = p + strlen(call);
		gint depth = 1;
		gboolean taken = FALSE;

		if (p > text && (g_ascii_isalnum(p[-1]) || p[-1] == '_')) {
			p = q;
			continue;
		}
		while (*q != '\0' && depth > 0) {
			if (*q == '"') {
				const gchar *start = ++q;
				g_autofree gchar *literal = NULL;

				while (*q != '\0' && *q != '"') {
					if (*q == '\\' && q[1] != '\0')
						q++;
					q++;
				}
				literal = g_strndup(start, (gsize)(q - start));
				if (!taken && (form == NULL || g_regex_match(form, literal, 0, NULL))) {
					g_hash_table_insert(found, g_steal_pointer(&literal), g_strdup(file));
					taken = first_only;
				}
				if (*q != '\0')
					q++;
				continue;
			}
			if (*q == '\'') {
				q++;
				if (*q == '\\' && q[1] != '\0')
					q++;
				if (*q != '\0')
					q++;
				if (*q == '\'')
					q++;
				continue;
			}
			if (*q == '(')
				depth++;
			else if (*q == ')')
				depth--;
			q++;
		}
		p = q;
	}
}

/* Every .c file under @dir, into @files. */
static void
list_sources(
	const gchar *dir,
	GPtrArray   *files
){
	g_autoptr(GDir) handle = g_dir_open(dir, 0, NULL);
	const gchar *name;

	g_assert_nonnull(handle);
	while ((name = g_dir_read_name(handle)) != NULL) {
		g_autofree gchar *path = g_build_filename(dir, name, NULL);

		if (g_file_test(path, G_FILE_TEST_IS_DIR))
			list_sources(path, files);
		else if (g_str_has_suffix(name, ".c"))
			g_ptr_array_add(files, g_steal_pointer(&path));
	}
}

/* Spec (attention): Every kind has its own.  Every kind that a source in
 * src/ gives is in the catalogue, so that its end has a sentence of its own,
 * and the catalogue has no kind that no source gives; and each kind's source
 * is one that is registered by that name. */
static void
test_catalogue_against_sources(void)
{
	g_autoptr(GRegex) form = g_regex_new("^[a-z][a-z0-9_]*\\.[a-z0-9_.]+$", 0, 0, NULL);
	g_autoptr(GPtrArray) files = g_ptr_array_new_with_free_func(g_free);
	g_autoptr(GHashTable) given = g_hash_table_new_full(g_str_hash, g_str_equal, g_free, g_free);
	g_autoptr(GHashTable) sources = g_hash_table_new_full(g_str_hash, g_str_equal, g_free, g_free);
	const AxisAttentionKind *kinds;
	GHashTableIter iter;
	gpointer key;
	gpointer value;
	guint n;
	guint i;

	list_sources(AXIS_SOURCE_DIR "/src", files);
	g_assert_cmpuint(files->len, >, 100);
	for (i = 0; i < files->len; i++) {
		const gchar *path = g_ptr_array_index(files, i);
		g_autofree gchar *text = NULL;
		guint k;

		g_assert_true(g_file_get_contents(path, &text, NULL, NULL));
		for (k = 0; k < G_N_ELEMENTS(makers); k++)
			scan_calls(text, makers[k], form, path + strlen(AXIS_SOURCE_DIR "/"), given, FALSE);
		/* The name a source is registered with: the first string. */
		scan_calls(text, "axis_web_add_attention_source(", NULL, path + strlen(AXIS_SOURCE_DIR "/"), sources, TRUE);
	}
	/* The scan finds what it is for: the disks' kinds, the workers' through
	 * their helper, the indexers' through theirs. */
	g_assert_true(g_hash_table_contains(given, "volume.offline"));
	g_assert_true(g_hash_table_contains(given, "worker.paused"));
	g_assert_true(g_hash_table_contains(given, "indexer.no_key"));
	g_assert_true(g_hash_table_contains(given, "conversion.ready"));
	g_assert_true(g_hash_table_contains(sources, "the disks"));

	g_hash_table_iter_init(&iter, given);
	while (g_hash_table_iter_next(&iter, &key, &value)) {
		if (axis_attention_kind_find(key) == NULL)
			g_error("%s gives the kind %s, which is not in the catalogue of kinds"
				" (src/web/axis-web-attention-reason.c): its end would have no sentence of its own",
				(const gchar *)value, (const gchar *)key);
	}
	kinds = axis_attention_kinds(&n);
	for (i = 0; i < n; i++) {
		if (!g_hash_table_contains(given, kinds[i].kind))
			g_error("the catalogue of kinds has %s, which no source gives", kinds[i].kind);
		if (!g_hash_table_contains(sources, kinds[i].source))
			g_error("the catalogue has %s from \"%s\", and no source is registered by that name", kinds[i].kind,
				kinds[i].source);
	}
}

int
main(
	int    argc,
	char **argv
){
	g_test_init(&argc, &argv, NULL);

	g_test_add_func("/attention-reason/every-kind", test_every_kind);
	g_test_add_func("/attention-reason/own-sentence", test_own_sentence);
	g_test_add_func("/attention-reason/fallback", test_fallback);
	g_test_add_func("/attention-reason/kind-group", test_kind_group);
	g_test_add_func("/attention-reason/probe-key", test_probe_key);
	g_test_add_func("/attention-reason/catalogue-form", test_catalogue_form);
	g_test_add_func("/attention-reason/catalogue-against-sources", test_catalogue_against_sources);

	return g_test_run();
}
