## ADDED Requirements

### Requirement: A profile may switch the audio check off or name its own languages
A quality profile's definition SHALL be able to say, for the check of a file's audio at import, that it follows the installation (the member absent, as in every definition stored before), that it is off (`"audio": "off"`), or which languages it checks against (`"audio"` a list of one to eight two-letter codes, each once), which then apply whatever the installation's check says. The profile's form SHALL offer the three as one choice, and its description SHALL say which it is. A list with a code that is not a language, a code twice or more than eight codes SHALL be refused.

#### Scenario: Off for one profile
- **WHEN** a title whose profile says `"audio": "off"` is imported with a file whose audio is German only and English wanted
- **THEN** it is imported

#### Scenario: Its own languages
- **WHEN** a profile says `"audio": ["de"]`, the installation's check is off and a file of one of its titles has English audio only, the title's original language being French
- **THEN** the file is held: its audio is English only and the profile wants German

#### Scenario: A stored definition from before
- **WHEN** a definition stored before this version is read
- **THEN** it follows the installation, and it is written back as it was
