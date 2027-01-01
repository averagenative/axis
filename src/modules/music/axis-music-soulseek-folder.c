/*
 * axis-music-soulseek-folder.c - what the people on Soulseek offer, read as
 * releases of one album
 * SPDX-License-Identifier: AGPL-3.0-or-later
 *
 * (add-music-module, stage 8; design.md section 15.)  See
 * axis-music-soulseek-folder.h for the rules.
 */

#include "modules/music/axis-music-soulseek-folder.h"

#include <string.h>

#include <json-glib/json-glib.h>

#include "import/axis-import-name.h"
#include "probe/axis-probe-json.h"

static void
file_free(gpointer data)
{
	AxisMusicSoulseekFile *file = data;

	g_free(file->name);
	g_free(file);
}

static void
part_free(gpointer data)
{
	AxisMusicSoulseekPart *part = data;

	g_free(part->folder);
	g_free(part);
}

static AxisMusicSoulseekFolder *
folder_new(
	const gchar *user,
	const gchar *name
){
	AxisMusicSoulseekFolder *folder = g_new0(AxisMusicSoulseekFolder, 1);

	folder->user = g_strdup(user);
	folder->folder = g_strdup(name);
	folder->key = axis_music_soulseek_folder_key(user, name);
	folder->parts = g_ptr_array_new_with_free_func(part_free);
	folder->files = g_ptr_array_new_with_free_func(file_free);
	return folder;
}

void
axis_music_soulseek_folder_free(AxisMusicSoulseekFolder *folder)
{
	if (folder == NULL)
		return;
	g_free(folder->user);
	g_free(folder->folder);
	g_free(folder->key);
	g_ptr_array_unref(folder->parts);
	g_ptr_array_unref(folder->files);
	g_free(folder->refused);
	g_free(folder);
}

static void
refuse(
	AxisMusicSoulseekFolder *folder,
	const gchar             *code,
	gchar                   *words
){
	if (folder->code != NULL) {
		g_free(words);
		return;
	}
	folder->code = code;
	folder->refused = words;
}

gchar *
axis_music_soulseek_folder_key(
	const gchar *user,
	const gchar *folder
){
	g_autoptr(GChecksum) sum = g_checksum_new(G_CHECKSUM_SHA256);

	g_checksum_update(sum, (const guchar *)user, (gssize)strlen(user) + 1);
	g_checksum_update(sum, (const guchar *)folder, (gssize)strlen(folder));
	return g_strconcat("soulseek:", g_checksum_get_string(sum), NULL);
}

gchar *
axis_music_soulseek_folder_name(const AxisMusicSoulseekFolder *folder)
{
	glong room = AXIS_MUSIC_SOULSEEK_NAME_CHARS - g_utf8_strlen(folder->user, -1) - 1;
	glong length = g_utf8_strlen(folder->folder, -1);
	const gchar *from = length > room ? g_utf8_offset_to_pointer(folder->folder, length - room + 3) : folder->folder;

	return g_strdup_printf("%s:%s%s", folder->user, length > room ? "..." : "", from);
}

/* What splits @name into folders: '\', or '/' when it has none. */
static const gchar *
last_separator(const gchar *name)
{
	const gchar *at = strrchr(name, '\\');

	return at != NULL ? at : strrchr(name, '/');
}

const gchar *
axis_music_soulseek_own_name(const gchar *folder)
{
	const gchar *at = last_separator(folder);

	if (at != NULL)
		return at + 1;
	/* (A release's name of a folder at the top; no user name holds a slash, and
	 * a folder's name of its own may hold a colon.) */
	return folder;
}

/* ── Grouping ───────────────────────────────────────────────────── */

/* The files of one folder of the peer's. */
typedef struct
{
	gchar     *folder;
	gchar      separator;
	gint       disc;	/* its last name reads as one, and it is in a folder: @parent */
	gchar     *parent;	/* nullable */
	gboolean   titled;	/* a word follows the number, as in "CD 10 Hits" */
	GPtrArray *files;	/* AxisSlskdFile, borrowed: its audio */
	gboolean   hostile;	/* an audio file whose name fails is in it */
} Group;

static void
group_free(gpointer data)
{
	Group *group = data;

	g_free(group->folder);
	g_free(group->parent);
	g_ptr_array_unref(group->files);
	g_free(group);
}

/* Whether a plain word follows the number of a disc's folder: "CD 10 Hits", and
 * not "CD1", "CD 1 (Bonus)" or "Disc 2 - Live". */
static gboolean
disc_titled(const gchar *name)
{
	const gchar *p = name;

	while (*p != '\0' && !g_ascii_isdigit(*p))
		p++;
	while (g_ascii_isdigit(*p))
		p++;
	while (*p == ' ' || *p == '_' || *p == '.')
		p++;
	return *p != '\0' && g_unichar_isalnum(g_utf8_get_char(p));
}

static Group *
group_of(
	GPtrArray   *groups,
	GHashTable  *by_name,
	const gchar *name,
	const gchar *at
){
	g_autofree gchar *folder = g_strndup(name, (gsize)(at - name));
	Group *group = g_hash_table_lookup(by_name, folder);
	const gchar *up;

	if (group != NULL)
		return group;
	group = g_new0(Group, 1);
	group->folder = g_steal_pointer(&folder);
	group->separator = *at;
	group->files = g_ptr_array_new();
	up = last_separator(group->folder);
	group->disc = axis_music_disc_of_dir(up != NULL ? up + 1 : group->folder);
	group->titled = group->disc > 0 && disc_titled(up != NULL ? up + 1 : group->folder);
	if (group->disc > 0 && up != NULL)
		group->parent = g_strndup(group->folder, (gsize)(up - group->folder));
	g_ptr_array_add(groups, group);
	g_hash_table_insert(by_name, group->folder, group);
	return group;
}

