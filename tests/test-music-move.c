/*
 * test-music-move.c - albums moved to the names of the naming choice
 * SPDX-License-Identifier: AGPL-3.0-or-later
 *
 * (add-music-module, stage 8; the album is that of axis-test-fix-tags.h, three
 * songs 01.mp3 to 03.mp3 in "Bo Sample/Copperfen Nights (2019)".)
 */

#include "axis-test-music-move.h"

#define SPEC "openspec/changes/add-music-module/specs/music/spec.md"

/* ── What the plan says ─────────────────────────────────────────── */

/* Spec (music, "A rename plan brings albums to the naming choice, at a person's
 * word"): every file and folder with its name now and after; a cover, a cue
 * sheet and a folder of scans go with the album's folder; a lyrics file goes by
 * its song's name; and nothing is written. */
static void
test_plan(Fixture *fx, gconstpointer data)
{
	g_autoptr(GError) error = NULL;
	g_auto(AxisMusicMoveBatch) batch = { 0 };
	AxisDbConn *conn;
	gint64 plan = 0;

	an_album(fx);
	put_file(fx, FOLDER "/cover.jpg", "a cover");
	put_file(fx, FOLDER "/album.cue", "a cue sheet");
	put_file(fx, FOLDER "/Scans/back.jpg", "a scan");
	put_file(fx, FOLDER "/02.lrc", "the words");
	assert_things(fx, TRUE,
		"artist Bo Sample -> Bo Sample\n"
		"album " FOLDER " -> " FOLDER "\n"
		"song " FOLDER "/01.mp3 -> " FOLDER "/01 - Lantern Song.mp3 by temp\n"
		"song " FOLDER "/02.mp3 -> " FOLDER "/02 - Paper Harbour.mp3 by temp\n"
		"song " FOLDER "/03.mp3 -> " FOLDER "/03 - Quiet Engine.mp3 by temp\n"
		"lyrics " FOLDER "/02.lrc -> " FOLDER "/02 - Paper Harbour.lrc by temp\n"
		"beside " FOLDER "/Scans -> " FOLDER "/Scans\n"
		"beside " FOLDER "/Scans/back.jpg -> " FOLDER "/Scans/back.jpg\n"
		"beside " FOLDER "/album.cue -> " FOLDER "/album.cue names_songs\n"
		"beside " FOLDER "/cover.jpg -> " FOLDER "/cover.jpg\n");
	name_by(fx, "artist-year-album");
#define TO "Bo Sample/Bo Sample -2019- Copperfen Nights"
	assert_things(fx, FALSE,
		"album " FOLDER " -> " TO "\n"
		"song " FOLDER "/01.mp3 -> " TO "/01 - Lantern Song.mp3 by temp\n"
		"song " FOLDER "/02.mp3 -> " TO "/02 - Paper Harbour.mp3 by temp\n"
		"song " FOLDER "/03.mp3 -> " TO "/03 - Quiet Engine.mp3 by temp\n"
		"lyrics " FOLDER "/02.lrc -> " TO "/02 - Paper Harbour.lrc by temp\n");

	/* The plan of a person: its rows are the look. */
	g_assert_true(axis_music_move_plan(fx->music, AXIS_MUSIC_MOVE_SCOPE_ALL, 0, "alice", &plan, &error));
	g_assert_no_error(error);
	assert_q(fx, "making artist-year-album to_look 1", "SELECT concat_ws(' ', p.state, p.naming, a.state, (SELECT count(*)"
		" FROM job WHERE kind = 'music.move_plan' AND state = 'queued')) FROM music_move_plan p JOIN music_move_album a"
		" ON a.plan_id = p.id");
	conn = axis_db_pool_acquire(fx->t->pool, &error);
	g_assert_no_error(error);
	/* (A plan that is not whole has nothing to say yes to.) */
	g_assert_true(axis_music_move_batch(conn, plan, 0, &batch, &error));
	g_assert_cmpuint(batch.albums, ==, 0);
	axis_music_move_plan_make(fx->music, NULL, plan, &error);
	g_assert_no_error(error);
	assert_q(fx, "ready planned album-year", "SELECT concat_ws(' ', p.state, a.state, a.follows) FROM music_move_plan p"
		" JOIN music_move_album a ON a.plan_id = p.id");
	assert_q(fx, "10", "SELECT count(*) FROM music_move_file WHERE temp_name = '.axis-partial-' ||"
		" (3000000000000000000 + id)");
	g_assert_true(axis_music_move_batch(conn, plan, 0, &batch, &error));
	g_assert_no_error(error);
	g_assert_cmpuint(batch.albums, ==, 1);
	g_assert_cmpuint(batch.folders, ==, 1);
	g_assert_cmpuint(batch.renamed, ==, 4);
	/* (The folder of scans is one thing, and what is in it another.) */
	g_assert_cmpuint(batch.files, ==, 8);
	{
		g_autoptr(GPtrArray) stored = axis_music_move_things_load(conn, axis_test_library_n(fx->t,
			"SELECT id FROM music_move_album"), &error);
		g_autoptr(AxisMusicMoveLook) look = look_at_album(fx);
		g_autofree gchar *digest = g_strdup(batch.digest);
		AxisMusicMoveThing *thing;

		g_assert_no_error(error);
		g_assert_true(axis_music_move_things_same(stored, look->things));
		thing = g_ptr_array_index(stored, 3);
		thing->size++;
		g_assert_false(axis_music_move_things_same(stored, look->things));
		/* The yes is to these names. */
		sql(fx, "UPDATE music_move_file SET name_to = 'Another name.mp3' WHERE name_from = '01.mp3'");
		g_assert_true(axis_music_move_batch(conn, plan, 0, &batch, &error));
		g_assert_cmpstr(batch.digest, !=, digest);
	}
	axis_db_pool_release(fx->t->pool, conn);
	{
		g_autofree gchar *song = song_path(fx, 1);

		g_assert_true(g_file_test(song, G_FILE_TEST_EXISTS));
	}
	g_assert_true(axis_music_move_plan(fx->music, AXIS_MUSIC_MOVE_SCOPE_ALBUM, the_album(fx), "alice", NULL, &error));
	g_assert_no_error(error);
	g_assert_false(axis_music_move_plan(fx->music, AXIS_MUSIC_MOVE_SCOPE_ALBUM, 999, "alice", NULL, &error));
	g_assert_error(error, AXIS_MUSIC_ERROR, AXIS_MUSIC_ERROR_NOT_FOUND);
}

