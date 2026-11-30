## ADDED Requirements

### Requirement: A video can be picked for one episode of a series
An administrator SHALL be able to give an episode of a managed series a YouTube video. The episode's row SHALL offer it while YouTube is switched on, for an episode that has no file and nothing in flight; its page SHALL show the episode and take one video's address, or its id alone (11 letters, digits, "-" and "_"), which is taken for the address Axis writes from it and never reaches yt-dlp as typed, and SHALL say, as the YouTube pages do, why nothing is offered when YouTube cannot run now (switched off, paused, held back by the outbound binding, yt-dlp not found) or the episode cannot have a video (gone from the series' data, with a file, in flight, a series with no library folder). A posted address SHALL be looked up as the YouTube page looks one up, downloading nothing, and the video's title, channel, length and upload date SHALL be shown beside the episode's title, air date and runtime, with a confirmation; nothing SHALL be fetched before a person confirms, and a confirmation whose video or episode is not what the page showed SHALL fetch nothing. Confirmed, the video SHALL be fetched as YouTube serves it into a folder of Axis's own in the series' library folder, and the series' import SHALL take it as the file of that episode, named under the series' numbering with "YouTube" in the release group's place. The series' history SHALL say who picked which video (its id, title and channel), for which episode, and when.

#### Scenario: Picked for an episode and imported under the series' numbering
- **WHEN** an administrator looks a video up for S01E02 of a series with no file for it, confirms, the video is fetched, and the series' import runs
- **THEN** the file is at `<Series folder>/Season 01/<Series> (<year>) - S01E02 - <Title> [WEB-DL 1080p][AAC 2.0][x264]-YouTube.mkv`, nothing of it is left in the folder it was fetched into, it is linked to S01E02 by the person who picked it and kept by hand, and the series' history names the person, the video's id, its title and its channel

#### Scenario: Nothing is fetched before a person confirms
- **WHEN** a video is looked up for an episode
- **THEN** yt-dlp is asked what it is once, and no download, grab or fetch is recorded

#### Scenario: Offered only while YouTube can run
- **WHEN** YouTube is switched off
- **THEN** no episode's row offers a video, the episode's page says that YouTube is switched off and offers no address box, a posted address is not looked up, and a posted confirmation fetches nothing

#### Scenario: An episode that has a file
- **WHEN** a video is asked for an episode that has a file
- **THEN** it is refused, saying that Axis never replaces an episode's file by itself, and nothing is asked of YouTube

#### Scenario: What the confirmation showed has changed
- **WHEN** a confirmation is posted for another episode than the one its page showed
- **THEN** it is refused with status 409, and nothing is fetched or grabbed

#### Scenario: A length the import would stop for
- **WHEN** the video runs further from the episode's runtime than an import allows
- **THEN** the confirmation says so, and that the import will stop and ask a person

### Requirement: One record and one place for each video
A video SHALL have at most one place: being fetched, a file in a YouTube library folder, or an episode's file. A video that is being fetched, that is in a YouTube library folder with its file there, that was fetched for an episode whose download waits for its import or is in it, or whose import placed a file that is in the library SHALL NOT be fetched again, for an episode or for the YouTube library, and the page SHALL say where it is. A video whose file is gone from the library MAY be fetched again.

#### Scenario: Another episode's file
- **WHEN** a video that is the file of S01E02 is looked up for S01E03, or downloaded into the YouTube library
- **THEN** both are refused, saying that it is the file of S01E02 already

#### Scenario: In the YouTube library
- **WHEN** a video in a YouTube library folder is looked up for an episode
- **THEN** the page says that it is in the library already, and offers no confirmation

#### Scenario: Waiting for its import
- **WHEN** a video fetched for S01E02 waits for its import, and is looked up for S01E03
- **THEN** the page says that it was downloaded for S01E02 and waits for its import

### Requirement: A fetch for an episode is followed as the series' grab
A video picked for an episode SHALL be fetched through a grab of the series made by hand and bound to that episode, claimed as every grab is, so that from the claim on the episode is in flight. A fetch for an episode that fails, stalls or is gone SHALL put nothing on the series' blocklist, and SHALL be followed by no search; the history SHALL say so. A download removed before its import (on the Downloads page, with or without its data, or by the follow-up) SHALL take the folder it was fetched into with it, and the episode and the video are free again; a removal SHALL concern only the fetch its download is, never a newer fetch of the same video. A download left with its client by a dismissed import SHALL stay, with its folder, until a person removes it.

#### Scenario: A failed fetch for an episode
- **WHEN** yt-dlp fails for a video picked for an episode, and the follow-up runs
- **THEN** the grab is closed as failed, the series' blocklist is empty, no search is queued, the history says that no search follows the video picked by hand, nothing of the fetch is left, and the episode can be given a video again

#### Scenario: Removed before its import
- **WHEN** the download of a video fetched for an episode is removed with its data before its import
- **THEN** the folder it was fetched into is gone, the follow-up closes the grab as removed, and the video can be picked again

## MODIFIED Requirements

### Requirement: A video is saved into a YouTube library folder, never over a file
A fetched video SHALL be written only inside the library folder it was asked for: a YouTube library folder, or, for an episode, the series' library folder. yt-dlp works in a folder of its own there. For a YouTube library folder, the finished file is moved under a temporary name and then given its final name by a rename that never replaces a file, and the names SHALL come from what yt-dlp says of the video (channel, upload date, title, ids), made safe by the import's character rule and byte budget. For an episode, the one finished file SHALL be left in the folder yt-dlp worked in, which is its download's place, for the series' import; that folder SHALL stay while its download waits for its import or is in it, and SHALL be removed after. Nothing SHALL be written while storage is read-only, the disk is read-only or offline, or the disk would be left with less than the free space imports keep; free space SHALL be checked before the download is queued, before yt-dlp starts and about once a minute while it runs. The folder yt-dlp worked in SHALL be removed however a fetch for a YouTube library folder ends, and however a fetch for an episode ends other than with its file.

#### Scenario: A download to completion
- **WHEN** an administrator looks a video up and downloads it
- **THEN** its file is at `<Channel> [<channel id>]/Season <year>/<Channel> - <date> - <Title> [<video id>].mkv` in the YouTube library folder, the download is listed as imported, and no other file or folder of the fetch remains

#### Scenario: A file of that name is there
- **WHEN** a file with the video's name is already in the library folder
- **THEN** the download is refused, and the file is as it was

#### Scenario: Read-only storage
- **WHEN** a download is asked for while `storage.read_only` is on
- **THEN** it is refused saying so, nothing is queued and nothing is written

#### Scenario: Not enough room
- **WHEN** the disk would be left with less than the free space imports keep
- **THEN** the download is refused, or the running fetch is stopped, saying so, and nothing of it is left

#### Scenario: A fetch for an episode waits for its import
- **WHEN** a video fetched for an episode is in the folder yt-dlp worked in, its download completed and not yet imported, and Axis starts again
- **THEN** the folder and the file are kept, and the download is listed as completed, not imported
