/*
 * axis-plugin-journal.h - which plugin's code was running when the process died
 * SPDX-License-Identifier: AGPL-3.0-or-later
 *
 * A small file mapped into memory: entering and leaving a call are stores, so
 * it costs nothing on a busy path, and the pages outlive the process however
 * it ends.  A call whose fault ended the process is marked, by the signal
 * handler; a process that was killed leaves calls that are not, which accuse
 * nobody by themselves.
 */

#ifndef AXIS_PLUGIN_JOURNAL_H
#define AXIS_PLUGIN_JOURNAL_H

#include <glib.h>

G_BEGIN_DECLS

#define AXIS_PLUGIN_JOURNAL_ID    48
#define AXIS_PLUGIN_JOURNAL_SLOTS 128

typedef struct
{
	gchar    id[AXIS_PLUGIN_JOURNAL_ID];
	gboolean fatal; /* its fault ended the process */
	gboolean owed;  /* a quarantine that could not be stored */
} AxisPluginJournalEntry;

/**
 * axis_plugin_journal_open:
 * @dir_fd: the folder it is in
 * @name: its name there
 * @left: (out) (transfer full) (element-type AxisPluginJournalEntry): the
 *   calls the last run left, each plugin once
 * @error: return location
 *
 * A file that is not a journal (cut short, of another version) says nothing
 * and is made anew.  A link, or anything that is not a plain file of this
 * user, is refused.
 */
gboolean
axis_plugin_journal_open(
	gint          dir_fd,
	const gchar  *name,
	GArray      **left,
	GError      **error
);

/* What axis_plugin_journal_open() gave was dealt with.  Until here it is kept,
 * so that a process killed before finds it again. */
void
axis_plugin_journal_begin(void);

/* An orderly end: what still runs is not what ended the process. */
void
axis_plugin_journal_clean(void);

/* That @id is in quarantine could not be stored (@owed), or is stored now. */
void
axis_plugin_journal_owe(
	const gchar *id,
	gboolean     owed
);

/* A slot, or -1 (no journal, or all are in use: the call runs unrecorded). */
gint
axis_plugin_journal_enter(const gchar *id);

void
axis_plugin_journal_leave(gint slot);

/* What the signal handler sets to 1; %NULL for slot -1. */
volatile guint8 *
axis_plugin_journal_note(gint slot);

/* Marks each running call of @id as fatal. */
void
axis_plugin_journal_mark(const gchar *id);

G_END_DECLS

#endif /* AXIS_PLUGIN_JOURNAL_H */
