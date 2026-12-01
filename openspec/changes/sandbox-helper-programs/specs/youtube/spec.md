## ADDED Requirements

### Requirement: yt-dlp's sandbox
yt-dlp, and the ffmpeg and JavaScript runtime it starts, SHALL run in the YouTube profile of the helpers' sandbox: they SHALL write only the fetch's folder and yt-dlp's cache, and SHALL only read its home and settings folder. Their temporary files SHALL go to the cache (`TMPDIR`). With a proxy, the only TCP port they SHALL connect to, besides DNS, is the proxy's: the one its address names, or 80, 443 or 1080 by its scheme.

#### Scenario: Its temporary files
- **WHEN** yt-dlp is run
- **THEN** its environment names its cache as `TMPDIR`

#### Scenario: Around the proxy
- **WHEN** a proxy is set and yt-dlp connects to another port than the proxy's, on a kernel whose Landlock is version 4 or later
- **THEN** the connection is refused

#### Scenario: A plugin left for the next run
- **WHEN** a run of yt-dlp tries to write into its home or settings folder
- **THEN** it is refused
