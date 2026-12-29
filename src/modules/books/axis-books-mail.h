/*
 * axis-books-mail.h - Send to Kindle: each person's device addresses, the
 * sends, "Send to <device> when it arrives", and the mail server's state
 * SPDX-License-Identifier: AGPL-3.0-or-later
 *
 * add-books-module, stage 2b, design.md section 6c, built as "Stage 2b as
 * built: Send to Kindle" says (the file is sent as it is: the repaired copy
 * of task 10.8 is not built).  The mail client is src/mail/.
 *
 *  - A person who may take books (an administrator; a user with "May read and
 *    send books") keeps up to %AXIS_BOOKS_MAX_DEVICES device addresses, each
 *    with a name; an administrator approves each (one added by an
 *    administrator for themselves is approved by that act).  Only an address
 *    of books.device_domains is taken.
 *  - A send is a row of book_send and a job books.send (queue books.mail, one
 *    at a time) whose payload is the send's id.  Its states, and the four
 *    statements that change them, are section 6c's "The send": the end of the
 *    message is written at most once, by the run that moved the send to
 *    `ending` under its own lease in a transaction that committed.
 *  - books.send-check ends the sends whose job ended without them, and makes
 *    the sends of an arrival that the import's savepoint could not.
 *  - The secret (books.smtp_password) is read once when a try begins, and is
 *    in nothing but the AUTH line inside TLS.
 */

#ifndef AXIS_BOOKS_MAIL_H
#define AXIS_BOOKS_MAIL_H

#include <gio/gio.h>
#include <glib.h>
#include <htmx-glib.h>

#include "core/axis-setting.h"
#include "db/axis-db-conn.h"
#include "jobs/axis-job-context.h"
#include "modules/books/axis-books.h"
#include "web/axis-web.h"

G_BEGIN_DECLS

#define AXIS_BOOKS_SEND_KIND             "books.send"
#define AXIS_BOOKS_SEND_QUEUE            "books.mail"
#define AXIS_BOOKS_SEND_MAX_ATTEMPTS     4
#define AXIS_BOOKS_SEND_CHECK_KIND       "books.send-check"
#define AXIS_BOOKS_SEND_CHECK_SCHEDULE   "books-send-check"
#define AXIS_BOOKS_SEND_CHECK_INTERVAL_S 3600
/* The transaction lock under which a send is counted and made. */
#define AXIS_BOOKS_SEND_LOCK             "hashtext('axis.books.send'), 0"

#define AXIS_BOOKS_SENDING_PATH          "/books/sending"
#define AXIS_BOOKS_DEVICES_PATH          "/account/devices"

#define AXIS_BOOKS_MAX_DEVICES           10
#define AXIS_BOOKS_DEVICE_NAME_MAX       60
/* Amazon's limit for a document mailed to a Kindle, taken as 50,000,000
 * bytes of attachment (believed; design.md, "Limits checked before a send"). */
#define AXIS_BOOKS_AMAZON_MAX_BYTES      G_GINT64_CONSTANT(50000000)
/* The sends the book's page shows. */
#define AXIS_BOOKS_SENDS_SHOWN           10
/* Check the server at most once in this. */
#define AXIS_BOOKS_CHECK_EVERY_S         60
/* Check the server's whole session, its QUIT included: the time a page
 * waits for its answer. */
#define AXIS_BOOKS_CHECK_SERVER_MS       30000
/* books.send-check makes the sends of an arrival that an import could not
 * make only for a file filed in this many days: fewer than the 30 days of
 * the history's shortest retention, so never again for a file whose send
 * the history's clean-up removed. */
#define AXIS_BOOKS_ARRIVAL_CATCH_UP_DAYS 2
/* The SIZE that a session saw is the limit of a send for this long, then
 * forgotten (a server that takes more again is believed). */
#define AXIS_BOOKS_SIZE_SEEN_HOURS       24

