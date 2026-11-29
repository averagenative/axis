## MODIFIED Requirements

### Requirement: Default-deny routes
The daemon SHALL refuse every request without a valid session except requests to `/healthz`, `/login`, `/setup` and static assets, and a link for a media player (file-preview), which is let in by its own signature and answers for the one file it names.

#### Scenario: Unauthenticated page request
- **WHEN** a client without a session requests a protected page
- **THEN** it is redirected to the login page, with the requested path preserved for after login

#### Scenario: Unauthenticated htmx request
- **WHEN** a client without a session sends an htmx request to a protected path
- **THEN** the response is 401 and instructs htmx to navigate to the login page

#### Scenario: New routes are protected without opting in
- **WHEN** a module registers a route and does nothing about authentication
- **THEN** that route refuses requests without a session

#### Scenario: Open redirect refused
- **WHEN** login succeeds with a `next` value that is an absolute URL or points to another host
- **THEN** the user is sent to the dashboard instead

#### Scenario: A link for a media player
- **WHEN** a client without a session opens a link for a media player
- **THEN** only the two routes of the links answer it, each after checking the link's signature, and any other path under their prefix is 404
