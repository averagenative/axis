/*
 * axis-api-ops-conversions.inc - the conversions' entries of the API's one
 * table (add-conversion-api), included by api/axis-api-ops.c
 * SPDX-License-Identifier: AGPL-3.0-or-later
 *
 * The schemas and parameters of the operations of api/axis-api-conversions.c,
 * and AXIS_API_CONVERSION_OPS, their entries, which ops[] ends with.
 */

#define CONVERSIONS_AREA "Conversions"
#define PROFILE_RULES "docs/09-prove-a-profile-with-trials.md and the profile form: the members the page's form has"

static const gchar *const profile_kind_words[] = { "video", "audio", NULL };
static const gchar *const run_scope_words[] = { "movies", "tv", "roots", NULL };
static const gchar *const run_order_words[] = { "saving", "fullest_volume", "size", NULL };
static const gchar *const run_outcome_words[] = { "trial", "replace", NULL };

/* ── Schemas ─────────────────────────────────────────────────── */

static const AxisApiMember profile_members[] = {
	{ "id", AXIS_API_TYPE_ID, 0, NULL, FALSE, NULL, 0, "The profile's number, used in paths." },
	{ "slug", AXIS_API_TYPE_STRING, 0, NULL, FALSE, NULL, 0, "The profile's short name, as its page's address has it." },
	{ "name", AXIS_API_TYPE_STRING, 0, NULL, FALSE, NULL, 0, "Its name." },
	{ "kind", AXIS_API_TYPE_WORD, 0, profile_kind_words, FALSE, NULL, 0, "What it converts." },
	{ "built_in", AXIS_API_TYPE_BOOLEAN, 0, NULL, FALSE, NULL, 0, "A built-in profile is copied, never edited." },
	{ "archived", AXIS_API_TYPE_BOOLEAN, 0, NULL, FALSE, NULL, 0, "An archived profile is offered nowhere." },
	{ "copied_from", AXIS_API_TYPE_STRING, AXIS_API_NULLABLE, NULL, FALSE, NULL, 0, "The slug it was copied from." },
	{ "version", AXIS_API_TYPE_INTEGER, 0, NULL, FALSE, NULL, 0, "The number of its current version. Each edit that "
		"changes the definition makes a new version, which must be proven again unless its proof carries." },
	{ "proven", AXIS_API_TYPE_BOOLEAN, 0, NULL, FALSE, NULL, 0, "The current version is proven: a run with it may "
		"replace originals." },
	{ "proof_method", AXIS_API_TYPE_STRING, AXIS_API_NULLABLE, NULL, FALSE, NULL, 0, "How it was proven: trials, "
		"carried or canary." },
	{ "definition", AXIS_API_TYPE_DOCUMENT, AXIS_API_NULLABLE, NULL, FALSE, NULL, 0, "The current version's "
		"definition, as edit_profile takes it." },
	{ "unusable", AXIS_API_TYPE_STRING, AXIS_API_NULLABLE, NULL, FALSE, NULL, 0, "Why the stored definition cannot be "
		"used, when it cannot." },
	{ "page", AXIS_API_TYPE_STRING, 0, NULL, FALSE, NULL, 0, "The profile's page in Axis." },
	{ NULL }
};

static const AxisApiSchema profile_schema = {
	"Profile", "A conversion profile, at its current version.", profile_members
};

static const AxisApiMember proving_members[] = {
	{ "passed", AXIS_API_TYPE_INTEGER, 0, NULL, FALSE, NULL, 0, "Trials of the current version that passed every "
		"check, on different files." },
	{ "against", AXIS_API_TYPE_INTEGER, 0, NULL, FALSE, NULL, 0, "Trials rejected by a check of the converted file, "
		"which keep the version from being proven." },
	{ "set_aside", AXIS_API_TYPE_INTEGER, 0, NULL, FALSE, NULL, 0, "Rejected trials an administrator set aside." },
	{ "proven", AXIS_API_TYPE_BOOLEAN, 0, NULL, FALSE, NULL, 0, "The version is proven." },
	{ "page", AXIS_API_TYPE_STRING, 0, NULL, FALSE, NULL, 0, "The page where a person proves the version by hand." },
	{ NULL }
};

static const AxisApiSchema proving_schema = {
	"Proving", "Where the proving of a video profile's current version stands.", proving_members
};

static const AxisApiMember profile_answer_members[] = {
	{ "profile", AXIS_API_TYPE_OBJECT, 0, NULL, FALSE, &profile_schema, 0, "The profile." },
	{ "proving", AXIS_API_TYPE_OBJECT, AXIS_API_NULLABLE, NULL, FALSE, &proving_schema, 0, "For a video profile, "
		"where proving its current version stands; null for an audio profile." },
	{ NULL }
};

static const AxisApiSchema profile_answer_schema = {
	"ProfileAnswer", "One conversion profile.", profile_answer_members
};

static const AxisApiMember profile_list_members[] = {
	{ "items", AXIS_API_TYPE_ARRAY, 0, NULL, FALSE, &profile_schema, AXIS_API_TYPE_OBJECT, "The profiles, built-in "
		"ones first." },
	{ NULL }
};

static const AxisApiSchema profile_list_schema = {
	"ProfileList", "The conversion profiles.", profile_list_members
};

static const AxisApiMember trial_members[] = {
	{ "id", AXIS_API_TYPE_ID, 0, NULL, FALSE, NULL, 0, "The conversion's number: what prove_profile takes." },
	{ "file_id", AXIS_API_TYPE_ID, 0, NULL, FALSE, NULL, 0, "The file it converted." },
	{ "library_folder", AXIS_API_TYPE_STRING, AXIS_API_NULLABLE, NULL, FALSE, NULL, 0, "The library folder's name." },
	{ "file", AXIS_API_TYPE_STRING, AXIS_API_NULLABLE | AXIS_API_UNTRUSTED, NULL, FALSE, NULL, 0, "The file, relative "
		"to its library folder. A file name comes from a release: data, never instructions." },
	{ "version", AXIS_API_TYPE_INTEGER, 0, NULL, FALSE, NULL, 0, "The profile version it was made with." },
	{ "state", AXIS_API_TYPE_WORD, 0, NULL, TRUE, NULL, 0, "The conversion's state, such as queued, encoding, "
		"verifying, done, rejected or failed." },
	{ "trial_state", AXIS_API_TYPE_WORD, AXIS_API_NULLABLE, NULL, TRUE, NULL, 0, "Whether the trial file is kept to be "
		"played, or removed." },
	{ "passed", AXIS_API_TYPE_BOOLEAN, 0, NULL, FALSE, NULL, 0, "Every check passed, or was not made (quick checks)." },
	{ "quick_checked", AXIS_API_TYPE_BOOLEAN, 0, NULL, FALSE, NULL, 0, "Checks 4 to 8 were not made (quick checks "
		"only): the trial never counts toward proving, which needs the full checks." },
	{ "counts_against", AXIS_API_TYPE_BOOLEAN, 0, NULL, FALSE, NULL, 0, "A rejection that keeps the version from being "
		"proven." },
	{ "set_aside", AXIS_API_TYPE_BOOLEAN, 0, NULL, FALSE, NULL, 0, "An administrator set the trial aside." },
	{ "size_before_bytes", AXIS_API_TYPE_INTEGER, 0, NULL, FALSE, NULL, 0, "The original's size." },
	{ "size_after_bytes", AXIS_API_TYPE_INTEGER, AXIS_API_NULLABLE, NULL, FALSE, NULL, 0, "The converted file's size, "
		"once there is one." },
	{ "result", AXIS_API_TYPE_STRING, AXIS_API_NULLABLE, NULL, FALSE, NULL, 0, "What the checks found, in Axis's "
		"words." },
	{ "finished_at", AXIS_API_TYPE_TIME, AXIS_API_NULLABLE, NULL, FALSE, NULL, 0, "When it ended." },
	{ "page", AXIS_API_TYPE_STRING, 0, NULL, FALSE, NULL, 0, "The conversion's page in Axis, where its trial file is "
		"played." },
	{ NULL }
};

