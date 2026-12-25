/*
 * axis-meta-share.h - the share of the books providers' budget that people
 * who are not administrators may use
 * SPDX-License-Identifier: AGPL-3.0-or-later
 *
 * (add-books-module, stage 7, design.md section 10, "How a person's look-ups
 * are held to a rate".)  Hardcover allows an account 60 questions a minute
 * and 5,000 a day, and one search of books is three.  Everything of the
 * installation shares them, so a person who may only look and ask is held
 * to a share: what one person causes, and what all of them cause together,
 * at once, in a minute and in a UTC day.  A question is counted when it is about to be
 * sent (axis_meta_ask_partly()): what the store answers, and what is on its
 * way for someone else, costs nothing.
 *
 * In memory: a restart begins again.  GLib only, no lock of its own: the
 * metadata layer's lock guards it.
 */

#ifndef AXIS_META_SHARE_H
#define AXIS_META_SHARE_H

#include <glib.h>

G_BEGIN_DECLS

/* Questions at once: three searches, for one person and for all of them
 * together, which is less than Hardcover's burst of 10, so that whoever is not
 * held to the share is still answered.  Then so many a minute, and in a UTC
 * day. */
#define AXIS_META_SHARE_PERSON_AT_ONCE  9
#define AXIS_META_SHARE_ALL_AT_ONCE     9
#define AXIS_META_SHARE_PERSON_A_MINUTE 18
#define AXIS_META_SHARE_ALL_A_MINUTE    30
#define AXIS_META_SHARE_PERSON_A_DAY    500
#define AXIS_META_SHARE_ALL_A_DAY       1500

/* What a search of books counts (Hardcover asks two searches and reads the
 * books they name), and any other question. */
#define AXIS_META_SHARE_SEARCH          3
#define AXIS_META_SHARE_OTHER           1

/* So many people are remembered; those with nothing left to remember go
 * when there are more. */
#define AXIS_META_SHARE_MAX_PEOPLE      4096

typedef struct _AxisMetaShare AxisMetaShare;

AxisMetaShare *
axis_meta_share_new(void);

void
axis_meta_share_free(AxisMetaShare *self);

G_DEFINE_AUTOPTR_CLEANUP_FUNC(AxisMetaShare, axis_meta_share_free)

/**
 * axis_meta_share_take:
 * @person: the account that asks
 * @questions: how many questions it causes (1 to
 *   %AXIS_META_SHARE_PERSON_AT_ONCE)
 * @now_us: the time by a clock that only goes on (microseconds)
 * @real_us: the time by the calendar (microseconds since 1970)
 *
 * Takes @questions from the person's share and from everyone's, or nothing
 * from either.
 *
 * Returns: 0 when they were taken; else how long until they may be asked
 *   (microseconds, above 0)
 */
gint64
axis_meta_share_take(
	AxisMetaShare *self,
	gint64         person,
	guint          questions,
	gint64         now_us,
	gint64         real_us
);

/* How long until axis_meta_share_take() would take @questions of @person, 0
 * for now; takes nothing. */
gint64
axis_meta_share_wait(
	AxisMetaShare *self,
	gint64         person,
	guint          questions,
	gint64         now_us,
	gint64         real_us
);

/* What a person reads instead of an answer, with the time to wait: "Axis
 * cannot look up more books for you right now. Try again in 20 seconds".
 * Transfer full. */
gchar *
axis_meta_share_words(gint64 wait_us);

/* The same of @what, "books" or "music" (a word that reads after "more"). */
gchar *
axis_meta_share_words_of(
	gint64       wait_us,
	const gchar *what
);

G_END_DECLS

#endif /* AXIS_META_SHARE_H */
