## ADDED Requirements

### Requirement: A site that moved is named
When an indexer's site, native or through a definition, answers a request with a redirect to another address, the daemon SHALL NOT follow it, and the indexer's message SHALL name where it points by its scheme and host only, so that an administrator can copy it into the indexer's address. The redirect's Location is untrusted: it SHALL be named only when it is plain printable ASCII, its scheme is http or https, its host is a DNS name or an IPv4 address of letters, digits, dots and hyphens of at most 253 characters, and it names no port other than its scheme's own; otherwise the message SHALL say only that the site redirects. No port, path, query, user or fragment SHALL be named, and the indexer's stored address SHALL NOT be changed.

#### Scenario: A site that moved, named
- **WHEN** a YTS indexer's address answers 301 with the Location `https://new-home.example/`
- **THEN** the indexer is failing with "YTS redirects to another address, https://new-home.example, which Axis does not follow: if the site has moved, change its address here", nothing is asked at the other address, and the indexer's address is unchanged

#### Scenario: What is not named
- **WHEN** the Location is not a plain web address (another scheme, a port that is not its scheme's, an IPv6 address, characters that are not a host's, or a host longer than 253 characters)
- **THEN** the message says the site redirects to another address without naming it