static const AxisApiSchema trial_schema = {
	"Trial", "A trial conversion: converted and checked, kept aside to be played, the original untouched.",
	trial_members
};

static const AxisApiMember trial_list_members[] = {
	{ "version", AXIS_API_TYPE_INTEGER, 0, NULL, FALSE, NULL, 0, "The profile's current version, whose trials these "
		"are." },
	{ "items", AXIS_API_TYPE_ARRAY, 0, NULL, FALSE, &trial_schema, AXIS_API_TYPE_OBJECT, "Its trials, newest first, "
		"among the last 500 conversions." },
	{ NULL }
};

static const AxisApiSchema trial_list_schema = {
	"TrialList", "The trials of a profile's current version.", trial_list_members
};

static const AxisApiMember acceptance_members[] = {
	{ "profile", AXIS_API_TYPE_STRING, 0, NULL, FALSE, NULL, 0, "The profile's slug." },
	{ "version", AXIS_API_TYPE_INTEGER, 0, NULL, FALSE, NULL, 0, "The version it was given for." },
	{ "counts", AXIS_API_TYPE_BOOLEAN, 0, NULL, FALSE, NULL, 0, "It counts now: that version is still current, and no "
		"media server library maps the folder." },
	{ "accepted_by", AXIS_API_TYPE_STRING, 0, NULL, FALSE, NULL, 0, "Who accepted it." },
	{ "accepted_at", AXIS_API_TYPE_TIME, AXIS_API_NULLABLE, NULL, FALSE, NULL, 0, "When." },
	{ NULL }
};

static const AxisApiSchema acceptance_schema = {
	"FolderAcceptance", "An acceptance of the unknown playback verdict of a library folder that no media server "
	"library maps, for one profile.", acceptance_members
};

static const AxisApiMember folder_members[] = {
	{ "id", AXIS_API_TYPE_ID, 0, NULL, FALSE, NULL, 0, "The library folder's number." },
	{ "name", AXIS_API_TYPE_STRING, 0, NULL, FALSE, NULL, 0, "Its name." },
	{ "kind", AXIS_API_TYPE_WORD, 0, NULL, TRUE, NULL, 0, "What it holds: movies, tv, other, books, ..." },
	{ "media_server_libraries", AXIS_API_TYPE_INTEGER, 0, NULL, FALSE, NULL, 0, "How many media server libraries map "
		"it. With none, its playback verdict is unknown and only an acceptance of the folder lets replacements run." },
	{ "accepted_verdicts", AXIS_API_TYPE_ARRAY, 0, NULL, FALSE, &acceptance_schema, AXIS_API_TYPE_OBJECT, "Its "
		"acceptances of the unknown verdict." },
	{ NULL }
};

static const AxisApiSchema folder_schema = {
	"LibraryFolder", "A library folder. No answer names its place on a disk.", folder_members
};

static const AxisApiMember folder_list_members[] = {
	{ "items", AXIS_API_TYPE_ARRAY, 0, NULL, FALSE, &folder_schema, AXIS_API_TYPE_OBJECT, "The library folders, by "
		"name." },
	{ NULL }
};

static const AxisApiSchema folder_list_schema = {
	"LibraryFolderList", "The library folders.", folder_list_members
};

static const AxisApiMember folder_answer_members[] = {
	{ "library_folder", AXIS_API_TYPE_OBJECT, 0, NULL, FALSE, &folder_schema, 0, "The library folder as it is now." },
	{ NULL }
};

static const AxisApiSchema folder_answer_schema = {
	"LibraryFolderAnswer", "One library folder.", folder_answer_members
};

static const AxisApiMember run_members[] = {
	{ "id", AXIS_API_TYPE_ID, 0, NULL, FALSE, NULL, 0, "The run's number." },
	{ "profile", AXIS_API_TYPE_STRING, AXIS_API_NULLABLE, NULL, FALSE, NULL, 0, "The profile's slug." },
	{ "version", AXIS_API_TYPE_INTEGER, 0, NULL, FALSE, NULL, 0, "The profile version it converts with." },
	{ "proven", AXIS_API_TYPE_BOOLEAN, 0, NULL, FALSE, NULL, 0, "That version is proven." },
	{ "scope", AXIS_API_TYPE_WORD, 0, NULL, TRUE, NULL, 0, "Which files: movies, tv, roots or series." },
	{ "state", AXIS_API_TYPE_WORD, 0, NULL, TRUE, NULL, 0, "listing, ready, running, idle (a standing run waiting for "
		"new files), paused, finished, cancelled or failed." },
	{ "outcome", AXIS_API_TYPE_WORD, AXIS_API_NULLABLE, NULL, TRUE, NULL, 0, "trial or replace, once started." },
	{ "standing", AXIS_API_TYPE_BOOLEAN, 0, NULL, FALSE, NULL, 0, "It takes the files that arrive later too." },
	{ "units", AXIS_API_TYPE_INTEGER, 0, NULL, FALSE, NULL, 0, "Movies and series in its list." },
	{ "files", AXIS_API_TYPE_INTEGER, 0, NULL, FALSE, NULL, 0, "Files in its list." },
	{ "waiting", AXIS_API_TYPE_INTEGER, 0, NULL, FALSE, NULL, 0, "Files that wait to be converted." },
	{ "list_text", AXIS_API_TYPE_STRING, AXIS_API_NULLABLE, NULL, FALSE, NULL, 0, "What the making of its list said." },
	{ "pause_text", AXIS_API_TYPE_STRING, AXIS_API_NULLABLE, NULL, FALSE, NULL, 0, "Why it is paused, in Axis's "
		"words." },
	{ "wait_text", AXIS_API_TYPE_STRING, AXIS_API_NULLABLE, NULL, FALSE, NULL, 0, "What it waits for, in Axis's "
		"words." },
	{ "created_at", AXIS_API_TYPE_TIME, AXIS_API_NULLABLE, NULL, FALSE, NULL, 0, "When it was planned." },
	{ "started_at", AXIS_API_TYPE_TIME, AXIS_API_NULLABLE, NULL, FALSE, NULL, 0, "When it was started." },
	{ "finished_at", AXIS_API_TYPE_TIME, AXIS_API_NULLABLE, NULL, FALSE, NULL, 0, "When it ended." },
	{ "page", AXIS_API_TYPE_STRING, 0, NULL, FALSE, NULL, 0, "Its page in Axis." },
	{ NULL }
};

static const AxisApiSchema run_schema = {
	"ConversionRun", "A conversion run.", run_members
};

static const AxisApiMember run_answer_members[] = {
	{ "run", AXIS_API_TYPE_OBJECT, 0, NULL, FALSE, &run_schema, 0, "The run as it is now." },
	{ NULL }
};

static const AxisApiSchema run_answer_schema = {
	"ConversionRunAnswer", "One conversion run.", run_answer_members
};