/* (The end of a name that is too long may have been cut off.) */
static gboolean
reads_as_audio(const AxisSlskdFile *file)
{
	const gchar *name = file->name != NULL ? file->name : file->hostile;
	const gchar *at = name != NULL ? last_separator(name) : NULL;

	if (name == NULL)
		return FALSE;
	at = at != NULL ? at + 1 : name;
	return axis_import_audio_extension(at, strlen(at)) || (file->name == NULL && strlen(name) > AXIS_SLSKD_NAME_MAX);
}

static GPtrArray *
groups_of(const AxisSlskdPeer *peer)
{
	GPtrArray *groups = g_ptr_array_new_with_free_func(group_free);
	g_autoptr(GHashTable) by_name = g_hash_table_new(g_str_hash, g_str_equal);
	guint i;

	for (i = 0; i < peer->files->len; i++) {
		const AxisSlskdFile *file = g_ptr_array_index(peer->files, i);
		const gchar *name = file->name != NULL ? file->name : file->hostile;
		const gchar *at = name != NULL ? last_separator(name) : NULL;
		gboolean audio;
		Group *group;

		/* (A file in no folder is no release.) */
		if (at == NULL || at == name)
			continue;
		if (file->name == NULL) {
			g_autofree gchar *folder = g_strndup(name, (gsize)(at - name));

			/* (A folder whose own name fails is none of those read here.) */
			if (!axis_slskd_name_valid(folder))
				continue;
		}
		audio = reads_as_audio(file);
		group = group_of(groups, by_name, name, at);
		if (!audio)
			continue;
		if (file->name == NULL)
			group->hostile = TRUE;
		else
			g_ptr_array_add(group->files, (gpointer)file);
	}
	return groups;
}

/* ── What a folder is refused for ───────────────────────────────── */

/* As slskd names the file on disk, on a file system that folds case or writes
 * Unicode its own way: what two files must not share. */
static gchar *
landing_name(const gchar *name)
{
	g_autofree gchar *plain = g_strdelimit(g_strdup(name), "/", '_');
	g_autofree gchar *composed = g_utf8_normalize(plain, -1, G_NORMALIZE_NFC);
	g_autofree gchar *folded = composed != NULL ? g_utf8_casefold(composed, -1) : NULL;

	return folded != NULL ? g_utf8_normalize(folded, -1, G_NORMALIZE_NFC) : NULL;
}

static void
add_group(
	AxisMusicSoulseekFolder *folder,
	const Group             *group,
	gint                     disc
){
	AxisMusicSoulseekPart *part = g_new0(AxisMusicSoulseekPart, 1);
	guint i;

	part->disc = disc;
	part->folder = g_strdup(group->folder);
	part->separator = group->separator;
	g_ptr_array_add(folder->parts, part);
	if (group->hostile)
		refuse(folder, "name", g_strdup("a song of it has a name that Axis does not ask for"));
	for (i = 0; i < group->files->len; i++) {
		const AxisSlskdFile *from = g_ptr_array_index(group->files, i);
		AxisMusicSoulseekFile *file = g_new0(AxisMusicSoulseekFile, 1);

		file->name = g_strdup(last_separator(from->name) + 1);
		file->part = folder->parts->len - 1;
		file->size = from->size;
		file->bit_rate = from->bit_rate;
		file->bit_depth = from->bit_depth;
		file->sample_rate = from->sample_rate;
		file->length_s = from->length_s;
		file->variable = from->variable;
		g_ptr_array_add(folder->files, file);
		if (from->locked)
			refuse(folder, "locked", g_strdup("its peer keeps songs of it locked"));
		else if (from->size <= 0)
			refuse(folder, "empty", g_strdup("a song of it has no bytes"));
		else if (from->size > AXIS_SLSKD_FILE_BYTES_MAX)
			refuse(folder, "large", g_strdup("a song of it is larger than 2 GiB"));
	}
}

/* The codec of a file by its extension: NONE for one that no profile takes. */
static AxisMusicCodec
codec_of(const gchar *name)
{
	static const struct {
		const gchar    *ext;
		AxisMusicCodec  codec;
	} codecs[] = {
		{ ".flac", AXIS_MUSIC_CODEC_FLAC }, { ".mp3", AXIS_MUSIC_CODEC_MP3 }, { ".m4a", AXIS_MUSIC_CODEC_AAC },
		{ ".ogg", AXIS_MUSIC_CODEC_VORBIS }, { ".opus", AXIS_MUSIC_CODEC_OPUS }, { ".wv", AXIS_MUSIC_CODEC_WAVPACK },
		{ ".ape", AXIS_MUSIC_CODEC_APE }, { ".wav", AXIS_MUSIC_CODEC_WAV }
	};
	g_autofree gchar *ext = axis_import_extension(name, strlen(name));
	guint i;

	for (i = 0; ext != NULL && i < G_N_ELEMENTS(codecs); i++) {
		if (strcmp(ext, codecs[i].ext) == 0)
			return codecs[i].codec;
	}
	return AXIS_MUSIC_CODEC_NONE;
}

/* The rules that need its files and nothing of the album. */
static void
check_files(AxisMusicSoulseekFolder *folder)
{
	g_autoptr(GHashTable) seen = g_hash_table_new_full(g_str_hash, g_str_equal, g_free, NULL);
	g_autofree gchar *first = NULL;
	guint i;

	if (folder->files->len == 0) {
		refuse(folder, "no_audio", g_strdup("it has no song"));
		return;
	}
	if (folder->files->len > AXIS_SLSKD_MAX_BATCH_FILES) {
		refuse(folder, "many", g_strdup_printf("it has %u songs, more than Axis matches by itself", folder->files->len));
		return;
	}
	folder->size = 0;
	for (i = 0; i < folder->files->len; i++) {
		const AxisMusicSoulseekFile *file = g_ptr_array_index(folder->files, i);
		g_autofree gchar *landing = landing_name(file->name);
		g_autofree gchar *ext = axis_import_extension(file->name, strlen(file->name));

		if (landing == NULL || !g_hash_table_add(seen, g_strdup_printf("%u/%s", file->part, landing)))
			refuse(folder, "same_name", g_strdup("two songs of it would land on one name"));
		if (first == NULL)
			first = g_strdup(ext);
		if (g_strcmp0(ext, first) != 0)
			refuse(folder, "mixed", g_strdup_printf("its songs are of two formats (%s and %s)", first, ext));
		if (codec_of(file->name) == AXIS_MUSIC_CODEC_NONE)
			refuse(folder, "format", g_strdup_printf("its songs are %s files, which no profile takes", ext));
		folder->size += CLAMP(file->size, 0, AXIS_SLSKD_FILE_BYTES_MAX);
	}
}

