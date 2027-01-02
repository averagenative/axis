/*
 * axis-meta-music-ask.h - what a page asks MusicBrainz, asked behind the page
 * SPDX-License-Identifier: AGPL-3.0-or-later
 *
 * MusicBrainz takes one request at a time and, when it is busy, turns away
 * more than half of everyone's, so a page that waits for it is slow, and can
 * wait for nothing.  A page (Add music, the header's search) shows what Axis
 * has stored at once, and asks here for the rest: the artists that some
 * words find, or the albums.  Each is an ask of its own, on a thread of its
 * own, so that neither holds the other, and is found by its words, so that a
 * reload, a second person and another page join the one under way.  The page
 * then looks for the outcome every second (AXIS_META_MUSIC_ASK_POLL).
 *
 * One round of an ask is one look-up of a person's, with the repeats and the
 * pace that axis-meta-musicbrainz.c allows itself, and no more.  When
 * MusicBrainz was busy to the end of it, the ask waits
 * AXIS_META_MUSIC_ASK_PAUSE_MS, twice as long each further time, and then
 * begins another, but only when a page still looks for the outcome: nobody's
 * ask sends nothing.  No round begins later than AXIS_META_MUSIC_ASK_BOUND_MS
 * after the first.  Any other failure (this address asked to wait, no
 * connection, an answer that cannot be read) ends the ask at once.
 */

#ifndef AXIS_META_MUSIC_ASK_H
#define AXIS_META_MUSIC_ASK_H

#include "meta/axis-meta.h"

G_BEGIN_DECLS

/* The pause after the first busy round, and how long after its start an ask
 * may begin one more: rounds of at most 7.5 seconds each begin at about 0,
 * 10, 24 and 44 seconds. */
#define AXIS_META_MUSIC_ASK_PAUSE_MS 3000
#define AXIS_META_MUSIC_ASK_BOUND_MS 60000

/* How long what was found is given to every page that asks the same, and
 * how long an outcome that no page had yet waits for one (a hidden tab looks
 * once a minute). */
#define AXIS_META_MUSIC_ASK_KEEP_S        60
#define AXIS_META_MUSIC_ASK_KEEP_UNSEEN_S 600

typedef enum
{
	AXIS_META_MUSIC_ASK_ARTISTS,
	AXIS_META_MUSIC_ASK_ALBUMS
} AxisMetaMusicAskWhat;

/**
 * AxisMetaMusicAskHow:
 * @AXIS_META_MUSIC_ASK_PAGE: a page was opened: joins the ask under way, or
 *   is given what one found of late or a failure no page showed yet; else
 *   it begins one
 * @AXIS_META_MUSIC_ASK_POLL: a page that is open looks for the outcome: it
 *   begins no ask of its own, only the next round of the one it looks for
 * @AXIS_META_MUSIC_ASK_AGAIN: a person pressed Try again: as a page, and a
 *   failure is always asked about again
 */
typedef enum
{
	AXIS_META_MUSIC_ASK_PAGE,
	AXIS_META_MUSIC_ASK_POLL,
	AXIS_META_MUSIC_ASK_AGAIN
} AxisMetaMusicAskHow;

typedef enum
{
	AXIS_META_MUSIC_ASK_ASKING,	/* the first round is under way */
	AXIS_META_MUSIC_ASK_BUSY,	/* busy so far; Axis asks again by itself */
	AXIS_META_MUSIC_ASK_FOUND,	/* ended: .artists or .answer */
	AXIS_META_MUSIC_ASK_STILL_BUSY,	/* ended: busy to the bound */
	AXIS_META_MUSIC_ASK_FAILED	/* ended: .problem says why */
} AxisMetaMusicAskState;

/* One ask.  The outcome is written before it ends and never after, so it is
 * read without a lock once the state says that it ended. */
typedef struct
{
	/*< public >*/
	GPtrArray            *artists;	/* found: AxisMetaMusicArtist * */
	AxisMetaSearchAnswer  answer;	/* found: the albums */
	gchar                *problem;	/* failed: a sentence for the page */
	/*< private >*/
	gint                  refs;	/* atomic */
	gchar                *key;
	AxisMetaMusicAskWhat  what;
	gchar                *words;
	gboolean              last;	/* axis_meta_music_ask_last()'s */
	/* All below: the layer's lock. */
	AxisMetaMusicAskState state;
	gboolean              running;	/* a round is under way */
	gboolean              shown;	/* a page had the outcome */
	guint                 begun;	/* rounds begun */
	guint                 rounds;	/* ended */
	gint64                begun_us;	/* monotonic */
	gint64                looked_us;	/* when somebody last looked for the outcome */
	gint64                next_us;	/* when the next round may begin */
	gint64                ended_us;
} AxisMetaMusicAsk;

/* Whether @state is an outcome. */
gboolean
axis_meta_music_ask_ended(AxisMetaMusicAskState state);

/**
 * axis_meta_music_ask:
 * @words: what is looked for, as a person typed it
 * @wait_ms: how long to wait for the outcome; 0 for a page that shows it
 *   when it comes, more only for a page read without script
 * @state: (out): how it stands
 *
 * For an administrator's pages.  Thread-safe.
 *
 * Returns: (transfer full) (nullable): the ask, to free with
 *   axis_meta_music_ask_unref(); %NULL only when a poll asked for one that
 *   Axis does not know (it was restarted, or the outcome is long gone)
 */
AxisMetaMusicAsk *
axis_meta_music_ask(
	AxisMeta              *self,
	AxisMetaMusicAskWhat   what,
	const gchar           *words,
	AxisMetaMusicAskHow    how,
	guint                  wait_ms,
	AxisMetaMusicAskState *state
);

/**
 * axis_meta_music_ask_last:
 * @wait_ms: how long to wait for the outcome
 * @sent: (out): this call began a round that asked MusicBrainz, or may ask it
 *   still; %FALSE when it joined one or was given what was found of late
 *
 * As axis_meta_music_ask() of albums, by a page that was opened, for a client
 * of the API (add-title-search-api): its requests go after every other, the
 * Music module's own in the background too, so that while those keep
 * MusicBrainz busy it finds nothing new.  It joins the asks of this kind
 * alone.  One that nobody looked for in AXIS_META_MUSIC_ASK_BOUND_MS, when its
 * thread comes, sends nothing.
 *
 * Returns: (transfer full): the ask
 */
AxisMetaMusicAsk *
axis_meta_music_ask_last(
	AxisMeta              *self,
	const gchar           *words,
	guint                  wait_ms,
	AxisMetaMusicAskState *state,
	gboolean              *sent
);

void
axis_meta_music_ask_unref(AxisMetaMusicAsk *ask);

G_DEFINE_AUTOPTR_CLEANUP_FUNC(AxisMetaMusicAsk, axis_meta_music_ask_unref)

/* What a look-up of @read that failed with @error says on a page, and what
 * to do, as whole sentences; a fault of Axis's own goes to the log. */
gchar *
axis_meta_music_problem_words(
	const GError            *error,
	const AxisMetaMusicRead *read
);

G_END_DECLS

#endif /* AXIS_META_MUSIC_ASK_H */