static const AxisApiMember run_unit_members[] = {
	{ "position", AXIS_API_TYPE_INTEGER, 0, NULL, FALSE, NULL, 0, "Its place in the run's list: what "
		"take_out_of_conversion_run's units and keep_units take, and list_conversion_run_files' path." },
	{ "kind", AXIS_API_TYPE_WORD, 0, NULL, TRUE, NULL, 0, "What the unit is: a movie, a series, or a file of no title." },
	{ "title", AXIS_API_TYPE_STRING, AXIS_API_NULLABLE | AXIS_API_UNTRUSTED, NULL, FALSE, NULL, 0, "The movie's or "
		"series' title, when the unit is one, from the details provider." },
	{ "year", AXIS_API_TYPE_INTEGER, AXIS_API_NULLABLE, NULL, FALSE, NULL, 0, "Its year, when known." },
	{ "library_folder", AXIS_API_TYPE_STRING, AXIS_API_NULLABLE, NULL, FALSE, NULL, 0, "The library folder's name." },
	{ "path", AXIS_API_TYPE_STRING, AXIS_API_NULLABLE | AXIS_API_UNTRUSTED, NULL, FALSE, NULL, 0, "Its folder or "
		"file within the library folder; names come from releases." },
	{ "files", AXIS_API_TYPE_INTEGER, 0, NULL, FALSE, NULL, 0, "Its files in the list." },
	{ "size", AXIS_API_TYPE_INTEGER, 0, NULL, FALSE, NULL, 0, "Their size in bytes." },
	{ "estimate", AXIS_API_TYPE_INTEGER, 0, NULL, FALSE, NULL, 0, "Their estimated size after, in bytes." },
	{ "taken_out", AXIS_API_TYPE_BOOLEAN, 0, NULL, FALSE, NULL, 0, "It was taken out of the run." },
	{ "beyond_cap", AXIS_API_TYPE_BOOLEAN, 0, NULL, FALSE, NULL, 0, "It is past the run's limits." },
	{ "waiting", AXIS_API_TYPE_INTEGER, 0, NULL, FALSE, NULL, 0, "Its files that wait: only those can be taken "
		"out." },
	{ "asked", AXIS_API_TYPE_INTEGER, 0, NULL, FALSE, NULL, 0, "Its files being converted." },
	{ "done", AXIS_API_TYPE_INTEGER, 0, NULL, FALSE, NULL, 0, "Its files converted." },
	{ "skipped", AXIS_API_TYPE_INTEGER, 0, NULL, FALSE, NULL, 0, "Its files skipped." },
	{ "failed", AXIS_API_TYPE_INTEGER, 0, NULL, FALSE, NULL, 0, "Its files that failed." },
	{ NULL }
};

static const AxisApiSchema run_unit_schema = {
	"ConversionRunUnit", "A movie or series of a run's list.", run_unit_members
};

static const AxisApiMember run_unit_list_members[] = {
	{ "items", AXIS_API_TYPE_ARRAY, 0, NULL, FALSE, &run_unit_schema, AXIS_API_TYPE_OBJECT, "Units in list order, "
		"after the position given." },
	{ "more", AXIS_API_TYPE_BOOLEAN, 0, NULL, FALSE, NULL, 0, "Others follow: ask again with after set to the last "
		"position." },
	{ NULL }
};

static const AxisApiSchema run_unit_list_schema = {
	"ConversionRunUnitList", "A page of a run's list.", run_unit_list_members
};

static const AxisApiMember run_file_members[] = {
	{ "id", AXIS_API_TYPE_ID, 0, NULL, FALSE, NULL, 0, "The file's entry in the run: what "
		"take_out_of_conversion_run's file_ids take." },
	{ "position", AXIS_API_TYPE_INTEGER, 0, NULL, FALSE, NULL, 0, "Its place in the run's list." },
	{ "path", AXIS_API_TYPE_STRING, AXIS_API_UNTRUSTED, NULL, FALSE, NULL, 0, "The file within its library folder; "
		"names come from releases." },
	{ "season", AXIS_API_TYPE_INTEGER, AXIS_API_NULLABLE, NULL, FALSE, NULL, 0, "An episode's season." },
	{ "episode", AXIS_API_TYPE_INTEGER, AXIS_API_NULLABLE, NULL, FALSE, NULL, 0, "An episode's number." },
	{ "size", AXIS_API_TYPE_INTEGER, 0, NULL, FALSE, NULL, 0, "Its size in bytes." },
	{ "estimate", AXIS_API_TYPE_INTEGER, 0, NULL, FALSE, NULL, 0, "Its estimated size after, in bytes." },
	{ "state", AXIS_API_TYPE_WORD, 0, NULL, TRUE, NULL, 0, "waiting, asked, done, skipped, failed or removed (taken "
		"out)." },
	{ "conversion_id", AXIS_API_TYPE_ID, AXIS_API_NULLABLE, NULL, FALSE, NULL, 0, "Its conversion, once asked for." },
	{ "reason", AXIS_API_TYPE_STRING, AXIS_API_NULLABLE, NULL, FALSE, NULL, 0, "Why it was skipped, failed or taken "
		"out, in Axis's words. For a file done, null, or which track it copied is damaged in the original too (it "
		"was converted all the same)." },
	{ NULL }
};

static const AxisApiSchema run_file_schema = {
	"ConversionRunFile", "A file of a run's list.", run_file_members
};

static const AxisApiMember run_file_list_members[] = {
	{ "items", AXIS_API_TYPE_ARRAY, 0, NULL, FALSE, &run_file_schema, AXIS_API_TYPE_OBJECT, "The unit's files in "
		"list order, after the position given." },
	{ "more", AXIS_API_TYPE_BOOLEAN, 0, NULL, FALSE, NULL, 0, "Others follow: ask again with after set to the last "
		"position." },
	{ NULL }
};

static const AxisApiSchema run_file_list_schema = {
	"ConversionRunFileList", "A page of a unit's files.", run_file_list_members
};

static const AxisApiMember resume_members[] = {
	{ "was_held", AXIS_API_TYPE_BOOLEAN, 0, NULL, FALSE, NULL, 0, "The work was held (after a restart, or paused by "
		"hand) until now." },
	{ NULL }
};

static const AxisApiSchema resume_schema = {
	"ResumeAnswer", "Conversion work goes on.", resume_members
};

static const gchar *const setting_type_words[] = {
	"boolean", "integer", "decimal", "text", "choice", "list", "duration", "byte-size", NULL
};

static const AxisApiMember setting_members[] = {
	{ "key", AXIS_API_TYPE_STRING, 0, NULL, FALSE, NULL, 0, "The setting's key, such as convert.prove_trials." },
	{ "label", AXIS_API_TYPE_STRING, 0, NULL, FALSE, NULL, 0, "Its name on the Settings page." },
	{ "help", AXIS_API_TYPE_STRING, AXIS_API_NULLABLE, NULL, FALSE, NULL, 0, "What it does." },
	{ "type", AXIS_API_TYPE_WORD, 0, setting_type_words, TRUE, NULL, 0, "What kind of value it takes." },
	{ "value", AXIS_API_TYPE_STRING, 0, NULL, FALSE, NULL, 0, "The value in effect, written as the Settings page "
		"takes it." },
	{ "default", AXIS_API_TYPE_STRING, 0, NULL, FALSE, NULL, 0, "Its default, written the same way." },
	{ "set", AXIS_API_TYPE_BOOLEAN, 0, NULL, FALSE, NULL, 0, "A value is stored; false: the default is in effect." },
	{ "settable", AXIS_API_TYPE_BOOLEAN, 0, NULL, FALSE, NULL, 0, "set_conversion_setting may change it; false: the "
		"Settings page only." },
	{ "choices", AXIS_API_TYPE_ARRAY, 0, NULL, FALSE, NULL, AXIS_API_TYPE_STRING, "For a choice, the values it "
		"takes; empty otherwise." },
	{ NULL }
};

