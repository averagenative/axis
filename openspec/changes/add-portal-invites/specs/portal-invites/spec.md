# portal-invites Specification (delta)

## ADDED Requirements

### Requirement: Joining is off by default and by invite only
The daemon SHALL make an account through the portal API only when an administrator has switched `portal.joining` on, a valid invite is presented, and a sign-in for the new account has been completed. `portal.joining` SHALL be off by default. An account made this way SHALL have the role requester, and no operation, page or invite SHALL be able to give it another. Joining SHALL NOT be possible to switch on while `portal.public_url` is not set or no way to join is on. Whether people who have an account can sign in SHALL NOT depend on `portal.joining`.

#### Scenario: Off by default
- **WHEN** the daemon is updated from a version before this change and nothing is set
- **THEN** no invite can be made, `/join` and `/login/return/generic` of the portal answer 404, and requesters log in with their passwords as before

#### Scenario: No invite, no account
- **WHEN** a person completes a sign-in with a provider, has no account and presents no invite
- **THEN** no account, identity or other row is stored

#### Scenario: Always a requester
- **WHEN** an account is made by any invite, whatever members a caller adds to the operation
- **THEN** its role is requester, and a body with a member that the operation does not define is refused with 422

#### Scenario: Joining is switched off again
- **WHEN** joining is switched off while a provider is on, and a member signs in with it and a stranger opens a link that was valid
- **THEN** the member is signed in, and the link is answered as an invite that cannot be used
### Requirement: What an invite carries
An administrator SHALL be able to make an invite with a note that only administrators see, a fixed username or none, a number of uses from 1 to 10 (1 by default), an end from 1 hour to 30 days away (`portal.invite_days`, 7 days by default), whether the account needs approval, whether requests need approval, the person's limits, and an e-mail address to mail it to. An invite for more than one use SHALL carry no username and no e-mail address and SHALL end within 7 days. At most 50 invites SHALL be open at once. Only administrators SHALL be able to make, list or revoke invites, and only in the engine's interface.

#### Scenario: The defaults
- **WHEN** an administrator makes an invite and changes nothing in the form
- **THEN** it has one use, ends in 7 days, and asks for approval of neither the account nor the requests

#### Scenario: Several uses
- **WHEN** an administrator asks for an invite with 5 uses and a username, or with 5 uses and an end in 20 days
- **THEN** the form is refused with a sentence that states the rule, and no invite exists

#### Scenario: Not for a requester
- **WHEN** a requester's session proof and a valid portal token are used to call any operation of the portal API
- **THEN** none makes, lists or revokes an invite

### Requirement: The secret of an invite
An invite's link SHALL hold a random secret of 256 bits and a check mark, a keyed hash of the secret by which the portal can refuse a made-up link without asking the daemon. The check mark SHALL open nothing by itself. The link SHALL begin with `portal.public_url` and never with an address taken from a request, and SHALL be shown once. The daemon SHALL store only a hash of the secret. No page, log line, job, notice or error SHALL hold the secret, except the page that shows the link once and the mail that carries it. The portal's own log SHALL write the path of a link with the secret hidden. The portal SHALL answer a visit to a link with a redirect to an address without the secret.

#### Scenario: Stored as a hash
- **WHEN** the database is read after an invite was made
- **THEN** no value in it opens the invite

#### Scenario: Shown once
- **WHEN** an administrator loads the page of an invite again after it was made
- **THEN** the link is not on it, and **Make a new link** gives another link and ends the first

#### Scenario: A forged Host
- **WHEN** an invite is made or mailed by a request whose `Host` names another site
- **THEN** the link begins with `portal.public_url`

#### Scenario: Not in the portal's log
- **WHEN** the portal keeps log files with debug logging on and a link is opened and used
- **THEN** no line holds the secret, and `access.log` has `/join/[hidden]`

#### Scenario: Not left in the address
- **WHEN** a browser opens a link
- **THEN** it is redirected to `/join`, and no link, form action or later redirect holds the secret

### Requirement: Opening a link changes nothing
A `GET` or `HEAD` of a link or of the page to join SHALL change nothing in the daemon: no use is taken, nothing is reserved and the invite is not marked. The visit to a link SHALL ask the daemon nothing; only the page to join asks whether the invite can be used. A visit whose `Sec-Fetch-Dest` header is there and is not `document` SHALL be refused, without a cookie and without a question to the daemon. The page SHALL say neither who made the invite nor the e-mail address it was sent to, SHALL ask not to be indexed, and SHALL tell a person whose button does not work to open the link in their browser.

