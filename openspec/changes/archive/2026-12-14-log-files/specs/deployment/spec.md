## ADDED Requirements

### Requirement: Log files written and rotated by Axis
Beside standard error, which SHALL stay as it is, the daemon SHALL write `axis.log` (every line of standard error, in its format), `access.log`, `api.log` and `audit.log` (the lines that begin `audit:`, also in `axis.log`) into one folder, `logs` in the data directory unless `log.dir` names another, and SHALL rotate them itself: a file that would pass `log.max_size` (default 10 MiB) SHALL be renamed `.1` between two lines, the newest `log.keep` (default 10) rotated files of each log and `log.keep_audit` (default 20) of `audit.log` SHALL be kept, and the folder's log files SHALL be held to `log.max_total` (default 500 MiB) by removing the oldest rotated files, never a file of another name. Writing SHALL never wait for the disk, SHALL lose no line and interleave none while the queue in memory has room, and SHALL say in `axis.log` how many lines a full queue dropped. Files SHALL be opened without following a symbolic link and created with mode 0640, the folder with 0750; a folder every user may write SHALL be refused. A folder removed while the daemon runs SHALL be created again. A folder that can't be created or written SHALL be said once on standard error and under Needs attention, and the daemon SHALL start and answer without the files. The crash report SHALL go to standard error only.

#### Scenario: A file rotates at its size
- **WHEN** lines are written past `log.max_size` with `log.keep` at 3
- **THEN** the log and three rotated files hold the newest lines in order, each file under the size and ended by a whole line, and no fourth rotated file is there

#### Scenario: The folder's cap
- **WHEN** the log files would add up to more than `log.max_total`
- **THEN** the oldest rotated files are removed until they don't, and a file of another name in the folder is neither counted nor touched

#### Scenario: Many threads
- **WHEN** eight threads write two thousand lines each at once
- **THEN** every line is in the files whole, each thread's in its order, none missing

#### Scenario: The folder is removed
- **WHEN** the folder is removed while the daemon runs and a line is written
- **THEN** the folder is there again with mode 0750 and the line is in `axis.log`

#### Scenario: A symbolic link at a log's name
- **WHEN** `access.log` is a symbolic link to a file elsewhere
- **THEN** nothing is written to that file, the link stays, the problem is kept for the page, and `axis.log` is written as before

#### Scenario: A folder the daemon can't make
- **WHEN** the daemon starts with a log folder whose parent is a file
- **THEN** it answers `/livez` and its pages as without the files

### Requirement: One line for each request, and what it never holds
The daemon SHALL write one line for each request to the web interface in `access.log`, and for each request of the worker API and the portal API in `api.log`, naming the worker or the portal's token number and never a key: the time it ended in UTC with milliseconds, the account, the client's address as the trusted-proxy rules give it, the method, the path, the status, the bytes of the body and the milliseconds it took, in a documented order, as text or as one JSON object when `log.format` is `json`. An event stream SHALL be one line, when it ends, with its duration; a refusal the request limits write themselves SHALL be logged. No line SHALL hold a query string, a header, a cookie, a CSRF token, an API key or token, a password or a body; the secret part of a media player's link SHALL be written `[hidden]`; a control character, a space, a quote or a backslash in a field SHALL be escaped so that a request can't add a line or a field. Static files, the icons and the probes SHALL be left out while they succeed, unless `log.access_routine` is true.

#### Scenario: A page and a login
- **WHEN** a person signs in with a password and opens a page with a query string
- **THEN** `access.log` has one line for each request with its status and the account, and no file holds the password, the form's token, the session's cookie or the query string

#### Scenario: A worker
- **WHEN** a worker calls the worker API with its token
- **THEN** `api.log` has one line naming `worker:` and its name, and no file holds the token

#### Scenario: A worker with nothing to do
- **WHEN** a worker asks for work, is given none, and `log.access_routine` is off
- **THEN** `api.log` has no line for that request, and it has one for a request for work that is given a job or that fails

#### Scenario: An event stream
- **WHEN** a browser holds an event stream open and closes it
- **THEN** `access.log` has no line for it while it is open and one line when it ends, with the milliseconds it was open

#### Scenario: A forged line
- **WHEN** a request's path holds a line break and the text of another line
- **THEN** its line in `access.log` is one line with the same fields, the line break written `\x0a`
