## ADDED Requirements

### Requirement: Conversions through the API
The API SHALL offer, in the area "Conversions", the operations list_profiles, get_profile, copy_profile, edit_profile, list_trials, prove_profile, list_library_folders, accept_folder_verdict, withdraw_folder_verdict, plan_conversion_run, get_conversion_run, start_conversion_run and resume_conversion_work. Each SHALL call the engine function its page calls, with the actor `<maker> via API (<token name>)`, so that every rule of the page holds. What a page asks a person to tick SHALL be a boolean member that a call must send as true: `played_them` to prove a profile, `accept_unknown` to accept an unknown verdict, `confirm_replace` to start replacing originals; without it the call SHALL be refused with 400 `invalid`, naming the member, and nothing SHALL be done.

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