#### Scenario: A mail scanner
- **WHEN** a program without cookies opens a link for one use a hundred times
- **THEN** the invite can still be used, and its row is unchanged

#### Scenario: A chat preview
- **WHEN** a chat service fetches a link to show a preview
- **THEN** the page it gets holds the portal's name and the title "You are invited", and no name of a person

#### Scenario: A post without the form's token
- **WHEN** a post to join arrives without the token of the form, or from another site
- **THEN** it is answered 403, the daemon is not asked to begin a sign-in, and the invite can still be used

#### Scenario: A picture on another site
- **WHEN** a page of another site has a link as the address of a picture, and a browser loads it
- **THEN** the portal refuses it, sets no cookie, and the daemon is not asked
### Requirement: An invite is used with the account, or not at all
The daemon SHALL take a use of an invite, make the account, bind its first way and record who joined in one transaction, after the sign-in has been checked. An invite SHALL never have more uses than it carries. A sign-in that fails or is abandoned SHALL take no use. When the identity belongs to an account already, the person SHALL be signed in to it and no use SHALL be taken. An invite SHALL never be applied to the account of a session that the browser has.

#### Scenario: Joining
- **WHEN** a person with a link for one use signs in with a provider for the first time
- **THEN** one requester's account with that identity exists, the invite is used, the person is signed in, and the invite's page names the account

#### Scenario: Abandoned at the provider
- **WHEN** a person presses the button of a provider and cancels there
- **THEN** no account exists and the same link still works

#### Scenario: Two at once
- **WHEN** two people complete a sign-in with the same link for one use at the same moment
- **THEN** exactly one account is made, and the other person is told that the invitation can't be used

#### Scenario: A failure in between
- **WHEN** the database fails after the use was taken and before the identity was stored
- **THEN** there is no account and the invite can still be used

#### Scenario: Already a member
- **WHEN** a person whose identity has an account uses another invite with it
- **THEN** they are signed in to their account and the invite can still be used

#### Scenario: Signed in as someone
- **WHEN** a browser with a session of the portal opens a link
- **THEN** the page says as whom it is signed in and offers to sign out first, and nothing is added to that account

### Requirement: One answer for an invite that cannot be used
An invite that is unknown, malformed, used, ended or revoked SHALL be answered with one status and one page, which does not say which it was. A revoked invite SHALL stop working at once, also for a sign-in that is under way. The portal SHALL answer a link without the right check mark, and a link that the daemon has called over within the last hour, without asking the daemon. No limit SHALL count wrong links, and none SHALL delay an address because of them. The calls that a link needs SHALL have a budget of their own, with a share for each link and for each address, that no caller without a link that works can use up.

#### Scenario: The same page
- **WHEN** links are opened that were never made, were used, have ended and were revoked
- **THEN** each answer has the same status and the same body

#### Scenario: Revoked during the sign-in
- **WHEN** an administrator revokes an invite while the person is at the provider
- **THEN** no account is made when they return

#### Scenario: Guessing
- **WHEN** a thousand made-up links are opened within a minute, from a hundred addresses
- **THEN** each gets the page of an invite that cannot be used, the daemon is asked nothing, and a person with a link that works joins meanwhile

#### Scenario: A used link sent again and again
- **WHEN** the holder of a link that was used opens it 200 times within a minute
- **THEN** the daemon is asked once, and a person with another link joins meanwhile

#### Scenario: One link cannot hold up another
- **WHEN** the holder of a link that works asks as often as they can
- **THEN** they are refused with 429 by the share of that link, and a person with another link, at another address, joins meanwhile

### Requirement: Choosing a username
A person who joins SHALL choose a username of 2 to 32 characters in the form of the engine's usernames, unless the invite fixes one. A name that is taken, a name that begins with a reserved word, and a name that equals an administrator's or an ordinary user's SHALL be refused with one and the same sentence; `.`, `_` and `-` SHALL be left out of both sides of each comparison.

With a provider, the name SHALL be judged only after the sign-in is complete. If it is refused, the person SHALL get a ticket for at most five more names, good for 10 minutes. The daemon SHALL count the tries of a ticket itself, SHALL accept it for one success only, and SHALL check the invite, the provider and the identity again when it is used. A ticket SHALL never sign anybody in to an account that exists. With a passkey, the name SHALL be judged before the passkey is made; with a passkey or a password, at most five names SHALL be judged in an hour for one invite. After 20 refused names for one invite within 24 hours, over all ways and all sign-ins, that invite SHALL take no name for 24 hours. The counts of an invite SHALL survive a restart of the daemon.

