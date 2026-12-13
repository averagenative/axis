## ADDED Requirements

### Requirement: Why a download failed is said in plain words
When a download client reports a download as failed, Axis SHALL record why in plain words of its own, and the kind of the reason (`incomplete`, `retention`, `repair`, `password`, `unpack`, `space`, `refused`, `aborted`, `fetch`, `files` or `other`). A reason that Axis knows SHALL be said in a sentence; any other reason SHALL be kept as the client gave it, without its web addresses; a client that gives no reason SHALL be said to give none. The same words SHALL be shown on the Downloads page, in the title's history and in the events of plugins, and the Downloads page SHALL show a failure recorded before in them too. Given its own words again, the wording SHALL give them back unchanged.

#### Scenario: SABnzbd's incomplete posting
- **WHEN** SABnzbd reports a download failed with "Aborted, cannot be completed - https://sabnzbd.org/not-complete"
- **THEN** Axis records "The posting is incomplete on the Usenet servers: too many of its parts are missing, so it cannot be completed." with the kind `incomplete`

#### Scenario: A reason Axis does not know
- **WHEN** a client reports a reason that Axis does not know, with a web address in it
- **THEN** Axis keeps the reason without the address, with the kind `other`

#### Scenario: No reason
- **WHEN** a client reports a download failed without a reason
- **THEN** Axis records "The client says it failed, without saying why."