#define AXIS_BOOKS_SETTING_MAIL_WAY        "books.mail_way"
#define AXIS_BOOKS_SETTING_SMTP_HOST       "books.smtp_host"
#define AXIS_BOOKS_SETTING_SMTP_PORT       "books.smtp_port"
#define AXIS_BOOKS_SETTING_SMTP_SECURITY   "books.smtp_security"
#define AXIS_BOOKS_SETTING_SMTP_USER       "books.smtp_user"
#define AXIS_BOOKS_SETTING_SMTP_PASSWORD   "books.smtp_password"
#define AXIS_BOOKS_SETTING_MAIL_FROM       "books.mail_from"
#define AXIS_BOOKS_SETTING_MAIL_MAX        "books.mail_max_bytes"
#define AXIS_BOOKS_SETTING_DEVICE_DOMAINS  "books.device_domains"
#define AXIS_BOOKS_SETTING_SENDS_PERSON    "books.sends_per_person"
#define AXIS_BOOKS_SETTING_SENDS_DAY       "books.sends_per_day"

typedef struct _AxisBooksMail AxisBooksMail;

AxisBooksMail *
axis_books_mail_new(void);

void
axis_books_mail_free(AxisBooksMail *mail);

/* The settings' declarations, for the module's table (axis-books.c), and
 * their checks, registered once. */
extern const AxisSettingInfo axis_books_mail_settings[];

void
axis_books_mail_register_checks(void);

/**
 * axis_books_mail_from_resolve:
 * @from: books.mail_from as typed, or empty
 * @user: books.smtp_user as typed, or empty
 * @from_user: (out) (optional): the address is the user name's
 *
 * The one address Axis sends from: @from when it is not empty, else @user
 * when it passes the rule of a mail address (written small), else %NULL.
 * The message's From, the envelope sender, what a person is told to add to
 * Amazon's approved list and the Sending books page all read it from here.
 */
gchar *
axis_books_mail_from_resolve(
	const gchar *from,
	const gchar *user,
	gboolean    *from_user
);

/* The same from the stored settings. */
gchar *
axis_books_mail_from_address(
	AxisBooks *self,
	gboolean  *from_user
);

/* A sentence for the page when settings with sending on (@way "smtp") would
 * leave no address to send from; %NULL when they would not. */
gchar *
axis_books_mail_from_problem(
	const gchar *way,
	const gchar *from,
	const gchar *user
);

/* ── Who ───────────────────────────────────────────────────────── */

/**
 * AxisBooksPerson:
 * @id: the account
 * @name: its user name (for the records)
 * @admin: an administrator
 * @may: may take books (an administrator, or a user with the switch)
 *
 * Who asks, as the web shell knows them.
 */
typedef struct
{
	gint64       id;
	const gchar *name;
	gboolean     admin;
	gboolean     may;
} AxisBooksPerson;

/* ── Devices ───────────────────────────────────────────────────── */

typedef struct
{
	gint64  id;
	gint64  user_id;
	gchar  *user_name;	/* for Sending books */
	gchar  *name;
	gchar  *address;
	gchar  *state;	/* waiting, approved, refused, revoked */
	gint64  added_us;
	gchar  *decided_by;	/* nullable */
	gint64  decided_us;
	gchar  *also_of;	/* nullable: other persons who hold the same address, ", " between */
	gboolean is_default;	/* the person's default: the one they chose, else the one added first */
} AxisBooksDevice;

void
axis_books_device_free(AxisBooksDevice *device);

/* @user_id's devices, or with @user_id 0 every person's (Sending books),
 * waiting first. */
gboolean
axis_books_devices_list(
	AxisBooks  *self,
	gint64      user_id,
	GPtrArray **devices,
	GError    **error
);

/**
 * axis_books_device_add:
 * @refused: (out): on a refusal, the sentence for the page
 *
 * A device of @who: the rule of an address, the domains, ten at most, a name
 * of 1 to 60 characters without bidirectional controls (taken out), unique
 * with case ignored.  Waits for an administrator unless @who is one.
 */
gboolean
axis_books_device_add(
	AxisBooks              *self,
	const AxisBooksPerson  *who,
	const gchar            *name,
	const gchar            *address,
	gint64                 *id,
	gchar                 **refused,
	GError                **error
);

/* Removes @who's device @device_id; *@found FALSE for another person's. */
gboolean
axis_books_device_remove(
	AxisBooks              *self,
	const AxisBooksPerson  *who,
	gint64                  device_id,
	gboolean               *found,
	GError                **error
);

/* Makes @who's device @device_id their default, the one ticked when the card
 * of a book is drawn; *@found FALSE for another person's. */
gboolean
axis_books_device_make_default(
	AxisBooks              *self,
	const AxisBooksPerson  *who,
	gint64                  device_id,
	gboolean               *found,
	GError                **error
);

