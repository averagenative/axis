# Tasks

## 1. The database and the queue

- [x] 1.1 `data/migrations/20261211124107_job_dismiss.sql`: `job.dismissed_at`, `job.dismissed_by`, the checks `job_dismissed_complete` and `job_dismissed_if_ended`, the partial index `job_dismissed_idx`; `data/schema-manifest.txt` written again.
- [x] 1.2 `axis_job_dismiss()` (`src/jobs/axis-job-lifecycle.c`): one conditional statement that marks a failed or cancelled job not yet dismissed, with its NOTIFY `dismissed`; the outcomes done, already dismissed and not ended; no such job and an empty name are errors.
- [x] 1.3 The retry (`retry_sql`) clears both columns in the statement that queues the job again. Every other statement that changes a job's state starts from queued or running, so none moves a dismissed job.
- [x] 1.4 `axis_job_queue_dismiss()` and the event `AXIS_JOB_EVENT_DISMISSED` (`src/jobs/axis-job-queue.c`).

## 2. The Jobs pages

- [x] 2.1 The route `POST /jobs/:id/dismiss`, for administrators, as retry's; the answer as a cancel's (the row or the job's section, a redirect without htmx), 409 for a job that is not failed or cancelled, the row as it is for one already dismissed.
- [x] 2.2 The button "Dismiss" beside "Retry job"; the mark "Dismissed" beside the state in the list and on the job's page; the fact "Dismissed" on the job's page, who to administrators only.
- [x] 2.3 The filter: "Dismissed" lists the dismissed failed and cancelled jobs, Failed and Cancelled leave them out, All lists them.
- [x] 2.4 The count of the notice about failed jobs leaves them out, and so does the dashboard's "Recently failed jobs" (the list with the filter Failed); the bridge fetches the lists again and pings the notices on `dismissed`; the notice's sentence says "or dismiss them".
- [x] 2.5 The phone layout: the buttons of a job's row wrap as whole buttons.

## 3. Tests

- [x] 3.1 `tests/test-job-lifecycle.c`: a failed and a cancelled job dismissed with nothing else changed, once only, refused for a queued, running and succeeded job, no such job, no name, the checks of the table, a retry that clears it, and the `dismissed` notification.
- [x] 3.2 `tests/test-web-jobs.c`: dismissed by an administrator from the list and from the job's page, the filters Failed, Cancelled, Dismissed and All, the count and the dashboard, the job's page for an administrator and for a viewer, the live refresh, refused for a queued, running and succeeded job, a retry that clears it, refused for a viewer, without a session, without the CSRF token, and without the queue.
- [x] 3.3 `tests/test-web-attention.c`: a dismissed failed job is not counted by the notice, nor listed by its link.

## 4. Documents

- [x] 4.1 `docs/19-see-what-needs-your-attention.md`: "Jobs that failed for good", with Retry job and Dismiss; the notice's row and the row about old failures.
- [x] 4.2 `docs/04-find-and-download-a-movie.md`: Dismiss beside Retry job.