static gint
compare_parts(
	gconstpointer a,
	gconstpointer b
){
	return (*(const Group *const *)a)->disc - (*(const Group *const *)b)->disc;
}

/* The disc folders @discs of @parent as one release. */
static AxisMusicSoulseekFolder *
join(
	const AxisSlskdPeer *peer,
	const gchar         *parent,
	GPtrArray           *discs,
	const Group         *beside	/* nullable: @parent's own files */
){
	AxisMusicSoulseekFolder *folder = folder_new(peer->user, parent);
	guint i;

	if (beside != NULL && (beside->files->len > 0 || beside->hostile))
		refuse(folder, "beside", g_strdup("it has songs beside its discs' folders"));
	if (discs->len > AXIS_SLSKD_MAX_PARTS) {
		refuse(folder, "discs", g_strdup_printf("it has %u discs, more than the %d that Axis asks for", discs->len,
			AXIS_SLSKD_MAX_PARTS));
		return folder;
	}
	g_ptr_array_sort(discs, compare_parts);
	for (i = 0; i < discs->len; i++) {
		const Group *disc = g_ptr_array_index(discs, i);

		if (i > 0 && ((const Group *)g_ptr_array_index(discs, i - 1))->disc == disc->disc)
			refuse(folder, "discs", g_strdup_printf("two of its folders are disc %d", disc->disc));
		add_group(folder, disc, disc->disc);
	}
	return folder;
}

GPtrArray *
axis_music_soulseek_folders(const AxisSlskdPeer *peer)
{
	GPtrArray *folders = g_ptr_array_new_with_free_func((GDestroyNotify)axis_music_soulseek_folder_free);
	g_autoptr(GPtrArray) groups = groups_of(peer);
	g_autoptr(GHashTable) joined = g_hash_table_new(g_str_hash, g_str_equal);
	g_autoptr(GHashTable) by_name = g_hash_table_new(g_str_hash, g_str_equal);
	g_autoptr(GHashTable) discs_of = g_hash_table_new_full(g_str_hash, g_str_equal, NULL,
		(GDestroyNotify)g_ptr_array_unref);
	guint i;

	for (i = 0; i < groups->len; i++) {
		Group *group = g_ptr_array_index(groups, i);
		GPtrArray *discs;

		g_hash_table_insert(by_name, group->folder, group);
		/* (A disc's folder with no song, its covers say, is no disc.) */
		if (group->parent == NULL || (group->files->len == 0 && !group->hostile))
			continue;
		discs = g_hash_table_lookup(discs_of, group->parent);
		if (discs == NULL) {
			discs = g_ptr_array_new();
			g_hash_table_insert(discs_of, group->parent, discs);
		}
		g_ptr_array_add(discs, group);
	}
	/* (Alone in its folder, one that a word follows is an album's own name.) */
	for (i = 0; i < groups->len; i++) {
		Group *group = g_ptr_array_index(groups, i);
		GPtrArray *discs = group->titled && group->parent != NULL ? g_hash_table_lookup(discs_of, group->parent) : NULL;

		if (!group->titled || (discs != NULL && (discs->len > 1 || g_ptr_array_index(discs, 0) != group)))
			continue;
		if (discs != NULL)
			g_hash_table_remove(discs_of, group->parent);
		g_clear_pointer(&group->parent, g_free);
		group->disc = 0;
	}
	for (i = 0; i < groups->len; i++) {
		const Group *group = g_ptr_array_index(groups, i);
		const gchar *name = group->folder;
		GPtrArray *discs = g_hash_table_lookup(discs_of, group->folder);
		AxisMusicSoulseekFolder *folder;

		if (discs == NULL && group->parent != NULL && (group->files->len > 0 || group->hostile)) {
			name = group->parent;
			discs = g_hash_table_lookup(discs_of, group->parent);
		}
		if (discs != NULL) {
			if (!g_hash_table_add(joined, (gpointer)name))
				continue;
			folder = join(peer, name, discs, g_hash_table_lookup(by_name, name));
		} else {
			folder = folder_new(peer->user, name);
			add_group(folder, group, group->disc);
		}
		folder->free_slot = peer->free_slot;
		folder->queue_length = peer->queue_length;
		folder->speed = peer->speed;
		check_files(folder);
		g_ptr_array_add(folders, folder);
	}
	return folders;
}

/* ── The fit and the format ─────────────────────────────────────── */

typedef struct
{
	AxisMusicAssignment fit;
	guint               release;
	gboolean            found;
	gboolean            whole;
	guint               lacking;
} Best;

/* The songs that the album lacks and @fit has no file for. */
static guint
lacking_of(
	const AxisMusicSoulseekRelease *release,
	const AxisMusicAssignment      *fit
){
	guint n = 0;
	guint i;

	for (i = 0; i < fit->n_tracks; i++) {
		if (fit->file_of[i] < 0 && (release->had == NULL || !release->had[i]))
			n++;
	}
	return n;
}

/* The release that @files fit best, of those with a track for each file: with
 * @part, whatever it has no file for. */