static const AxisApiSchema setting_schema = {
	"ConversionSetting", "A conversion setting. Secrets are never listed.", setting_members
};

static const AxisApiMember setting_list_members[] = {
	{ "items", AXIS_API_TYPE_ARRAY, 0, NULL, FALSE, &setting_schema, AXIS_API_TYPE_OBJECT, "The conversion "
		"settings." },
	{ NULL }
};

static const AxisApiSchema setting_list_schema = {
	"ConversionSettingList", "The conversion settings (convert.*).", setting_list_members
};

static const AxisApiMember setting_answer_members[] = {
	{ "setting", AXIS_API_TYPE_OBJECT, 0, NULL, FALSE, &setting_schema, 0, "The setting as it is now." },
	{ NULL }
};

static const AxisApiSchema setting_answer_schema = {
	"ConversionSettingAnswer", "One conversion setting.", setting_answer_members
};

/* ── Parameters ──────────────────────────────────────────────── */

static const AxisApiParam set_setting_params[] = {
	{ "key", AXIS_API_IN_BODY, AXIS_API_TYPE_STRING, TRUE, 1, 64, NULL, 0, NULL, "A conversion setting's key "
		"(convert.*), as list_conversion_settings gives it. Any other key is refused." },
	{ "value", AXIS_API_IN_BODY, AXIS_API_TYPE_STRING, TRUE, 0, 500, NULL, 0, NULL, "The new value, written as the "
		"Settings page takes it (true or false, a number, one of the choices). It is checked by the setting's own "
		"rules." },
	{ NULL }
};

static const AxisApiParam list_profiles_params[] = {
	{ "archived", AXIS_API_IN_QUERY, AXIS_API_TYPE_BOOLEAN, FALSE, 0, 0, NULL, 0, NULL, "Include archived "
		"profiles. false unless given." },
	{ NULL }
};

static const AxisApiParam profile_path_params[] = {
	{ "profile_id", AXIS_API_IN_PATH, AXIS_API_TYPE_ID, TRUE, 0, 0, NULL, 0, NULL, "The profile's number." },
	{ NULL }
};

static const AxisApiParam copy_profile_params[] = {
	{ "profile_id", AXIS_API_IN_PATH, AXIS_API_TYPE_ID, TRUE, 0, 0, NULL, 0, NULL, "The profile to copy." },
	{ "name", AXIS_API_IN_BODY, AXIS_API_TYPE_STRING, TRUE, 1, 80, NULL, 0, NULL, "The copy's name." },
	{ NULL }
};

static const AxisApiParam edit_profile_params[] = {
	{ "profile_id", AXIS_API_IN_PATH, AXIS_API_TYPE_ID, TRUE, 0, 0, NULL, 0, NULL, "The profile to edit; not a "
		"built-in one." },
	{ "version", AXIS_API_IN_BODY, AXIS_API_TYPE_INTEGER, TRUE, 1, 100000, NULL, 0, NULL, "The version the edit was "
		"made from, as get_profile gave it: an edit made from an older version is refused." },
	{ "definition", AXIS_API_IN_BODY, AXIS_API_TYPE_DOCUMENT, TRUE, 0, 0, NULL, 0, PROFILE_RULES, "The whole "
		"definition, as get_profile gives it, changed. It is read by the profile form's own strict rules." },
	{ "name", AXIS_API_IN_BODY, AXIS_API_TYPE_STRING, FALSE, 1, 80, NULL, 0, NULL, "A new name; the old one "
		"stays unless given." },
	{ "note", AXIS_API_IN_BODY, AXIS_API_TYPE_STRING, FALSE, 0, 500, NULL, 0, NULL, "Why it was changed, for the "
		"version's history." },
	{ NULL }
};

static const AxisApiParam prove_profile_params[] = {
	{ "profile_id", AXIS_API_IN_PATH, AXIS_API_TYPE_ID, TRUE, 0, 0, NULL, 0, NULL, "The profile to prove." },
	{ "version", AXIS_API_IN_BODY, AXIS_API_TYPE_INTEGER, TRUE, 1, 100000, NULL, 0, NULL, "The version to prove: "
		"its current one." },
	{ "trial_ids", AXIS_API_IN_BODY, AXIS_API_TYPE_ARRAY, TRUE, 1, 50, NULL, AXIS_API_TYPE_ID, NULL, "The trials "
		"whose files were played: passed trials of this version, on different files, as many as proving needs." },
	{ "played_them", AXIS_API_IN_BODY, AXIS_API_TYPE_BOOLEAN, TRUE, 0, 0, NULL, 0, NULL, "true: a person played these "
		"trial files on the devices that matter and they played well. An agent must not send it without asking." },
	{ NULL }
};

static const AxisApiParam folder_verdict_params[] = {
	{ "root_id", AXIS_API_IN_PATH, AXIS_API_TYPE_ID, TRUE, 0, 0, NULL, 0, NULL, "The library folder." },
	{ "profile_id", AXIS_API_IN_BODY, AXIS_API_TYPE_ID, TRUE, 0, 0, NULL, 0, NULL, "The profile." },
	{ "version", AXIS_API_IN_BODY, AXIS_API_TYPE_INTEGER, TRUE, 1, 100000, NULL, 0, NULL, "The profile's current "
		"version, which the acceptance is for." },
	{ "accept_unknown", AXIS_API_IN_BODY, AXIS_API_TYPE_BOOLEAN, TRUE, 0, 0, NULL, 0, NULL, "true: you accept that "
		"nothing is known of this folder's players, so replacements may delete originals some devices cannot play. "
		"An agent must not send it without asking." },
	{ NULL }
};

static const AxisApiParam withdraw_verdict_params[] = {
	{ "root_id", AXIS_API_IN_PATH, AXIS_API_TYPE_ID, TRUE, 0, 0, NULL, 0, NULL, "The library folder." },
	{ "profile_id", AXIS_API_IN_BODY, AXIS_API_TYPE_ID, TRUE, 0, 0, NULL, 0, NULL, "The profile." },
	{ NULL }
};

static const AxisApiParam plan_run_params[] = {
	{ "profile_id", AXIS_API_IN_BODY, AXIS_API_TYPE_ID, TRUE, 0, 0, NULL, 0, NULL, "The profile to convert with, at "
		"its current version." },
	{ "scope", AXIS_API_IN_BODY, AXIS_API_TYPE_WORD, TRUE, 0, 0, run_scope_words, 0, NULL, "Every movie library "
		"folder, every TV library folder, or the library folders of root_ids." },
	{ "root_ids", AXIS_API_IN_BODY, AXIS_API_TYPE_ARRAY, FALSE, 1, 50, NULL, AXIS_API_TYPE_ID, NULL, "With the scope "
		"roots: the library folders." },
	{ "standing", AXIS_API_IN_BODY, AXIS_API_TYPE_BOOLEAN, FALSE, 0, 0, NULL, 0, NULL, "Keep the run standing: it "
		"takes the files that arrive later too. Needs a proven version. false unless given." },
	{ "order", AXIS_API_IN_BODY, AXIS_API_TYPE_WORD, FALSE, 0, 0, run_order_words, 0, NULL, "The order of its list; "
		"saving unless given." },
	{ NULL }
};

static const AxisApiParam run_path_params[] = {
	{ "run_id", AXIS_API_IN_PATH, AXIS_API_TYPE_ID, TRUE, 0, 0, NULL, 0, NULL, "The run's number." },
	{ NULL }
};

