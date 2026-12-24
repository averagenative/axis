## ADDED Requirements

### Requirement: A file whose audio is in no wanted language waits for a person
At the import of a movie's file or of an episode's file, the daemon SHALL read the language of each audio stream of the file as the probe gives it, leaving out a stream whose title calls it a commentary, and SHALL read a three-letter code in either of its ISO 639-2 forms as its two-letter code; `und`, `mul`, `mis`, `zxx`, an empty or a missing code SHALL be no language stated. The file SHALL be fine when no stream states a language, when one stream is in a wanted language, or when one is in the title's original language. Otherwise the file SHALL be held with an overridable reason that names, in one sentence, the languages of its audio and those wanted, and the original language when it is not wanted or not known ("Its audio is German only; you want English."). The wanted languages SHALL be the quality profile's own when it names some, else the installation's; the check SHALL be off when the profile switches it off, when the profile follows the installation and the installation's check is off, or when no language is wanted. A held movie's import SHALL wait for a person; a held episode file SHALL be left while the series' other files are imported. The check SHALL never delete, move or replace a file. "Import anyway" SHALL override it, and its page SHALL say so.

#### Scenario: A dub only
- **WHEN** a movie whose original language is English is imported with English wanted, and its file's one audio stream is German
- **THEN** nothing is placed, the import waits for a person with "Its audio is German only; you want English.", and its page offers Import anyway and Block this release and delete its files, each saying what it does

#### Scenario: The original language
- **WHEN** a movie whose original language is Japanese is imported with English wanted, and its audio is Japanese
- **THEN** it is imported

#### Scenario: No language stated
- **WHEN** a file's audio streams carry no language, or only `und`
- **THEN** it is imported

#### Scenario: One stream of several
- **WHEN** a file has a German stream and an English stream, with English wanted
- **THEN** it is imported

#### Scenario: A commentary does not count
- **WHEN** a file's audio is a German stream and an English stream titled "Commentary", with English wanted
- **THEN** it is held

#### Scenario: Import anyway
- **WHEN** a person imports anyway a movie held for its audio
- **THEN** it is imported, and the override is recorded under their name

#### Scenario: An episode of a season pack
- **WHEN** a season pack holds one episode file whose audio is German only and others in English, with English wanted
- **THEN** the English episodes are imported and the German one is held with the reason

#### Scenario: Switched off
- **WHEN** the installation's audio check is off and the title's profile follows it
- **THEN** a file whose audio is German only is imported