static void
best_fit(
	const AxisMusicSoulseekWanted *wanted,
	const AxisMusicFolderFacts    *about,
	const AxisMusicFileFacts      *files,
	guint                          n_files,
	gboolean                       part,
	Best                          *best
){
	AxisMusicFolderFacts folder = *about;
	guint i;

	folder.present_only = part;
	for (i = 0; i < wanted->n_releases; i++) {
		const AxisMusicSoulseekRelease *release = &wanted->releases[i];
		AxisMusicAssignment fit;
		guint lacking;
		gboolean whole;

		if (release->facts.n_tracks < n_files ||
		    !axis_music_assign(&folder, files, n_files, &release->facts, axis_music_grace_ms(AXIS_MUSIC_SOURCE_NONE), &fit))
			continue;
		lacking = lacking_of(release, &fit);
		whole = lacking == 0;
		if (fit.unmatched > 0 || fit.distance >= AXIS_MUSIC_ALBUM_DISTANCE_MAX ||
		    fit.worst >= AXIS_MUSIC_TRACK_DISTANCE_MAX || (!part && !whole) ||
		    (best->found && (fit.distance > best->fit.distance || (!(fit.distance < best->fit.distance) &&
		     lacking >= best->lacking)))) {
			axis_music_assignment_clear(&fit);
			continue;
		}
		if (best->found)
			axis_music_assignment_clear(&best->fit);
		best->fit = fit;
		best->release = i;
		best->found = TRUE;
		best->whole = whole;
		best->lacking = lacking;
	}
}

static AxisMusicCodec
folder_codec(const AxisMusicSoulseekFolder *folder)
{
	return codec_of(((const AxisMusicSoulseekFile *)g_ptr_array_index(folder->files, 0))->name);
}

/* The rate that its peer states is one that its size can hold, with tags. */
static gboolean
stated_agrees(const AxisMusicSoulseekFolder *folder)
{
	return folder->rate_stated > 0 && folder->rate_stated <= folder->rate_size &&
		folder->rate_stated >= folder->rate_size - AXIS_MUSIC_SOULSEEK_TAGS_KBPS;
}

/* The format that the sizes of its files give, and the rate that holds. */
static void
read_format(
	AxisMusicSoulseekFolder        *folder,
	const AxisMusicSoulseekRelease *release
){
	AxisMusicCodec codec = folder_codec(folder);
	gdouble seconds = 0;
	gdouble stated = 0;
	gboolean lengths = TRUE;	/* each song has one, by MusicBrainz or its peer */
	gboolean own_lengths = TRUE;
	gboolean any_rate = FALSE;
	gboolean every_rate = TRUE;
	gboolean deep = TRUE;
	gboolean depths = TRUE;
	gboolean variable = TRUE;
	gboolean agrees;
	guint i;

	for (i = 0; i < folder->files->len; i++) {
		const AxisMusicSoulseekFile *file = g_ptr_array_index(folder->files, i);
		const AxisMusicTrackFacts *track = &release->facts.tracks[file->track - 1];
		gdouble length = track->length_ms > 0 ? (gdouble)track->length_ms / 1000.0 : (gdouble)file->length_s;

		lengths = lengths && length > 0;
		own_lengths = own_lengths && file->length_s > 0;
		any_rate = any_rate || file->bit_rate > 0;
		every_rate = every_rate && file->bit_rate > 0;
		deep = deep && file->bit_depth == 24;
		depths = depths && file->bit_depth > 0;
		variable = variable && file->variable == 1;
		seconds += length;
		stated += length * file->bit_rate;
	}
	folder->rate_size = lengths ? (gdouble)folder->size * 8.0 / seconds / 1000.0 : 0;
	folder->rate_stated = lengths && every_rate ? stated / seconds : 0;
	agrees = stated_agrees(folder);
	folder->rate = agrees ? folder->rate_stated : folder->rate_size;
	folder->claims = own_lengths && (agrees || (!any_rate && axis_music_codec_lossless(codec)));
	folder->depth = 0;
	switch (codec) {
	case AXIS_MUSIC_CODEC_FLAC:
		folder->format = deep || folder->rate_size > AXIS_MUSIC_SOULSEEK_CD_KBPS ? AXIS_MUSIC_FORMAT_FLAC_24 :
			AXIS_MUSIC_FORMAT_FLAC;
		break;
	case AXIS_MUSIC_CODEC_MP3:
		folder->format = axis_music_mp3_class((gint64)(folder->rate * 1000.0));
		/* (A constant 320 is never stated variable.) */
		if (folder->format == AXIS_MUSIC_FORMAT_MP3_320 && variable)
			folder->format = AXIS_MUSIC_FORMAT_MP3_V0;
		break;
	case AXIS_MUSIC_CODEC_AAC:
		folder->format = !depths ? AXIS_MUSIC_FORMAT_AAC : deep ? AXIS_MUSIC_FORMAT_ALAC_24 : AXIS_MUSIC_FORMAT_ALAC;
		break;
	case AXIS_MUSIC_CODEC_VORBIS:
		folder->format = AXIS_MUSIC_FORMAT_VORBIS;
		break;
	case AXIS_MUSIC_CODEC_OPUS:
		folder->format = AXIS_MUSIC_FORMAT_OPUS;
		break;
	case AXIS_MUSIC_CODEC_WAVPACK:
		folder->format = AXIS_MUSIC_FORMAT_WAVPACK;
		break;
	case AXIS_MUSIC_CODEC_APE:
		folder->format = AXIS_MUSIC_FORMAT_APE;
		break;
	default:
		folder->format = AXIS_MUSIC_FORMAT_WAV;
		break;
	}
	if (folder->format == AXIS_MUSIC_FORMAT_FLAC_24 || folder->format == AXIS_MUSIC_FORMAT_ALAC_24)
		folder->depth = 24;
}

void
axis_music_soulseek_folder_found(
	AxisMusicSoulseekFolder      *folder,
	const AxisMusicSoulseekFound *found
){
	gboolean lower = axis_music_format_mp3(found->format) && axis_music_format_mp3(folder->format) && found->kbps > 0 &&
		found->kbps < folder->rate;

	if (!lower && !axis_music_format_less(found->format, folder->format))
		return;
	folder->found = TRUE;
	folder->format = found->format;
	folder->depth = 0;
	if (axis_music_format_lossless(found->format) || found->kbps <= 0)
		return;
	folder->rate = folder->rate_size = found->kbps;
	folder->rate_stated = 0;
}

