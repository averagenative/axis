/*
 * axis-web-music-ask.h - the part of a page that waits for MusicBrainz
 * SPDX-License-Identifier: AGPL-3.0-or-later
 *
 * A page that asks MusicBrainz (Add music, the header's search) answers at
 * once with what Axis has stored, and holds a line that says how the rest
 * stands (meta/axis-meta-music-ask.h): asking, busy and asking again, or
 * ended, with a button "Try again" when there is no answer.  While the ask is
 * under way htmx looks for the outcome every second at the line's own
 * address; it is answered 204 while the line would say the same, so nothing
 * on the page moves or loses the focus, and at the end with the line and,
 * out of band, what was found.
 *
 * Without script the page is asked for with "wait=1", which its forms send
 * then and only then (axis_web_music_ask_wait_field()): it waits a few
 * seconds, and shows what came in the page itself.
 */

#ifndef AXIS_WEB_MUSIC_ASK_H
#define AXIS_WEB_MUSIC_ASK_H

#include <glib.h>
#include <htmx-glib.h>

#include "meta/axis-meta-music-ask.h"

G_BEGIN_DECLS

/* How long a page read without script is held for the outcome. */
#define AXIS_WEB_MUSIC_ASK_WAIT_MS 4000

/**
 * AxisWebMusicAskPart:
 * @id: the line's element id
 * @what: what is looked for, plural: "artists"
 * @path: the address that answers for the line
 * @page: the page's own address, for Try again without script
 * @fields: name, value, name, value, ..., %NULL: what both addresses take
 * @include: (nullable): a CSS selector of the page's controls whose values
 *   go with each request, so that what is chosen there is kept
 */
typedef struct
{
	const gchar         *id;
	const gchar         *what;
	const gchar         *path;
	const gchar         *page;
	const gchar *const  *fields;
	const gchar         *include;
} AxisWebMusicAskPart;

/* The line of @part for @ask (nullable: Axis does not know it any more) as
 * @state says.  Of an answer that came it is an empty element. */
HtmxNode *
axis_web_music_ask_line(
	const AxisWebMusicAskPart *part,
	const AxisMetaMusicAsk    *ask,
	AxisMetaMusicAskState      state
);

/* How @request asks: a page, its line's look for the outcome (@poll), or
 * Try again. */
AxisMetaMusicAskHow
axis_web_music_ask_how(
	HtmxRequest *request,
	gboolean     poll
);

/* Whether the line that @request comes from says already what it would say
 * for @state: nothing is sent then. */
gboolean
axis_web_music_ask_seen(
	HtmxRequest           *request,
	AxisMetaMusicAskState  state
);

/* The answer to a line's request: @line (nullable: 204, nothing changes)
 * and, out of band, @found (nullable), an element of the page by its id.
 * Takes both. */
HtmxResponse *
axis_web_music_ask_respond(
	HtmxNode *line,
	HtmxNode *found
);

/* Whether @request comes from a form sent without script. */
gboolean
axis_web_music_ask_waits(HtmxRequest *request);

/* The field that says so, for a page's GET form: a browser that runs scripts
 * does not see it. */
HtmxNode *
axis_web_music_ask_wait_field(void);

G_END_DECLS

#endif /* AXIS_WEB_MUSIC_ASK_H */
