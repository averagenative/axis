/*
 * axis-plugin-journal.c - which plugin's code was running when the process died
 * SPDX-License-Identifier: AGPL-3.0-or-later
 */

#ifndef _GNU_SOURCE
#define _GNU_SOURCE
#endif

#include "plugin/axis-plugin-journal.h"
#include "core/axis-error.h"

#include <errno.h>
#include <fcntl.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <unistd.h>

static const gchar magic[16] = "axis-plugins-1\n";

typedef struct
{
	gint            used;
	volatile guint8 fatal;
	gchar           id[AXIS_PLUGIN_JOURNAL_ID];
	guint8          owed; /* not a call: a quarantine that could not be stored */
	guint8          abandoned; /* Axis stopped waiting for it: it says nothing of the end */
	guint8          pad[9];
} Slot;

typedef struct
{
	gchar magic[16];
	Slot  slots[AXIS_PLUGIN_JOURNAL_SLOTS];
} Journal;

static Journal *journal;
static gint generation; /* a call of an earlier journal does not touch this one */

static gboolean
id_valid(const gchar *id)
{
	guint i;

	for (i = 0; i < AXIS_PLUGIN_JOURNAL_ID && id[i] != '\0'; i++) {
		if (!g_ascii_islower(id[i]) && !g_ascii_isdigit(id[i]) && id[i] != '-')
			return FALSE;
	}
	return i > 0 && i < AXIS_PLUGIN_JOURNAL_ID;
}

static void
read_left(GArray *left)
{
	guint i;
	guint k;

	if (memcmp(journal->magic, magic, sizeof(magic)) != 0)
		return;
	for (i = 0; i < AXIS_PLUGIN_JOURNAL_SLOTS; i++) {
		const Slot *slot = &journal->slots[i];
		AxisPluginJournalEntry entry;

		if (slot->used == 0 || !id_valid(slot->id))
			continue;
		for (k = 0; k < left->len; k++) {
			AxisPluginJournalEntry *there = &g_array_index(left, AxisPluginJournalEntry, k);

			if (strcmp(there->id, slot->id) == 0) {
				there->fatal = there->fatal || slot->fatal == 1;
				there->host = there->host || slot->fatal == 2;
				there->owed = there->owed || slot->owed != 0;
				there->abandoned = there->abandoned && slot->abandoned != 0 && slot->fatal == 0;
				break;
			}
		}
		if (k < left->len)
			continue;
		memset(&entry, 0, sizeof(entry));
		g_strlcpy(entry.id, slot->id, sizeof(entry.id));
		entry.fatal = slot->fatal == 1;
		entry.host = slot->fatal == 2;
		entry.owed = slot->owed != 0;
		entry.abandoned = slot->abandoned != 0 && slot->fatal == 0;
		g_array_append_val(left, entry);
	}
}

static gboolean
fail(
	GError      **error,
	const gchar  *what
){
	g_set_error(error, AXIS_ERROR, AXIS_ERROR_CONFIG, "the journal of the plugins' calls %s: %s", what,
		g_strerror(errno));
	return FALSE;
}