/* An album in another artist's folder, and one in none: the artist's folder is
 * found in any letters, or made; the old one goes when nothing is left in it. */
static void
test_artist_folder(Fixture *fx, gconstpointer data)
{
	an_album(fx);
	move_file(fx, FOLDER, "Unsorted/Copperfen Nights (2019)");
	scan(fx);
	sql(fx, "UPDATE music_disk_unit SET path = 'Unsorted/Copperfen Nights (2019)'");
	/* ("Bo Sample" is there still, and empty.) */
	assert_things(fx, FALSE,
		"artist Unsorted -> Unsorted empties\n"
		"album Unsorted/Copperfen Nights (2019) -> " FOLDER "\n"
		"song Unsorted/Copperfen Nights (2019)/01.mp3 -> " FOLDER "/01 - Lantern Song.mp3 by temp\n"
		"song Unsorted/Copperfen Nights (2019)/02.mp3 -> " FOLDER "/02 - Paper Harbour.mp3 by temp\n"
		"song Unsorted/Copperfen Nights (2019)/03.mp3 -> " FOLDER "/03 - Quiet Engine.mp3 by temp\n");
	{
		g_autofree gchar *artist = g_build_filename(fx->disk, "music", ARTIST_FOLDER, NULL);

		g_assert_cmpint(g_rmdir(artist), ==, 0);
	}
	put_file(fx, "Unsorted/notes.txt", "a person's notes");
	{
		g_autoptr(AxisMusicMoveLook) look = look_at_album(fx);
		g_autofree gchar *text = things_text(look, FALSE);

		g_assert_true(g_str_has_prefix(text, "artist Unsorted -> Unsorted empties\nartist (made) -> Bo Sample\n"
			"album Unsorted/"));
	}
	move_file(fx, "Unsorted/notes.txt", "bo sample/notes.txt");
	{
		g_autoptr(AxisMusicMoveLook) look = look_at_album(fx);

		g_assert_cmpstr(look->reason, ==, NULL);
		g_assert_cmpstr(look->folder_to, ==, "bo sample/Copperfen Nights (2019)");
	}
	/* The folder that the artist's row names is gone, and one like it is there. */
	sql(fx, "INSERT INTO music_artist (artist_id) SELECT id FROM meta_music_artist;"
		"INSERT INTO music_artist_folder (artist_id, root_id, folder) SELECT m.id, r.id, 'Bo Sample' FROM music_artist m,"
		" library_root r");
	assert_left(fx, "folder_taken", "Unsorted/Copperfen Nights (2019) and bo sample");
}