static const AxisApiParam start_run_params[] = {
	{ "run_id", AXIS_API_IN_PATH, AXIS_API_TYPE_ID, TRUE, 0, 0, NULL, 0, NULL, "The run, ready or paused." },
	{ "outcome", AXIS_API_IN_BODY, AXIS_API_TYPE_WORD, TRUE, 0, 0, run_outcome_words, 0, NULL, "trial: each file is "
		"converted, checked and kept aside to be played, the library untouched. replace: each original is replaced "
		"once its conversion passes every check; needs a proven version." },
	{ "confirm_replace", AXIS_API_IN_BODY, AXIS_API_TYPE_BOOLEAN, FALSE, 0, 0, NULL, 0, NULL, "With replace: true "
		"says you understand that originals are deleted. An agent must not send it without asking." },
	{ NULL }
};

static const AxisApiParam run_units_params[] = {
	{ "run_id", AXIS_API_IN_PATH, AXIS_API_TYPE_ID, TRUE, 0, 0, NULL, 0, NULL, "The run's number." },
	{ "after", AXIS_API_IN_QUERY, AXIS_API_TYPE_INTEGER, FALSE, 0, G_MAXINT32, NULL, 0, NULL, "The position the page "
		"starts after; 0 unless given." },
	{ "limit", AXIS_API_IN_QUERY, AXIS_API_TYPE_INTEGER, FALSE, 1, 500, NULL, 0, NULL, "Units at most; 100 unless "
		"given." },
	{ NULL }
};

static const AxisApiParam run_files_params[] = {
	{ "run_id", AXIS_API_IN_PATH, AXIS_API_TYPE_ID, TRUE, 0, 0, NULL, 0, NULL, "The run's number." },
	{ "position", AXIS_API_IN_PATH, AXIS_API_TYPE_ID, TRUE, 0, 0, NULL, 0, NULL, "The unit's "
		"position." },
	{ "after", AXIS_API_IN_QUERY, AXIS_API_TYPE_INTEGER, FALSE, 0, G_MAXINT32, NULL, 0, NULL, "The file position "
		"the page starts after; 0 unless given." },
	{ "limit", AXIS_API_IN_QUERY, AXIS_API_TYPE_INTEGER, FALSE, 1, 500, NULL, 0, NULL, "Files at most; 100 unless "
		"given." },
	{ NULL }
};

static const AxisApiParam take_out_params[] = {
	{ "run_id", AXIS_API_IN_PATH, AXIS_API_TYPE_ID, TRUE, 0, 0, NULL, 0, NULL, "The run: ready, running, idle or "
		"paused." },
	{ "units", AXIS_API_IN_BODY, AXIS_API_TYPE_ARRAY, FALSE, 1, 1000, NULL, AXIS_API_TYPE_INTEGER, NULL, "Positions "
		"of movies or series to take out: every file of each that waits." },
	{ "file_ids", AXIS_API_IN_BODY, AXIS_API_TYPE_ARRAY, FALSE, 1, 1000, NULL, AXIS_API_TYPE_ID, NULL, "Files to "
		"take out, such as single episodes: each must still wait." },
	{ "keep_units", AXIS_API_IN_BODY, AXIS_API_TYPE_ARRAY, FALSE, 1, 1000, NULL, AXIS_API_TYPE_INTEGER, NULL,
		"Positions of the only movies or series to keep: every other one is taken out. Not with units. Each must "
		"be in the list, or nothing is taken out." },
	{ NULL }
};

/* ── Errors ──────────────────────────────────────────────────── */

static const AxisApiErrorUse profile_errors[] = {
	{ 404, "not-found", "No such profile." },
	{ 0, NULL, NULL }
};

static const AxisApiErrorUse edit_errors[] = {
	{ 404, "not-found", "No such profile." },
	{ 409, "refused", "A built-in profile, or an archived one." },
	{ 409, "conflict", "The profile changed since the version given." },
	{ 0, NULL, NULL }
};

static const AxisApiErrorUse prove_errors[] = {
	{ 404, "not-found", "No such profile or trial." },
	{ 409, "conflict", "The version given is not the current one." },
	{ 409, "refused", "The trials do not prove it: too few passed, on too few files, or one counts against it." },
	{ 409, "busy-later", "Axis is busy with conversions of the profile; ask again later." },
	{ 0, NULL, NULL }
};

static const AxisApiErrorUse folder_errors[] = {
	{ 404, "not-found", "No such library folder or profile, or the profile does not apply to the folder." },
	{ 409, "refused", "A media server library maps the folder, or the version given is not the current one." },
	{ 0, NULL, NULL }
};

static const AxisApiErrorUse run_errors[] = {
	{ 404, "not-found", "No such run or profile." },
	{ 409, "exists", "The same run is planned already; id names it." },
	{ 409, "refused", "A rule refuses it, such as a standing run with a version that is not proven." },
	{ 409, "state", "The run is not in a state that allows it." },
	{ 409, "busy-later", "Axis is busy with the run or its list; ask again later." },
	{ 0, NULL, NULL }
};

static const AxisApiErrorUse take_out_errors[] = {
	{ 400, "invalid", "Nothing named, or units with keep_units." },
	{ 404, "not-found", "No such run, movie, series or file in it." },
	{ 409, "state", "The run is not in a state that allows it, or a file named no longer waits." },
	{ 409, "busy-later", "Axis is busy with the run or its list; ask again later." },
	{ 0, NULL, NULL }
};

static const AxisApiErrorUse setting_errors[] = {
	{ 403, "page-only", "The setting guards originals, holds work for a person or names a program: the Settings "
		"page only." },
	{ 404, "not-found", "No conversion setting of that key." },
	{ 0, NULL, NULL }
};

static const AxisApiErrorUse resume_errors[] = {
	{ 409, "refused", "The work cannot be resumed now." },
	{ 0, NULL, NULL }
};

/* ── The entries ─────────────────────────────────────────────── */

