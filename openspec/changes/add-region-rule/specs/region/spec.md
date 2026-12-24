## ADDED Requirements

### Requirement: One region and one list of languages for the installation
The daemon SHALL offer one installation-wide choice, "Region and language", as a required module with three settings: the region (`region.country`, one ISO 3166-1 alpha-2 code shown by its English name, United States by default), the languages wanted (`region.languages`, ISO 639-1 codes in order, the first the most wanted, English by default, at most eight, each one Axis knows, a code given twice counting once), and the audio check (`region.audio_check`, on by default). Its card SHALL be the first of the Settings page.

#### Scenario: A new installation
- **WHEN** an installation whose database had no account when it was migrated opens the Settings page
- **THEN** the first card is "Region and language", with United States, English and the audio check on

#### Scenario: A code that is not a language
- **WHEN** an administrator saves the languages `en` and `xq`
- **THEN** nothing is stored and the field says that each line must be a two-letter language code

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
