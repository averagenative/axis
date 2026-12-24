## ADDED Requirements

### Requirement: One region and one list of languages for the installation
The daemon SHALL offer one installation-wide choice, "Region and language", as a required module with three settings: the region (`region.country`, one ISO 3166-1 alpha-2 code shown by its English name, United States by default), the languages wanted (`region.languages`, ISO 639-1 codes in order, the first the most wanted, English by default, at most eight, each one Axis knows, a code given twice counting once), and the audio check (`region.audio_check`, on by default). Its card SHALL be the first of the Settings page.

#### Scenario: A new installation
- **WHEN** an installation whose database had no account when it was migrated opens the Settings page
- **THEN** the first card is "Region and language", with United States, English and the audio check on

#### Scenario: A code that is not a language
- **WHEN** an administrator saves the languages `en` and `xq` as text
- **THEN** nothing is stored and the field says that each line must be a two-letter language code

### Requirement: The languages are chosen by name
Wherever a setting is a list of languages that follows the installation's choice and can be set on its own (`region.languages`, `movies.languages`, `tv.languages`, `discover.languages`, flagged `AXIS_SETTING_LANGUAGES`) and in a quality profile's own audio languages, the Settings page, the setup guide's step and the profile's form SHALL offer the languages as rows of selects of language names in alphabetical order ("First language", "Second language" and so on, the order of the rows the order of preference), with no JavaScript and no box of codes. There SHALL be as many rows as languages are set plus one empty, at least four and at most the most the setting keeps. Every row but a required first one SHALL start with "None"; the first row of `region.languages` SHALL be required while the audio check is on. The stored value SHALL stay the list of two-letter codes. A row at "None" SHALL be left out and a language chosen twice SHALL count once. A stored code that Axis has no name for SHALL be shown as its code and SHALL be kept by a save; a posted code that is neither in the list nor already stored SHALL be refused, and nothing SHALL be saved.

#### Scenario: Chosen in order
- **WHEN** an administrator chooses German in the first row, None in the second and English in the third
- **THEN** `region.languages` is stored as `de` then `en`, and the page shows German first and English second, with one empty row more

#### Scenario: Chosen twice
- **WHEN** English is chosen in two rows
- **THEN** it is stored once

#### Scenario: A code that is not in the list
- **WHEN** a form posted by hand gives a code that Axis has no name for and that was not stored before
- **THEN** nothing is stored and the row says that a language must be chosen from the list

#### Scenario: A stored code without a name
- **WHEN** a list holds a code that Axis has no name for and a save changes another row
- **THEN** the code is shown as itself and is still stored after the save

#### Scenario: Nothing chosen with the check on
- **WHEN** every row is at None and the audio check is on
- **THEN** nothing is stored and the field says that a first language is needed or the check must be switched off

### Requirement: The settings that follow the choice
`movies.languages`, `tv.languages`, `discover.languages`, `metadata.tmdb_language`, `metadata.tmdb_region`, `metadata.tvdb_language` and the languages of a book format profile SHALL follow the installation's choice while they are not set by hand: the lists SHALL be the wanted languages as they are; TMDb's language SHALL be the first wanted language and the region joined by a hyphen when the region is one of that language's own countries, else the first wanted language alone, and `en-US` with no language wanted; TMDb's region SHALL be the region; TheTVDB's language SHALL be the ISO 639-2/T code of the first wanted language, and `eng` with none or with a language it has no code for. A setting SHALL be set by hand when the settings table holds a value for it, and a book format profile when its list of languages is not empty. A value set by hand SHALL win. A change of the choice SHALL change every follower that is not set by hand at once, without a restart.

#### Scenario: Following
- **WHEN** no value is stored for `movies.languages` and the wanted languages are `de` and `en`
- **THEN** a movie release that names French only is rejected, and one that names German is not

#### Scenario: Set by hand wins
- **WHEN** `tv.languages` is stored as `ja` and the wanted languages are `en`
- **THEN** the TV module's searches want Japanese, and a change of the wanted languages does not change them

#### Scenario: TMDb's language
- **WHEN** the region is Germany and the wanted languages are `de` then `en`
- **THEN** TMDb is asked in `de-DE` with the region `DE`, and TheTVDB in `deu`

#### Scenario: A region that is not the language's own
- **WHEN** the region is Germany and the wanted languages are `en`
- **THEN** TMDb is asked in `en`

### Requirement: An upgrade changes nothing that behaves
The migration that brings the choice SHALL store, for a database that has an account already and only where no value is stored, no wanted language and the audio check off; it SHALL change no other value. With no language wanted, every follower that is not set by hand SHALL behave as it did before the choice existed: no release-name check, TMDb `en-US`, TheTVDB `eng`, Discover by the viewer's browser, a book format profile that takes any language, and no audio check.

#### Scenario: An existing installation is upgraded
- **WHEN** an installation with an account and no language settings stored is upgraded
- **THEN** a movie release that names German only is taken as before, an import whose audio is German only is imported as before, and the setup guide's step "Region and language" is not done and says that no language is chosen yet

#### Scenario: A value set before the upgrade
- **WHEN** an installation that stored `movies.languages` as `fr` is upgraded
- **THEN** `movies.languages` is still `fr`, shown as set here