/* A name that something has, or one like it; a folder that another has; two
 * songs of one track; a stale row of the index. */
static void
test_taken(Fixture *fx, gconstpointer data)
{
	an_album(fx);
	put_file(fx, FOLDER "/01 - lantern song.MP3", "a file of another, which is no audio of the album's");
	/* (An audio file: the folder would stay, and its name is in the way.) */
	assert_left(fx, "taken", FOLDER "/01.mp3 and " FOLDER "/01 - lantern song.MP3");
	move_file(fx, FOLDER "/01 - lantern song.MP3", "Elsewhere/x.txt");
	name_by(fx, "year-album");
	put_file(fx, ARTIST_FOLDER "/2019 - COPPERFEN Nights/x.txt", "another folder");
	assert_left(fx, "folder_taken", FOLDER " and " ARTIST_FOLDER "/2019 - COPPERFEN Nights");
	name_by(fx, "album-year");
	sql(fx, "INSERT INTO meta_music_medium (release_id, position, format, track_count) SELECT id, 2, 'CD', 1"
		" FROM meta_music_release;"
		"UPDATE meta_music_track SET title = 'Lantern Song', medium = 2, position = 1 WHERE position = 3");
	assert_left(fx, "same_name", FOLDER "/01.mp3 and " FOLDER "/03.mp3");
}

static void
test_index_has_name(Fixture *fx, gconstpointer data)
{
	put_songs(fx, 12);
	put_file(fx, FOLDER "/02 - Paper Harbour.mp3", "a song that goes");
	{
		g_autofree gchar *path = g_build_filename(fx->folder, "02 - Paper Harbour.mp3", NULL);

		scan(fx);
		g_assert_cmpint(g_unlink(path), ==, 0);
	}
	make_album(fx);
	assert_q(fx, "1", "SELECT count(*) FROM library_file WHERE rel_path LIKE '%Paper Harbour.mp3' AND state <> 'present'");
	assert_left(fx, "index_has_name", FOLDER "/02 - Paper Harbour.mp3");
}

/* Its folder holds a song that is not the album's, or another album: the files
 * get their names in it, and the folder is not moved. */
