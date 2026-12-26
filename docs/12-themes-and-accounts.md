# Choose a theme and manage accounts

This page shows you how to pick a color theme, change your password, end
sessions, and (as an administrator) add people and set the default theme.
Allow about 10 minutes.

Axis has two roles. An **Administrator** can change settings and start
searches, downloads, imports and conversions. A **User** can look, and can
ask for a movie or a series
([Let other people ask for titles](20-let-other-people-ask-for-titles.md)),
but changes nothing else. A user can also read, download and send books to
their own Kindle, when an administrator allows it for that user: see [Let a
user read and download
books](31-read-or-download-a-book.md#let-a-user-read-and-download-books).
Such a user's account page has a card **Your devices for Send to Kindle**,
where they keep their Kindles' addresses for an administrator to approve:
see [Add your Kindle's address](31-read-or-download-a-book.md#add-your-kindles-address).
An administrator made a user loses the approvals they gave their own
addresses, which wait again.
A user sees the book series and authors that Axis follows, and only an
administrator can follow one or stop following it. While the Books module is
on, a user can ask for a book as for a movie, and so can a requester, in the
request portal. While the Music module is on, a user sees the albums, the
artists and their states, and only an administrator can add, change or
remove an album or play its songs (see
[Play music in Axis](40-play-music-in-axis.md)); nobody can ask for an album
yet.

## Before you begin

You need to be logged in. To manage other people, you need an
administrator account.

## Choose your own theme

1. Select your name in the header of any page. This opens the **Your
   account** page.
2. In the **Theme** card, pick one under **Colour theme**. Each choice has a
   preview and a note: **Dark**, **Light** or **Follows the device**.

   | Theme | Kind |
   | --- | --- |
   | **Oxblood** | Dark |
   | **Dusk** | Dark |
   | **Forest** | Dark |
   | **Ember** | Dark |
   | **Plum** | Dark |
   | **Midnight** | Dark (true black for OLED screens; the default) |
   | **Graphite** | Dark |
   | **High contrast** | Dark |
   | **Paper** | Light |
   | **Linen** | Light |
   | **Match my device** | Follows the device: Oxblood on a dark device, Linen on a light one |

   ![The Theme card on the Your account page, with Use the default selected, which is currently Midnight](images/12-account.png)

3. Select **Save theme**. Axis shows "Your theme has been saved." The theme
   applies to your account only, on every browser you log in from.

To go back to what everyone else sees, choose **Use the default**. Its note
says which theme that is now.

## Change your password and end sessions

1. On the **Your account** page, in **Change password**, enter your **Current
   password**, a **New password (at least 10 characters)**, and the new
   password again. Select **Change password**. Axis ends your other
   sessions.
2. In **Browsers logged in to your account**, each row shows **Started**,
   **Last used**, **Address** and **Browser**. Your own is marked **This
   session**. Select **End this session** on any other row to log that browser out at once.

After too many wrong passwords, Axis answers "Too many wrong passwords. Try
again in N seconds."

## Log in when someone else keeps failing

After a few wrong passwords for one username, Axis makes everyone wait
before the next try for that username, with the right password too: "Too
many failed attempts. Try again in N seconds." The wait doubles with each
failure, up to 15 minutes.

The browser you log in with is remembered for 90 days after each
successful login. A remembered browser has a count of failures of its own,
so a stranger who keeps failing with your username does not lock you out
of your own browser. Your remembered browsers together also share a second
count: after ten wrong passwords on them, they wait too. On a browser that
has never logged in to your account, or after Axis's data directory was
lost, you wait like anyone else. Log in once, and that browser is
remembered from then on.

Axis remembers your 20 most recent browsers. Changing your password, or an
administrator disabling the account or setting its password, ends every
remembered browser of the account, so log in again on each one.

When you are logged in, the current password on the **Your account** page is
held to your session's own count, so a stranger who keeps failing with your
username does not stop you from changing your password.

## Add and manage accounts (administrators)

1. Open **System**, then **Access and network**, then **Users**. The **User
   accounts** page and its **All accounts** card list each person with
   **Username**, **Role** and **Status**.
2. In **New account**, enter a **Username**, a **Password (at least 10
   characters)**, the same password in **Password again**, and a **Role**,
   and select **Create account**.
3. For an existing account, select **Change** on its row, and use what opens:

   - **Change role to user**, **Change role to administrator** or **Change
     role to requester**. A change of role ends the account's sessions. A
     requester is an account for the request portal only and cannot log in
     here. To give a requester another role, choose the role, type a new
     password and the same password again in **Password again**, and select
     **Change role**. See
     [The Requester role](20-let-other-people-ask-for-titles.md#the-requester-role).
   - **Allow reading and sending books** or **Stop reading and sending
     books**, on the row of a user, while the Books module is on. See
     [Let a user read and download books](31-read-or-download-a-book.md#let-a-user-read-and-download-books).
   - **Disable this account** or **Enable this account**. Disabling ends the
     account's sessions.
   - **Set password**, which ends the account's sessions. Type the new
     password in **New password** and the same password in **Password
     again**. If the two differ, Axis says "The two passwords do not match."
     and changes nothing. On a narrow screen, the two boxes and the button
     stand one under the other.
   - **Delete this account**, which asks "Delete the account NAME?".

While the **Requests** module is on, the **User accounts** page also warns
when someone's requests are approved automatically but a default that the
approval needs is missing. The warning names each missing default, for
example "Automatic approval is on for 2 people, but the library folder for
requested movies is missing, so their movie requests wait for you.", and
the **Set the defaults** link opens the **Defaults** card on the
**Requests** page. See
[Let other people ask for titles](20-let-other-people-ask-for-titles.md).

## Set the default theme and session length (administrators)

1. Open **System**, then **General**, then **Settings**, and find the **Web
   interface** card.
2. **Default theme** sets the theme of the login and setup pages, and of
   every user who has not chosen one. Users who chose a theme keep it. Pick
   a theme and save.
3. **Session idle limit** sets how long a browser may go unused before it
   must log in again. The default is 30 days. A session also ends 90 days
   after it was opened, however busy.
4. **Log level** sets how much the Axis server writes to its log. Choose
   **Debug** to see more detail when you look into a problem, and
   **As the configuration says** to go back to `AXIS_LOG_LEVEL`. The change
   takes effect at once and needs no restart. It applies to the server only,
   not to the worker or the request portal.

## What can go wrong

| What you see | What to do |
| --- | --- |
| "The current password is not correct." | Retype it. After repeated failures, wait. |
| "Too many failed attempts" on the login page, though you typed the right password | Someone failed with your username. Wait the seconds it says, or log in from a browser you logged in with since your last password change. |
| "Live updates are off in this tab" | Your account already has the most live pages open that Axis allows (16, in its tabs and browsers). Close another Axis tab, or reload the page; the tab tries again within a minute. |
| "The two new passwords do not match." | Retype both. |
| "The two passwords do not match." on **User accounts** | The password and **Password again** differ, in **New account**, in **Set password** or beside **Change role** |
| "An account called NAME already exists." | Choose another username. |
| "Choose one of the themes listed." | Pick a theme in the list. |
| You are logged out after a password reset or a disable | Both end that account's sessions. Log in again. |
| You lost the only administrator's password | Ask another administrator to set it on the **User accounts** page. The `AXIS_ADMIN_*` settings create an administrator only while no account exists ([the first administrator](../deploy/README.md#the-first-administrator)). |

## Verified

- Accounts, sessions, the login throttle and themes are covered by the test
  suite. The queue records no separate run on real hardware for them, but
  every real run in the other pages needed a login.
- Remembered browsers came with the change `fix-web-hunt-findings`; they
  are covered by the test suite and have not been tried in a real browser.
- Midnight became the default theme in the change `default-theme-midnight`
  (1,974 tests passing). No account was migrated: an account that chose a
  theme keeps it.
- The second box, **Password again**, of **Set password** and of a
  requester's change of role is covered by the test suite. Its layout on a
  narrow phone follows the rule of every form in a table's actions (the
  boxes and the button wrap, each on its own line); it has not been seen on
  a phone.
