# portal Specification (delta)

The requirements modified here are those of the change `add-request-portal`, which is archived before this one.

## ADDED Requirements

### Requirement: A portal says that it knows the ways to sign in
`hello` SHALL take an optional member `sign_in`, which is true or absent. Only a caller that sends it SHALL be told the ways that are on, the portal's public address, the portal's name, whether joining by invite is on, whether the portal takes passwords and whether a person may choose one. Every other caller SHALL get the answer that it got before this change. A portal whose daemon refuses the member SHALL ask again without it and SHALL offer the password form only.

#### Scenario: A portal from before
- **WHEN** a portal calls `hello` without `sign_in` while two providers are on
- **THEN** the answer has the members it had before this change and no other

#### Scenario: A daemon from before
- **WHEN** a daemon refuses `sign_in` with 422
- **THEN** the portal asks again without it, and its login page works with a password

## MODIFIED Requirements

### Requirement: The scope is a closed list of operations
The portal API SHALL consist of exactly these operations, each a POST of one JSON object: `hello`, `login`, `logout`, `whoami`, `search`, `browse`, `title`, `art`, `request`, `requests`, `withdraw`, `invite_look`, `flow_start`, `flow_finish`, `join_name`, `join_password`, `ways`, `way_remove`, `password_set` and `logout_all`. A portal token SHALL open nothing else in the daemon. The daemon SHALL refuse, on the portal API, any method but POST (405), any body that is not `application/json` (415) or is larger than 16 KiB (413), any request that carries what a browser sends (`Origin`, `Sec-Fetch-Site`, `Sec-Fetch-Mode` or `Cookie`: 403), any path that is not one of the operations (404), and any body with a member that the operation does not define, or a member of the wrong type or over its length (422). Every refusal SHALL be JSON, and none SHALL redirect or set a cookie.

#### Scenario: Not an operation
- **WHEN** a valid token posts to `/api/v1/portal/approve`, `/api/v1/portal/users`, `/api/v1/portal/invites` or `/api/v1/portal/requests/all`
- **THEN** each is answered 404 and nothing is done

#### Scenario: Every other route of the daemon
- **WHEN** a test presents a valid portal token, with no session, to every route in the daemon's route table, on both listeners
- **THEN** none answers as it would to a session or a worker, and the only routes that do anything are the twenty operations on the portal listener

#### Scenario: A browser
- **WHEN** a request with a valid token also carries `Origin` or `Cookie`
- **THEN** it is refused with 403

#### Scenario: Methods and bodies
- **WHEN** an operation is sent as GET, with a form body, or with a body of 17 KiB
- **THEN** it is refused with 405, 415 and 413

#### Scenario: A member that is not defined
- **WHEN** a `request` body carries `profile`, `folder`, `requester`, `user_id` or `approve`
- **THEN** it is refused with 422 and no request exists

### Requirement: Login through the API is for requesters only, and its answers are uniform
The `login` operation SHALL take a username and a password, SHALL have the daemon check the password against its argon2id hash, and SHALL answer with a session proof for an enabled account whose role is requester and that has a password, while `portal.password_login` is on. It SHALL answer an unknown username, a disabled account, a wrong password, an account that has no password and an account of any other role with the same status, the same body and the same work (one password hash is computed in each case), and SHALL NOT say which it was. No operation SHALL return a password hash, and none SHALL say whether an account exists. A requester's password SHALL have at least 12 characters and SHALL NOT contain the username; an administrator sets it, or the person does while `portal.invite_passwords` is on. While `portal.password_login` is off, every `login` SHALL be answered with the same refusal and no password hash SHALL be computed.

#### Scenario: A requester logs in
- **WHEN** `login` carries the right password of the enabled requester `robin`
- **THEN** the answer carries a session proof, `robin`'s name and when the proof expires

#### Scenario: Uniform failures
- **WHEN** `login` carries an unknown username, a disabled requester's right password, a wrong password, or the right password of an administrator or of an ordinary user
- **THEN** each answer has the same status and the same body, and each took one password hash

#### Scenario: An administrator's password opens nothing here
- **WHEN** `login` carries an administrator's right username and password
- **THEN** no session proof is made, for the portal API or for the engine's interface

#### Scenario: Password rules for a requester
- **WHEN** an administrator sets a requester's password to 11 characters, or to one that contains the username
- **THEN** it is refused with a message that states the rule

#### Scenario: An account without a password
- **WHEN** `login` carries the username of a requester who has no password, with any password
- **THEN** the answer is that of a wrong password, and one password hash was computed

#### Scenario: Passwords switched off
- **WHEN** `portal.password_login` is off and `login` carries a requester's right password
- **THEN** the answer is that of a wrong password, no password hash is computed, and the portal's login page has no password field

### Requirement: A portal token alone acts as no one
Every operation except `hello`, `login`, `invite_look`, `flow_start`, `flow_finish`, `join_name` and `join_password` SHALL require, beside the portal token, the session proof of the person it is for: a random value that the daemon issued at that person's login and stores only as a hash. `flow_start` and `flow_finish` SHALL require it as well when they add a way or confirm a session. The five new exceptions SHALL give a session proof only for a sign-in or a join that the daemon itself checked. The daemon SHALL take the person from the proof and from nothing else in the request, so that no operation can name a person to read or to act for. A proof SHALL stop working at once when the person logs out, when their account is disabled or deleted, when their password or their role changes, 30 days after its last use and 90 days after it was issued. A proof that is missing, unknown or ended SHALL be answered 401 with the same body in each case. A session proof SHALL NOT be accepted as a session of the engine's interface, and a session of the engine's interface SHALL NOT be accepted as a proof.

