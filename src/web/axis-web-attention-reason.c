/*
 * axis-web-attention-reason.c - the kinds of notice there are, and what an
 * ended notice says of why it ended
 * SPDX-License-Identifier: AGPL-3.0-or-later
 *
 * See web/axis-web-attention-reason.h.  Each kind has a function that makes
 * its sentence from an AxisAttentionEnd, or a fixed sentence.  The words are
 * a person's: short, in the present tense, with the thing named by its name
 * ("The disk Attic is online again, after 25 minutes offline.").  A sentence
 * names a thing by the name the probe read now, or else by the name the
 * notice named it by when it was last told; with neither, it says "the
 * disk" and the like and does not stand alone (*alone), so the notice's own
 * sentence goes with it.
 *
 * A measure is folded in only from what Axis recorded, never from the
 * notice's words: how long the problem lasted (AxisAttentionEnd.lasted_s,
 * rounded down, so that it is never longer than it was) and the number the
 * notice was last told with ("down from 4").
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

/* An import: what it is of (its title), and its state, "audio" while it
 * waits for its audio (add-region-rule). */
#define PROBE_IMPORT "SELECT title_label, CASE WHEN state = 'blocked' AND reason = 'audio_language' THEN 'audio'" \
	" ELSE state END FROM import WHERE id = $1::bigint"

/* A conversion run: its number, which names it ("the conversion run 12"),
 * and its state. */
#define PROBE_RUN "SELECT id::text, state FROM conversion_run WHERE id = $1::bigint"

/* A migration's connection: its name, and which application it reads
 * ("radarr", "sonarr"). */
#define PROBE_CONNECTION "SELECT nullif(name, ''), app FROM arr_source WHERE id = $1::bigint"

/* A book of the Books module, by its id: its title and first author, and
 * "filed" when it has a file in the library, "blocked" when an import of it
 * is blocked, "attention" when searches stopped finding it, else "other". */
#define PROBE_BOOK "SELECT t.title || coalesce(' by ' || (SELECT a.name FROM meta_book_credit c" \
	" JOIN meta_book_author a ON a.id = c.author_id WHERE c.title_id = t.id AND c.role = 'author'" \
	" ORDER BY c.position LIMIT 1), ''), CASE WHEN EXISTS (SELECT 1 FROM book_file f JOIN library_file lf" \
	" ON lf.id = f.file_id WHERE f.book_id = b.id AND lf.state = 'present') THEN 'filed'" \
	" WHEN EXISTS (SELECT 1 FROM import i WHERE i.module = 'books' AND i.owner_id = b.id AND i.state = 'blocked')" \
	" THEN 'blocked' WHEN b.attention IS NOT NULL THEN 'attention' ELSE 'other' END" \
	" FROM book b JOIN meta_title t ON t.id = b.title_id WHERE b.id = $1::bigint"

/* An album of the Music module, by its id: its title and artist credit, and
 * "grabbed" when a grab of it is open (a release was sent), "off" when Axis
 * does not look for it, else "other". */
#define PROBE_ALBUM "SELECT t.title || coalesce(' by ' || (SELECT string_agg(coalesce(c.credited, ar.name)" \
	" || coalesce(c.join_phrase, ''), '' ORDER BY c.position) FROM meta_music_credit c JOIN meta_music_artist ar" \
	" ON ar.id = c.artist_id WHERE c.title_id = t.id), ''), CASE WHEN EXISTS (SELECT 1 FROM music_grab g" \
	" WHERE g.album_id = a.id AND g.closed_at IS NULL) THEN 'grabbed' WHEN NOT a.get_missing THEN 'off'" \
	" ELSE 'other' END FROM music_album a JOIN meta_title t ON t.id = a.title_id WHERE a.id = $1::bigint"

/* An album whose download's import waited for a person (the Music module,
 * stage 1c), by the album's id: its name, and what became of its latest
 * grab ("held" while it still waits; "imported", "deleted" or
 * "not_imported" once closed so), or "off" or "other". */
#define PROBE_ALBUM_HELD "SELECT t.title || coalesce(' by ' || (SELECT string_agg(coalesce(c.credited, ar.name)" \
	" || coalesce(c.join_phrase, ''), '' ORDER BY c.position) FROM meta_music_credit c JOIN meta_music_artist ar" \
	" ON ar.id = c.artist_id WHERE c.title_id = t.id), ''), coalesce((SELECT CASE WHEN g.closed_at IS NULL" \
	" THEN 'held' WHEN g.close_reason IN ('imported', 'deleted', 'not_imported') THEN g.close_reason END" \
	" FROM music_grab g WHERE g.album_id = a.id ORDER BY g.id DESC LIMIT 1), CASE WHEN NOT a.get_missing" \
	" THEN 'off' ELSE 'other' END) FROM music_album a JOIN meta_title t ON t.id = a.title_id" \
	" WHERE a.id = $1::bigint"

/* An album filed without tags (the Music module, stage 1c's tags), by the
 * album's id: its name, and how the songs of its latest import were filed
 * ("tagged" when one has Axis's tags, "own" when one was filed as it came
 * with no reason, the setting "Write tags at import" off, "untagged" when
 * every one was filed without tags for a reason, "none" when no song is
 * recorded of an import). */
#define PROBE_ALBUM_UNTAGGED "SELECT t.title || coalesce(' by ' || (SELECT string_agg(coalesce(c.credited, ar.name)" \
	" || coalesce(c.join_phrase, ''), '' ORDER BY c.position) FROM meta_music_credit c JOIN meta_music_artist ar" \
	" ON ar.id = c.artist_id WHERE c.title_id = t.id), ''), (SELECT CASE WHEN count(*) = 0 THEN 'none'" \
	" WHEN count(*) FILTER (WHERE f.tags = 'axis') > 0 THEN 'tagged' WHEN count(*) FILTER (WHERE f.tags = 'own'" \
	" AND f.tags_note IS NULL) > 0 THEN 'own' ELSE 'untagged' END FROM music_file f WHERE f.album_id = a.id" \
	" AND f.import_id = (SELECT max(g.import_id) FROM music_file g WHERE g.album_id = a.id))" \
	" FROM music_album a JOIN meta_title t ON t.id = a.title_id WHERE a.id = $1::bigint"

/* A followed artist of the Music module (stage 5), by the follow's id: its
 * name, and "failing" while its reads at MusicBrainz fail, else "ok". */
#define PROBE_MUSIC_FOLLOW "SELECT ar.name, CASE WHEN f.failures > 0 THEN 'failing' ELSE 'ok' END" \
	" FROM music_follow f JOIN meta_music_artist ar ON ar.id = f.artist_id WHERE f.id = $1::bigint"

/* Soulseek's source (the Music module, stage 8), by the id of its one row.  It
 * has no name.  "off" when a person switched it off, "stopped" while the stop
 * stands, else "on". */
#define PROBE_SOULSEEK "SELECT NULL::text, CASE WHEN NOT coalesce((SELECT s.value = 'true'::jsonb FROM setting s" \
	" WHERE s.key = 'music.soulseek'), false) THEN 'off' WHEN x.stopped_at IS NOT NULL THEN 'stopped' ELSE 'on' END" \
	" FROM music_soulseek_source x WHERE x.id = $1::bigint"

/* A run of Fix tags (the Music module, stage 6), by its id.  It has no name.
 * "goes_on" while it does, "later" when another one began, or went on, after
 * it, else "over". */
#define PROBE_FIX_RUN "SELECT NULL::text, CASE WHEN r.state IN ('waiting', 'running') THEN 'goes_on'" \
	" WHEN EXISTS (SELECT 1 FROM music_tag_run n WHERE (coalesce(n.gone_on_at, n.confirmed_at), n.id) >" \
	" (coalesce(r.gone_on_at, r.confirmed_at), r.id)) THEN 'later' ELSE 'over' END" \
	" FROM music_tag_run r WHERE r.id = $1::bigint"

/* A file of an import folder of Books (stage 3), by its row's id: its path
 * within the folder, and its state (done, dismissed, gone, waiting, ...). */
#define PROBE_IMPORT_ITEM "SELECT path, state FROM book_import_item WHERE id = $1::bigint"

/* A folder of a Music folder that recognition is not sure of (the Music
 * module, stage 4), by its id: the folder in words, and its state, with
 * "second_copy" for one recognized as a second copy of an album that has
 * its songs, and "missed" for one the library's index no longer has. */
#define PROBE_DISK_UNIT "SELECT shown, CASE WHEN gone_at IS NOT NULL THEN 'missed'" \
	" WHEN state = 'sure' AND code = 'second_copy' THEN 'second_copy' ELSE state END" \
	" FROM music_disk_unit WHERE id = $1::bigint"

/* What was put into an import folder of Music (stage 4's second part), by
 * its id: its name there, and its state. */
#define PROBE_DROP "SELECT d.name, d.state FROM music_drop d WHERE d.id = $1::bigint"

/* The files of an import folder of Books that one look found more than
 * three of (stage 3), by the first one's id: the import folder's name. */