void
axis_music_soulseek_folder_fit(
	AxisMusicSoulseekFolder       *folder,
	const AxisMusicSoulseekWanted *wanted
){
	g_autofree AxisMusicFileFacts *facts = NULL;
	g_autoptr(GPtrArray) titles = NULL;
	AxisMusicFolderFacts about;
	guint most = 0;
	Best best;
	guint i;

	if (folder->code != NULL)
		return;
	for (i = 0; i < wanted->n_releases; i++)
		most = MAX(most, wanted->releases[i].facts.n_tracks);
	if (folder->files->len > most) {
		refuse(folder, "more_songs", g_strdup_printf("it has %u songs, more than any release of the album",
			folder->files->len));
		return;
	}
	facts = g_new0(AxisMusicFileFacts, folder->files->len);
	titles = g_ptr_array_new_with_free_func(g_free);
	for (i = 0; i < folder->files->len; i++) {
		const AxisMusicSoulseekFile *file = g_ptr_array_index(folder->files, i);
		const AxisMusicSoulseekPart *part = g_ptr_array_index(folder->parts, file->part);
		gchar *title = NULL;
		gint number = -1;
		gint disc = -1;

		axis_music_name_facts(file->name, wanted->artist, &number, &disc, &title);
		g_ptr_array_add(titles, title);
		facts[i].length_ms = file->length_s > 0 ? (gint64)file->length_s * 1000 : -1;
		facts[i].number = number;
		facts[i].disc = disc > 0 ? disc : part->disc > 0 ? part->disc : -1;
		facts[i].title = title;
	}
	memset(&about, 0, sizeof(about));
	about.year = -1;
	about.media = folder->parts->len > 1 ? (gint)folder->parts->len : -1;
	memset(&best, 0, sizeof(best));
	best_fit(wanted, &about, facts, folder->files->len, FALSE, &best);
	if (!best.found)
		best_fit(wanted, &about, facts, folder->files->len, TRUE, &best);
	if (!best.found) {
		refuse(folder, "no_fit", g_strdup("its songs fit no release of the album"));
		return;
	}
	for (i = 0; i < folder->files->len; i++)
		((AxisMusicSoulseekFile *)g_ptr_array_index(folder->files, i))->track = best.fit.pairs[i].track + 1;
	folder->fit = best.fit.distance;
	folder->whole = best.whole;
	read_format(folder, &wanted->releases[best.release]);
	if (wanted->found != NULL) {
		const AxisMusicSoulseekFound *found = g_hash_table_lookup(wanted->found, folder->key);

		if (found != NULL)
			axis_music_soulseek_folder_found(folder, found);
	}
	axis_music_assignment_clear(&best.fit);
}

/* ── The profile ────────────────────────────────────────────────── */

static AxisMusicCodec
codec_of_format(AxisMusicFormat format)
{
	switch (format) {
	case AXIS_MUSIC_FORMAT_FLAC:
	case AXIS_MUSIC_FORMAT_FLAC_24:
		return AXIS_MUSIC_CODEC_FLAC;
	case AXIS_MUSIC_FORMAT_ALAC:
	case AXIS_MUSIC_FORMAT_ALAC_24:
		return AXIS_MUSIC_CODEC_ALAC;
	case AXIS_MUSIC_FORMAT_WAVPACK:
		return AXIS_MUSIC_CODEC_WAVPACK;
	case AXIS_MUSIC_FORMAT_APE:
		return AXIS_MUSIC_CODEC_APE;
	case AXIS_MUSIC_FORMAT_WAV:
		return AXIS_MUSIC_CODEC_WAV;
	case AXIS_MUSIC_FORMAT_AAC:
		return AXIS_MUSIC_CODEC_AAC;
	case AXIS_MUSIC_FORMAT_OPUS:
		return AXIS_MUSIC_CODEC_OPUS;
	case AXIS_MUSIC_FORMAT_VORBIS:
		return AXIS_MUSIC_CODEC_VORBIS;
	default:
		return AXIS_MUSIC_CODEC_MP3;
	}
}

/* A rate as a person reads it: the import rounds so too. */
static gint
kbps_of(gdouble rate)
{
	return (gint)(rate + 0.5);
}

void
axis_music_soulseek_folder_judge(
	const AxisMusicSoulseekFolder *folder,
	const AxisMusicJudge          *judge,
	AxisQualityVerdict            *verdict,
	AxisMusicJudged               *judged
){
	AxisMusicJudge own = *judge;
	AxisReleaseMusic name;
	gint floor_kbps = axis_music_format_lossless(folder->format) ? 0 :
		axis_music_formats_floor(judge->rules->formats, judge->rules->n_formats, folder->format);
	gint kbps = kbps_of(folder->rate);

	memset(&name, 0, sizeof(name));
	name.codec = codec_of_format(folder->format);
	name.bitrate = folder->format == AXIS_MUSIC_FORMAT_MP3_320 ? 320 : 0;
	name.lame = folder->format == AXIS_MUSIC_FORMAT_MP3_V0 ? 0 : -1;
	name.bit_depth = folder->depth;
	name.discs = (gint)folder->parts->len;
	own.name = &name;
	own.release_name = axis_music_soulseek_own_name(folder->folder);
	own.category = AXIS_MUSIC_CATEGORY_ANY;
	/* (Of a folder that is not whole, its listing tells the size.) */
	own.size_bytes = folder->whole ? folder->size : -1;
	if (folder->rate > 0 && kbps < floor_kbps) {
		g_autofree gchar *says = folder->rate_stated > 0 ? g_strdup_printf("; its peer says %d",
			kbps_of(folder->rate_stated)) : g_strdup("");
		g_autofree gchar *text = folder->found ? g_strdup_printf("its files were %d kbit/s when it was fetched before", kbps) :
			g_strdup_printf("its size gives %d kbit/s%s", kbps_of(folder->rate_size), says);

		axis_quality_verdict_add_reason(verdict, AXIS_QUALITY_REASON_PROFILE, "music_size", text);
		own.size_bytes = -1;
	}
	axis_music_judge(&own, verdict, judged);
}

/* ── The order ──────────────────────────────────────────────────── */

