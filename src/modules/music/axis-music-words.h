/*
 * axis-music-words.h - when two titles or two artists of music are one
 * SPDX-License-Identifier: AGPL-3.0-or-later
 *
 * (add-music-module, stage 1b; design.md section 5, "Words, titles and
 * artists".)  One file of rules, which the matcher of release names uses,
 * and later the import's fit of titles, recognition on disk and the ranking
 * of other sources' files.  Pure: no I/O.  Every function takes text from
 * outside and bounds it: text that is not valid UTF-8, or is longer than
 * 4 KiB, is no title (%NULL, or %FALSE).
 */

#ifndef AXIS_MUSIC_WORDS_H
#define AXIS_MUSIC_WORDS_H

#include <glib.h>

G_BEGIN_DECLS

/* The name a compilation's artist goes by. */
#define AXIS_MUSIC_VARIOUS_ARTISTS "Various Artists"

/**
 * axis_music_fold:
 * @text: (nullable): a title or an artist
 *
 * Folded to ASCII where it can be, lower case, apostrophes dropped, "&"
 * read as "and", and every run of what is not a letter or a digit made one
 * space: "Harbor's Song" is "harbors song".
 *
 * Returns: (transfer full) (nullable): the words, %NULL for no text
 */
gchar *
axis_music_fold(const gchar *text);

/**
 * axis_music_clean_title:
 * @text: (nullable): a title of a song or an album as written
 *
 * The title without what does not name another recording or album: a part
 * in brackets that names a featured artist, a remaster, explicit or clean,
 * a radio edit, a single or an album version, a soundtrack or "from ...",
 * an edition's note ("Deluxe Edition", "Expanded", "30th Anniversary
 * Edition") or "Bonus Track"; a " - suffix" that is such noise ("Remastered
 * 2009", "Mono", "Radio Edit") unless it names another recording (live,
 * acoustic, remix, instrumental, demo, unplugged, session); a trailing
 * "feat. ..." .  A note that changes the recording stays: "(Extended
 * Version)", "(Live)".  As written, not folded.
 *
 * Returns: (transfer full) (nullable): the cleaned title
 */
gchar *
axis_music_clean_title(const gchar *text);

/**
 * axis_music_core_title:
 * @text: (nullable): a title as written
 *
 * The cleaned title without any part in brackets: the words a file's name
 * must hold.
 *
 * Returns: (transfer full) (nullable): the core title
 */
gchar *
axis_music_core_title(const gchar *text);

/**
 * axis_music_titles_same:
 *
 * Whether two titles are one: their folded, cleaned forms are equal; or
 * they have as many words, and each pair of words is equal where a
 * censoring mark ("*", "%", "#", "@") stands for one letter, or where a
 * word of four letters or more that ends in "in" is the same word ending in
 * "ing" ("Goin'" and "Going").  "Example Light (Live Bonus Track)" is not
 * "Example Light", and "Sin" is not "Sing".  (Stage 4.)  The multiplication
 * sign (U+00D7) is the letter x, as a tag writes it; MusicBrainz's titles
 * of a track whose title is not known, "[untitled]", "[unknown]" and "[no
 * title]", and a bare "untitled", in any case, are one title; and a title of
 * which nothing is left folded, signs alone ("\\\\\\", "++++"), is compared
 * whole as written, trimmed: the same only as the same text.  Album titles
 * are compared by the same rules.
 */
gboolean
axis_music_titles_same(
	const gchar *a,
	const gchar *b
);

/**
 * AxisMusicTitleForm:
 *
 * The forms of one title that axis_music_titles_same() compares, made once
 * when a title is compared with many (a file's with every track's).
 */
typedef struct _AxisMusicTitleForm AxisMusicTitleForm;

/* The forms of @text, or %NULL when it is no title (%NULL, text that is not
 * readable, or nothing but spaces).  A title of which nothing is left
 * folded (signs alone) has a form of its text as written, trimmed. */
AxisMusicTitleForm *
axis_music_title_form_new(const gchar *text);

void
axis_music_title_form_free(AxisMusicTitleForm *form);

G_DEFINE_AUTOPTR_CLEANUP_FUNC(AxisMusicTitleForm, axis_music_title_form_free)

/* Its folded, cleaned form (as axis_music_fold() of the cleaned title, the
 * multiplication sign read as x); %NULL for a title of signs alone, which
 * has none and is compared whole. */
const gchar *
axis_music_title_form_folded(const AxisMusicTitleForm *form);