#define PROBE_IMPORT_GROUP "SELECT r.name, 'settled' FROM book_import_item i JOIN library_root r" \
	" ON r.id = i.root_id WHERE i.id = $1::bigint"

/* A followed series or author of the Books module (stages 4 and 5), by
 * the follow's id: its name, and its kind with "failing" while its reads at
 * Hardcover fail, else "ok" ("series:ok", "author:failing"). */
#define PROBE_FOLLOW "SELECT name, kind || CASE WHEN failures > 0 THEN ':failing' ELSE ':ok' END" \
	" FROM book_follow WHERE id = $1::bigint"

/* A direct source of the Books module (stage 6), by its row's id: its name,
 * and "off" when it is switched off, "ok" while it does not rest, else
 * "other". */
#define PROBE_BOOK_SOURCE "SELECT name, CASE WHEN NOT enabled THEN 'off' WHEN rest_reason IS NULL THEN 'ok' ELSE 'other'" \
	" END FROM book_source WHERE id = $1::bigint"

/* A book of the Books module, by its id, and what became of its latest
 * hand-over to an ingest folder (stage 2): "taken", "taken_back", "handed",
 * "not_taken", or "other" for none. */
#define PROBE_HANDOVER "SELECT t.title || coalesce(' by ' || (SELECT a.name FROM meta_book_credit c" \
	" JOIN meta_book_author a ON a.id = c.author_id WHERE c.title_id = t.id AND c.role = 'author'" \
	" ORDER BY c.position LIMIT 1), ''), coalesce((SELECT h.state FROM book_handover h WHERE h.book_id = b.id" \
	" ORDER BY h.id DESC LIMIT 1), 'other')" \
	" FROM book b JOIN meta_title t ON t.id = b.title_id WHERE b.id = $1::bigint"

/* A book of the Books module, by its id, and its EPUB copy (stage 2c):
 * "ready" when a file of it has one, "no_file" when it has no file, else
 * "other". */
#define PROBE_BOOK_COPY "SELECT t.title || coalesce(' by ' || (SELECT a.name FROM meta_book_credit c" \
	" JOIN meta_book_author a ON a.id = c.author_id WHERE c.title_id = t.id AND c.role = 'author'" \
	" ORDER BY c.position LIMIT 1), ''), CASE WHEN EXISTS (SELECT 1 FROM book_conversion v JOIN book_file f" \
	" ON f.id = v.book_file_id WHERE f.book_id = b.id AND v.state = 'ready') THEN 'ready'" \
	" WHEN NOT EXISTS (SELECT 1 FROM book_file f WHERE f.book_id = b.id) THEN 'no_file' ELSE 'other' END" \
	" FROM book b JOIN meta_title t ON t.id = b.title_id WHERE b.id = $1::bigint"

/* A worker, by its name, and $2 the second the notice was told: "refused"
 * and "paused" when it has that notice now, "heard" when it was heard from
 * in the last two minutes, "back" when it was heard from after the notice
 * was told (it was told only once the worker had been silent for
 * AXIS_ATTENTION_WORKER_WAIT_S, ten minutes, and more), and "quiet" when it
 * has not been heard from for a day (Axis takes it as switched off for good,
 * AXIS_ATTENTION_WORKER_GONE_S). */
#define PROBE_WORKER "SELECT name, CASE WHEN revoked_at IS NOT NULL THEN 'revoked'" \
	" WHEN refused_protocol IS NOT NULL THEN 'refused' WHEN paused_at IS NOT NULL THEN 'paused'" \
	" WHEN last_seen_at >= now() - interval '2 minutes' THEN 'heard'" \
	" WHEN last_seen_at > to_timestamp($2::bigint) - interval '10 minutes' THEN 'back'" \
	" WHEN last_seen_at < now() - interval '1 day' THEN 'quiet' ELSE 'other' END FROM worker WHERE name = $1"

/* ── Words ──────────────────────────────────────────────────────── */

/* A sentence: @format's words around the names given as arguments (a name
 * may hold a '%': it is never a format), with its first letter in upper
 * case. */
static gchar * G_GNUC_PRINTF(1, 2)
say(
	const gchar *format,
	...
){
	va_list args;
	gchar *text;

	va_start(args, format);
	text = g_strdup_vprintf(format, args);
	va_end(args);
	text[0] = g_ascii_toupper(text[0]);
	return text;
}

/* @words with @what in the place of its one "%s", or as they are when they
 * have none (not a format: @what may hold a '%'), and its first letter in
 * upper case. */
static gchar *
fill(
	const gchar *words,
	const gchar *what
){
	const gchar *at = strstr(words, "%s");
	gchar *text = at != NULL ? g_strdup_printf("%.*s%s%s", (gint)(at - words), words, what != NULL ? what : "", at + 2) :
		g_strdup(words);

	text[0] = g_ascii_toupper(text[0]);
	return text;
}

/* The name Axis knows the thing by: as the probe read it now, or else as the
 * notice named it when it was last told. */
static const gchar *
known_name(const AxisAttentionEnd *end)
{
	if (end->probed && !end->gone && end->name != NULL && *end->name != '\0')
		return end->name;
	if (end->told_name != NULL && *end->told_name != '\0')
		return end->told_name;
	return NULL;
}

/* "the disk Attic", or "the disk" when its name is not known, which the
 * notice's sentence must then name (*@alone).  @what is the thing's word,
 * lower case. */
