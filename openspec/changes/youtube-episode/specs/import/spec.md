## ADDED Requirements

### Requirement: A YouTube video fetched for an episode is imported from Axis's own folder in the root
A download inside the title's library root (or holding it) SHALL NOT be imported into it, except a download of the protocol `youtube` whose place is a folder directly in the root's `.axis-youtube` folder, Axis's own, where the built-in client left a video fetched for an episode. Its files SHALL be moved, whatever "Files taken from a download" says, nothing SHALL be asked of its client afterwards, and no leftover folder SHALL be recorded for the cleanup: the YouTube downloader removes that folder.

#### Scenario: Imported from Axis's own folder
- **WHEN** a video fetched for an episode completes in `<root>/.axis-youtube/<video id>-<job>` and its import runs
- **THEN** it is imported, its file moved by one rename into the series' folder, and the folder it came from holds nothing

#### Scenario: Any other download inside the root
- **WHEN** a download of another protocol, or one in another folder of the root, is imported into that root
- **THEN** it is blocked as before, saying that Axis does not import a folder of the library into itself