/* (Names that fit alike differ by less than this.) */
static gint64
fit_of(const AxisMusicSoulseekFolder *folder)
{
	return (gint64)(folder->fit * 1000.0 + 0.5);
}

static gint
before(
	gboolean             less,
	AxisMusicSoulseekBy  key,
	AxisMusicSoulseekBy *by
){
	if (by != NULL)
		*by = key;
	return less ? -1 : 1;
}

gint
axis_music_soulseek_folder_compare(
	const AxisMusicSoulseekFolder *a,
	const AxisMusicSoulseekFolder *b,
	AxisMusicSoulseekBy           *by
){
	if (by != NULL)
		*by = AXIS_MUSIC_SOULSEEK_BY_NOTHING;
	if (!a->whole != !b->whole)
		return before(a->whole, AXIS_MUSIC_SOULSEEK_BY_WHOLE, by);
	if (fit_of(a) != fit_of(b))
		return before(fit_of(a) < fit_of(b), AXIS_MUSIC_SOULSEEK_BY_FIT, by);
	if (!a->claims != !b->claims)
		return before(a->claims, AXIS_MUSIC_SOULSEEK_BY_CLAIMS, by);
	if (!a->free_slot != !b->free_slot)
		return before(a->free_slot, AXIS_MUSIC_SOULSEEK_BY_SLOT, by);
	if (a->queue_length != b->queue_length)
		return before(a->queue_length < b->queue_length, AXIS_MUSIC_SOULSEEK_BY_QUEUE, by);
	if (a->speed != b->speed)
		return before(a->speed > b->speed, AXIS_MUSIC_SOULSEEK_BY_SPEED, by);
	return strcmp(a->key, b->key);
}

/* A folder with its place under the profile. */
typedef struct
{
	AxisMusicSoulseekFolder *folder;
	gboolean                 taken;	/* now, or once its wait is over */
	guint                    tier;
	gint                     score;
} Placed;

static gint
compare_placed(
	const Placed *a,
	const Placed *b
){
	if (!a->taken != !b->taken)
		return a->taken ? -1 : 1;
	if (a->tier != b->tier)
		return a->tier < b->tier ? -1 : 1;
	if (a->score != b->score)
		return a->score > b->score ? -1 : 1;
	return axis_music_soulseek_folder_compare(a->folder, b->folder, NULL);
}

static gint
compare_placed_values(
	gconstpointer a,
	gconstpointer b
){
	return compare_placed(a, b);
}

static void
place(
	AxisMusicSoulseekFolder *folder,
	const AxisMusicJudge    *judge,
	Placed                  *placed
){
	g_autoptr(AxisQualityVerdict) verdict = axis_quality_verdict_new();
	AxisMusicJudged judged;
	guint i;

	axis_music_soulseek_folder_judge(folder, judge, verdict, &judged);
	placed->folder = folder;
	placed->taken = TRUE;
	for (i = 0; i < verdict->reasons->len; i++) {
		const AxisQualityReason *reason = g_ptr_array_index(verdict->reasons, i);

		placed->taken = placed->taken && g_strcmp0(reason->code, "wait") == 0;
	}
	placed->tier = verdict->keys.tier;
	placed->score = verdict->keys.score;
}

GPtrArray *
axis_music_soulseek_folders_choose(
	const AxisSlskdAnswers        *answers,
	const AxisMusicSoulseekWanted *wanted,
	const AxisMusicJudge          *judge,
	GHashTable                    *counts
){
	GPtrArray *chosen = g_ptr_array_new_with_free_func((GDestroyNotify)axis_music_soulseek_folder_free);
	g_autoptr(GArray) best = g_array_new(FALSE, FALSE, sizeof(Placed));
	g_autoptr(GHashTable) users = g_hash_table_new(g_str_hash, g_str_equal);
	gsize text = 0;
	guint i;
	guint k;

	for (i = 0; i < answers->peers->len; i++) {
		g_autoptr(GPtrArray) folders = axis_music_soulseek_folders(g_ptr_array_index(answers->peers, i));
		Placed of_peer = { 0 };

		for (k = 0; k < folders->len; k++) {
			AxisMusicSoulseekFolder *folder = g_ptr_array_index(folders, k);
			Placed placed;

			axis_music_soulseek_folder_fit(folder, wanted);
			if (folder->code != NULL) {
				if (counts != NULL)
					g_hash_table_insert(counts, (gpointer)folder->code, GUINT_TO_POINTER(
						GPOINTER_TO_UINT(g_hash_table_lookup(counts, folder->code)) + 1));
				continue;
			}
			place(folder, judge, &placed);
			if (of_peer.folder == NULL || compare_placed(&placed, &of_peer) < 0)
				of_peer = placed;
		}
		if (of_peer.folder == NULL)
			continue;
		for (k = 0; k < folders->len && g_ptr_array_index(folders, k) != of_peer.folder; k++)
			;
		of_peer.folder = g_ptr_array_steal_index(folders, k);
		g_array_append_val(best, of_peer);
	}
	g_array_sort(best, compare_placed_values);
	for (i = 0; i < best->len; i++) {
		AxisMusicSoulseekFolder *folder = g_array_index(best, Placed, i).folder;
		g_autofree gchar *parts = axis_music_soulseek_parts_json(folder);
		g_autofree gchar *files = axis_music_soulseek_files_json(folder);
		gsize length = strlen(parts) + strlen(files);

		/* (A person may answer twice: one folder of each all the same.) */
		if (g_hash_table_contains(users, folder->user) || chosen->len >= AXIS_MUSIC_SOULSEEK_MAX_FOLDERS ||
		    length > AXIS_MUSIC_SOULSEEK_MAX_TEXT - text) {
			axis_music_soulseek_folder_free(folder);
			continue;
		}
		text += length;
		g_hash_table_add(users, folder->user);
		g_ptr_array_add(chosen, folder);
	}
	return chosen;
}

/* ── The peer's own listing ─────────────────────────────────────── */