static gchar *
thing(
	const AxisAttentionEnd *end,
	const gchar            *what,
	gboolean               *alone
){
	const gchar *name = known_name(end);

	if (name != NULL)
		return g_strdup_printf("the %s %s", what, name);
	*alone = FALSE;
	return g_strdup_printf("the %s", what);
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

/* ", after 25 minutes offline": how long the problem lasted, @how being
 * what it was ("offline", "of silence"), in the largest unit that fits and
 * rounded down; "" when Axis does not know, or it was less than a minute. */
static gchar *
after(
	const AxisAttentionEnd *end,
	const gchar            *how
){
	gint64 minutes = MAX(end->lasted_s, 0) / 60;

	if (minutes < 1)
		return g_strdup("");
	if (minutes < 120)
		return g_strdup_printf(", after %" G_GINT64_FORMAT " %s %s", minutes, minutes == 1 ? "minute" : "minutes", how);
	if (minutes < 48 * 60)
		return g_strdup_printf(", after %" G_GINT64_FORMAT " hours %s", minutes / 60, how);
	return g_strdup_printf(", after %" G_GINT64_FORMAT " days %s", minutes / (24 * 60), how);
}

/* ", down from 4": the number the notice was last told with, when it was
 * more than one; "" otherwise. */
static gchar *
down_from(const AxisAttentionEnd *end)
{
	if (end->count < 2)
		return g_strdup("");
	return g_strdup_printf(", down from %" G_GUINT64_FORMAT, end->count);
}

/* @words with the number in the place of its "%s" (down_from()). */
static gchar *
counted(
	const AxisAttentionEnd *end,
	const gchar            *words
){
	g_autofree gchar *down = down_from(end);

	return fill(words, down);
}

/* ── The kinds ──────────────────────────────────────────────────── */

typedef gchar *(*ReasonFunc)(const AxisAttentionEnd *end, gboolean *alone);

/* The disks.  Each sentence is true however the disk's notice ended: a disk
 * that is no longer in Axis says so, and a state that does not tell why says
 * what the notice said, as no longer so. */

static gboolean
disk_usable(const AxisAttentionEnd *end)
{
	return state_is(end, "online") || state_is(end, "read_only");
}

static gchar *
volume_offline(
	const AxisAttentionEnd *end,
	gboolean               *alone
){
	g_autofree gchar *disk = thing(end, "disk", alone);
	g_autofree gchar *lasted = after(end, "offline");

	if (end->probed && end->gone)
		return say("%s was removed from Axis.", disk);
	if (disk_usable(end))
		return say("%s is online again%s.", disk, lasted);
	if (state_is(end, "mismatch"))
		return say("%s is no longer offline, but Axis does not recognise what is at its path.", disk);
	/* Offline, and the notice ended: it was usable in between, or not
	 * recognised for a while, or a person moved it, and it is away again for
	 * less than the wait; which, Axis does not read. */
	return say("Axis no longer counts %s as offline for 10 minutes or more.", disk);
}

static gchar *
volume_mismatch(
	const AxisAttentionEnd *end,
	gboolean               *alone
){
	g_autofree gchar *disk = thing(end, "disk", alone);

	if (end->probed && end->gone)
		return say("%s was removed from Axis.", disk);
	if (disk_usable(end))
		return say("Axis recognises %s again.", disk);
	if (state_is(end, "offline"))
		return say("%s is no longer unrecognised: it is offline now.", disk);
	return say("%s is no longer unrecognised at its path.", disk);
}

static gchar *
volume_low_space(
	const AxisAttentionEnd *end,
	gboolean               *alone
){
	g_autofree gchar *disk = thing(end, "disk", alone);

	if (end->probed && end->gone)
		return say("%s was removed from Axis.", disk);
	/* Not "has room again": a smaller share in Settings ends it too. */
	if (disk_usable(end))
		return say("%s has as much free space as Settings asks for now.", disk);
	return say("Axis no longer finds %s almost full.", disk);
}

static gchar *
volume_read_only(
	const AxisAttentionEnd *end,
	gboolean               *alone
){
	g_autofree gchar *disk = thing(end, "disk", alone);

	if (end->probed && end->gone)
		return say("%s was removed from Axis.", disk);
	if (state_is(end, "online"))
		return say("%s is mounted read-write again.", disk);
	/* Still read-only, there and checked (else its notice is not known, and
	 * does not end): Axis writes nothing, so it is no notice. */
	if (state_is(end, "read_only"))
		return say("%s is still mounted read-only, but Read-only storage is on, so Axis writes nothing to it.", disk);
	return say("%s is no longer mounted read-only while Axis may write to it.", disk);
}

static gchar *
volume_marker(
	const AxisAttentionEnd *end,
	gboolean               *alone
){
	g_autofree gchar *disk = thing(end, "disk", alone);

	if (end->probed && end->gone)
		return say("%s was removed from Axis.", disk);
	return say("Axis no longer reports a problem with its marker file on %s.", disk);
}

/* An import held for its audio (add-region-rule): imported, dismissed, held
 * for something else, or gone; many: fewer now. */
static gchar *
import_audio(
	const AxisAttentionEnd *end,
	gboolean               *alone
){
	const gchar *name = known_name(end);
	g_autofree gchar *import = NULL;

	if (is_many(end))
		return counted(end, end->split ? "Five or fewer imports wait for their audio now%s, and each has its own "
			"notice." : "No import waits for you because of its audio now%s.");
	if (name == NULL)
		*alone = FALSE;
	import = name != NULL ? g_strdup_printf("the import of %s", name) : g_strdup("the import");
	if (end->grouped)
		return say("%s no longer has a notice of its own: more than five imports wait for their audio, and one "
			"notice counts them all.", import);
	if (end->probed && end->gone)
		return say("%s was removed.", import);
	if (state_is(end, "imported"))
		return say("%s is done.", import);
	if (state_is(end, "dismissed"))
		return say("%s was dismissed.", import);
	return say("%s no longer waits for its audio.", import);
}

/* A book (stage 1c of the Books module): filed, no longer blocked, or no
 * longer out of reach of the searches. */
static gchar *
books_attention(
	const AxisAttentionEnd *end,
	gboolean               *alone
){
	g_autofree gchar *book = thing(end, "book", alone);

	if (end->probed && end->gone)
		return say("%s was removed from Axis.", book);
	if (state_is(end, "filed"))
		return say("%s is in the library now.", book);
	return say("%s no longer needs attention.", book);
}

/* An album that needed attention (the Music module, stage 1b): its chosen
 * release gone, or searched twenty times without an acceptable release.  A
 * release of it sent, Axis no longer looking for it, or anything else that
 * ended it (another release chosen, another format profile). */
static gchar *
music_album(
	const AxisAttentionEnd *end,
	gboolean               *alone
){
	g_autofree gchar *album = thing(end, "album", alone);

	if (end->probed && end->gone)
		return say("%s was removed from Axis.", album);
	if (state_is(end, "grabbed"))
		return say("A release of %s was sent to a download client.", album);
	if (state_is(end, "off"))
		return say("Axis no longer looks for %s.", album);
	return say("%s no longer needs attention.", album);
}

/* An album whose download waited for a person (stage 1c): its songs filed,
 * the download deleted or refused, Axis no longer looking for it, or
 * anything else that ended it. */
static gchar *
music_held(
	const AxisAttentionEnd *end,
	gboolean               *alone
){
	g_autofree gchar *album = thing(end, "album", alone);

	if (end->probed && end->gone)
		return say("%s was removed from Axis.", album);
	if (state_is(end, "imported"))
		return say("The songs of the download that %s waited on were filed.", album);
	if (state_is(end, "deleted"))
		return say("The download that %s waited on was deleted.", album);
	if (state_is(end, "not_imported"))
		return say("The download that %s waited on was refused.", album);
	if (state_is(end, "off"))
		return say("Axis no longer looks for %s.", album);
	return say("%s no longer waits for you.", album);
}

/* An album whose last import filed every song without tags for a reason
 * (stage 1c's tags; the notice's subject is the album, its number the
 * import's): a later import filed songs with Axis's tags, or as they came
 * with the setting off, the songs are no longer recorded, the album was
 * removed, or anything else that ended it. */
static gchar *
music_untagged(
	const AxisAttentionEnd *end,
	gboolean               *alone
){
	g_autofree gchar *album = thing(end, "album", alone);

	if (end->probed && end->gone)
		return say("%s was removed from Axis.", album);
	if (state_is(end, "tagged"))
		return say("The latest songs of %s were filed with Axis's tags.", album);
	if (state_is(end, "own"))
		return say("The latest songs of %s were filed as they came, with \"Write tags at import\" off.", album);
	if (state_is(end, "none"))
		return say("The songs of %s that were filed without tags are no longer recorded.", album);
	return say("%s no longer needs a look for its tags.", album);
}

/* What was put into an import folder of Music that waited for a person
 * (stage 4's second part): filed, being filed, looked at again, left there
 * by the person's choice, or gone from the folder; many: fewer now. */
static gchar *
music_import_folder(
	const AxisAttentionEnd *end,
	gboolean               *alone
){
	const gchar *name = known_name(end);

	if (is_many(end))
		return counted(end, end->split ? "Three or fewer folders put into an import folder of Music wait for you "
			"now%s, and each has its own notice." : "Nothing put into an import folder of Music waits for you now%s.");
	if (name == NULL) {
		*alone = FALSE;
		name = "What was put into the import folder";
	}
	if (end->grouped)
		return say("%s no longer has a notice of its own: more of what was put into an import folder of Music waits "
			"for you, and one notice counts them all.", name);
	if (end->probed && end->gone)
		return say("%s is no longer in the import folder.", name);
	if (state_is(end, "filed"))
		return say("%s was filed into the library.", name);
	if (state_is(end, "importing"))
		return say("%s is being filed now.", name);
	if (state_is(end, "settling"))
		return say("Axis checks %s again.", name);
	if (state_is(end, "left"))
		return say("%s is left in the import folder, as you chose.", name);
	return say("%s no longer waits for you.", name);
}

/* A folder of a Music folder that waited for a person (stage 4): linked to
 * the album it is, not recognized (the person said it is none of these),
 * looked at again, or gone with its files; many: fewer now. */
static gchar *
music_on_disk(
	const AxisAttentionEnd *end,
	gboolean               *alone
){
	const gchar *name = known_name(end);
	g_autofree gchar *folder = NULL;

	if (is_many(end))
		return counted(end, end->split ? "Three or fewer album folders in Music wait for you now%s, and each has "
			"its own notice." : "No album folder in Music waits for you now%s.");
	if (name == NULL)
		*alone = FALSE;
	folder = name != NULL ? g_strdup_printf("the folder %s", name) : g_strdup("the folder");
	if (end->grouped)
		return say("%s no longer has a notice of its own: more album folders in Music wait for you, and one "
			"notice counts them all.", folder);
	if ((end->probed && end->gone) || state_is(end, "missed"))
		return say("%s is no longer in the library.", folder);
	if (state_is(end, "second_copy"))
		return say("%s is a second copy of an album that has its songs in another folder.", folder);
	if (state_is(end, "sure"))
		return say("%s is linked to its album now.", folder);
	if (state_is(end, "not_recognized"))
		return say("%s is listed as not recognized now.", folder);
	if (state_is(end, "pending"))
		return say("Axis checks %s again on its next pass.", folder);
	return say("%s no longer waits for you.", folder);
}

/* A followed artist whose reads failed (the Music module, stage 5): read
 * again, or no longer followed. */
static gchar *
music_follow(
	const AxisAttentionEnd *end,
	gboolean               *alone
){
	g_autofree gchar *artist = thing(end, "followed artist", alone);

	if (end->probed && end->gone)
		return say("%s is no longer followed.", artist);
	if (state_is(end, "ok"))
		return say("Axis read %s at MusicBrainz again.", artist);
	return say("%s no longer needs attention.", artist);
}

/* Soulseek was stopped (the Music module, stage 8): a person switched it on
 * again after the stop, or off. */
static gchar *
music_soulseek(
	const AxisAttentionEnd *end,
	gboolean               *alone
){
	(void)alone;
	if (state_is(end, "off"))
		return g_strdup("Search Soulseek was switched off.");
	if (state_is(end, "on"))
		return g_strdup("Soulseek was switched on again.");
	return g_strdup("Axis no longer tells you that Soulseek is stopped.");
}

/* The last run of Fix tags ended (the Music module, stage 6): another one
 * came, or a week passed. */
static gchar *
music_fix_run(
	const AxisAttentionEnd *end,
	gboolean               *alone
){
	(void)alone;
	if (end->probed && end->gone)
		return g_strdup("The record of that run of Fix tags is gone, with its album.");
	if (state_is(end, "later"))
		return g_strdup("A newer run of Fix tags began.");
	return g_strdup("That run of Fix tags is no longer new.");
}

/* Songs that were not as a run of Fix tags left them: they are again, a person
 * decided, or a week passed. */
static gchar *
music_fix_kept(
	const AxisAttentionEnd *end,
	gboolean               *alone
){
	(void)alone;
	if (end->probed && end->gone)
		return g_strdup("The record of that run of Fix tags is gone, with its album.");
	return g_strdup("Axis no longer tells you of songs that were not as that run of Fix tags left them.");
}

/* A run of Fix tags that waited for room, or for a setting. */
static gchar *
music_fix_paused(
	const AxisAttentionEnd *end,
	gboolean               *alone
){
	(void)alone;
	if (end->probed && end->gone)
		return g_strdup("The run of Fix tags that was paused is gone, with its album.");
	if (state_is(end, "goes_on"))
		return g_strdup("Fix tags is no longer paused, and its run goes on.");
	return g_strdup("The run of Fix tags that was paused is over.");
}

/* A book's file handed to an ingest folder and not taken (stage 2): taken
 * now, or taken back. */
static gchar *
books_handover(
	const AxisAttentionEnd *end,
	gboolean               *alone
){
	g_autofree gchar *book = thing(end, "book", alone);

	if (end->probed && end->gone)
		return say("%s was removed from Axis.", book);
	if (state_is(end, "taken"))
		return say("The library application took the file of %s.", book);
	if (state_is(end, "taken_back"))
		return say("The file of %s was taken back into the recycle folder.", book);
	return say("The file of %s no longer waits in an ingest folder.", book);
}

/* A followed series or author whose reads failed (stages 4 and 5): read
 * again, or no longer followed. */
static gchar *
books_follow(
	const AxisAttentionEnd *end,
	gboolean               *alone
){
	gboolean found = end->probed && !end->gone && end->state != NULL;
	const gchar *what = found && g_str_has_prefix(end->state, "series:") ? "followed series" :
		found && g_str_has_prefix(end->state, "author:") ? "followed author" : "followed series or author";
	g_autofree gchar *follow = thing(end, what, alone);

	if (end->probed && end->gone)
		return say("%s is no longer followed.", follow);
	if (found && g_str_has_suffix(end->state, ":ok"))
		return say("Axis read %s at Hardcover again.", follow);
	return say("%s no longer needs attention.", follow);
}

/* A direct source of Books that answered with a challenge, refused its key or
 * was not itself (stage 6): it answered again, a person changed it, or it was
 * switched off or removed. */
static gchar *
books_direct_source(
	const AxisAttentionEnd *end,
	gboolean               *alone
){
	g_autofree gchar *source = thing(end, "book source", alone);

	if (end->probed && end->gone)
		return say("%s was removed.", source);
	if (state_is(end, "off"))
		return say("%s is switched off.", source);
	if (state_is(end, "ok"))
		return say("Axis can ask %s again.", source);
	return say("%s no longer needs attention.", source);
}

/* A direct source of Books whose files or searches of the day were used up
 * while a book waited for it (stage 6): its day began, or no book waits any
 * more.  Its own kind, so that a person who dismissed this does not lose the
 * notice of a challenge. */
static gchar *
books_direct_source_used(
	const AxisAttentionEnd *end,
	gboolean               *alone
){
	g_autofree gchar *source = thing(end, "book source", alone);

	if (end->probed && end->gone)
		return say("%s was removed.", source);
	if (state_is(end, "off"))
		return say("%s is switched off.", source);
	return say("Axis can ask %s again, or no book waits for it now.", source);
}

/* A file of an import folder that waited for a person (stage 3): filed,
 * dismissed, gone from the folder, or looked at again. */
static gchar *
books_import_folder(
	const AxisAttentionEnd *end,
	gboolean               *alone
){
	g_autofree gchar *file = thing(end, "file", alone);

	if (end->probed && end->gone)
		return say("Axis no longer keeps a row for %s of the import folder.", file);
	if (state_is(end, "done"))
		return say("Axis filed %s from the import folder.", file);
	if (state_is(end, "dismissed"))
		return say("%s was dismissed: it stays in the import folder, and Axis leaves it alone while it is unchanged.",
			file);
	if (state_is(end, "gone"))
		return say("%s is no longer in the import folder.", file);
	if (state_is(end, "settling") || state_is(end, "checking") || state_is(end, "identifying") ||
	    state_is(end, "placing"))
		return say("Axis is looking at %s in the import folder again.", file);
	return say("%s in the import folder no longer waits for you.", file);
}

/* The files that one look of an import folder found more than three of
 * (stage 3): none of them waits for a person any more. */
static gchar *
books_import_folder_group(
	const AxisAttentionEnd *end,
	gboolean               *alone
){
	g_autofree gchar *folder = thing(end, "import folder", alone);

	if (end->probed && end->gone)
		return say("Axis no longer keeps the rows of the files found together in %s.", folder);
	return say("None of the files found together in %s waits for you now.", folder);
}

/* A book whose EPUB copy failed at its third strike (stage 2c): a copy made
 * now, or its file gone. */
static gchar *
books_convert(
	const AxisAttentionEnd *end,
	gboolean               *alone
){
	g_autofree gchar *book = thing(end, "book", alone);

	if (end->probed && end->gone)
		return say("%s was removed from Axis.", book);
	if (state_is(end, "ready"))
		return say("%s has an EPUB copy now.", book);
	if (state_is(end, "no_file"))
		return say("The file of %s is no longer in the library.", book);
	return say("The EPUB copy of %s no longer needs a look.", book);
}

/* A download client, and an indexer: "ok" is the state of one whose last
 * contact worked. */
static gchar *
client_failing(
	const AxisAttentionEnd *end,
	gboolean               *alone
){
	g_autofree gchar *client = thing(end, "download client", alone);
	g_autofree gchar *lasted = after(end, "down");

	if (end->probed && end->gone)
		return say("%s was deleted.", client);
	if (state_is(end, "ok"))
		return say("%s works again%s.", client, lasted);
	if (state_is(end, "off"))
		return say("%s is switched off.", client);
	/* It worked for a moment and fails again for less than the wait, or its
	 * address was taken away. */
	return say("%s no longer needs attention.", client);
}

static gchar *
download_stuck(
	const AxisAttentionEnd *end,
	gboolean               *alone
){
	g_autofree gchar *client = thing(end, "download client", alone);
	g_autofree gchar *down = down_from(end);

	if (end->probed && end->gone)
		return say("%s was deleted.", client);
	/* Imported, removed, or stuck for less than the wait. */
	return say("Axis counts no finished download at %s as stuck now%s.", client, down);
}

static gchar *
compat_failing(
	const AxisAttentionEnd *end,
	gboolean               *alone
){
	g_autofree gchar *server = thing(end, "media server", alone);
	g_autofree gchar *lasted = after(end, "out of reach");

	if (end->probed && end->gone)
		return say("%s was removed from Axis.", server);
	if (state_is(end, "ok"))
		return say("Axis reaches %s again%s.", server, lasted);
	return say("Axis no longer counts %s as out of reach for 30 minutes or more.", server);
}

/*
 * The kinds whose notices are one each, up to five, and one for them all
 * beyond (AXIS_ATTENTION_MAX_OF_A_KIND).  A notice for many that ended
 * because the notices are one each again says so (@split).  A notice about
 * one thing that ended while the board has the one for many (@grouped) may
 * have been counted into it, or may have mended: what the probe read says
 * which, where there is one; otherwise the sentence says only what is true
 * either way, that the thing has no notice of its own and one notice counts
 * them all now, never that this one's thing is among them.
 */

static gchar *
indexer_failing(
	const AxisAttentionEnd *end,
	gboolean               *alone
){
	g_autofree gchar *indexer = NULL;
	g_autofree gchar *lasted = NULL;

	if (is_many(end))
		return counted(end, end->split ? "Five or fewer indexers are not working now%s, and each has its own notice." :
			"Axis counts no indexer as not working now%s.");
	indexer = thing(end, "indexer", alone);
	lasted = after(end, "down");
	if (end->probed && end->gone)
		return say("%s was deleted.", indexer);
	if (state_is(end, "ok"))
		return say("%s works again%s.", indexer, lasted);
	if (state_is(end, "off"))
		return say("%s is switched off.", indexer);
	if (end->grouped)
		return say("%s no longer has a notice of its own: more than five indexers are not working, and one notice "
			"counts them all.", indexer);
	/* Held, without its key, or behind an outbound interface that is down:
	 * each is a notice of its own; or it worked for a moment. */
	return say("Axis no longer counts %s as not working.", indexer);
}

static gchar *
indexer_held(
	const AxisAttentionEnd *end,
	gboolean               *alone
){
	g_autofree gchar *indexer = thing(end, "indexer", alone);

	if (end->probed && end->gone)
		return say("%s was deleted.", indexer);
	if (state_is(end, "off"))
		return say("%s is switched off.", indexer);
	/* Switched on, and no notice: Axis does not hold it back. */
	if (end->probed)
		return say("Axis asks %s again.", indexer);
	return say("Axis no longer holds back %s.", indexer);
}

static gchar *
indexer_no_key(
	const AxisAttentionEnd *end,
	gboolean               *alone
){
	g_autofree gchar *indexer = NULL;

	if (is_many(end))
		return counted(end, end->split ? "Five or fewer indexers lack an API key now%s, and each has its own notice." :
			"No indexer lacks an API key that it needs now%s.");
	indexer = thing(end, "indexer", alone);
	if (end->probed && end->gone)
		return say("%s was deleted.", indexer);
	if (state_is(end, "off"))
		return say("%s is switched off.", indexer);
	if (state_is(end, "key"))
		return say("%s has its API key now.", indexer);
	if (state_is(end, "ok"))
		return say("%s works without an API key.", indexer);
	if (end->grouped)
		return say("%s no longer has a notice of its own: more than five indexers lack an API key, and one notice "
			"counts them all.", indexer);
	/* Switched on, no key, its last contact did not work, and no notice:
	 * its kind takes no key now, or is not known any more. */
	return say("%s is no longer missing an API key that it needs.", indexer);
}

static gchar *
indexer_caps(
	const AxisAttentionEnd *end,
	gboolean               *alone
){
	g_autofree gchar *indexer = NULL;

	if (is_many(end))
		return counted(end, end->split ? "Five or fewer indexers have capabilities that Axis could not read now%s, and "
			"each has its own notice." : "No indexer has capabilities that Axis could not read now%s.");
	indexer = thing(end, "indexer", alone);
	if (end->probed && end->gone)
		return say("%s was deleted.", indexer);
	if (state_is(end, "off"))
		return say("%s is switched off.", indexer);
	if (state_is(end, "read"))
		return say("Axis now knows what %s can be searched by.", indexer);
	if (end->grouped)
		return say("%s no longer has a notice of its own: more than five indexers have capabilities that Axis could "
			"not read, and one notice counts them all.", indexer);
	/* The notice about its key took over, or its kind has no capabilities to
	 * read now. */
	return say("Axis no longer warns about what %s can be searched by.", indexer);
}

static gchar *
conversion_provable(
	const AxisAttentionEnd *end,
	gboolean               *alone
){
	g_autofree gchar *version = NULL;

	if (is_many(end))
		return counted(end, end->split ? "Five or fewer conversion profile versions wait to be proved now%s, and each "
			"has its own notice." : "No conversion profile version waits for you to prove it now%s.");
	version = thing(end, "conversion profile version", alone);
	if (end->grouped)
		return say("%s no longer has a notice of its own: more than five conversion profile versions wait to be "
			"proved, and one notice counts them all.", version);
	/* Proved, a trial rejected (a notice of its own), a newer version of the
	 * profile, or fewer passed trials. */
	return say("%s no longer waits for you to prove it.", version);
}

static gchar *
conversion_trial_rejected(
	const AxisAttentionEnd *end,
	gboolean               *alone
){
	g_autofree gchar *version = NULL;

	if (is_many(end))
		return counted(end, end->split ? "Five or fewer conversion profile versions have rejected trials now%s, and "
			"each has its own notice." : "No conversion profile version is held back by a rejected trial now%s.");
	version = thing(end, "conversion profile version", alone);
	if (end->grouped)
		return say("%s no longer has a notice of its own: more than five conversion profile versions have rejected "
			"trials, and one notice counts them all.", version);
	/* Set aside, or a newer version of the profile: either way the trials
	 * hold nothing back. */
	if (end->count >= 2)
		return say("The %" G_GUINT64_FORMAT " rejected trials no longer hold back %s.", end->count, version);
	return say("The rejected trial no longer holds back %s.", version);
}

/* Approved, declined, withdrawn or at rest while Books is off: the request's
 * own page says which. */
static gchar *
requests_waiting_book(
	const AxisAttentionEnd *end,
	gboolean               *alone
){
	g_autofree gchar *book = NULL;

	if (is_many(end))
		return counted(end, end->split ? "Five or fewer requests for books wait for approval now%s, and each has its own "
			"notice." : "No request for a book waits for approval now%s.");
	book = thing(end, "book", alone);
	if (end->grouped)
		return say("%s no longer has a notice of its own: more than five requests for books wait for approval, and one "
			"notice counts them all.", book);
	return say("The request for %s no longer waits for approval.", book);
}

static gchar *
conversion_run(
	const AxisAttentionEnd *end,
	gboolean               *alone
){
	(void)alone;
	return counted(end, end->split ? "Five or fewer conversion runs are paused or ready now%s, and each has its own "
		"notice." : "No conversion run is paused or waiting to be started now%s.");
}

static gboolean
run_ended(const AxisAttentionEnd *end)
{
	return state_is(end, "finished") || state_is(end, "cancelled") || state_is(end, "failed");
}

/* A conversion run is named by its number, its subject. */
static gchar *
run_thing(
	const AxisAttentionEnd *end,
	gboolean               *alone
){
	if (is_many(end)) {
		*alone = FALSE;
		return g_strdup("the conversion run");
	}
	return g_strdup_printf("the conversion run %s", end->subject);
}

#define RUN_COUNTED "%s no longer has a notice of its own: more than five conversion runs are paused or ready, and " \
	"one notice counts them all."

static gchar *
conversion_paused(
	const AxisAttentionEnd *end,
	gboolean               *alone
){
	g_autofree gchar *run = run_thing(end, alone);

	if (end->probed && end->gone)
		return say("%s was removed.", run);
	if (state_is(end, "running") || state_is(end, "idle"))
		return say("%s was resumed.", run);
	if (run_ended(end))
		return say("%s has ended.", run);
	if (end->grouped && (state_is(end, "paused") || !end->probed))
		return say(RUN_COUNTED, run);
	if (state_is(end, "paused"))
		return say("%s is still paused, but Axis no longer counts it as waiting for you.", run);
	if (!end->probed)
		return say("Axis no longer counts %s as waiting for you.", run);
	return say("%s is no longer paused.", run);
}

static gchar *
conversion_ready(
	const AxisAttentionEnd *end,
	gboolean               *alone
){
	g_autofree gchar *run = run_thing(end, alone);

	if (end->probed && end->gone)
		return say("%s was removed.", run);
	if (state_is(end, "running") || state_is(end, "idle"))
		return say("%s was started.", run);
	if (state_is(end, "paused"))
		return say("%s was started, and is paused now.", run);
	if (run_ended(end))
		return say("%s has ended.", run);
	if (end->grouped && (state_is(end, "ready") || !end->probed))
		return say(RUN_COUNTED, run);
	/* Listed again lately: it is a notice again only after the wait. */
	if (state_is(end, "ready"))
		return say("%s is still ready, but Axis no longer counts it as waiting for you.", run);
	if (!end->probed)
		return say("Axis no longer counts %s as waiting for you.", run);
	return say("%s no longer waits to be started.", run);
}

/* A details provider's subject is its name: TMDb's and TheTVDB's, as their
 * pages call them, or %NULL for one that is not known here. */
static const gchar *
provider_label(const gchar *subject)
{
	if (g_strcmp0(subject, "tmdb") == 0)
		return "TMDb";
	if (g_strcmp0(subject, "tvdb") == 0)
		return "TheTVDB";
	return NULL;
}

static gchar *
meta_refused(
	const AxisAttentionEnd *end,
	gboolean               *alone
){
	const gchar *label = provider_label(end->subject);

	if (end->off) {
		*alone = label != NULL;
		return say("Axis no longer checks whether %s takes its key" AXIS_ATTENTION_REASON_OFF,
			label != NULL ? label : "the details provider");
	}
	if (label == NULL) {
		*alone = FALSE;
		return g_strdup("The details provider no longer refuses the key Axis has.");
	}
	/* A key it takes, or no key at all. */
	return say("%s no longer refuses the key Axis has.", label);
}

static gchar *
meta_no_key(
	const AxisAttentionEnd *end,
	gboolean               *alone
){
	const gchar *label = provider_label(end->subject);

	if (end->off) {
		*alone = label != NULL;
		return say("Axis no longer checks whether it has a key for %s" AXIS_ATTENTION_REASON_OFF,
			label != NULL ? label : "the details provider");
	}
	if (label == NULL) {
		*alone = FALSE;
		return g_strdup("A key is set for the details provider now, or Axis no longer needs one.");
	}
	/* TheTVDB is needed only while a series follows its numbering. */
	if (g_strcmp0(end->subject, "tvdb") == 0)
		return say("A %s key is set now, or no series follows %s's numbering any more.", label, label);
	return say("A %s key is set now, or Axis no longer needs one.", label);
}

static gboolean worker_name_valid(const gchar *name);
static gchar *worker_name(const gchar *text);

/* The name of the one worker a notice of silent workers was about: as the
 * probe read it, as recorded, or as its sentence gave it (a notice told
 * before names were recorded).  %NULL for a notice of many. */
static gchar *
silent_worker(const AxisAttentionEnd *end)
{
	const gchar *name = known_name(end);

	if (end->count != 1)
		return NULL;
	if (name != NULL)
		return g_strdup(name);
	return worker_name(end->text);
}

/* A worker's notice is for many (its subject is ""), and names the worker
 * when there is one: the probe reads it by that name. */
static gchar *
worker_silent(
	const AxisAttentionEnd *end,
	gboolean               *alone
){
	g_autofree gchar *name = silent_worker(end);
	g_autofree gchar *worker = NULL;
	g_autofree gchar *lasted = NULL;

	if (end->count != 1)
		return counted(end, "No worker counts as silent now%s.");
	if (name == NULL)
		*alone = FALSE;
	worker = name != NULL ? g_strdup_printf("the worker %s", name) : g_strdup("the worker");
	lasted = after(end, "of silence");
	if (end->probed && end->gone)
		return say("%s was removed from Axis.", worker);
	if (state_is(end, "revoked"))
		return say("%s was revoked.", worker);
	/* Each of these is a notice of its own. */
	if (state_is(end, "refused"))
		return say("%s is back, but is refused: it runs another version of Axis than this server.", worker);
	if (state_is(end, "paused"))
		return say("%s is paused now, after its encoder crashed.", worker);
	if (state_is(end, "heard"))
		return say("%s is back%s.", worker, lasted);
	if (state_is(end, "back"))
		return say("%s came back%s, but has not been heard from in the last 2 minutes.", worker, lasted);
	if (state_is(end, "quiet"))
		return say("%s has been silent for more than a day, so Axis takes it as switched off for good.", worker);
	return say("Axis no longer counts %s as silent.", worker);
}

/* A migration's connection: by its name, and the application it reads from
 * where the probe says which. */
static gchar *
arr_waiting(
	const AxisAttentionEnd *end,
	gboolean               *alone
){
	const gchar *name = known_name(end);
	g_autofree gchar *down = down_from(end);
	const gchar *app = NULL;
	const gchar *what = "title";

	if (end->probed && end->gone) {
		if (name == NULL) {
			*alone = FALSE;
			return g_strdup("The migration's connection was forgotten.");
		}
		return say("The connection %s was forgotten.", name);
	}
	if (state_is(end, "radarr")) {
		app = "Radarr";
		what = "movie";
	} else if (state_is(end, "sonarr")) {
		app = "Sonarr";
		what = "series";
	}
	/* A connection named as its application reads as the application, as
	 * on its page. */
	if (app != NULL && name != NULL && g_ascii_strcasecmp(name, app) == 0)
		name = NULL;
	/* As the notice says it: the connection's name after the application's,
	 * where it has one. */
	if (app != NULL && name != NULL)
		return say("No %s migrated from %s (%s) waits for you to start searching now%s.", what, app, name, down);
	if (app != NULL)
		return say("No %s migrated from %s waits for you to start searching now%s.", what, app, down);
	if (name != NULL)
		return say("No title migrated through the connection %s waits for you to start searching now%s.", name, down);
	*alone = FALSE;
	return say("No title migrated through the connection waits for you to start searching now%s.", down);
}

/* The outbound interface, from memory (web/axis-web-attention.c reads it):
 * "up", "unbound" when no binding is set, and "down" otherwise. */
static gchar *
outbound_down(
	const AxisAttentionEnd *end,
	gboolean               *alone
){
	g_autofree gchar *lasted = after(end, "down");

	(void)alone;
	if (state_is(end, "up"))
		return say("The outbound interface is up again%s.", lasted);
	if (state_is(end, "unbound"))
		return g_strdup("Axis no longer binds its connections to an outbound interface.");
	/* Up for a moment and down again, or a binding Axis no longer judges. */
	return g_strdup("Axis no longer counts the outbound interface as down for 10 minutes or more.");
}

/* The address the notice named is the only one that forwarded requests. */
static gchar *
web_proxy(
	const AxisAttentionEnd *end,
	gboolean               *alone
){
	const gchar *address = known_name(end);

	(void)alone;
	if (address != NULL)
		return say("Axis no longer suggests trusting %s as a reverse proxy.", address);
	return g_strdup("Axis no longer suggests trusting a reverse proxy.");
}

/* ── The catalogue ──────────────────────────────────────────────── */

/*
 * A kind: its information; its function, or its sentence, in which a "%s"
 * is the number it was last told with ("No import is blocked or partly done
 * now%s." with ", down from 3"); and what Axis no longer does when its
 * source is switched off, in which a "%s" is the thing the notice was about
 * ("the disk Attic"), named by @what, or for a notice of many by "the" and
 * @whats.  A function whose kind has no @off says it itself.
 */
typedef struct
{
	AxisAttentionKind  info;
	ReasonFunc         reason;	/* or */
	const gchar       *sentence;
	const gchar       *off;
	const gchar       *what;
	const gchar       *whats;
} Kind;

#define ALONE AXIS_ATTENTION_FORM_ALONE
#define NAMED AXIS_ATTENTION_FORM_NAMED

/* Sorted by kind.  The sources' names are as they register them. */
static const Kind catalogue[] = {
	{ { "arr.forgotten_movies", "the migrations", NULL, ALONE }, NULL,
	  "No movie from a forgotten connection waits for you to start its search now%s.",
	  "Axis no longer counts the movies from forgotten connections that wait for you", NULL, NULL },
	{ { "arr.forgotten_series", "the migrations", NULL, ALONE }, NULL,
	  "No series from a forgotten connection waits for you to start its search now%s.",
	  "Axis no longer counts the series from forgotten connections that wait for you", NULL, NULL },
	{ { "arr.waiting", "the migrations", PROBE_CONNECTION, NAMED }, arr_waiting, NULL,
	  "Axis no longer counts the titles migrated through %s that wait for you", "connection", NULL },
	{ { "books.attention", "the books", PROBE_BOOK, NAMED }, books_attention, NULL,
	  "Axis no longer checks whether %s needs attention", "book", NULL },
	{ { "books.convert", "the books", PROBE_BOOK_COPY, NAMED }, books_convert, NULL,
	  "Axis no longer checks whether %s has an EPUB copy", "book", NULL },
	{ { "books.converter", "the books", NULL, ALONE }, NULL,
	  "Axis's book converter works again, or no conversion waits for it now%s.",
	  "Axis no longer checks whether its book converter works", NULL, NULL },
	{ { "books.follow", "the books", PROBE_FOLLOW, NAMED }, books_follow, NULL,
	  "Axis no longer checks whether %s can be read at Hardcover", "followed series or author", NULL },
	{ { "books.handover", "the books", PROBE_HANDOVER, NAMED }, books_handover, NULL,
	  "Axis no longer checks whether the file it handed over for %s was taken", "book", NULL },
	{ { "books.import_folder", "the books", PROBE_IMPORT_ITEM, NAMED }, books_import_folder, NULL,
	  "Axis no longer checks whether %s in the import folder needs you", "file", NULL },
	{ { "books.import_folder_group", "the books", PROBE_IMPORT_GROUP, NAMED }, books_import_folder_group, NULL,
	  "Axis no longer checks whether the files found together in %s need you", "import folder", NULL },
	{ { "books.irc", "the books", NULL, ALONE }, NULL,
	  "The IRC source of books can be asked again, is switched off, or has nothing to do now.",
	  "Axis no longer checks whether the IRC source of books can be asked", NULL, NULL },
	{ { "books.mail", "the mail server for books", NULL, ALONE }, NULL,
	  "The mail server for Send to Kindle took a send or passed Check the server, or sending books is off.",
	  "Axis no longer checks the mail server for Send to Kindle", NULL, NULL },
	{ { "books.signin", "the books provider's sign-in", NULL, ALONE }, NULL,
	  "Axis is signed in to Hardcover again, or no longer needs to be.",
	  "Axis no longer checks its sign-in to Hardcover", NULL, NULL },
	{ { "books.source", "the books", PROBE_BOOK_SOURCE, NAMED }, books_direct_source, NULL,
	  "Axis no longer checks whether %s answers", "book source", NULL },
	{ { "books.source_used", "the books", PROBE_BOOK_SOURCE, NAMED }, books_direct_source_used, NULL,
	  "Axis no longer checks whether %s has files left today", "book source", NULL },
	{ { "books.unreadable", "the books provider's sign-in", NULL, ALONE }, NULL,
	  "Axis can read Hardcover's answers again.",
	  "Axis no longer checks whether it can read Hardcover's answers", NULL, NULL },
	{ { "client.failing", "the download clients", PROBE_CLIENT, NAMED }, client_failing, NULL,
	  "Axis no longer checks whether %s works", "download client", NULL },
	{ { "compat.failing", "the media servers", PROBE_SERVER, NAMED }, compat_failing, NULL,
	  "Axis no longer checks whether it reaches %s", "media server", NULL },
	{ { "conversion.held", "the conversion work that is held", NULL, ALONE }, NULL,
	  "No conversion job or run waits for you to resume conversion work now%s.",
	  "Axis no longer counts the conversion work that waits for you to resume it", NULL, NULL },
	{ { "conversion.paused", "the conversion runs", PROBE_RUN, ALONE }, conversion_paused, NULL,
	  "Axis no longer checks whether %s is paused", NULL, NULL },
	{ { "conversion.provable", "the conversion profile versions' trials", NULL, NAMED }, conversion_provable, NULL,
	  "Axis no longer tracks the proving of %s", "conversion profile version", "conversion profile versions" },
	{ { "conversion.ready", "the conversion runs", PROBE_RUN, ALONE }, conversion_ready, NULL,
	  "Axis no longer checks whether %s waits to be started", NULL, NULL },
	{ { "conversion.run", "the conversion runs", NULL, ALONE }, conversion_run, NULL,
	  "Axis no longer counts the conversion runs that are paused or ready", NULL, NULL },
	{ { "conversion.trial_rejected", "the conversion profile versions' trials", NULL, NAMED },
	  conversion_trial_rejected, NULL, "Axis no longer tracks the rejected trials of %s", "conversion profile version",
	  "conversion profile versions" },
	{ { "database.schema", "the schema check", NULL, ALONE }, NULL,
	  "The database schema check no longer reports a problem.", "Axis no longer reports the database schema check",
	  NULL, NULL },
	{ { "download.leftovers", "the download folders' leftovers", NULL, ALONE }, NULL,
	  "Axis counts no leftovers in the download folders now%s.",
	  "Axis no longer counts the leftovers in the download folders", NULL, NULL },
	{ { "download.stuck", "the finished downloads", PROBE_CLIENT, NAMED }, download_stuck, NULL,
	  "Axis no longer checks the finished downloads at %s", "download client", NULL },
	{ { "identify.doubt", "the links Axis is no longer sure of", NULL, ALONE }, NULL,
	  "No folder that Axis linked by itself is in doubt now%s.",
	  "Axis no longer counts the folders that it linked by itself and is no longer sure of", NULL, NULL },
	{ { "identify.review", "what waits in Identify", NULL, ALONE }, NULL,
	  "No movie or series folder waits for you to say which title it is now%s.",
	  "Axis no longer counts the folders that wait for you in Identify", NULL, NULL },
	{ { "import.audio", "the imports", PROBE_IMPORT, NAMED }, import_audio, NULL,
	  "Axis no longer checks whether %s waits for its audio", "import of", "imports" },
	{ { "import.blocked", "the imports", NULL, ALONE }, NULL, "No import is blocked or partly done now%s.",
	  "Axis no longer counts the imports that are blocked or partly done", NULL, NULL },
	{ { "import.duplicates", "the duplicates", NULL, ALONE }, NULL,
	  "No movie or episode has more than one file at the last hourly count%s.",
	  "Axis no longer counts the movies and episodes that have more than one file", NULL, NULL },
	{ { "import.read_only", "the imports that wait", NULL, ALONE }, NULL,
	  "No import waits because of Read-only storage now.",
	  "Axis no longer counts the imports that wait because of Read-only storage", NULL, NULL },
	{ { "indexer.caps", "the indexers' keys and capabilities", PROBE_INDEXER_CAPS, NAMED }, indexer_caps, NULL,
	  "Axis no longer tracks what %s can be searched by", "indexer", "indexers" },
	{ { "indexer.failing", "the indexers", PROBE_INDEXER, NAMED }, indexer_failing, NULL,
	  "Axis no longer tracks failures of %s", "indexer", "indexers" },
	{ { "indexer.held", "the indexers Axis holds", PROBE_INDEXER, NAMED }, indexer_held, NULL,
	  "Axis no longer tracks whether it holds back %s", "indexer", NULL },
	{ { "indexer.no_key", "the indexers' keys and capabilities", PROBE_INDEXER_KEY, NAMED }, indexer_no_key, NULL,
	  "Axis no longer tracks the missing API keys of %s", "indexer", "indexers" },
	{ { "job.failed", "the jobs that failed", NULL, ALONE }, NULL,
	  "No job that failed for good waits for you on the Jobs page now%s.",
	  "Axis no longer counts the jobs that failed for good", NULL, NULL },
	{ { "library.incomplete", "the library folders' last scans", NULL, ALONE }, NULL,
	  "No library folder's last scan is incomplete now%s.",
	  "Axis no longer counts the library folders whose last scan was incomplete", NULL, NULL },
	{ { "library.missing", "the files that were not found", NULL, ALONE }, NULL,
	  "No file in the library is listed as missing now%s.", "Axis no longer counts the files that were not found",
	  NULL, NULL },
	{ { "library.unread", "the files Axis could not read", NULL, ALONE }, NULL,
	  "No file in the library is listed as unreadable now%s.", "Axis no longer counts the files that it could not read",
	  NULL, NULL },
	{ { "library.unscanned", "the library folders' scans", NULL, ALONE }, NULL,
	  "No library folder is without a complete scan now%s.",
	  "Axis no longer counts the library folders that were never completely scanned", NULL, NULL },
	{ { "logs.unwritable", "the log files", NULL, ALONE }, NULL,
	  "Axis writes its log files again.",
	  "Axis no longer checks whether it can write its log files", NULL, NULL },
	{ { "meta.no_key", "the details providers' keys", NULL, NAMED }, meta_no_key, NULL, NULL, NULL, NULL },
	{ { "meta.refused", "the details providers", NULL, NAMED }, meta_refused, NULL, NULL, NULL, NULL },
	{ { "movies.attention", "the movies", NULL, ALONE }, NULL, "No movie needs attention at the last count%s.",
	  "Axis no longer counts the movies that need attention", NULL, NULL },
	{ { "movies.hand_failed", "the movies' grabs by hand", NULL, ALONE }, NULL,
	  "No movie waits for you to choose another release by hand now%s.",
	  "Axis no longer counts the movies whose release chosen by hand failed", NULL, NULL },
	{ { "music.chosen_release", "the albums", PROBE_ALBUM, NAMED }, music_album, NULL,
	  "Axis no longer checks whether the release chosen for %s is one of its own", "album", NULL },
	{ { "music.fix_album", "the runs of Fix tags", NULL, ALONE }, NULL,
	  "No album of that run of Fix tags is written in part now%s.",
	  "Axis no longer checks for albums that Fix tags wrote in part", NULL, NULL },
	{ { "music.fix_kept", "the runs of Fix tags", PROBE_FIX_RUN, ALONE }, music_fix_kept, NULL,
	  "Axis no longer checks whether songs are as Fix tags left them", NULL, NULL },
	{ { "music.fix_paused", "the runs of Fix tags", PROBE_FIX_RUN, ALONE }, music_fix_paused, NULL,
	  "Axis no longer checks whether Fix tags is paused", NULL, NULL },
	{ { "music.fix_run", "the runs of Fix tags", PROBE_FIX_RUN, ALONE }, music_fix_run, NULL,
	  "Axis no longer checks how the last run of Fix tags ended", NULL, NULL },
	{ { "music.follow", "the followed artists", PROBE_MUSIC_FOLLOW, NAMED }, music_follow, NULL,
	  "Axis no longer checks whether %s can be read at MusicBrainz", "followed artist", NULL },
	{ { "music.held", "the albums", PROBE_ALBUM_HELD, NAMED }, music_held, NULL,
	  "Axis no longer checks whether %s waits for you", "album", NULL },
	{ { "music.import_folder", "the music put into the import folders", PROBE_DROP, NAMED }, music_import_folder,
	  NULL, "Axis no longer asks you about %s in an import folder", "folder", "folders" },
	{ { "music.on_disk", "the album folders on disk", PROBE_DISK_UNIT, NAMED }, music_on_disk, NULL,
	  "Axis no longer asks you about %s", "album folder", "album folders" },
	{ { "music.rename_part", "the runs of Rename albums", NULL, ALONE }, NULL,
	  "That album is not one that Axis renamed in part now%s.",
	  "Axis no longer checks for albums that Axis renamed in part", NULL, NULL },
	{ { "music.soulseek", "the stop of Soulseek", PROBE_SOULSEEK, ALONE }, music_soulseek, NULL,
	  "Axis no longer checks whether Soulseek is stopped", NULL, NULL },
	{ { "music.unfound", "the albums", PROBE_ALBUM, NAMED }, music_album, NULL,
	  "Axis no longer checks whether %s needs attention", "album", NULL },
	{ { "music.unreadable", "the music provider's answers", NULL, ALONE }, NULL,
	  "Axis can read MusicBrainz's answers again.",
	  "Axis no longer checks whether it can read MusicBrainz's answers", NULL, NULL },
	{ { "music.untagged", "the albums", PROBE_ALBUM_UNTAGGED, NAMED }, music_untagged, NULL,
	  "Axis no longer checks whether %s was filed without tags", "album", NULL },
	{ { "outbound.down", "the outbound interface", NULL, ALONE }, outbound_down, NULL,
	  "Axis no longer checks the outbound interface", NULL, NULL },
	{ { "plugins.held", "the plugins", NULL, ALONE }, NULL, "No action is held for a plugin's answer now%s.",
	  "Axis no longer counts the actions held for a plugin's answer", NULL, NULL },
	{ { "plugins.not_running", "the plugins", NULL, ALONE }, NULL, "No plugin that is switched on fails to run now%s.",
	  "Axis no longer checks whether the plugins that are switched on run", NULL, NULL },
	{ { "plugins.parked", "the plugins", NULL, ALONE }, NULL,
	  "No plugin event from the last seven days is left undelivered now%s.",
	  "Axis no longer counts the events that could not be delivered to plugins", NULL, NULL },
	{ { "requests.no_defaults", "the defaults for requested titles", NULL, ALONE }, NULL,
	  "The defaults for requested titles are no longer missing.",
	  "Axis no longer checks the defaults for requested titles", NULL, NULL },
	{ { "requests.not_added", "the approved requests", NULL, ALONE }, NULL,
	  "No approved request is left waiting to be added now%s.",
	  "Axis no longer counts the approved requests that could not be added", NULL, NULL },
	{ { "requests.portal_limit", "the request portal's limits", NULL, ALONE }, NULL,
	  "Axis has not seen the request portal hit a limit in the last 24 hours.",
	  "Axis no longer watches the request portal's limits", NULL, NULL },
	{ { "requests.portal_peers_overlap", "the request portal's addresses", NULL, ALONE }, NULL,
	  "The request portal and the trusted reverse proxies no longer share an address.",
	  "Axis no longer checks the request portal's addresses", NULL, NULL },
	{ { "requests.waiting", "the requests", NULL, ALONE }, NULL, "No request waits for approval now%s.",
	  "Axis no longer counts the requests that wait for approval", NULL, NULL },
	{ { "requests.waiting_book", "the requests", NULL, NAMED }, requests_waiting_book, NULL,
	  "Axis no longer checks whether the request for %s waits for approval", "book", "books" },
	{ { "sandbox.partial", "the helper programs' sandbox", NULL, ALONE }, NULL,
	  "Axis no longer runs the helper programs in a partial sandbox.",
	  "Axis no longer checks whether the helper programs' sandbox is partial", NULL, NULL },
	{ { "sandbox.refused", "the helper programs' sandbox", NULL, ALONE }, NULL,
	  "The sandbox no longer stops the helper programs from running.",
	  "Axis no longer checks whether the sandbox stops the helper programs", NULL, NULL },
	{ { "tv.attention", "the series", NULL, ALONE }, NULL, "No series needs attention at the last count%s.",
	  "Axis no longer counts the series that need attention", NULL, NULL },
	{ { "tv.hand_failed", "the series' grabs by hand", NULL, ALONE }, NULL,
	  "No series waits for you to choose another release by hand now%s.",
	  "Axis no longer counts the series whose release chosen by hand failed", NULL, NULL },
	{ { "tv.held", "the series", NULL, ALONE }, NULL,
	  "No series has an episode that only a person can grab at the last count%s.",
	  "Axis no longer counts the series with episodes that only a person can grab", NULL, NULL },
	{ { "tv.new_source", "the numbering of new series", NULL, ALONE }, NULL,
	  "New series no longer fall back to TMDb for lack of a TheTVDB key.",
	  "Axis no longer checks which numbering new series follow", NULL, NULL },
	{ { "volume.low_space", "the disks", PROBE_DISK, NAMED }, volume_low_space, NULL,
	  "Axis no longer checks whether %s is almost full", "disk", NULL },
	{ { "volume.marker", "the disks", PROBE_DISK, NAMED }, volume_marker, NULL,
	  "Axis no longer checks the marker file on %s", "disk", NULL },
	{ { "volume.mismatch", "the disks", PROBE_DISK, NAMED }, volume_mismatch, NULL,
	  "Axis no longer checks whether it recognises %s at its path", "disk", NULL },
	{ { "volume.offline", "the disks", PROBE_DISK, NAMED }, volume_offline, NULL,
	  "Axis no longer checks whether %s is offline", "disk", NULL },
	{ { "volume.read_only", "the disks", PROBE_DISK, NAMED }, volume_read_only, NULL,
	  "Axis no longer checks whether %s is mounted read-only", "disk", NULL },
	{ { "web.proxy", "the reverse proxies", NULL, ALONE }, web_proxy, NULL,
	  "Axis no longer looks at the addresses that forward requests to it", NULL, NULL },
	{ { "worker.built_in", "the workers", NULL, ALONE }, NULL,
	  "Axis no longer reports a problem with this server's own worker.",
	  "Axis no longer checks this server's own worker", NULL, NULL },
	{ { "worker.paused", "the workers", NULL, ALONE }, NULL, "No worker is paused after an encoder crash now%s.",
	  "Axis no longer counts the workers paused after an encoder crash", NULL, NULL },
	{ { "worker.refused", "the workers", NULL, ALONE }, NULL,
	  "No worker is refused for running another version of Axis now%s.",
	  "Axis no longer counts the workers that were refused", NULL, NULL },
	{ { "worker.silent", "the workers", PROBE_WORKER, NAMED }, worker_silent, NULL,
	  "Axis no longer watches %s for silence", "worker", "workers" },
	{ { "youtube.blocked", "what holds YouTube back", NULL, ALONE }, NULL,
	  "Axis can run yt-dlp for YouTube now, or YouTube is switched off.", "Axis no longer checks whether YouTube can run",
	  NULL, NULL },
	{ { "youtube.failed", "the YouTube downloads", NULL, ALONE }, NULL,
	  "No failed YouTube download waits for you now%s.", "Axis no longer counts the YouTube downloads that failed",
	  NULL, NULL }
};

#undef ALONE
#undef NAMED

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

/* A name of the form the table of workers keeps. */
static gboolean
worker_name_valid(const gchar *name)
{
	gsize i;

	if (name == NULL || name[0] == '\0' || strlen(name) > 48 || !g_ascii_islower(name[0]))
		return FALSE;
	for (i = 1; name[i] != '\0'; i++) {
		if (!(g_ascii_islower(name[i]) || g_ascii_isdigit(name[i]) || name[i] == '-'))
			return FALSE;
	}
	return TRUE;
}

/* A worker's name as its notice says it: "The worker <name> has not been
 * heard from for ..." (web/axis-web-workers.c), and a name of the form the
 * table keeps.  For a notice told before Axis recorded names. */
static gchar *
worker_name(const gchar *text)
{
	static const gchar prefix[] = "The worker ";
	const gchar *end;
	g_autofree gchar *name = NULL;

	if (text == NULL || !g_str_has_prefix(text, prefix))
		return NULL;
	end = strstr(text + strlen(prefix), " has not been heard from for ");
	if (end == NULL)
		return NULL;
	name = g_strndup(text + strlen(prefix), (gsize)(end - (text + strlen(prefix))));
	if (!worker_name_valid(name))
		return NULL;
	return g_steal_pointer(&name);
}

gchar *
axis_attention_probe_key(
	const AxisAttentionKind *info,
	const gchar             *subject,
	guint64                  count,
	const gchar             *name,
	const gchar             *text
){
	gsize i;

	if (info == NULL || info->probe == NULL)
		return NULL;
	if (strcmp(info->kind, "worker.silent") == 0) {
		if (count != 1)
			return NULL;
		return worker_name_valid(name) ? g_strdup(name) : worker_name(text);
	}
	/* The others read a row by its id. */
	if (subject == NULL || subject[0] == '\0' || strlen(subject) > 18)
		return NULL;
	for (i = 0; subject[i] != '\0'; i++) {
		if (!g_ascii_isdigit(subject[i]))
			return NULL;
	}
	return g_strdup(subject);
}

/* What Axis no longer does when @kind's source is switched off, with the
 * thing named as the other sentences name it. */
static gchar *
off_reason(
	const Kind             *kind,
	const AxisAttentionEnd *end,
	gboolean               *alone
){
	gboolean worker = strcmp(kind->info.kind, "worker.silent") == 0;
	gboolean run = strcmp(axis_attention_kind_group(kind->info.kind), "conversion.run") == 0;
	g_autofree gchar *subject = NULL;
	g_autofree gchar *words = NULL;

	if (worker && end->count == 1) {
		g_autofree gchar *name = silent_worker(end);

		if (name == NULL)
			*alone = FALSE;
		subject = name != NULL ? g_strdup_printf("the worker %s", name) : g_strdup("the worker");
	} else if (run) {
		subject = run_thing(end, alone);
	} else if (kind->whats != NULL && (worker || is_many(end))) {
		subject = g_strdup_printf("the %s", kind->whats);
	} else if (kind->what != NULL) {
		subject = thing(end, kind->what, alone);
	}
	words = fill(kind->off, subject);
	return g_strconcat(words, AXIS_ATTENTION_REASON_OFF, NULL);
}

gchar *
axis_attention_reason(
	const AxisAttentionEnd *end,
	gboolean               *alone
){
	const Kind *kind;
	gboolean stands = TRUE;
	gchar *reason;

	g_return_val_if_fail(end != NULL, NULL);

	kind = find(end->kind);
	if (kind == NULL) {
		reason = g_strdup(AXIS_ATTENTION_REASON_FALLBACK);
		stands = FALSE;
	} else if (end->off && kind->off != NULL) {
		reason = off_reason(kind, end, &stands);
	} else if (kind->reason != NULL) {
		reason = kind->reason(end, &stands);
	} else {
		reason = counted(end, kind->sentence);
	}
	if (alone != NULL)
		*alone = stands;
	return reason;
}
