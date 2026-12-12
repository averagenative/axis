## ADDED Requirements

### Requirement: A request post and a withdrawal are answered with a redirect
`axis-portal` SHALL answer a request post that the daemon made with `303` to the title's page, `/title/<id>`, and a withdrawal that the daemon made with `303` to `/requests`, and not with a page. The page that the redirect leads to SHALL show what the daemon answered, once, and only to the session that posted: for a request its outcome, the seasons left out and a link to My requests, with what is left of the quota as that answer said; for a withdrawal "The request is withdrawn.". Loading that page again SHALL show the plain page and SHALL ask the daemon for no request. The redirect's address SHALL hold nothing but the page's own path, and nothing in an address SHALL make a page show such a notice. The portal SHALL keep the answer in memory for that session and title, for at most five minutes and at most a fixed number of answers, and SHALL drop a session's answers when it logs out, when the daemon no longer knows its proof and when another login replaces it in the same browser. A refusal SHALL still answer the post with its own page.

#### Scenario: A reload after a request
- **WHEN** a requester posts a request for a title, the browser follows the redirect, and the page is then loaded again
- **THEN** the post is answered 303 to the title's page, the first load says "Your request is made. It waits for the administrator." with what is left of the quota as the daemon's answer said, the second load shows the plain page, and the daemon was asked for one request

#### Scenario: Another session
- **WHEN** another person opens the same title after the post and before the requester's browser follows the redirect
- **THEN** their page says nothing of the request, and the requester's page still says it

#### Scenario: A withdrawal
- **WHEN** a requester withdraws a request that waits
- **THEN** the post is answered 303 to `/requests`, which says "The request is withdrawn." once, and `/requests?done=withdrawn` says nothing of it

#### Scenario: Kept no longer than needed
- **WHEN** the page after the redirect is loaded more than five minutes after the post, or after the session logged out, or after the daemon stopped knowing the session
- **THEN** the page is the plain one, or the browser is sent to `/login`, and the portal holds nothing of the answer

#### Scenario: A refusal answers the post
- **WHEN** the daemon refuses a request post because the title is closed to requests
- **THEN** the post is answered 409 with the page that says so, with no redirect, and nothing is kept

## MODIFIED Requirements

### Requirement: The portal keeps nothing, and a change at the daemon takes effect at once
`axis-portal` SHALL keep no session and no account of its own: every page that shows or changes something of a person SHALL present that person's proof to the daemon, and the daemon's answer SHALL decide. The portal MAY keep in memory, for at most 30 seconds, what `whoami` said, to draw a page's header, and SHALL drop it at a 401. A restart of the portal SHALL log nobody out; a new token for the portal logs everyone out of it. What the portal holds in memory SHALL be only: its token and the key derived from it, its throttle counts and budgets, the key of its pre-login forms, answers of `whoami` for at most 30 seconds, which sessions the daemon confirmed in the last 15 minutes, posters up to a fixed size, and, for at most five minutes and until the page after its redirect shows it, what a session's request post or withdrawal answered (see "A request post and a withdrawal are answered with a redirect").

#### Scenario: A restart
- **WHEN** a person is logged in and the portal restarts
- **THEN** their next page is served without logging in again

#### Scenario: Disabled while logged in
- **WHEN** an administrator disables a requester who has a page of the portal open
- **THEN** the requester's next request, page or post, is sent to `/login`, and no request can be made in between

#### Scenario: A role change
- **WHEN** a requester is made an ordinary user
- **THEN** their next request to the portal is sent to `/login`

#### Scenario: Logout
- **WHEN** a person logs out and their old cookie is sent again
- **THEN** it is treated as no session, by the portal and by the daemon
