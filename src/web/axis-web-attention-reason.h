/*
 * axis-web-attention-reason.h - the kinds of notice there are, and what an
 * ended notice says of why it ended
 * SPDX-License-Identifier: AGPL-3.0-or-later
 *
 * (ended-notice-says-why.)  The event attention.ended carries "reason": one
 * plain sentence that says what is true now, such as "The disk Attic is
 * online again, after 25 minutes offline.".  It is worked out on the
 * reading's thread just before the board tells the end
 * (web/axis-web-attention.c, tell_run()), from the notice's kind and from
 * what Axis can read at that moment:
 *
 *   - whether the source of the kind is switched off with its module;
 *   - whether the board now has the kind's notice for many where this one
 *     was about one thing (it may have been counted into it, or mended: the
 *     probe says which where there is one), or notices of the kind about one
 *     thing each where this one was for many (fewer of them now);
 *   - for some kinds, a probe: one small statement that reads the thing the
 *     notice was about by its subject (a disk, a download client, an
 *     indexer, a worker), and says whether it is still there, its name, and
 *     a word of its state;
 *   - what Axis recorded of the notice when it was last told: the name of
 *     the thing it named, its number, and when it began, which with the
 *     reading that first found it gone says how long the problem lasted.
 *
 * A sentence never says more than that.  Where a notice can end in more
 * than one way and the probe cannot tell which, the sentence says what is
 * true in every way it can end ("Axis no longer counts the disk Attic as
 * offline for 10 minutes or more.").
 *
 * The reason names what the notice was about, so that it can be read
 * without the notice: the thing by its name, or what was counted.  It then
 * stands alone, and the Webhook notifier sends it without the notice's
 * sentence.  Where Axis cannot name the thing (it is gone, and its notice
 * named none or was told before Axis recorded names), the reason says "the
 * disk" and the like, and wants the notice's sentence after it ("Earlier:
 * ...").  The event says which in "reason_stands_alone".
 *
 * The catalogue lists every kind a source gives, with the name its source is
 * registered with (axis_web_add_attention_source()) and its form.  A kind
 * that is not in it, such as one added later without a sentence, ends with
 * %AXIS_ATTENTION_REASON_FALLBACK, which does not stand alone;
 * tests/test-web-attention-reason.c fails when a kind given in src/ is not in
 * the catalogue, when one in the catalogue has no sentence of its own, or
 * when one declares no form.
 */

#ifndef AXIS_WEB_ATTENTION_REASON_H
#define AXIS_WEB_ATTENTION_REASON_H

#include <glib.h>

G_BEGIN_DECLS

/* The reason of a kind that has no sentence of its own. */
#define AXIS_ATTENTION_REASON_FALLBACK "This no longer applies."

/* What every reason of a notice whose source is switched off with its module
 * ends with, after what Axis no longer looks at ("Axis no longer checks
 * whether the disk Attic is offline"). */
#define AXIS_ATTENTION_REASON_OFF ": its module is switched off."

/**
 * AxisAttentionForm:
 * @AXIS_ATTENTION_FORM_ALONE: every reason of the kind stands alone: the
 *   kind is about many and the reason says what it counted, or the thing is
 *   named by the subject itself (a conversion run's number, a details
 *   provider), or the sentence needs no name
 * @AXIS_ATTENTION_FORM_NAMED: the reason stands alone when Axis knows the
 *   name of the thing (from the probe, or as the notice named it when it
 *   was last told), and wants the notice's sentence after it when not
 *
 * Whether the reasons of a kind can be read without the notice's sentence.
 * 0 is no form: every kind of the catalogue declares one.
 */
typedef enum
{
	AXIS_ATTENTION_FORM_ALONE = 1,
	AXIS_ATTENTION_FORM_NAMED = 2
} AxisAttentionForm;

