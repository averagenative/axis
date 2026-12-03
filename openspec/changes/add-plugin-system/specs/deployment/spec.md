## MODIFIED Requirements

### Requirement: Reproducible image
The project SHALL provide a container build that produces an image containing the daemon, `ffmpeg` and `ffprobe` from a pinned base, with no compiler or development packages in the final image. The image SHALL contain Axis's own plugins, owned by root and writable by nobody else. A second target of the same file SHALL add a compiler for people who write plugins; it SHALL NOT be what a plain build produces. The image SHALL also contain yt-dlp with the Python and JavaScript (Node.js) runtimes it needs, both from the distribution's packages. yt-dlp SHALL be the newest release at the time of the build, or the release the build argument `YTDLP_VERSION` names, fetched over https from yt-dlp's own release location and checked against the checksum list published with that release, and its version SHALL be recorded in the image. That part of the image is not reproducible: two builds of one commit can hold different yt-dlp releases unless `YTDLP_VERSION` pins one.

#### Scenario: Image builds from a clean checkout
- **WHEN** the container build is run on a fresh clone with submodules
- **THEN** it completes without network access beyond the base image, distribution packages and yt-dlp's release location, and the image starts the daemon

#### Scenario: No build tools shipped
- **WHEN** the final image is inspected
- **THEN** it contains no C compiler and no development packages

#### Scenario: The yt-dlp that was taken
- **WHEN** the image is built
- **THEN** the yt-dlp file's SHA-256 is one the release's checksum list names, the build prints its version, and the image holds that version in `/usr/share/axis/yt-dlp.version`

#### Scenario: The target with a compiler
- **WHEN** `make container-plugins` is run
- **THEN** an image of its own name has the compiler and the plugin header, and the usual image still has neither