When the name that an invite fixes was taken after the invite was made, the person SHALL choose another, and the notice that they joined SHALL name both.

#### Scenario: One sentence for every refusal
- **WHEN** a person who has completed a sign-in chooses `admin`, `axis-support`, `a.x.i.s`, a taken name, or `da.na` where `dana` is an administrator
- **THEN** each answer is the same sentence, and the same invite can still be used with another name

#### Scenario: Not before the sign-in
- **WHEN** a person posts a taken name with a valid invite and a provider, and does not complete the sign-in
- **THEN** no answer says that the name is taken

#### Scenario: A ticket that has worked
- **WHEN** a person joins with a ticket and the same ticket is sent again within its 10 minutes
- **THEN** it is refused, and no session and no account is made

#### Scenario: An invite revoked before the second name
- **WHEN** an administrator revokes the invite, or switches the provider off, while a person chooses another name
- **THEN** the ticket makes no account

#### Scenario: Names tried over many sign-ins
- **WHEN** 20 names were refused for one invite over several sign-ins, the daemon is restarted, and a 21st is tried
- **THEN** it is refused before the name is looked at, and the invite's entry says that it takes no name until the next day

#### Scenario: Five tries
- **WHEN** a sixth name is tried with one ticket, also with a copy of the ticket from before the first try
- **THEN** it is refused, and the person has to sign in again to try more

#### Scenario: Names tried with a password
- **WHEN** six taken names are tried within an hour with one invite and a password or a passkey
- **THEN** the sixth is refused with the time to wait, before the name is looked at

#### Scenario: A fixed name
- **WHEN** the invite carries the username `robin` and the post carries another
- **THEN** the account is `robin`

#### Scenario: A fixed name that was taken meanwhile
- **WHEN** the invite carries `robin` and an administrator has made another `robin` since
- **THEN** the person chooses another name and joins, and the notice names both names
### Requirement: A new account is live unless approval is asked for
An account made by an invite SHALL be usable at once, unless the invite or `portal.invite_accounts_wait` asks for approval when it is used. An account that waits SHALL be able to sign in, to see that it waits, to see its ways and to sign out, and nothing else. An administrator SHALL be able to approve it, or to turn it down after a confirmation, which deletes the account and its ways.

#### Scenario: Live at once
- **WHEN** a person joins by an invite with the default settings
- **THEN** their next page is the lists of titles, and no administrator had to act

#### Scenario: It waits
- **WHEN** the account needs approval and its proof is presented to `search`, `browse`, `title`, `art`, `request`, `requests`, `password_set` and `flow_start` to add a way
- **THEN** each is refused in the same way, nothing is read or done, and the portal shows that the account waits for the administrator

#### Scenario: Switched on after the invite was made
- **WHEN** an invite that asks for no approval is made, `portal.invite_accounts_wait` is then switched on, and the invite is used
- **THEN** the account waits

#### Scenario: Turned down
- **WHEN** an administrator turns an account down and confirms it
- **THEN** the account, its ways and its sessions are gone, and its next request is sent to the login page

### Requirement: The pages of the invites
The page Invites SHALL list each invite with its note, who made it and when, when it ends, its uses, its state, how it was sent, how many names were refused, and the accounts that joined by it. Revoking SHALL go to a confirmation page that says that the link stops working and that accounts made with it stay, and names them. **Mail it** and **Make a new link** SHALL say that the link that was copied before stops working. The account's row on the Users page SHALL say how the person joined, and their ways. Deleting an account SHALL name every open invite by which that person could join again, and SHALL offer a button that also revokes them. The pages that set an administrator's password, disable or delete an administrator, or change an administrator's role SHALL name the open invites that this administrator made, and SHALL offer to revoke them.

#### Scenario: Who joined by which
- **WHEN** three people joined by one invite with five uses
- **THEN** its entry says 3 of 5 and links to the three accounts, and each account links to the invite

#### Scenario: Revoking keeps the accounts
- **WHEN** an administrator revokes an invite that two people joined by
- **THEN** the confirmation names both, the link stops working, and both can still sign in

#### Scenario: Deleted and back again
- **WHEN** an administrator deletes the account of a person who joined by an invite that has uses left, with the button that also revokes
- **THEN** the person cannot join by that link again