AxisMusicSoulseekFolder *
axis_music_soulseek_folder_listed(
	const AxisMusicSoulseekFolder *folder,
	const GPtrArray               *listings,
	const AxisMusicSoulseekWanted *wanted
){
	AxisSlskdPeer peer;
	g_autoptr(GPtrArray) files = g_ptr_array_new();
	g_autoptr(GPtrArray) folders = NULL;
	AxisMusicSoulseekFolder *found = NULL;
	gboolean other = listings->len != folder->parts->len;
	gboolean hostile = FALSE;
	guint i;
	guint k;

	for (i = 0; i < listings->len && !other; i++) {
		const AxisSlskdListing *listing = g_ptr_array_index(listings, i);
		const AxisMusicSoulseekPart *part = g_ptr_array_index(folder->parts, i);

		other = listing == NULL || g_strcmp0(listing->folder, part->folder) != 0;
		for (k = 0; !other && k < listing->files->len; k++) {
			const AxisSlskdFile *file = g_ptr_array_index(listing->files, k);

			hostile = hostile || (file->name == NULL && reads_as_audio(file));
			g_ptr_array_add(files, (gpointer)file);
		}
	}
	if (!other) {
		memset(&peer, 0, sizeof(peer));
		peer.user = folder->user;
		peer.free_slot = folder->free_slot;
		peer.queue_length = folder->queue_length;
		peer.speed = folder->speed;
		peer.files = files;
		folders = axis_music_soulseek_folders(&peer);
		for (i = 0; i < folders->len && found == NULL; i++) {
			if (strcmp(((const AxisMusicSoulseekFolder *)g_ptr_array_index(folders, i))->key, folder->key) == 0)
				found = g_ptr_array_steal_index(folders, i);
		}
	}
	if (found == NULL) {
		found = folder_new(folder->user, folder->folder);
		refuse(found, other ? "other_folder" : "no_audio", g_strdup(other ? "its peer lists another folder than it "
			"offered" : "its peer lists no song in it"));
	}
	/* (A song that says it is in another folder than was listed.) */
	if (hostile)
		refuse(found, "name", g_strdup("a song of it has a name that Axis does not ask for"));
	found->id = folder->id;
	axis_music_soulseek_folder_fit(found, wanted);
	if (found->code == NULL && !found->whole)
		refuse(found, "part", g_strdup("it lacks songs that the album lacks"));
	return found;
}

/* ── Stored ─────────────────────────────────────────────────────── */

static void
member_int(
	JsonBuilder *builder,
	const gchar *name,
	gint64       value
){
	json_builder_set_member_name(builder, name);
	json_builder_add_int_value(builder, value);
}

static void
member_text(
	JsonBuilder *builder,
	const gchar *name,
	const gchar *value
){
	json_builder_set_member_name(builder, name);
	json_builder_add_string_value(builder, value);
}

static gchar *
built(JsonBuilder *builder)
{
	g_autoptr(JsonNode) root = json_builder_get_root(builder);

	return json_to_string(root, FALSE);
}

gchar *
axis_music_soulseek_parts_json(const AxisMusicSoulseekFolder *folder)
{
	g_autoptr(JsonBuilder) builder = json_builder_new();
	guint i;

	json_builder_begin_array(builder);
	for (i = 0; i < folder->parts->len; i++) {
		const AxisMusicSoulseekPart *part = g_ptr_array_index(folder->parts, i);
		const gchar separator[2] = { part->separator, '\0' };

		json_builder_begin_object(builder);
		member_int(builder, "disc", part->disc);
		member_text(builder, "folder", part->folder);
		member_text(builder, "separator", separator);
		json_builder_end_object(builder);
	}
	json_builder_end_array(builder);
	return built(builder);
}

/* The claims of a file as they are stored, each only when its peer makes it. */
static const struct {
	const gchar *name;
	gsize        offset;
	gint64       most;
} claims[] = {
	{ "rate", G_STRUCT_OFFSET(AxisMusicSoulseekFile, bit_rate), 100000 },
	{ "depth", G_STRUCT_OFFSET(AxisMusicSoulseekFile, bit_depth), 64 },
	{ "hertz", G_STRUCT_OFFSET(AxisMusicSoulseekFile, sample_rate), 10000000 },
	{ "length", G_STRUCT_OFFSET(AxisMusicSoulseekFile, length_s), 10000000 },
	{ "track", G_STRUCT_OFFSET(AxisMusicSoulseekFile, track), AXIS_MUSIC_ASSIGN_MAX_TRACKS }
};

gchar *
axis_music_soulseek_files_json(const AxisMusicSoulseekFolder *folder)
{
	g_autoptr(JsonBuilder) builder = json_builder_new();
	guint i;
	guint k;

	json_builder_begin_array(builder);
	for (i = 0; i < folder->files->len; i++) {
		const AxisMusicSoulseekFile *file = g_ptr_array_index(folder->files, i);

		json_builder_begin_object(builder);
		member_text(builder, "name", file->name);
		member_int(builder, "part", file->part);
		member_int(builder, "size", file->size);
		for (k = 0; k < G_N_ELEMENTS(claims); k++) {
			gint value = G_STRUCT_MEMBER(gint, file, claims[k].offset);

			if (value > 0)
				member_int(builder, claims[k].name, value);
		}
		if (file->variable >= 0)
			member_int(builder, "variable", file->variable);
		json_builder_end_object(builder);
	}
	json_builder_end_array(builder);
	return built(builder);
}

/* The peer's full name of @file. */
static gchar *
full_name(
	const AxisMusicSoulseekFolder *folder,
	const AxisMusicSoulseekFile   *file
){
	const AxisMusicSoulseekPart *part = g_ptr_array_index(folder->parts, file->part);

	return g_strdup_printf("%s%c%s", part->folder, part->separator, file->name);
}