/**
 * AxisAttentionKind:
 * @kind: the kind, as an item has it ("volume.offline")
 * @source: the name its source is registered with ("the disks")
 * @probe: (nullable): one statement that reads the thing a notice of the
 *   kind is about, by $1 (axis_attention_probe_key()) and, where it names
 *   $2, the second the notice was told: one row of its name (nullable) and
 *   a word of its state, or no row when it is no longer in Axis
 * @form: whether its reasons stand alone
 */
typedef struct
{
	const gchar       *kind;
	const gchar       *source;
	const gchar       *probe;
	AxisAttentionForm  form;
} AxisAttentionKind;

/* Every kind, in the order of their names.  @n: (out). */
const AxisAttentionKind *
axis_attention_kinds(guint *n);

/* The kind called @kind, or %NULL. */
const AxisAttentionKind *
axis_attention_kind_find(const gchar *kind);

/* The kinds whose notices about one thing each and notice for many are
 * counted together, as one name: @kind itself, but for the conversion runs,
 * whose notices of one run (conversion.paused, conversion.ready) and for
 * many (conversion.run) are of different kinds. */
const gchar *
axis_attention_kind_group(const gchar *kind);

/**
 * axis_attention_probe_key:
 * @info: a kind of the catalogue
 * @subject: the notice's subject
 * @count: the notice's number, as last told
 * @name: (nullable): the name the notice named its thing by, as last told
 * @text: the notice's sentence, as last told
 *
 * What @info's probe reads the thing by: the subject when it is a row's id,
 * or for a silent worker its name, as recorded or, for a notice told before
 * names were, as its sentence gives it.
 *
 * Returns: (nullable): the key, or %NULL when there is no probe or nothing
 *   to read it by (a notice for many).  Transfer full.
 */
gchar *
axis_attention_probe_key(
	const AxisAttentionKind *info,
	const gchar             *subject,
	guint64                  count,
	const gchar             *name,
	const gchar             *text
);

/**
 * AxisAttentionEnd:
 * @kind: the notice's kind
 * @subject: its subject ("" for a notice for many)
 * @count: its number, as last told
 * @text: its sentence, as last told
 * @off: the source of its kind is switched off with its module
 * @grouped: a notice about one thing, and the board now has the kind's
 *   notice for many (subject ""), as axis_attention_kind_group() counts
 *   them; the thing may be in it, or may have mended meanwhile
 * @split: a notice for many, and the board now has notices of the kind
 *   about one thing each
 * @probed: the probe ran and answered
 * @gone: (with @probed) the thing it was about is no longer in Axis
 * @state: (with @probed and not @gone) the probe's word of its state
 * @name: (nullable): (with @probed and not @gone) its name now
 * @told_name: (nullable): the name the notice named its thing by when it
 *   was last told (the part of its sentence drawn as a name), which outlives
 *   the thing; %NULL for a notice that named none, or that was told before
 *   Axis recorded names
 * @lasted_s: how long the problem lasted at least, in seconds: from when the
 *   notice says it began (its "since") to the whole reading that first found
 *   the notice gone, less a reading's period (%AXIS_ATTENTION_PERIOD_S), the
 *   most by which that reading can come after the end; 0 when Axis does not
 *   know
 *
 * What is known of a notice that is told ended, for axis_attention_reason().
 */
typedef struct
{
	const gchar *kind;
	const gchar *subject;
	guint64      count;
	const gchar *text;
	gboolean     off;
	gboolean     grouped;
	gboolean     split;
	gboolean     probed;
	gboolean     gone;
	const gchar *state;
	const gchar *name;
	const gchar *told_name;
	gint64       lasted_s;
} AxisAttentionEnd;

/**
 * axis_attention_reason:
 * @end: what is known of the notice
 * @alone: (out) (optional): whether the sentence stands alone: it names
 *   what the notice was about, so the notice's own sentence adds nothing
 *
 * The sentence that says why @end's notice ended, ASCII words around the
 * names Axis holds.
 *
 * Returns: the sentence.  Transfer full.
 */
gchar *
axis_attention_reason(
	const AxisAttentionEnd *end,
	gboolean               *alone
);

G_END_DECLS

#endif /* AXIS_WEB_ATTENTION_REASON_H */