/* Gives @who's device @device_id the name @name (the rule of a name when it
 * is added); the address stays, for a changed address is a new device that an
 * administrator approves.  *@found FALSE for another person's; *@refused
 * says why a name is not taken. */
gboolean
axis_books_device_rename(
	AxisBooks              *self,
	const AxisBooksPerson  *who,
	gint64                  device_id,
	const gchar            *name,
	gboolean               *found,
	gchar                 **refused,
	GError                **error
);

/* An administrator's decision on a device: "approve", "refuse" or "revoke",
 * recorded with who and when.  *@refused says why it cannot be made. */
gboolean
axis_books_device_decide(
	AxisBooks              *self,
	const AxisBooksPerson  *admin,
	gint64                  device_id,
	const gchar            *decision,
	gboolean               *found,
	gchar                 **refused,
	GError                **error
);

/* A name as it is kept: valid UTF-8, the bidirectional controls taken out,
 * trimmed; %NULL when it is not one (empty, a control character, longer than
 * 60 characters). */
gchar *
axis_books_device_name_clean(const gchar *name);

/* ── Sends ─────────────────────────────────────────────────────── */

typedef struct
{
	gint64   id;
	gchar   *user_name;	/* shown to an administrator */
	gint64   user_id;
	gchar   *device;	/* its name as it was */
	gchar   *state;
	gchar   *why;
	gchar   *reason;	/* nullable: a code */
	guint    server_code;
	gchar   *server_status;
	gchar   *server_text;
	gboolean hash_checked;
	gboolean hash_known;	/* hash_checked is not null */
	gboolean ending_at;	/* the end was begun */
	gboolean job_alive;	/* a job of its key is queued or running */
	gboolean job_cancelled;
	gint64   created_us;
	gint64   ended_us;
	gint64   retry_us;	/* when its job runs again, 0: not known */
	gint     tries;
	gchar   *book;	/* its label as it was */
} AxisBooksSend;

void
axis_books_send_free(AxisBooksSend *send);

/**
 * AxisBooksSendOffer:
 *
 * What the book's page offers @who for a send: the file, whether it may be
 * sent and why not, the devices, the counts, the sends, the wishes.
 */
typedef struct
{
	gboolean   on;	/* books.mail_way is smtp, and the server is set */
	gboolean   may;	/* the person may take books */
	gboolean   has_file;	/* a present file in a folder Axis keeps */
	gchar     *format;
	gint64     size;	/* of what would be sent: the file, or its EPUB copy */
	gchar     *why_not;	/* nullable: why there is no Send */
	GPtrArray *devices;	/* AxisBooksDevice: the person's approved ones */
	GPtrArray *waiting;	/* AxisBooksDevice: the person's that wait */
	GPtrArray *sends;	/* AxisBooksSend: the last ones */
	GPtrArray *wishes;	/* AxisBooksDevice: the devices of the person's wishes for this book */
	gint64     person_day;	/* the person's sends of the last 24 hours */
	gint64     installation_day;
	gint64     per_person;
	gint64     per_day;
	gint64     limit_bytes;	/* the smallest limit of the message */
	gboolean   limit_seen;	/* it is the SIZE a session saw, not the setting */
	gboolean   open;	/* a send of it shown is not final */
	gboolean   handed_over;	/* the book went to an ingest folder */
} AxisBooksSendOffer;

/* What the book's card says is sent, as "Sends the EPUB file, 0.6 MB": the
 * file as it is (an EPUB or a PDF), or for a file of the MOBI family the EPUB
 * copy that Axis made, with @size of what is sent. */
gchar *
axis_books_mail_sent_words(
	const gchar *format,
	gint64       size
);

void
axis_books_send_offer_clear(AxisBooksSendOffer *offer);

gboolean
axis_books_send_offer(
	AxisBooks              *self,
	gint64                  book_id,
	const AxisBooksPerson  *who,
	AxisBooksSendOffer     *offer,
	GError                **error
);

/**
 * AxisBooksAskDevice:
 * @id: the device
 * @name: its name
 * @last_us: when the person last sent the book to its address (a send that
 *   may have reached it), 0 for never
 * @recent: that was within 24 hours
 * @send_id: the send made to it, 0 when none was
 *
 * One device of a send asked for, as the confirmation lists it.
 */
