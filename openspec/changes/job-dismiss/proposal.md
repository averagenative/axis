# Dismiss a failed or cancelled job

## Why

A job that failed for good stays in the Jobs page's Failed list, and in the count of the notice "jobs failed for good", for as long as failed jobs are kept. The only action on it is "Retry job". A person who has read the failure and does not want the job to run again has no way to say so: the notice can be dismissed, but the list and the count stay, and the next failed job brings the notice back with the old ones counted. The owner asked for a "Dismiss" button beside "Retry job".

## What changes

- An administrator can dismiss a job whose state is failed or cancelled and that nobody dismissed yet: a button "Dismiss" beside "Retry job", in the list and on the job's page, a POST to `/jobs/:id/dismiss` with the same checks as a retry (an administrator's session, the CSRF token, the same origin). From the list the row is replaced by its new self, from the job's page the job's section; without htmx the browser goes to the job. A job that someone dismissed just before is shown as it is; a job that is queued, running or succeeded is refused with 409.
- The job row stays, with who dismissed it and when: two new nullable columns, `job.dismissed_at` and `job.dismissed_by`. The job's state does not change, and nothing else of it does: no retry, no effect on what the job was working on, no plugin event.
- A dismissed job is not listed under the state filters Failed and Cancelled, not counted by the notice about failed jobs, and not among the dashboard's "Recently failed jobs". The state filter gains a choice "Dismissed" that lists the dismissed jobs. Under "All" a dismissed job is listed with a "Dismissed" mark beside its state.
- The job's page says "Dismissed: By NAME on DATE" in its facts; who dismissed it is shown to administrators only, as who retried it.
- A dismissed job can still be retried. The retry clears the dismissal in the statement that queues it again.
- The dismissal is announced on the job channel as an event of its own, `dismissed`, so that open pages that list failed or cancelled jobs fetch their list again, and the notice about failed jobs is counted again at once.
- The notice's sentence ends "Retry them, or dismiss them." instead of "Retry them, or leave them.".
- On a phone, the two buttons of a row sit side by side under the row's other cells, and the second takes a line of its own when both do not fit.

## What does not change

- History and retention: a dismissed job is removed with the others when its keeping time is up, and a retry keeps its earlier runs as before.
- The Activity page lists what ended in the last hour, a dismissed failed job included: it is a history, not a count of failed jobs.
- The metrics and `axisd --check-database` count no failed jobs.
- There is no "dismiss all".

## Impact

- Database: `data/migrations/20261211124107_job_dismiss.sql`: `job.dismissed_at` and `job.dismissed_by`, the checks `job_dismissed_complete` (both or neither) and `job_dismissed_if_ended` (only on a failed or cancelled job), and the partial index `job_dismissed_idx` for the filter Dismissed. No stored function or view lists jobs or counts failed ones.
- Code: `src/jobs/axis-job-lifecycle.c` and `.h` (`axis_job_dismiss()`, the retry clears the dismissal), `src/jobs/axis-job-queue.c` and `.h` (`axis_job_queue_dismiss()`, the event `AXIS_JOB_EVENT_DISMISSED`), `src/web/axis-web-jobs.c` (the route, the notice's sentence), `src/web/axis-web-jobs-data.c` and `.h` (the columns, the filter, the count), `src/web/axis-web-jobs-view.c` (the button, the mark, the fact, the filter's choice), `src/web/axis-web-jobs-bridge.c`, `data/web/axis.css`.
- Tests: `tests/test-web-jobs.c`, `tests/test-job-lifecycle.c`, `tests/test-web-attention.c`.
- Docs: `docs/19-see-what-needs-your-attention.md` (Jobs that failed for good), `docs/04-find-and-download-a-movie.md`.
- Specs: job-ui, job-queue, attention.
