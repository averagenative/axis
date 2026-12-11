## ADDED Requirements

### Requirement: Dismiss a failed or cancelled job
An administrator SHALL be able to dismiss a job whose state is failed or cancelled and that nobody has dismissed, with a button "Dismiss" offered wherever "Retry job" is, by a request with the same protection as a retry; other users SHALL NOT. A dismissal SHALL keep the job, its state and everything else of it, and SHALL record who dismissed it and when. A dismissed job SHALL NOT be listed under the state filters Failed and Cancelled, nor among the dashboard's recently failed jobs; the state filter SHALL offer "Dismissed", which lists the dismissed jobs, and under "All" a dismissed job SHALL be listed with a mark that says it is dismissed. The job's page SHALL say when it was dismissed, and who dismissed it to administrators only. A dismissed job SHALL still be offered "Retry job", and a retry SHALL end the dismissal. A job that is queued, running or succeeded SHALL NOT be dismissed. Pages open on a list SHALL fetch it again when a job is dismissed.

#### Scenario: Dismiss
- **WHEN** an administrator dismisses a failed job from the list
- **THEN** its row is replaced by one that shows the job still failed, marked "Dismissed", with "Retry job" and without "Dismiss", and the job keeps its attempts, its error and its earlier runs, with who dismissed it and when

#### Scenario: The lists
- **WHEN** a failed job and a cancelled job are dismissed
- **THEN** the filters Failed and Cancelled no longer list them, the filter Dismissed lists both, the filter All lists both marked, and the dashboard's recently failed jobs leave the failed one out

#### Scenario: The job's page
- **WHEN** an administrator opens a job that "root" dismissed
- **THEN** its facts say "Dismissed" with "By root on" and the date, while a user who is not an administrator sees the date without the name

#### Scenario: Not a failed or cancelled job
- **WHEN** an administrator sends a dismissal for a queued, a running or a succeeded job
- **THEN** the response is 409 and nothing changes, and no such job's row offers "Dismiss"

#### Scenario: Dismissed twice
- **WHEN** an administrator dismisses a job that another administrator dismissed a moment before
- **THEN** the row is shown as it is, and the first dismissal is kept

#### Scenario: A dismissed job retried
- **WHEN** an administrator retries a dismissed failed job
- **THEN** it runs again as itself and is no longer dismissed

#### Scenario: Non-admin cannot dismiss
- **WHEN** a user who is not an administrator, or a request without the CSRF token, sends a dismissal
- **THEN** the response is 403 and nothing changes