typedef struct
{
	gint64    id;
	gchar    *name;
	gint64    last_us;
	gboolean  recent;
	gint64    send_id;
} AxisBooksAskDevice;

/**
 * AxisBooksAskAnswer:
 * @id: the send made (the first, when several were), 0 when none was
 * @refused: (nullable): why none was, a sentence
 * @confirm: a send of the book to one of the addresses by the person was
 *   made within 24 hours: none is made until @again is given
 * @open: a send to each of them is on its way already
 * @devices: (nullable): #AxisBooksAskDevice, each device asked for that is
 *   the person's, in the order of their names
 */
typedef struct
{
	gint64     id;
	gchar     *refused;
	gboolean   confirm;
	gboolean   open;
	gboolean   not_found;	/* no such book, or a device that is not the person's */
	GPtrArray *devices;
} AxisBooksAskAnswer;

void
axis_books_ask_answer_clear(AxisBooksAskAnswer *answer);

/* A send by hand, asked for on the book's page. */
gboolean
axis_books_send_ask(
	AxisBooks              *self,
	gint64                  book_id,
	const AxisBooksPerson  *who,
	gint64                  device_id,
	gboolean                again,
	AxisBooksAskAnswer     *answer,
	GError                **error
);

/**
 * axis_books_send_ask_several:
 * @device_ids: (array length=n_devices): the devices ticked, each once
 *
 * A send by hand of @book_id to each of @device_ids, in one transaction:
 * one send for each device, or none.  Each device is checked as one alone
 * is, and the limits of the last 24 hours count each device as one send:
 * when they leave room for fewer than @n_devices, none is made and
 * @refused says how many were asked for and how many are left.  When the
 * book went to one of the addresses within 24 hours, none is made until
 * @again is given, and @devices says of each what was sent when.
 */
gboolean
axis_books_send_ask_several(
	AxisBooks              *self,
	gint64                  book_id,
	const AxisBooksPerson  *who,
	const gint64           *device_ids,
	guint                   n_devices,
	gboolean                again,
	AxisBooksAskAnswer     *answer,
	GError                **error
);

/* "Send to <device> when it arrives", on or off, for a book (@book_id) or a
 * follow (@follow_id); *@found FALSE for another person's device. */
gboolean
axis_books_wish_set(
	AxisBooks              *self,
	gint64                  book_id,
	gint64                  follow_id,
	const AxisBooksPerson  *who,
	gint64                  device_id,
	gboolean                on,
	gboolean               *found,
	gchar                 **refused,
	GError                **error
);

/* The devices of @who's wishes for the follow @follow_id. */
gboolean
axis_books_wishes_of_follow(
	AxisBooks  *self,
	gint64      follow_id,
	gint64      user_id,
	GPtrArray **devices,
	GError    **error
);

/* The sends of @book_id that @who may see, the last ones; *@open whether
 * one is not final.  For the card alone. */
gboolean
axis_books_sends_list(
	AxisBooks              *self,
	gint64                  book_id,
	const AxisBooksPerson  *who,
	GPtrArray             **sends,
	gboolean               *open,
	GError                **error
);

/* The sends of the last 24 hours of every person (Sending books). */
gboolean
axis_books_sends_of_day(
	AxisBooks  *self,
	GPtrArray **sends,
	GError    **error
);

/* The sentence of a send's state, as the book's page says it. */
gchar *
axis_books_send_sentence(const AxisBooksSend *send);

/* The plain words of a reason's code ("the address waits for an
 * administrator's approval"). */
const gchar *
axis_books_send_reason_words(const gchar *reason);

/* ── The job ───────────────────────────────────────────────────── */

gboolean
axis_books_send_run(
	AxisBooks       *self,
	AxisJobContext  *context,
	GError         **error
);

typedef struct
{
	guint ended;	/* sends left behind, ended */
	guint made;	/* sends of arrivals made */
} AxisBooksSendCheckReport;

gboolean
axis_books_send_check(
	AxisBooks                 *self,
	AxisBooksSendCheckReport  *report,
	GError                   **error
);

/* Queues books.send-check once at the module's start. */
void
axis_books_mail_started(AxisBooks *self);

/* In the transaction that records the file @book_file_id of @book_id filed
 * by an import, after a savepoint: the sends of the wishes for it.  Never
 * fails the import: a failure goes back to the savepoint, and
 * books.send-check makes the sends. */
