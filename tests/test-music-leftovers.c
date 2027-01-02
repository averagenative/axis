/*
 * test-music-leftovers.c - what becomes of an album's download at its client
 * after the import (add-music-module): its folder goes only when everything in
 * it is accounted for
 * SPDX-License-Identifier: AGPL-3.0-or-later
 *
 * The cases stand in test-music-import.c, whose fixture, files and helpers they
 * use; add_leftover_cases() there lists them.  They are a program of their own
 * because the two together would not end within the time that one program has.
 */

#define ONLY_LEFTOVERS TRUE

#include "test-music-import.c"