gboolean
axis_plugin_journal_open(
	gint          dir_fd,
	const gchar  *name,
	GArray      **left,
	GError      **error
){
	struct stat st;
	void *map;
	gint fd;


	*left = NULL;
	fd = openat(dir_fd, name, O_RDWR | O_CREAT | O_CLOEXEC | O_NOFOLLOW | O_NONBLOCK, 0600);
	if (fd < 0)
		return fail(error, "cannot be opened");
	if (fstat(fd, &st) != 0 || !S_ISREG(st.st_mode) || st.st_uid != geteuid() || st.st_nlink != 1) {
		close(fd);
		errno = EPERM;
		return fail(error, "is not a plain file of this user");
	}
	/* posix_fallocate(): a full disk is told here, and not by SIGBUS at the
	 * first store. */
	if (st.st_size != (off_t)sizeof(Journal) && ftruncate(fd, 0) != 0) {
		close(fd);
		return fail(error, "cannot be made anew");
	}
	errno = posix_fallocate(fd, 0, sizeof(Journal));
	if (errno != 0) {
		close(fd);
		return fail(error, "cannot be given its size");
	}
	map = mmap(NULL, sizeof(Journal), PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
	close(fd);
	if (map == MAP_FAILED)
		return fail(error, "cannot be mapped");
	/* An earlier one stays mapped: a call that was abandoned may mark it. */
	journal = map;
	generation++;
	*left = g_array_new(FALSE, TRUE, sizeof(AxisPluginJournalEntry));
	read_left(*left);
	return TRUE;
}

/* What was left was dealt with (what could not be stored is owed): killed
 * before here, the next start finds it again. */
void
axis_plugin_journal_begin(void)
{
	Slot keep[AXIS_PLUGIN_JOURNAL_SLOTS];
	guint i;

	if (journal == NULL)
		return;
	memset(keep, 0, sizeof(keep));
	for (i = 0; i < AXIS_PLUGIN_JOURNAL_SLOTS; i++) {
		if (journal->slots[i].used != 0 && journal->slots[i].owed != 0 && id_valid(journal->slots[i].id) &&
		    memcmp(journal->magic, magic, sizeof(magic)) == 0)
			keep[i] = journal->slots[i];
	}
	memcpy(journal->slots, keep, sizeof(keep));
	memcpy(journal->magic, magic, sizeof(magic));
}

/* Axis ends in order.  The map stays: what was abandoned may mark it. */
void
axis_plugin_journal_clean(void)
{
	guint i;

	for (i = 0; journal != NULL && i < AXIS_PLUGIN_JOURNAL_SLOTS; i++) {
		if (journal->slots[i].owed == 0)
			g_atomic_int_set(&journal->slots[i].used, 0);
	}
	generation++;
}

void
axis_plugin_journal_owe(
	const gchar *id,
	gboolean     owed
){
	static GMutex owing;
	g_autoptr(GMutexLocker) locker = g_mutex_locker_new(&owing);
	gint free_slot = -1;
	guint i;

	/* One at a time: a slot that is owed is written here alone.  A call's
	 * slot (axis_plugin_journal_enter()) is never owed: a slot is free only
	 * with nothing owed in it, and a call does not write that. */
	for (i = 0; journal != NULL && i < AXIS_PLUGIN_JOURNAL_SLOTS; i++) {
		Slot *slot = &journal->slots[i];

		if (g_atomic_int_get(&slot->used) == 0 || slot->owed == 0 || strncmp(slot->id, id, sizeof(slot->id)) != 0)
			continue;
		if (owed)
			return;
		slot->owed = 0;
		g_atomic_int_set(&slot->used, 0);
	}
	for (i = 0; owed && journal != NULL && i < AXIS_PLUGIN_JOURNAL_SLOTS && free_slot < 0; i++) {
		Slot *slot = &journal->slots[i];

		if (!g_atomic_int_compare_and_exchange(&slot->used, 0, 1))
			continue;
		free_slot = (gint)i;
		slot->fatal = 0;
		g_strlcpy(slot->id, id, sizeof(slot->id));
		slot->owed = 1;
	}
}

gint
axis_plugin_journal_enter(const gchar *id)
{
	gint i;

	for (i = 0; journal != NULL && i < AXIS_PLUGIN_JOURNAL_SLOTS; i++) {
		Slot *slot = &journal->slots[i];

		if (!g_atomic_int_compare_and_exchange(&slot->used, 0, 1))
			continue;
		slot->fatal = 0;
		slot->abandoned = 0;
		g_strlcpy(slot->id, id, sizeof(slot->id));
		return generation * AXIS_PLUGIN_JOURNAL_SLOTS + i;
	}
	return -1;
}

void
axis_plugin_journal_leave(gint slot)
{
	if (journal == NULL || slot < 0 || slot / AXIS_PLUGIN_JOURNAL_SLOTS != generation)
		return;
	slot %= AXIS_PLUGIN_JOURNAL_SLOTS;
	memset(journal->slots[slot].id, 0, sizeof(journal->slots[slot].id));
	journal->slots[slot].fatal = 0;
	journal->slots[slot].abandoned = 0;
	g_atomic_int_set(&journal->slots[slot].used, 0);
}

void
axis_plugin_journal_abandon(gint slot)
{
	if (journal == NULL || slot < 0 || slot / AXIS_PLUGIN_JOURNAL_SLOTS != generation)
		return;
	journal->slots[slot % AXIS_PLUGIN_JOURNAL_SLOTS].abandoned = 1;
}

volatile guint8 *
axis_plugin_journal_note(gint slot)
{
	return journal != NULL && slot >= 0 && slot / AXIS_PLUGIN_JOURNAL_SLOTS == generation ?
		&journal->slots[slot % AXIS_PLUGIN_JOURNAL_SLOTS].fatal : NULL;
}

void
axis_plugin_journal_mark(const gchar *id)
{
	guint i;

	for (i = 0; journal != NULL && i < AXIS_PLUGIN_JOURNAL_SLOTS; i++) {
		if (g_atomic_int_get(&journal->slots[i].used) && strcmp(journal->slots[i].id, id) == 0)
			journal->slots[i].fatal = 1;
	}
}