static void
test_folder_stays(Fixture *fx, gconstpointer data)
{
	an_album(fx);
	name_by(fx, "album");
	if (data == NULL) {
		/* (At any depth, whether or not the index has it.) */
		put_file(fx, FOLDER "/Live/Old/a song.flac", "another song");
	} else {
		sql(fx, "INSERT INTO music_disk_unit (root_id, path, shown, stamp, kind) SELECT id, '" FOLDER "/Live', '" FOLDER
			"/Live', repeat('1', 64), 'album' FROM library_root");
	}
	{
		g_autoptr(AxisMusicMoveLook) look = look_at_album(fx);
		g_autofree gchar *text = things_text(look, FALSE);

		g_assert_cmpstr(look->reason, ==, NULL);
		g_assert_cmpstr(look->folder_stays, ==, data == NULL ? "other_songs" : "other_album");
		g_assert_cmpstr(look->folder_to, ==, FOLDER);
		g_assert_cmpstr(text, ==, "song " FOLDER "/01.mp3 -> " FOLDER "/01 - Lantern Song.mp3 by temp\n"
			"song " FOLDER "/02.mp3 -> " FOLDER "/02 - Paper Harbour.mp3 by temp\n"
			"song " FOLDER "/03.mp3 -> " FOLDER "/03 - Quiet Engine.mp3 by temp\n");
	}
}

/* Which albums are left as they are, and why. */
static void
test_left(Fixture *fx, gconstpointer data)
{
	an_album(fx);
	fx->hooks.fs_type = 0x65735546;	/* FUSE */
	assert_left(fx, "filesystem", NULL);
	fx->hooks.fs_type = 0xef53;
	sql(fx, "UPDATE music_disk_unit SET state = 'pending'");
	assert_left(fx, "folder_not_sure", NULL);
	sql(fx, "UPDATE music_disk_unit SET state = 'sure'; UPDATE library_root SET mode = 'import'");
	assert_left(fx, "library_mode", NULL);
	sql(fx, "UPDATE library_root SET mode = 'keep'");
	sql(fx, "UPDATE library_file SET pinned = true, pinned_downloads = true WHERE rel_path LIKE '%02.mp3'");
	assert_left(fx, "downloads", FOLDER "/02.mp3");
	sql(fx, "UPDATE library_file SET pinned = false, pinned_downloads = false");
	{
		g_autofree gchar *song = song_path(fx, 3);
		g_autofree gchar *further = g_build_filename(fx->disk, "music", "further.mp3", NULL);

		/* (The disk has it, and the index not yet.) */
		g_assert_cmpint(link(song, further), ==, 0);
		assert_left(fx, "hard_link", FOLDER "/03.mp3");
		g_assert_cmpint(g_unlink(further), ==, 0);
		put_file(fx, FOLDER "/.axis-partial-3000000000000000009", "left by a crash");
		assert_left(fx, "axis_name", FOLDER "/.axis-partial-3000000000000000009");
		move_file(fx, FOLDER "/.axis-partial-3000000000000000009", "x.txt");
		append_to(song);
		assert_left(fx, "changed_since_scan", FOLDER "/03.mp3");
	}
}

/* A conversion writes a new file in a song's place: that album is left until it
 * is done. */
static void
test_converting(Fixture *fx, gconstpointer data)
{
	(void)data;
	an_album(fx);
	sql(fx, "INSERT INTO conversion (file_id, volume_id, root_id, root_path, rel_path, new_rel_path, container, revision_id,"
		" outcome, state, requested_by, verdict, src_size, src_mtime_sec, src_mtime_nsec, src_ctime_sec, src_ctime_nsec,"
		" src_inode, src_nlink) SELECT f.id, f.volume_id, f.root_id, 'music', f.rel_path, f.rel_path, 'mkv',"
		" (SELECT min(id) FROM conversion_profile_revision), 'replace', 'queued', 'alice', 'safe', f.size, f.mtime_sec,"
		" f.mtime_nsec, f.ctime_sec, f.ctime_nsec, f.inode, 1 FROM library_file f WHERE f.rel_path LIKE '%02.mp3'");
	assert_left(fx, "converting", FOLDER "/02.mp3");
	sql(fx, "DELETE FROM conversion");
	assert_things(fx, FALSE, "song " FOLDER "/01.mp3 -> " FOLDER "/01 - Lantern Song.mp3 by temp\n"
		"song " FOLDER "/02.mp3 -> " FOLDER "/02 - Paper Harbour.mp3 by temp\n"
		"song " FOLDER "/03.mp3 -> " FOLDER "/03 - Quiet Engine.mp3 by temp\n");
}