AxisMusicSoulseekFolder *
axis_music_soulseek_folder_read(
	const gchar *user,
	const gchar *name,
	const gchar *parts,
	const gchar *files
){
	g_autoptr(AxisMusicSoulseekFolder) folder = NULL;
	g_autoptr(AxisJsonDoc) parts_doc = NULL;
	g_autoptr(AxisJsonDoc) files_doc = NULL;
	const AxisJsonNode *list;
	guint i;
	guint k;

	if (!axis_slskd_user_valid(user) || !axis_slskd_name_valid(name) || parts == NULL || files == NULL)
		return NULL;
	parts_doc = axis_json_parse(parts, strlen(parts), NULL);
	files_doc = axis_json_parse(files, strlen(files), NULL);
	if (parts_doc == NULL || files_doc == NULL)
		return NULL;
	folder = folder_new(user, name);
	list = axis_json_doc_get_root(parts_doc);
	if (axis_json_type(list) != AXIS_JSON_ARRAY || axis_json_length(list) < 1 ||
	    axis_json_length(list) > AXIS_SLSKD_MAX_PARTS)
		return NULL;
	for (i = 0; i < axis_json_length(list); i++) {
		const AxisJsonNode *node = axis_json_element(list, i);
		const gchar *text = axis_json_string(axis_json_member(node, "folder"));
		const gchar *separator = axis_json_string(axis_json_member(node, "separator"));
		AxisMusicSoulseekPart *part;
		gint64 disc = 0;

		if (!axis_slskd_name_valid(text) || separator == NULL ||
		    (strcmp(separator, "\\") != 0 && strcmp(separator, "/") != 0) ||
		    !axis_json_get_integer(axis_json_member(node, "disc"), 0, 99, &disc))
			return NULL;
		part = g_new0(AxisMusicSoulseekPart, 1);
		part->disc = (gint)disc;
		part->folder = g_strdup(text);
		part->separator = separator[0];
		g_ptr_array_add(folder->parts, part);
	}
	list = axis_json_doc_get_root(files_doc);
	if (axis_json_type(list) != AXIS_JSON_ARRAY || axis_json_length(list) < 1 ||
	    axis_json_length(list) > AXIS_SLSKD_MAX_BATCH_FILES)
		return NULL;
	for (i = 0; i < axis_json_length(list); i++) {
		const AxisJsonNode *node = axis_json_element(list, i);
		const gchar *text = axis_json_string(axis_json_member(node, "name"));
		AxisMusicSoulseekFile *file;
		g_autofree gchar *whole = NULL;
		gint64 value = 0;

		if (text == NULL || strpbrk(text, "/\\") != NULL ||
		    !axis_json_get_integer(axis_json_member(node, "part"), 0, (gint64)folder->parts->len - 1, &value))
			return NULL;
		file = g_new0(AxisMusicSoulseekFile, 1);
		g_ptr_array_add(folder->files, file);
		file->name = g_strdup(text);
		file->part = (guint)value;
		whole = full_name(folder, file);
		if (!axis_slskd_name_valid(whole) ||
		    !axis_json_get_integer(axis_json_member(node, "size"), 1, AXIS_SLSKD_FILE_BYTES_MAX, &file->size))
			return NULL;
		for (k = 0; k < G_N_ELEMENTS(claims); k++) {
			if (axis_json_get_integer(axis_json_member(node, claims[k].name), 0, claims[k].most, &value))
				G_STRUCT_MEMBER(gint, file, claims[k].offset) = (gint)value;
		}
		file->variable = axis_json_get_integer(axis_json_member(node, "variable"), 0, 1, &value) ? (gint)value : -1;
	}
	check_files(folder);
	return folder->code == NULL ? g_steal_pointer(&folder) : NULL;
}

void
axis_music_soulseek_folder_claims(AxisMusicSoulseekFolder *folder)
{
	gdouble seconds = 0;
	gdouble stated = 0;
	gboolean any_rate = FALSE;
	gboolean every_rate = TRUE;
	gboolean own_lengths = TRUE;
	guint i;

	for (i = 0; i < folder->files->len; i++) {
		const AxisMusicSoulseekFile *file = g_ptr_array_index(folder->files, i);

		own_lengths = own_lengths && file->length_s > 0;
		any_rate = any_rate || file->bit_rate > 0;
		every_rate = every_rate && file->bit_rate > 0;
		seconds += file->length_s;
		stated += (gdouble)file->length_s * file->bit_rate;
	}
	folder->rate_stated = own_lengths && every_rate ? stated / seconds : 0;
	folder->claims = own_lengths && (stated_agrees(folder) ||
		(!any_rate && axis_music_format_lossless(folder->format)));
}

GBytes *
axis_music_soulseek_folder_description(
	const AxisMusicSoulseekFolder *folder,
	const gchar                   *search
){
	g_autoptr(JsonBuilder) builder = json_builder_new();
	gchar *text;
	guint i;
	guint k;

	json_builder_begin_object(builder);
	member_int(builder, "v", 1);
	member_text(builder, "user", folder->user);
	member_text(builder, "folder", folder->folder);
	if (search != NULL)
		member_text(builder, "search", search);
	json_builder_set_member_name(builder, "parts");
	json_builder_begin_array(builder);
	for (i = 0; i < folder->parts->len; i++) {
		const AxisMusicSoulseekPart *part = g_ptr_array_index(folder->parts, i);
		g_autofree gchar *batch = g_uuid_string_random();

		json_builder_begin_object(builder);
		member_int(builder, "disc", part->disc);
		member_text(builder, "batch", batch);
		json_builder_set_member_name(builder, "files");
		json_builder_begin_array(builder);
		for (k = 0; k < folder->files->len; k++) {
			const AxisMusicSoulseekFile *file = g_ptr_array_index(folder->files, k);
			g_autofree gchar *name = NULL;

			if (file->part != i)
				continue;
			name = full_name(folder, file);
			json_builder_begin_object(builder);
			member_text(builder, "name", name);
			member_int(builder, "size", file->size);
			member_int(builder, "track", file->track);
			json_builder_end_object(builder);
		}
		json_builder_end_array(builder);
		json_builder_end_object(builder);
	}
	json_builder_end_array(builder);
	json_builder_end_object(builder);
	text = built(builder);
	return g_bytes_new_take(text, strlen(text));
}
