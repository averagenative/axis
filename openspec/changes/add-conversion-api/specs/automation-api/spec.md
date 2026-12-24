## ADDED Requirements

### Requirement: Conversions through the API
The API SHALL offer, in the area "Conversions", the operations list_profiles, get_profile, copy_profile, edit_profile, list_trials, prove_profile, list_library_folders, accept_folder_verdict, withdraw_folder_verdict, plan_conversion_run, get_conversion_run, start_conversion_run, pause_conversion_run, cancel_conversion_run, list_conversion_run_units, list_conversion_run_files, take_out_of_conversion_run, resume_conversion_work, list_conversion_settings and set_conversion_setting. Each SHALL call the engine function its page calls, with the actor `<maker> via API (<token name>)`, so that every rule of the page holds. What a page asks a person to tick SHALL be a boolean member that a call must send as true: `played_them` to prove a profile, `accept_unknown` to accept an unknown verdict, `confirm_replace` to start replacing originals; without it the call SHALL be refused with 400 `invalid`, naming the member, and nothing SHALL be done.

#### Scenario: Proving without having played
- **WHEN** prove_profile is called with `played_them` false
- **THEN** it is refused with 400 `invalid` naming `played_them`, and the version is not proven

#### Scenario: A standing run of a locked version
- **WHEN** plan_conversion_run asks for a standing run with a profile whose current version is not proven
- **THEN** it is refused with 409 `refused`, in the engine's words

#### Scenario: A built-in profile
- **WHEN** edit_profile is called for a built-in profile
- **THEN** it is refused with 409 `refused`, and a copy is suggested

#### Scenario: The same run twice
- **WHEN** plan_conversion_run is called twice with the same profile and scope
- **THEN** the second is refused with 409 `exists`, and `id` names the first

### Requirement: Replacing originals needs a scope of its own
A token SHALL have one of three scopes: read, act ("Read and act") or replace ("Read, act and replace originals"), and act SHALL never imply replace. prove_profile and accept_folder_verdict SHALL need the scope replace, start_conversion_run SHALL need it to start or resume a run replacing originals, and resume_conversion_work SHALL need it while a replacing conversion is in flight or a replacing run runs or waits for new files; a token without it SHALL be refused with 403 `scope`, and nothing SHALL be done.

#### Scenario: Replacing with a Read and act token
- **WHEN** start_conversion_run is called with `outcome` replace and `confirm_replace` true by a token of the scope act
- **THEN** it is refused with 403 `scope`, and the run is not started

#### Scenario: Proving with a Read and act token
- **WHEN** prove_profile is called by a token of the scope act
- **THEN** it is refused with 403 `scope`, and the version is not proven

### Requirement: The API sets only the settings that tune the work
set_conversion_setting SHALL change only the conversion settings listed as settable (the software encoders' preset, the encoders' order, the threads of this server's worker and of the checks, and trial retention). Every other conversion setting SHALL be refused with 403 `page-only` and left as it is: the paths of ffmpeg and ffprobe, and every setting that guards an original, holds work for a person or says what a conversion may lose.

#### Scenario: The path of a program
- **WHEN** set_conversion_setting is called with `convert.ffmpeg_path`
- **THEN** it is refused with 403 `page-only`, and the setting is unchanged

#### Scenario: A safeguard
- **WHEN** set_conversion_setting is called with `convert.quick_checks` true
- **THEN** it is refused with 403 `page-only`, and every check is still made