#### Scenario: The token without a proof
- **WHEN** a valid portal token calls `requests`, `request`, `search`, `browse`, `title`, `art`, `whoami`, `withdraw`, `ways`, `way_remove`, `password_set` or `logout_all` with no proof, or `flow_start` to add a way with none
- **THEN** each is answered 401 and nothing is read or done

#### Scenario: Naming a person does nothing
- **WHEN** `requests` is called with `robin`'s proof and a member that names `sam`
- **THEN** it is refused with 422, and with the member removed the answer holds `robin`'s requests only

#### Scenario: Another person's request
- **WHEN** `withdraw` is called with `robin`'s proof and the identifier of a request that `sam` made and `robin` does not follow
- **THEN** the answer is 404, the same as for an identifier that was never issued, and the request is unchanged

#### Scenario: A made-up proof
- **WHEN** an operation carries a well-formed proof that the daemon did not issue
- **THEN** it is answered 401

#### Scenario: Disabled at once
- **WHEN** an administrator disables `robin` and `robin`'s proof is presented in the next request
- **THEN** it is answered 401

#### Scenario: A password or role change ends proofs
- **WHEN** an administrator changes `robin`'s password, or makes `robin` an ordinary user
- **THEN** every proof issued to `robin` before is answered 401

#### Scenario: Logout
- **WHEN** `logout` is called with a proof and the proof is presented again
- **THEN** it is answered 401

#### Scenario: Not a session of the engine
- **WHEN** a session proof is sent to the engine's interface as its session cookie, and an engine session's cookie value is sent to the portal API as a proof
- **THEN** neither is accepted

#### Scenario: Stored as a hash
- **WHEN** the session table is read from the database
- **THEN** it holds no value that can be used as a proof

### Requirement: The portal's pages
`axis-portal` SHALL serve these pages and no others: `/login`, `/logout`, `/join`, `/join/<secret>`, `/login/return/<provider>`, `/account` and the posts of its actions, `/` (the lists to browse), `/search`, `/title/<id>`, `/requests` (my requests), the posts that ask for a title and that withdraw a request, `/art/<title id>` and its static files. Every page and post except `/login`, `/join`, `/join/<secret>`, `/login/return/<provider>` and the static files SHALL require a session, and a request without one SHALL be sent to `/login`; a health probe SHALL be answered only to a loopback address that forwards for nobody and SHALL say nothing but that the program runs. The pages SHALL be rendered on the server, SHALL send the same security headers as the engine's interface with a content security policy that allows nothing but the portal's own stylesheet, pictures and forms, and no script except on `/login`, `/join` and `/account`, which allow the one file of the requirement "One script, on three pages" (capability `portal-sign-in`), SHALL send Strict-Transport-Security to a visit that came over HTTPS, and SHALL load nothing from a third party. Every title SHALL show its state, a request form SHALL offer for a series the whole series, the first season, the latest season or picked seasons, and the page SHALL show what is left of the quota. Text from the provider SHALL never be markup.

#### Scenario: Without a session
- **WHEN** a client without a session requests `/`, `/search`, `/title/7`, `/requests`, `/account` or `/art/7`, or posts a request
- **THEN** each is sent to `/login` (an htmx request is answered 401) and the daemon is not asked anything

#### Scenario: The probe
- **WHEN** `/healthz` is requested from an address that is not loopback
- **THEN** it is answered 404

#### Scenario: Headers
- **WHEN** any page of the portal is served over HTTPS
- **THEN** it carries the engine interface's security headers, the portal's own content security policy and Strict-Transport-Security, and refers to no address but the portal's own

#### Scenario: A title's state and the form
- **WHEN** a logged-in requester opens a series that is partly available
- **THEN** the page shows the state of the series and of each season, offers only the seasons that can be requested, and shows what is left of the quota for seasons

#### Scenario: Provider text
- **WHEN** a title's overview holds `<script>` and a quotation mark
- **THEN** the page shows them as text

#### Scenario: A failure in plain words
- **WHEN** a request reads failed with the cause that a download failed
- **THEN** "My requests" says "A download failed. Axis is looking again."

### Requirement: The portal is not a way to the engine's pages
`axis-portal` SHALL answer a path it does not serve with its own 404 and SHALL NOT pass any request on. Its only requests to the daemon SHALL be the twenty operations, to the one configured address, built by the portal from fields it has checked; no part of a browser's request SHALL choose the address, the path or a header of a request to the daemon.

#### Scenario: The engine's paths
- **WHEN** a logged-in requester requests `/admin/users`, `/films`, `/attention`, `/api/v1/worker/claim` or `/api/v1/portal/requests` from the portal
- **THEN** each is answered 404 by the portal and the daemon received no request

#### Scenario: Headers are not passed on
- **WHEN** a browser's request carries `Authorization`, `X-Forwarded-For`, `Host` and `Cookie` values of its own choosing
- **THEN** no request to the daemon carries any of them, and the daemon's address is the configured one

#### Scenario: Not a way to a provider
- **WHEN** a person signs in with a provider
- **THEN** the portal made no connection to any address but the daemon's