void
axis_books_mail_arrived_in(
	AxisBooks  *self,
	AxisDbConn *conn,
	gint64      book_id,
	gint64      book_file_id
);

/* In the transaction that records a hand-over of @book_id: its wishes end
 * unsent, with the history's line (after a savepoint, never failing it). */
void
axis_books_mail_handed_in(
	AxisBooks  *self,
	AxisDbConn *conn,
	gint64      book_id
);

/* ── The server ────────────────────────────────────────────────── */

typedef struct
{
	gboolean  ran;	/* FALSE: refused, within a minute of the last */
	gboolean  passed;
	gchar    *problem;	/* nullable: what failed */
	gchar    *tls_version;
	gchar    *certificate;
	gboolean  size_listed;
	guint64   size;
	gchar    *auth;
	gboolean  user_set;
	gboolean  signed_in;
	guint     code;
	gchar    *status;
	gint64    next_us;	/* when the next may run, when refused */
} AxisBooksServerCheck;

void
axis_books_server_check_clear(AxisBooksServerCheck *check);

/* Check the server: steps 1 to 5 and QUIT, no message; once a minute. */
gboolean
axis_books_mail_check_server(
	AxisBooks             *self,
	AxisBooksServerCheck  *check,
	GError               **error
);

typedef struct
{
	gint64  failing_us;	/* 0: not failing */
	gchar  *reason;
	gint64  checked_us;
	gint64  size_seen;	/* -1: none seen in the last %AXIS_BOOKS_SIZE_SEEN_HOURS */
	gint64  size_seen_us;	/* when it was seen, 0 for none */
} AxisBooksMailStatus;

void
axis_books_mail_status_clear(AxisBooksMailStatus *status);

gboolean
axis_books_mail_status(
	AxisBooks           *self,
	AxisBooksMailStatus *status,
	GError             **error
);

/* The notice of the mail server, for the attention source. */
gboolean
axis_books_mail_notice(
	AxisBooks  *self,
	GPtrArray  *items,
	GError    **error
);

/* The routes (axis-books-mail-page.c). */
void
axis_books_mail_register(
	AxisBooks *self,
	AxisWeb   *web
);

/* The card of the book's page (axis-books-mail-page.c). */
HtmxNode *
axis_books_mail_card(
	HtmxRequest              *request,
	gint64                    book_id,
	const AxisBooksSendOffer *offer
);

/* The card of a follow's own page: "Send its new books to <device> when they
 * arrive", for a person who may take books (tasks 6.4 and 7.3). */
typedef struct
{
	gboolean   on;	/* sending is on and set up */
	GPtrArray *devices;	/* AxisBooksDevice: the person's approved ones */
	GPtrArray *wishes;	/* AxisBooksDevice: those of the person's wishes for the follow */
} AxisBooksFollowSend;

void
axis_books_follow_send_clear(AxisBooksFollowSend *send);

gboolean
axis_books_follow_send_read(
	AxisBooks            *self,
	gint64                follow_id,
	gint64                user_id,
	AxisBooksFollowSend  *send,
	GError              **error
);

HtmxNode *
axis_books_mail_follow_card(
	HtmxRequest               *request,
	gint64                     follow_id,
	const AxisBooksFollowSend *send
);

/* ── For tests ─────────────────────────────────────────────────── */

/**
 * AxisBooksMailTuning:
 * @first: (nullable): addresses connected to before the mail server's name
 * @answer_ms, @end_ms: the mail client's limits, 0 for its own
 * @check_ms: Check the server's whole time, 0 for
 *   %AXIS_BOOKS_CHECK_SERVER_MS
 * @before_ending: (nullable): called after the message is written and
 *   before the transaction that writes `ending` (a revocation made then)
 * @commit_lost: the commit of `ending` returns an error after it committed
 */
typedef struct
{
	const gchar *const *first;
	guint               answer_ms;
	guint               end_ms;
	guint               check_ms;
	void              (*before_ending)(gpointer data);
	gpointer            before_ending_data;
	gboolean            commit_lost;
	gboolean            fail_arrival;	/* the arrival's statements fail after the savepoint */
} AxisBooksMailTuning;

void
axis_books_mail_set_tuning(
	AxisBooks                 *self,
	const AxisBooksMailTuning *tuning
);

G_END_DECLS

#endif /* AXIS_BOOKS_MAIL_H */
