/*
 * test-music-replace.c - "Replace this album's files with these" beside what
 * else may happen to the album (add-music-module, task 8.15): a crash and a scan
 * at each step, Rename albums, Fix tags and their undos, a person's hand in the
 * folder, and a download that is gone
 * SPDX-License-Identifier: AGPL-3.0-or-later
 *
 * The cases stand in test-music-import.c, whose fixture, files and helpers they
 * use, with the replacing itself; add_replace_cases() there lists them.  They are
 * a program of their own because the two together would not end within the time
 * that one program has.
 */

#define ONLY_REPLACE TRUE

#include "test-music-import.c"