/* The artist's folder that an album would go into is a symbolic link: that is
 * said, and not that it is on another disk. */
static void
test_link(Fixture *fx, gconstpointer data)
{
	g_autofree gchar *artist = g_path_get_dirname(fx->folder);

	(void)data;
	an_album(fx);
	move_file(fx, FOLDER, "Unsorted/Copperfen Nights (2019)");
	scan(fx);
	sql(fx, "UPDATE music_disk_unit SET path = 'Unsorted/Copperfen Nights (2019)'");
	g_assert_cmpint(g_rmdir(artist), ==, 0);
	g_assert_cmpint(symlink("Unsorted", artist), ==, 0);
	assert_left(fx, "folder_is_link", ARTIST_FOLDER);
	g_assert_nonnull(strstr(axis_music_move_reason_text("folder_is_link"), "symbolic link"));
}

/* Two albums whose folders have each other's names, and two that would get one
 * folder, are all left as they are. */
static void
test_swapped_folders(Fixture *fx, gconstpointer data)
{
	g_autoptr(GError) error = NULL;
	gint64 plan = 0;

	an_album(fx);
	if (data == NULL) {
		/* "Copperfen Nights" is in "Quiet Rooms (2019)", and the other way. */
		move_file(fx, FOLDER, ARTIST_FOLDER "/Quiet Rooms (2019)");
		scan(fx);
		sql(fx, "UPDATE music_disk_unit SET path = '" ARTIST_FOLDER "/Quiet Rooms (2019)'");
		second_album(fx, FOLDER, "Quiet Rooms");
	} else {
		move_file(fx, FOLDER, ARTIST_FOLDER "/One");
		scan(fx);
		sql(fx, "UPDATE music_disk_unit SET path = '" ARTIST_FOLDER "/One'");
		second_album(fx, ARTIST_FOLDER "/Two", "Copperfen nights");
	}
	g_assert_true(axis_music_move_plan(fx->music, AXIS_MUSIC_MOVE_SCOPE_FOLDER, fx->root_id, "alice", &plan, &error));
	g_assert_true(axis_music_move_plan_make(fx->music, NULL, plan, &error));
	g_assert_no_error(error);
	if (data == NULL)
		assert_q(fx, "left folder_taken " ARTIST_FOLDER "/Quiet Rooms (2019) and " FOLDER " | left folder_taken " FOLDER
			" and " ARTIST_FOLDER "/Quiet Rooms (2019)", "SELECT string_agg(concat_ws(' ', state, reason, said), ' | '"
			" ORDER BY album_id) FROM music_move_album");
	else
		assert_q(fx, "left folder_wanted_twice " ARTIST_FOLDER "/Two | left folder_wanted_twice " ARTIST_FOLDER "/One",
			"SELECT string_agg(concat_ws(' ', state, reason, said), ' | ' ORDER BY album_id) FROM music_move_album");
}

/* An album of two discs: the folders "CD1" and "CD2" get the names of the
 * choice as folders, with what is in them; one folder that holds songs of both
 * gives them up, and goes when nothing else is in it. */