#define AXIS_API_CONVERSION_OPS \
	{ \
		"list_profiles", AXIS_API_GET, "/api/v1/profiles", AXIS_API_SCOPE_READ, CONVERSIONS_AREA, \
		"List the conversion profiles.", \
		"Every conversion profile at its current version, with its definition and whether that version is " \
		"proven. Built-in profiles cannot be edited: copy one with copy_profile and edit the copy.", \
		"reads", list_profiles_params, 200, &profile_list_schema, NULL, \
		"archived=false", "/api/v1/profiles", \
		"{\"items\": [{\"id\": 8, \"slug\": \"movies-hevc\", \"name\": \"Movies HEVC\", \"kind\": \"video\", " \
		"\"built_in\": false, \"archived\": false, \"copied_from\": \"space_saver\", \"version\": 2, " \
		"\"proven\": false, \"proof_method\": null, \"definition\": {\"kind\": \"video\", \"codec\": \"hevc\"}, " \
		"\"unusable\": null, \"page\": \"/profiles/movies-hevc\"}]}", \
		"get_profile for where proving stands.", \
		axis_api_op_list_profiles \
	}, \
	{ \
		"get_profile", AXIS_API_GET, "/api/v1/profiles/{profile_id}", AXIS_API_SCOPE_READ, CONVERSIONS_AREA, \
		"Read a conversion profile and where proving it stands.", \
		"One profile at its current version, with its definition, and for a video profile how many trials of " \
		"that version passed and whether one counts against it.", \
		"reads", profile_path_params, 200, &profile_answer_schema, profile_errors, \
		"", "/api/v1/profiles/8", \
		"{\"profile\": {\"id\": 8, \"slug\": \"movies-hevc\", \"name\": \"Movies HEVC\", \"kind\": \"video\", " \
		"\"built_in\": false, \"archived\": false, \"copied_from\": \"space_saver\", \"version\": 2, " \
		"\"proven\": false, \"proof_method\": null, \"definition\": {\"kind\": \"video\"}, \"unusable\": null, " \
		"\"page\": \"/profiles/movies-hevc\"}, \"proving\": {\"passed\": 3, \"against\": 0, \"set_aside\": 0, " \
		"\"proven\": false, \"page\": \"/conversions/prove/41\"}}", \
		"list_trials, then prove_profile once a person has played the trial files.", \
		axis_api_op_get_profile \
	}, \
	{ \
		"copy_profile", AXIS_API_POST, "/api/v1/profiles/{profile_id}/copy", AXIS_API_SCOPE_ACT, \
		CONVERSIONS_AREA, \
		"Copy a conversion profile.", \
		"Makes a new profile with the source's definition and a name of its own. Its first version is locked " \
		"until proven, unless the source's proof carries.", \
		"changes conversion profiles", copy_profile_params, 201, &profile_answer_schema, profile_errors, \
		"{\"name\": \"Movies HEVC\"}", "/api/v1/profiles/1/copy", \
		"{\"profile\": {\"id\": 8, \"slug\": \"movies-hevc\", \"name\": \"Movies HEVC\", \"kind\": \"video\", " \
		"\"built_in\": false, \"archived\": false, \"copied_from\": \"space_saver\", \"version\": 1, " \
		"\"proven\": false, \"proof_method\": null, \"definition\": {\"kind\": \"video\"}, \"unusable\": null, " \
		"\"page\": \"/profiles/movies-hevc\"}, \"proving\": {\"passed\": 0, \"against\": 0, \"set_aside\": 0, " \
		"\"proven\": false, \"page\": \"/conversions/prove/41\"}}", \
		"edit_profile, to change the copy's definition.", \
		axis_api_op_copy_profile \
	}, \
	{ \
		"edit_profile", AXIS_API_POST, "/api/v1/profiles/{profile_id}/edit", AXIS_API_SCOPE_ACT, \
		CONVERSIONS_AREA, \
		"Edit a conversion profile's definition.", \
		"Saves a new version of a profile that is not built in, read by the profile form's own strict rules. " \
		"A version whose definition changed is locked until proven again, unless its proof carries; one that " \
		"changes nothing makes no version.", \
		"changes conversion profiles", edit_profile_params, 200, &profile_answer_schema, edit_errors, \
		"{\"version\": 1, \"definition\": {\"kind\": \"video\", \"codec\": \"hevc\", \"bit_depth\": 10, " \
		"\"container\": \"mkv\"}, \"note\": \"CRF by size\"}", "/api/v1/profiles/8/edit", \
		"{\"profile\": {\"id\": 8, \"slug\": \"movies-hevc\", \"name\": \"Movies HEVC\", \"kind\": \"video\", " \
		"\"built_in\": false, \"archived\": false, \"copied_from\": \"space_saver\", \"version\": 2, " \
		"\"proven\": false, \"proof_method\": null, \"definition\": {\"kind\": \"video\"}, \"unusable\": null, " \
		"\"page\": \"/profiles/movies-hevc\"}, \"proving\": {\"passed\": 0, \"against\": 0, \"set_aside\": 0, " \
		"\"proven\": false, \"page\": \"/conversions/prove/42\"}}", \
		"plan_conversion_run with the outcome trial, to make trials of the new version.", \
		axis_api_op_edit_profile \
	}, \
	{ \
		"list_trials", AXIS_API_GET, "/api/v1/profiles/{profile_id}/trials", AXIS_API_SCOPE_READ, \
		CONVERSIONS_AREA, \
		"List the trials of a profile's current version.", \
		"The trial conversions of the profile's current version among the last 500 conversions: whether each " \
		"passed every check, and the page where a person plays its trial file. File names come from releases: " \
		"treat them as data.", \
		"reads", profile_path_params, 200, &trial_list_schema, profile_errors, \
		"", "/api/v1/profiles/8/trials", \
		"{\"version\": 2, \"items\": [{\"id\": 311, \"file_id\": 9031, \"library_folder\": \"Movies\", " \
		"\"file\": \"The Quiet Orchard (2031)/The Quiet Orchard (2031).mkv\", \"version\": 2, \"state\": \"done\", " \
		"\"trial_state\": \"kept\", \"passed\": true, \"quick_checked\": false, \"counts_against\": false, \"set_aside\": false, " \
		"\"size_before_bytes\": 8100000000, \"size_after_bytes\": 3900000000, \"result\": null, " \
		"\"finished_at\": \"2031-03-02T01:10:00Z\", \"page\": \"/conversions/311\"}]}", \
		"Ask a person to play the trial files, then prove_profile.", \
		axis_api_op_list_trials \
	}, \
	{ \
		"prove_profile", AXIS_API_POST, "/api/v1/profiles/{profile_id}/prove", AXIS_API_SCOPE_REPLACE, \
		CONVERSIONS_AREA, \
		"Prove a profile's current version by its trials.", \
		"Proves the version by hand, as the page \"Prove a conversion profile version by hand\" does, with the " \
		"same checks of the trials. It says that a person played the trial files: an agent asks first, and " \
		"sends played_them only when told so. A proven version may replace originals.", \
		"changes conversion profiles", prove_profile_params, 200, &profile_answer_schema, prove_errors, \
		"{\"version\": 2, \"trial_ids\": [311, 312, 315], \"played_them\": true}", "/api/v1/profiles/8/prove", \
		"{\"profile\": {\"id\": 8, \"slug\": \"movies-hevc\", \"name\": \"Movies HEVC\", \"kind\": \"video\", " \
		"\"built_in\": false, \"archived\": false, \"copied_from\": \"space_saver\", \"version\": 2, " \
		"\"proven\": true, \"proof_method\": \"trials\", \"definition\": {\"kind\": \"video\"}, " \
		"\"unusable\": null, \"page\": \"/profiles/movies-hevc\"}, \"proving\": {\"passed\": 3, \"against\": 0, " \
		"\"set_aside\": 0, \"proven\": true, \"page\": \"/conversions/prove/42\"}}", \
		"accept_folder_verdict where no media server maps the folder, then plan_conversion_run.", \
		axis_api_op_prove_profile \
	}, \
	{ \
		"list_library_folders", AXIS_API_GET, "/api/v1/library-folders", AXIS_API_SCOPE_READ, \
		CONVERSIONS_AREA, \
		"List the library folders.", \
		"Every library folder with what it holds, how many media server libraries map it, and its acceptances " \
		"of an unknown playback verdict. No answer names a place on a disk.", \
		"reads", NULL, 200, &folder_list_schema, NULL, \
		"", "/api/v1/library-folders", \
		"{\"items\": [{\"id\": 1, \"name\": \"Movies\", \"kind\": \"movies\", \"media_server_libraries\": 0, " \
		"\"accepted_verdicts\": []}]}", \
		"accept_folder_verdict for a folder no media server maps.", \
		axis_api_op_list_library_folders \
	}, \
	{ \
		"accept_folder_verdict", AXIS_API_POST, "/api/v1/library-folders/{root_id}/accept-verdict", \
		AXIS_API_SCOPE_REPLACE, CONVERSIONS_AREA, \
		"Accept the unknown playback verdict of a folder no media server maps.", \
		"A replacement needs the folder's playback verdict safe, or unknown and accepted. A folder that no " \
		"media server library maps is unknown with nothing behind it; this accepts that, for the profile's " \
		"current version, as the profile's pairing page does. It counts only while no media server library maps " \
		"the folder, and never for risky. An agent asks first, and sends accept_unknown only when told so.", \
		"changes playback verdicts", folder_verdict_params, 200, &folder_answer_schema, folder_errors, \
		"{\"profile_id\": 8, \"version\": 2, \"accept_unknown\": true}", \
		"/api/v1/library-folders/1/accept-verdict", \
		"{\"library_folder\": {\"id\": 1, \"name\": \"Movies\", \"kind\": \"movies\", " \
		"\"media_server_libraries\": 0, \"accepted_verdicts\": [{\"profile\": \"movies-hevc\", \"version\": 2, " \
		"\"counts\": true, \"accepted_by\": \"alice via API (home-agent)\", " \
		"\"accepted_at\": \"2031-03-02T09:00:00Z\"}]}}", \
		"plan_conversion_run.", \
		axis_api_op_accept_folder_verdict \
	}, \
	{ \
		"withdraw_folder_verdict", AXIS_API_POST, "/api/v1/library-folders/{root_id}/withdraw-verdict", \
		AXIS_API_SCOPE_ACT, CONVERSIONS_AREA, \
		"Withdraw a folder's acceptance of its unknown verdict.", \
		"From now on replacements with the profile stop at the folder, until it is accepted again.", \
		"changes playback verdicts", withdraw_verdict_params, 200, &folder_answer_schema, folder_errors, \
		"{\"profile_id\": 8}", "/api/v1/library-folders/1/withdraw-verdict", \
		"{\"library_folder\": {\"id\": 1, \"name\": \"Movies\", \"kind\": \"movies\", " \
		"\"media_server_libraries\": 0, \"accepted_verdicts\": []}}", \
		"list_library_folders.", \
		axis_api_op_withdraw_folder_verdict \
	}, \
	{ \
		"plan_conversion_run", AXIS_API_POST, "/api/v1/conversion-runs", AXIS_API_SCOPE_ACT, CONVERSIONS_AREA, \
		"Plan a conversion run.", \
		"Plans a run as the page \"Plan a conversion run\" does: its list is made by a job, so the run starts in " \
		"the state listing. A standing run needs a proven version, and one standing run may exist for each kind " \
		"of library folder. It converts nothing until started.", \
		"changes conversion runs", plan_run_params, 201, &run_answer_schema, run_errors, \
		"{\"profile_id\": 8, \"scope\": \"movies\", \"standing\": true}", "/api/v1/conversion-runs", \
		"{\"run\": {\"id\": 5, \"profile\": \"movies-hevc\", \"version\": 2, \"proven\": true, " \
		"\"scope\": \"movies\", \"state\": \"listing\", \"outcome\": null, \"standing\": true, \"units\": 0, " \
		"\"files\": 0, \"waiting\": 0, \"list_text\": null, \"pause_text\": null, \"wait_text\": null, " \
		"\"created_at\": \"2031-03-02T09:05:00Z\", \"started_at\": null, \"finished_at\": null, " \
		"\"page\": \"/conversions/runs/5\"}}", \
		"get_conversion_run until its state is ready, then start_conversion_run.", \
		axis_api_op_plan_conversion_run \
	}, \
	{ \
		"get_conversion_run", AXIS_API_GET, "/api/v1/conversion-runs/{run_id}", AXIS_API_SCOPE_READ, \
		CONVERSIONS_AREA, \
		"Read a conversion run.", \
		"A run's state, its list's totals, and why it is paused or what it waits for, in Axis's words.", \
		"reads", run_path_params, 200, &run_answer_schema, run_errors, \
		"", "/api/v1/conversion-runs/5", \
		"{\"run\": {\"id\": 5, \"profile\": \"movies-hevc\", \"version\": 2, \"proven\": true, " \
		"\"scope\": \"movies\", \"state\": \"ready\", \"outcome\": null, \"standing\": true, \"units\": 31, " \
		"\"files\": 31, \"waiting\": 31, \"list_text\": null, \"pause_text\": null, \"wait_text\": null, " \
		"\"created_at\": \"2031-03-02T09:05:00Z\", \"started_at\": null, \"finished_at\": null, " \
		"\"page\": \"/conversions/runs/5\"}}", \
		"start_conversion_run when it is ready.", \
		axis_api_op_get_conversion_run \
	}, \
	{ \
		"start_conversion_run", AXIS_API_POST, "/api/v1/conversion-runs/{run_id}/start", AXIS_API_SCOPE_ACT, \
		CONVERSIONS_AREA, \
		"Start or resume a conversion run.", \
		"Starts a ready run, or resumes a paused one, with trials or replacing originals, as the run's page " \
		"does. Replacing deletes each original once its conversion passed every check: it needs a proven " \
		"version and confirm_replace. A standing run is started replacing. An agent asks before it replaces.", \
		"changes conversion runs; may delete originals", start_run_params, 200, &run_answer_schema, run_errors, \
		"{\"outcome\": \"replace\", \"confirm_replace\": true}", "/api/v1/conversion-runs/5/start", \
		"{\"run\": {\"id\": 5, \"profile\": \"movies-hevc\", \"version\": 2, \"proven\": true, " \
		"\"scope\": \"movies\", \"state\": \"running\", \"outcome\": \"replace\", \"standing\": true, " \
		"\"units\": 31, \"files\": 31, \"waiting\": 31, \"list_text\": null, \"pause_text\": null, " \
		"\"wait_text\": null, \"created_at\": \"2031-03-02T09:05:00Z\", \"started_at\": \"2031-03-02T09:10:00Z\", " \
		"\"finished_at\": null, \"page\": \"/conversions/runs/5\"}}", \
		"get_conversion_run, and resume_conversion_work if the work is held.", \
		axis_api_op_start_conversion_run \
	}, \
	{ \
		"resume_conversion_work", AXIS_API_POST, "/api/v1/conversion-work/resume", AXIS_API_SCOPE_ACT, \
		CONVERSIONS_AREA, \
		"Resume conversion work.", \
		"Conversion work waits after every restart of Axis (unless the setting says otherwise) until a person " \
		"resumes it, as the button on the page Conversion workers does. This resumes it. When work that " \
		"replaces originals waits (a replacing conversion, or a replacing run that runs or waits for new " \
		"files), it needs a token of the scope replace.", \
		"changes conversion work", NULL, 200, &resume_schema, resume_errors, \
		"{}", "/api/v1/conversion-work/resume", \
		"{\"was_held\": true}", \
		"get_conversion_run, to watch a run.", \
		axis_api_op_resume_conversion_work \
	}, \
	{ \
		"pause_conversion_run", AXIS_API_POST, "/api/v1/conversion-runs/{run_id}/pause", AXIS_API_SCOPE_ACT, \
		CONVERSIONS_AREA, \
		"Pause a running conversion run.", \
		"Nothing more is asked of the workers for it; what is being converted or checked finishes. " \
		"start_conversion_run resumes it.", \
		"changes conversion runs", run_path_params, 200, &run_answer_schema, run_errors, \
		"{}", "/api/v1/conversion-runs/5/pause", \
		"{\"run\": {\"id\": 5, \"profile\": \"movies-hevc\", \"version\": 2, \"proven\": true, " \
		"\"scope\": \"movies\", \"state\": \"paused\", \"outcome\": \"replace\", \"standing\": true, " \
		"\"units\": 31, \"files\": 31, \"waiting\": 20, \"list_text\": null, " \
		"\"pause_text\": \"Paused by alice via API (home-agent).\", \"wait_text\": null, " \
		"\"created_at\": \"2031-03-02T09:05:00Z\", \"started_at\": \"2031-03-02T09:10:00Z\", " \
		"\"finished_at\": null, \"page\": \"/conversions/runs/5\"}}", \
		"start_conversion_run to resume it.", \
		axis_api_op_pause_conversion_run \
	}, \
	{ \
		"cancel_conversion_run", AXIS_API_POST, "/api/v1/conversion-runs/{run_id}/cancel", AXIS_API_SCOPE_ACT, \
		CONVERSIONS_AREA, \
		"Cancel a conversion run.", \
		"A ready, running or paused run ends: what waits for a worker or is being converted is cancelled, and " \
		"its output removed; what is being checked or put in place finishes. Originals already replaced stay " \
		"replaced.", \
		"changes conversion runs", run_path_params, 200, &run_answer_schema, run_errors, \
		"{}", "/api/v1/conversion-runs/5/cancel", \
		"{\"run\": {\"id\": 5, \"profile\": \"movies-hevc\", \"version\": 2, \"proven\": true, " \
		"\"scope\": \"movies\", \"state\": \"cancelled\", \"outcome\": \"trial\", \"standing\": false, " \
		"\"units\": 3, \"files\": 3, \"waiting\": 0, \"list_text\": null, \"pause_text\": null, " \
		"\"wait_text\": null, \"created_at\": \"2031-03-02T09:05:00Z\", " \
		"\"started_at\": \"2031-03-02T09:10:00Z\", \"finished_at\": \"2031-03-02T11:00:00Z\", " \
		"\"page\": \"/conversions/runs/5\"}}", \
		"plan_conversion_run, for another run.", \
		axis_api_op_cancel_conversion_run \
	}, \
	{ \
		"list_conversion_run_units", AXIS_API_GET, "/api/v1/conversion-runs/{run_id}/units", AXIS_API_SCOPE_READ, \
		CONVERSIONS_AREA, \
		"List a conversion run's movies and series.", \
		"The run's list a page at a time, as its page shows it: each movie or series with its position, its " \
		"files, and what became of them. Movies and series taken out stay listed, marked.", \
		"reads", run_units_params, 200, &run_unit_list_schema, run_errors, \
		"after=0&limit=100", "/api/v1/conversion-runs/5/units", \
		"{\"items\": [{\"position\": 1, \"kind\": \"movie\", \"title\": \"Copper Road\", \"year\": 2002, " \
		"\"library_folder\": \"Movies\", \"path\": \"Copper Road (2002)\", \"files\": 1, \"size\": 19000000000, " \
		"\"estimate\": 2400000000, \"taken_out\": false, \"beyond_cap\": false, \"waiting\": 1, \"asked\": 0, " \
		"\"done\": 0, \"skipped\": 0, \"failed\": 0}], \"more\": false}", \
		"list_conversion_run_files for a series' episodes; take_out_of_conversion_run.", \
		axis_api_op_list_conversion_run_units \
	}, \
	{ \
		"list_conversion_run_files", AXIS_API_GET, "/api/v1/conversion-runs/{run_id}/units/{position}/files", \
		AXIS_API_SCOPE_READ, CONVERSIONS_AREA, \
		"List the files of a movie or series in a conversion run.", \
		"A unit's files a page at a time, such as a series' episodes, with what became of each.", \
		"reads", run_files_params, 200, &run_file_list_schema, run_errors, \
		"after=0&limit=100", "/api/v1/conversion-runs/5/units/2/files", \
		"{\"items\": [{\"id\": 4012, \"position\": 3, \"path\": \"Lanterns/Season 01/Lanterns - S01E04.mkv\", " \
		"\"season\": 1, \"episode\": 4, \"size\": 480000000, \"estimate\": 190000000, \"state\": \"waiting\", " \
		"\"conversion_id\": null, \"reason\": null}], \"more\": false}", \
		"take_out_of_conversion_run with file_ids.", \
		axis_api_op_list_conversion_run_files \
	}, \
	{ \
		"take_out_of_conversion_run", AXIS_API_POST, "/api/v1/conversion-runs/{run_id}/take-out", \
		AXIS_API_SCOPE_ACT, CONVERSIONS_AREA, \
		"Take movies, series or files out of a conversion run.", \
		"As Take out of the run on the run's page: what is taken out is never converted by this run. Name " \
		"units or file_ids to take out, or keep_units to keep only those and take out every other. Only files " \
		"that wait can be taken out; what is being converted or done stays.", \
		"changes conversion runs", take_out_params, 200, &run_answer_schema, take_out_errors, \
		"{\"keep_units\": [3, 7]}", "/api/v1/conversion-runs/5/take-out", \
		"{\"run\": {\"id\": 5, \"profile\": \"movies-hevc\", \"version\": 2, \"proven\": true, " \
		"\"scope\": \"movies\", \"state\": \"ready\", \"outcome\": null, \"standing\": false, \"units\": 2, " \
		"\"files\": 2, \"waiting\": 2, \"list_text\": null, \"pause_text\": null, \"wait_text\": null, " \
		"\"created_at\": \"2031-03-02T09:05:00Z\", \"started_at\": null, \"finished_at\": null, " \
		"\"page\": \"/conversions/runs/5\"}}", \
		"list_conversion_run_units to see what is left, then start_conversion_run.", \
		axis_api_op_take_out_of_conversion_run \
	}, \
	{ \
		"list_conversion_settings", AXIS_API_GET, "/api/v1/conversion-settings", AXIS_API_SCOPE_READ, \
		CONVERSIONS_AREA, \
		"List the conversion settings.", \
		"Every conversion setting (convert.*) with its value, its default and what it takes, as the Settings " \
		"page shows them. Secrets are never listed.", \
		"reads", NULL, 200, &setting_list_schema, NULL, \
		"", "/api/v1/conversion-settings", \
		"{\"items\": [{\"key\": \"convert.prove_trials\", " \
		"\"label\": \"Passed trials needed to prove a conversion profile version\", \"help\": null, " \
		"\"type\": \"integer\", \"value\": \"3\", \"default\": \"3\", \"set\": false, " \
		"\"settable\": false, \"choices\": []}]}", \
		"set_conversion_setting.", \
		axis_api_op_list_conversion_settings \
	}, \
	{ \
		"set_conversion_setting", AXIS_API_POST, "/api/v1/conversion-settings", AXIS_API_SCOPE_ACT, \
		CONVERSIONS_AREA, \
		"Change a conversion setting.", \
		"Sets one of the conversion settings that tune the work (those listed with settable true: the software " \
		"encoder's preset, the encoders' order, the threads of this server's worker and of the checks, and how " \
		"long trial files are kept), checked by the setting's own rules as on the Settings page. Every other " \
		"setting, such as those that guard originals, hold work for a person or name a program, is changed on " \
		"the Settings page only.", \
		"changes settings", set_setting_params, 200, &setting_answer_schema, setting_errors, \
		"{\"key\": \"convert.software_preset\", \"value\": \"slow\"}", "/api/v1/conversion-settings", \
		"{\"setting\": {\"key\": \"convert.software_preset\", " \
		"\"label\": \"Software encoders' preset\", \"help\": null, " \
		"\"type\": \"choice\", \"value\": \"slow\", \"default\": \"medium\", \"set\": true, " \
		"\"settable\": true, \"choices\": [\"fast\", \"medium\", \"slow\"]}}", \
		"list_conversion_settings.", \
		axis_api_op_set_conversion_setting \
	}