/* As axis_music_titles_same(), of two titles' forms; %FALSE when either is
 * %NULL.  Of two whole titles (axis_music_title_form_whole()): whether they are
 * one once their notes are left out, and a credit that only one of them has, or
 * of which they share a guest.  A credit in no brackets, which nothing bounds,
 * is left out only when both have the same, or the other title is a track's and
 * each guest is found inside the name of one of its artists.  Two titles that
 * credit guests of whom none is the same are not one. */
gboolean
axis_music_title_forms_same(
	const AxisMusicTitleForm *a,
	const AxisMusicTitleForm *b
);

/**
 * axis_music_title_form_whole:
 * @text: (nullable): a song's title as written
 *
 * (R10 of design.md section 13.)  The form for matching songs to a release
 * that a person chose, where a title is evidence by itself and recognition's
 * cleaning drops too much.  Two such forms are compared in three ways:
 *
 *  - axis_music_title_forms_exact(): nothing is left out.  This alone decides
 *    between two tracks, and says that one file is a copy of another.
 *  - axis_music_title_forms_same(): a note that makes no other recording is
 *    left out, and a featuring credit, where it is certain to be nothing else.
 *    This puts a song on a track that is the only one it may be.
 *  - axis_music_title_forms_alike(): every credit is left out.  This only says
 *    which tracks a song may be.
 *
 * A note that makes no other recording is a part in brackets, or a " -
 * suffix", that is nothing but "Remaster" or "Remastered" (with "Digital",
 * "Version" or a year), "Explicit", "Album Version" or "Bonus Track(s)".
 * Anything else stays and counts, "(Mono)", "(Radio Edit)", "(With Strings)",
 * "(with Ann Example)" and "(From the Hall)" too.
 *
 * A featuring credit is "feat.", "ft.", "ft" or "featuring" and what follows.
 * In brackets it is all that is in them, unless that has a word or a number
 * that may be of the song ("live", "remix", "with", "part"): then the part is
 * of the title.  In no brackets it goes on to the next bracket, " - " or the
 * end, and may have words of the song's own ("feat. Ann Example Rework").  One
 * with a "/", which joins two songs as well, or of more than eight guests is of
 * the title either way, but for axis_music_title_forms_alike().
 *
 * Returns: (transfer full) (nullable): the form
 */
AxisMusicTitleForm *
axis_music_title_form_whole(const gchar *text);

/* The same, of a track whose artists MusicBrainz lists as @artist (nullable),
 * a line with a comma or a joining word between two. */
AxisMusicTitleForm *
axis_music_title_form_track(
	const gchar *text,
	const gchar *artist
);

/* Whether two whole titles are the same with nothing left out: only case,
 * spaces, accents, quotes, dashes, brackets and the like, and how "feat." is
 * written, may differ.  The signs that tell titles apart ("#", "+", "?", "!",
 * "&") count: "Study in C#" is "Study in C sharp", and not "Study in C". */
gboolean
axis_music_title_forms_exact(
	const AxisMusicTitleForm *a,
	const AxisMusicTitleForm *b
);

/* Whether two whole titles may be of one song: they are the same once their
 * notes and every credit are left out, whatever else the credit may hold. */
gboolean
axis_music_title_forms_alike(
	const AxisMusicTitleForm *a,
	const AxisMusicTitleForm *b
);

/* As axis_music_title_forms_more(), with the harmless notes, the credits and the
 * signs of @a left out, and only where that begins @b: another version of it. */
gboolean
axis_music_title_forms_more_bare(
	const AxisMusicTitleForm *a,
	const AxisMusicTitleForm *b
);

/* Whether whole title @b has every word of @a in its order, and more: the same
 * title with a note or a credit that @a lacks, wherever it is. */
gboolean
axis_music_title_forms_more(
	const AxisMusicTitleForm *a,
	const AxisMusicTitleForm *b
);

/* A key that two forms of whole titles have in common only when they are
 * axis_music_title_forms_exact(); %NULL for a title not known
 * ("[untitled]").  The form's own. */
const gchar *
axis_music_title_form_key(const AxisMusicTitleForm *form);

/* Whether two forms of whole titles are not one, and have the same words
 * before their parts in brackets and their " - suffixes": another recording
 * of one song ("Example Light" and "Example Light (With Strings)"). */
gboolean
axis_music_title_forms_other_note(
	const AxisMusicTitleForm *a,
	const AxisMusicTitleForm *b
);