static void
test_discs(Fixture *fx, gconstpointer data)
{
	an_album(fx);
	sql(fx, "UPDATE meta_music_release SET media_count = 2;"
		"INSERT INTO meta_music_medium (release_id, position, format, track_count) SELECT id, 2, 'CD', 1"
		" FROM meta_music_release;"
		"UPDATE meta_music_track SET medium = 2, position = 1 WHERE position = 3");
	move_file(fx, FOLDER "/01.mp3", FOLDER "/CD1/01.mp3");
	move_file(fx, FOLDER "/02.mp3", FOLDER "/CD1/02.mp3");
	move_file(fx, FOLDER "/03.mp3", data == NULL ? FOLDER "/CD2/03.mp3" : FOLDER "/CD1/03.mp3");
	put_file(fx, FOLDER "/CD1/rip.log", "a log");
	scan(fx);
	if (data == NULL) {
		assert_things(fx, TRUE,
			"artist Bo Sample -> Bo Sample\n"
			"album " FOLDER " -> " FOLDER "\n"
			"disc " FOLDER "/CD1 -> " FOLDER "/Disc 1 by temp\n"
			"disc " FOLDER "/CD2 -> " FOLDER "/Disc 2 by temp\n"
			"song " FOLDER "/CD1/01.mp3 -> " FOLDER "/Disc 1/01 - Lantern Song.mp3 by temp\n"
			"song " FOLDER "/CD1/02.mp3 -> " FOLDER "/Disc 1/02 - Paper Harbour.mp3 by temp\n"
			"song " FOLDER "/CD2/03.mp3 -> " FOLDER "/Disc 2/01 - Quiet Engine.mp3 by temp\n"
			"beside " FOLDER "/CD1/rip.log -> " FOLDER "/Disc 1/rip.log\n");
		return;
	}
	assert_things(fx, FALSE,
		"disc (made) -> " FOLDER "/Disc 1\n"
		"disc (made) -> " FOLDER "/Disc 2\n"
		"song " FOLDER "/CD1/01.mp3 -> " FOLDER "/Disc 1/01 - Lantern Song.mp3 by temp\n"
		"song " FOLDER "/CD1/02.mp3 -> " FOLDER "/Disc 1/02 - Paper Harbour.mp3 by temp\n"
		"song " FOLDER "/CD1/03.mp3 -> " FOLDER "/Disc 2/01 - Quiet Engine.mp3 by temp\n");
	move_file(fx, FOLDER "/CD1/rip.log", FOLDER "/rip.log");
	{
		g_autoptr(AxisMusicMoveLook) look = look_at_album(fx);
		g_autofree gchar *text = things_text(look, FALSE);

		g_assert_true(g_str_has_prefix(text, "disc " FOLDER "/CD1 -> " FOLDER "/CD1 empties\n"));
	}
}

int
main(int argc, char **argv)
{
	g_test_init(&argc, &argv, NULL);
	AXIS_TEST_ADD_DB_CASE("/music/rename/plan", Fixture, NULL, test_plan);
	AXIS_TEST_ADD_DB_CASE("/music/rename/artist-folder", Fixture, NULL, test_artist_folder);
	AXIS_TEST_ADD_DB_CASE("/music/rename/taken", Fixture, NULL, test_taken);
	AXIS_TEST_ADD_DB_CASE("/music/rename/index-has-name", Fixture, NULL, test_index_has_name);
	AXIS_TEST_ADD_DB_CASE("/music/rename/folder-with-other-songs", Fixture, NULL, test_folder_stays);
	AXIS_TEST_ADD_DB_CASE("/music/rename/folder-unit-below", Fixture, "unit", test_folder_stays);
	AXIS_TEST_ADD_DB_CASE("/music/rename/filesystem-left", Fixture, NULL, test_left);
	AXIS_TEST_ADD_DB_CASE("/music/rename/converting-left", Fixture, NULL, test_converting);
	AXIS_TEST_ADD_DB_CASE("/music/rename/folder-is-link", Fixture, NULL, test_link);
	AXIS_TEST_ADD_DB_CASE("/music/rename/swapped-folders-left", Fixture, NULL, test_swapped_folders);
	AXIS_TEST_ADD_DB_CASE("/music/rename/folder-wanted-twice", Fixture, "twice", test_swapped_folders);
	AXIS_TEST_ADD_DB_CASE("/music/rename/discs", Fixture, NULL, test_discs);
	AXIS_TEST_ADD_DB_CASE("/music/rename/discs-in-one-folder", Fixture, "one", test_discs);
	return g_test_run();
}
