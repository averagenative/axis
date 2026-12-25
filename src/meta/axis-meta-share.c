/*
 * axis-meta-share.c - the share of the books providers' budget that people
 * who are not administrators may use
 * SPDX-License-Identifier: AGPL-3.0-or-later
 *
 * Two budgets of so many questions a minute, each one time: when it would be
 * whole again (the generic cell rate algorithm, as the portal API's budgets).
 * And two counts of the day, which begin again when the UTC day turns.
 */

#include "meta/axis-meta-share.h"

#define MINUTE_US (G_GINT64_CONSTANT(60) * G_USEC_PER_SEC)
#define DAY_US    (G_GINT64_CONSTANT(86400) * G_USEC_PER_SEC)

typedef struct
{
	gint64 whole_us;	/* when the budget is whole again */
	guint  today;
} Person;

struct _AxisMetaShare
{
	GHashTable *people;	/* gint64* account -> Person* */
	gint64      whole_us;
	guint       today;
	gint64      day;
};

AxisMetaShare *
axis_meta_share_new(void)
{
	AxisMetaShare *self = g_new0(AxisMetaShare, 1);

	self->people = g_hash_table_new_full(g_int64_hash, g_int64_equal, g_free, g_free);
	return self;
}

void
axis_meta_share_free(AxisMetaShare *self)
{
	if (self == NULL)
		return;
	g_hash_table_unref(self->people);
	g_free(self);
}

/* When a budget of @limit a minute is whole after @questions more. */
static gint64
after(
	gint64 whole_us,
	guint  limit,
	guint  questions,
	gint64 now_us
){
	return MAX(whole_us, now_us) + (gint64)questions * (MINUTE_US / limit);
}

/* How long until a budget that would be whole at @whole_us has room for it,
 * when it holds @at_once: not above 0 when it has. */
static gint64
wait_for(
	gint64 whole_us,
	guint  limit,
	guint  at_once,
	gint64 now_us
){
	return whole_us - now_us - (gint64)at_once * (MINUTE_US / limit);
}

static gboolean
is_whole(
	gpointer key,
	gpointer value,
	gpointer data
){
	const Person *person = value;

	return person->today == 0 && person->whole_us <= *(const gint64 *)data;
}

static gboolean
forget_day(
	gpointer key,
	gpointer value,
	gpointer data
){
	Person *person = value;

	person->today = 0;
	return is_whole(key, value, data);
}

/* How long until @questions more fit: 0 when they do now.  @person:
 * (nullable): what is remembered of the person, %NULL for nothing; the day's
 * counts are @real_us's. */
static gint64
wait_of(
	const AxisMetaShare *self,
	const Person        *person,
	guint                questions,
	gint64               now_us,
	gint64               real_us
){
	guint today = person != NULL ? person->today : 0;
	gint64 person_whole = after(person != NULL ? person->whole_us : 0, AXIS_META_SHARE_PERSON_A_MINUTE, questions,
		now_us);
	gint64 all_whole = after(self->whole_us, AXIS_META_SHARE_ALL_A_MINUTE, questions, now_us);

	if (today + questions > AXIS_META_SHARE_PERSON_A_DAY || self->today + questions > AXIS_META_SHARE_ALL_A_DAY)
		return (real_us / DAY_US + 1) * DAY_US - real_us;
	return MAX(MAX(wait_for(person_whole, AXIS_META_SHARE_PERSON_A_MINUTE, AXIS_META_SHARE_PERSON_AT_ONCE, now_us),
		wait_for(all_whole, AXIS_META_SHARE_ALL_A_MINUTE, AXIS_META_SHARE_ALL_AT_ONCE, now_us)), 0);
}

/* The day's counts begin again when the UTC day turns. */
static void
turn_day(
	AxisMetaShare *self,
	gint64         now_us,
	gint64         real_us
){
	gint64 day = real_us / DAY_US;

	if (day == self->day)
		return;
	self->day = day;
	self->today = 0;
	g_hash_table_foreach_remove(self->people, forget_day, &now_us);
}

gint64
axis_meta_share_wait(
	AxisMetaShare *self,
	gint64         person_id,
	guint          questions,
	gint64         now_us,
	gint64         real_us
){
	g_return_val_if_fail(self != NULL, MINUTE_US);
	g_return_val_if_fail(questions >= 1 && questions <= AXIS_META_SHARE_PERSON_AT_ONCE, MINUTE_US);

	turn_day(self, now_us, real_us);
	return wait_of(self, g_hash_table_lookup(self->people, &person_id), questions, now_us, real_us);
}

gint64
axis_meta_share_take(
	AxisMetaShare *self,
	gint64         person_id,
	guint          questions,
	gint64         now_us,
	gint64         real_us
){
	Person *person;
	gint64 wait;

	g_return_val_if_fail(self != NULL, MINUTE_US);
	g_return_val_if_fail(questions >= 1 && questions <= AXIS_META_SHARE_PERSON_AT_ONCE, MINUTE_US);

	turn_day(self, now_us, real_us);
	person = g_hash_table_lookup(self->people, &person_id);
	if (person == NULL) {
		gint64 *key;

		if (g_hash_table_size(self->people) >= AXIS_META_SHARE_MAX_PEOPLE)
			g_hash_table_foreach_remove(self->people, is_whole, &now_us);
		if (g_hash_table_size(self->people) >= AXIS_META_SHARE_MAX_PEOPLE)
			return MINUTE_US;
		key = g_new(gint64, 1);
		*key = person_id;
		person = g_new0(Person, 1);
		g_hash_table_insert(self->people, key, person);
	}
	wait = wait_of(self, person, questions, now_us, real_us);
	if (wait > 0)
		return wait;
	person->whole_us = after(person->whole_us, AXIS_META_SHARE_PERSON_A_MINUTE, questions, now_us);
	person->today += questions;
	self->whole_us = after(self->whole_us, AXIS_META_SHARE_ALL_A_MINUTE, questions, now_us);
	self->today += questions;
	return 0;
}

gchar *
axis_meta_share_words_of(
	gint64       wait_us,
	const gchar *what
){
	gint64 seconds = MAX((wait_us + G_USEC_PER_SEC - 1) / G_USEC_PER_SEC, 1);

	if (seconds > 60)
		return g_strdup_printf("Axis cannot look up more %s for you today. Try again tomorrow", what);
	return g_strdup_printf("Axis cannot look up more %s for you right now. Try again in %" G_GINT64_FORMAT " second%s",
		what, seconds, seconds == 1 ? "" : "s");
}

gchar *
axis_meta_share_words(gint64 wait_us)
{
	return axis_meta_share_words_of(wait_us, "books");
}