#### Scenario: An administrator's open invites
- **WHEN** the password of an administrator who made two open invites is changed
- **THEN** the page names both invites and offers to revoke them, and they stay open if that is not chosen
### Requirement: A new way in for an account that exists
An administrator SHALL be able to make a link that adds a way to one requester's account. It SHALL have one use and end after 24 hours, and a new one SHALL end an earlier one for the same account. Its page SHALL name the account, SHALL say that it adds a way to sign in to that account, and SHALL NOT say "You are invited". Using it SHALL bind the new way, end every session of the account that existed, and sign the person in. It SHALL be used only while the account is an enabled requester, which SHALL be checked in the transaction that uses it. Disabling or deleting the account, or changing its role, SHALL revoke the link for good. The administrator SHALL choose on the confirmation page whether the old ways stay or are removed when the link is used. Nothing in the portal SHALL offer a recovery to a person who is not signed in.

#### Scenario: A lost phone
- **WHEN** a person who has lost their only passkey uses the link and makes another
- **THEN** they are signed in to the same account with the same requests, and every session from before has ended

#### Scenario: The old ways go
- **WHEN** the administrator chose to remove the old ways and the link is used
- **THEN** the old ways no longer sign in, and until the link was used they did

#### Scenario: A disabled account
- **WHEN** the link is used after the account was disabled, and again after it was enabled
- **THEN** it is answered both times as an invite that cannot be used

#### Scenario: An identity of someone else
- **WHEN** the link is used with an identity that is bound to another account
- **THEN** nothing is changed in either account and the link can still be used

#### Scenario: An account that became an administrator
- **WHEN** a link for `vic` is open and `vic` is made an administrator, and somebody then uses the link
- **THEN** it is answered as an invite that cannot be used, nothing is bound, and the sessions of `vic` go on

#### Scenario: Somebody else's link
- **WHEN** a person opens the link that was made for `robin`
- **THEN** the title of the page is "Add a way to sign in to the account robin", and the page says to continue only if this is their account
### Requirement: An invite can be mailed
The daemon SHALL be able to send an invite's link to the one address it carries, through the mail server that is set for Axis, over TLS, to one recipient. The mail SHALL be plain text with the portal's name, the link and when it ends, and SHALL hold no text that the administrator typed for it, no picture, no address other than the link, and no name of a person. The secret SHALL be made when the mail server has accepted the recipient, SHALL be in no job and no log, and a mail SHALL be sent at most once for each press. At most 20 invites SHALL be mailed in 24 hours, and at most 3 to one address in 7 days. The page SHALL say that the server took the mail, and never that it arrived. A link that was copied before SHALL stop working when the mail is sent.

#### Scenario: What the mail holds
- **WHEN** an invite with a note, an address and an approval flag is mailed
- **THEN** the message has one `text/plain` part with the portal's name, one link and the end, and holds neither the note nor the administrator's name

#### Scenario: Not in the queue
- **WHEN** the jobs and the database are read while the mail waits and after it was sent
- **THEN** no value in them opens the invite

#### Scenario: The outcome is not known
- **WHEN** the connection is lost after the end of the message was written
- **THEN** the page says that it is not known whether the mail was sent, nothing is sent again by itself, and **Mail it again** makes a new link

#### Scenario: A name that ends a line
- **WHEN** the portal's name or an address with a line break is submitted
- **THEN** it is refused, and no message is made

#### Scenario: The day's limit
- **WHEN** a 21st invite is to be mailed within 24 hours, or a fourth to one address within 7 days
- **THEN** it is refused with the time to wait, no mail is sent, and the link can still be copied

### Requirement: What is kept of an invited person
The daemon SHALL keep no real name, e-mail address, picture or token that a provider gives. It SHALL remove the e-mail address of an invite 30 days after the invite was used, ended or was revoked, and the invite 90 days after that. When a way is removed, its issuer, subject or key SHALL be deleted at once, and the record that it existed after 90 days. Deleting an account SHALL delete its ways, the record of its removed ways and its sessions, and SHALL offer to replace its name on requests that stay. The page to join SHALL say, before a person joins, what the administrator sees and, while `requests.show_who_asked` is on, that other people see who asked for a title.

#### Scenario: The address goes
- **WHEN** 31 days have passed since a mailed invite was used
- **THEN** the address is in no table

#### Scenario: Deleted and forgotten
- **WHEN** an administrator deletes an account with **Delete and forget the name**
- **THEN** its requests say that someone who left asked, and the username is in no table of accounts, invites or requests

#### Scenario: Told before joining
- **WHEN** a person opens a link while `requests.show_who_asked` is on
- **THEN** the page says that other people here can see who asked for a title, and with the setting off it does not
