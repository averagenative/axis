# portal Specification

## Purpose
TBD - created by archiving change approved-batch. Update Purpose after archive.
## Requirements
### Requirement: The error page links back to the portal's page the browser came from
A page of the portal that says something went wrong (a path that is not one, a refusal, a limit, a failure of the daemon) SHALL offer "Back to the page you came from", a link to the path and query of the request's Referer, only when the Referer is printable ASCII of at most 2048 bytes, has the request's own scheme as the portal decided it, the request's host and port (Host, or a trusted proxy's X-Forwarded-Host; a default port on either side and case ignored), no user name or password, and a path and query of one of the portal's own pages (the lists, a search, a title, My requests) that starts with one "/", without a fragment, and is not the page asked for itself. The link SHALL be escaped, and the portal SHALL never redirect to it. A foreign, missing or malformed Referer SHALL give no such link; the link to the main page SHALL stay.

#### Scenario: From a search to a path that is not one
- **WHEN** a browser on the portal's search page follows a link to a path that is not a page of the portal
- **THEN** the 404 page has "Back to the page you came from" to that search, its query escaped, and no Location header

#### Scenario: A Referer that is not the portal's
- **WHEN** the Referer names another site, another port or scheme, a user name, a page that is not one of the portal's, or cannot be read, or there is none
- **THEN** the page has no "Back to the page you came from"