/* As axis_music_titles_same(), of the forms of the whole titles. */
gboolean
axis_music_titles_same_whole(
	const gchar *a,
	const gchar *b
);

/**
 * axis_music_artist_key:
 * @text: (nullable): an artist as written
 *
 * The folded artist without a leading "The" or a trailing ", The" ("The
 * Saltmere Lights" and "Saltmere Lights, The" are "saltmere lights"), and
 * "various artists" for Various Artists however it is written ("VA",
 * "V.A.", "Various").
 *
 * Returns: (transfer full) (nullable): the key
 */
gchar *
axis_music_artist_key(const gchar *text);

/* Whether @text names Various Artists ("Various Artists", "VA", "V.A.",
 * "Various", in any case). */
gboolean
axis_music_is_various(const gchar *text);

/**
 * axis_music_artists_same:
 *
 * Whether two artist credits are one: their keys are one, or the first
 * credited artist of either (what comes before a comma; "Ann Example & The
 * Placeholders" stays whole) is the other whole; or the two share a whole
 * name once each is split on ",", "&", "x", "and", "with", "vs" and "feat".
 * "Ann Example & Bo Sample" is "Bo Sample & Ann Example"; "Ann Example" is
 * not "Ann Sample"; a duo "Example & Sample" is not "Tom Sample"; "Sample"
 * is not "Bo Sample" (a name is never matched by a part of it).
 */
gboolean
axis_music_artists_same(
	const gchar *a,
	const gchar *b
);

/* The characters an ID3v1 tag holds of a title. */
#define AXIS_MUSIC_ID3V1_CHARS 30

/**
 * axis_music_less_edition:
 * @text: (nullable): an album's title as a tag or a folder writes it
 *
 * (Recognition's rule 6.)  axis_music_clean_title(), then without what ends
 * it and names an edition only: a part in brackets that holds "edition",
 * "remaster", "deluxe", "reissue" and the like ("(Northland Limited
 * Edition)", "[The Re-Masters]") or is "(2 CD)"; and the same in no brackets
 * ("Harbour Lights CD", "Harbour Lights - Deluxe Edition").  A word that says
 * what kind of release or recording it is stays, with the part it is in
 * ("EP", "[Split]", "(Limited Edition EP)", "(Live Deluxe Edition)"):
 * MusicBrainz keeps those as albums of their own.  Never empty for a text
 * that is not.  For a search and to name what it found, not to compare titles
 * otherwise.
 *
 * Returns: (transfer full) (nullable): the title
 */
gchar *
axis_music_less_edition(const gchar *text);

/* Whether @text has a word that says what kind of release or recording it is
 * ("EP", "single", "split", "compilation", "live", "remixes" and the like)
 * that @title does not have: @title may name another album. */
gboolean
axis_music_kind_lost(
	const gchar *text,
	const gchar *title
);

/* @text without "EP", "LP", "single", "split" and "compilation" at its end,
 * for a search whose results name nothing. */
gchar *
axis_music_less_kind(const gchar *text);

/* Whether an album's title says only that it is named as its artist
 * ("s/t", "self titled", "Self-Titled"). */
gboolean
axis_music_is_self_titled(const gchar *text);

/* Whether @text is as long as an ID3v1 tag can be (%AXIS_MUSIC_ID3V1_CHARS,
 * or one less when a space was last), so that it may be cut off. */
gboolean
axis_music_tag_cut_off(const gchar *text);

/* @text, when axis_music_tag_cut_off(), without the part in brackets that
 * was cut off before its end, else without its last word; else @text. */
gchar *
axis_music_less_cut_word(const gchar *text);

/**
 * axis_music_search_words:
 * @text: (nullable): a title or an artist as written
 *
 * Its words for a search that asks for each of them in any order, in lower
 * case with a space between them, without those that are written in more
 * than one way: a word with an apostrophe, one letter or digit alone, and
 * "the", "and", "pt", "vol" and the like (all of its words when no other is
 * left).  An abbreviation written with full stops ("L.A.") is left out too,
 * since MusicBrainz's search does not split it; when nothing else is left it
 * is one word, with its stops ("n.e.r.d.").
 *
 * Returns: (transfer full) (nullable): the words, %NULL for none
 */
gchar *
axis_music_search_words(const gchar *text);

/* Whether @text holds every word of @words, folded, in any order; *@more
 * (nullable) how many more words it has. */
gboolean
axis_music_holds_words(
	const gchar *text,
	const gchar *words,
	guint       *more
);

G_END_DECLS

#endif /* AXIS_MUSIC_WORDS_H */
