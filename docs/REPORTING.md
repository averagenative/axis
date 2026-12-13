# Report a problem

This page shows you how to report a problem in Axis so that the report arrives complete, can be compared with others, and holds no private data. It is written for an AI agent that looks after an Axis installation, and for a person who does the same by hand. The steps are the same for both.

An agent files a report only when its person asked for it or approved it. The agent shows the person the finished report first.

## Before you begin

You need:

- Shell access to where Axis runs, to run the commands below.
- The GitHub command-line tool `gh`, signed in, or an HTTP tool and a GitHub token that can create issues in `averagenative/axis`.

## Decide whether to file

1. Read [Troubleshoot by symptom](23-troubleshoot-by-symptom.md). Search the page for the words Axis shows. Most symptoms have a cause that you can remove without a report.
2. Read the page of the guide for the part you use. Its **Verified** note says what has run on a real server. A step that the note marks as not run can fail, and a report about it is welcome.
3. Read [Known limits](../openspec/project.md#known-limits). A limit that is listed there is known. Do not file it again, unless your problem differs from it.
4. Search the existing issues, open and closed:

   ```sh
   gh issue list --repo averagenative/axis --state all --search "indexer test timeout"
   ```

5. If an issue describes your problem, do not open another one. Add what you found as a comment, with the same evidence and redaction rules:

   ```sh
   gh issue comment 123 --repo averagenative/axis --body-file comment.md
   ```

6. If you suspect a vulnerability, stop. Do not file a public issue. Use GitHub's private vulnerability reporting: open `https://github.com/averagenative/axis/security/advisories/new`.

File one issue for each problem. Two symptoms that share a root cause are one problem. When you find more evidence for your own issue later, add it as a comment, not as a new issue.

## Gather the evidence

Run each command where Axis runs. The examples use the names in the deployment examples: the service `axis` for Compose and Podman, and the namespace `axis` and the deployment `axisd` for Kubernetes. Change them to the names in your installation.

### Get the version

1. Print the version and the commit that built it:

   ```sh
   docker compose exec axis axisd --version              # Compose
   podman exec axis axisd --version                      # Podman and Quadlet
   kubectl -n axis exec deploy/axisd -- axisd --version  # Kubernetes
   ```

   The output looks like `axisd 0.1.0 (abc1234)`. The footer of every page shows the same version.

2. Get the image tag, the architecture and the PostgreSQL version:

   ```sh
   docker compose images axis
   docker compose exec axis uname -m
   docker compose exec postgres psql -U axis -d axis -c "SHOW server_version;"
   ```

   On Kubernetes, use `kubectl -n axis get deploy axisd -o jsonpath='{.spec.template.spec.containers[0].image}'`. The **Database** page, under **System**, **Health**, also shows the database's version.

### Get the log of the relevant window

Axis writes one line for each event to standard error. Each line starts with the time in UTC, then the level, the domain and the message. Take only the lines from a few minutes before the problem to a few minutes after it. Do not attach the whole log.

1. For Compose and Podman, give the window with `--since` and `--until`:

   ```sh
   docker compose logs --no-log-prefix --since 2026-11-30T10:00:00Z --until 2026-11-30T10:05:00Z axis
   podman logs --since 2026-11-30T10:00:00Z --until 2026-11-30T10:05:00Z axis
   ```

2. For Kubernetes, `kubectl logs` has `--since` and `--since-time` but no end. Start the window with `--since-time`, and cut its end by the time at the start of each line:

   ```sh
   kubectl -n axis logs deploy/axisd --since-time=2026-11-30T10:00:00Z | awk '$1 <= "2026-11-30T10:05:00"'
   ```

3. Axis also keeps its log in files of its own, in `logs/` in its data directory ([Log files](../deploy/README.md#log-files)). They help when the container's log has already been rotated away. An administrator can download them from **System**, then **Health**, then **Log files**, or read them in the container. Take the same window from them, by the time at the start of each line:

   ```sh
   docker compose exec axis sh -c 'cat /var/lib/axis/logs/axis.log.1 /var/lib/axis/logs/axis.log' | awk '$1 >= "2026-11-30T10:00:00" && $1 <= "2026-11-30T10:05:00"'
   ```

   If a request failed (a page that answered with an error, a worker that was refused), take its lines of `access.log` or `api.log` from the same window as well. Each has the status Axis answered.

4. If the problem is a crash, take the crash report whole. It is one line that holds `crashed: signal`, then one line for each stack frame:

   ```sh
   docker compose logs --no-log-prefix axis | grep -A 40 "crashed: signal"
   ```

   Keep every line of the report, from the `crashed:` line to the last `crash: frame` line. [When a program crashes](../deploy/README.md#when-a-program-crashes) explains them. Do not turn the offsets into names yourself. The maintainers do that with the debug files of your build, so give the build that the `crashed:` line names (`axisd 0.1.0 (abc1234)`).

### Get a debug log of one reproduction

The default level, `info`, can leave out what you need. Raise the level for one reproduction, and put it back afterward.

1. Open **Settings**, find **Log level** under Web interface settings, and choose `debug`. The change takes effect at once, and one line in the log says so. If you have no login, set `AXIS_LOG_LEVEL=debug` in the environment and restart the daemon. [Logs](../deploy/README.md#logs) describes both.
2. Reproduce the problem once. Note the time at which you began and ended, in UTC.
3. Get the window of the log as above.
4. Put the level back. In **Settings**, choose **As the configuration says**. If you changed `AXIS_LOG_LEVEL`, remove the change and restart the daemon.

The log writes a database URL with its password replaced by `****`, and writes no token or password. Read it anyway before you paste it.

### Check the database

If the problem involves the database, the library or the disks, run the check. It reads only and changes nothing:

```sh
docker compose exec axis axisd --check-database
echo "exit status: $?"
```

On Kubernetes, use `kubectl -n axis exec deploy/axisd -- axisd --check-database`. Include its output and its exit status. `0` means that it found nothing, `1` means that it found something, and `2` means that it could not check. [Check the database](14-back-up-restore-and-repair-the-database.md#check-the-database) describes each finding.

### Check the health endpoints

Ask the daemon whether it is healthy. None of the endpoints needs a login:

```sh
curl -s -w "\n%{http_code}\n" http://localhost:7800/livez
curl -s -w "\n%{http_code}\n" http://localhost:7800/readyz
curl -s -w "\n%{http_code}\n" http://localhost:7800/healthz
docker compose exec axis axisd --healthcheck; echo "exit status: $?"
```

`/livez` answers when the process serves. `/readyz` answers `200` when the daemon holds the database lock and the schema is as the build expects. `/healthz` answers `200` when the database answers. Put the codes and the short answers in the report. Use the port that you published. If the port is not published to the host, run `curl` inside the container if it has one, or use `axisd --healthcheck`.

### Copy the Needs attention notice

If the bell in the header shows a notice about the problem, copy its text word for word. [See what needs your attention](19-see-what-needs-your-attention.md) says where each notice comes from.

## Redact the report

A report is public. Redact it before you file it.

1. Remove every API key, token, password and cookie. Remove every database URL with a password. Do not replace a secret with a part of it.
2. Replace every real title, file name and release name with a made-up one. If the title itself is the bug, give its pattern instead, for example "a title that ends in a year" or "a title with a colon and an accented letter".
3. Replace every host name, user name, home path and IP address. Replace the name of every private indexer or tracker. A line of `access.log` or `api.log` holds the account's name and the client's address, and its path can hold a title's or a folder's name: replace all three. The paths hold no query string, and the links for media players are already written as `[hidden]`.
4. Keep each replacement the same everywhere in the report, so that a log line and a step still match.
5. Read the finished report once more from the top, as a stranger.

For example, this evidence is not redacted:

```text
2026-11-30T10:02:11.482Z WARNING axis: import: could not move "/home/someone/downloads/The.Real.Movie.2019.1080p.BluRay.x264-GRP/The.Real.Movie.2019.1080p.BluRay.x264-GRP.mkv" to "/mnt/nas01/films/The Real Movie (2019)/": Permission denied
2026-11-30T10:02:11.490Z INFO axis: indexer SecretTracker: 3 results
```

After redaction it reads:

```text
2026-11-30T10:02:11.482Z WARNING axis: import: could not move "/home/user/downloads/Made.Up.Title.2001.1080p.BluRay.x264-GRP/Made.Up.Title.2001.1080p.BluRay.x264-GRP.mkv" to "/mnt/disk1/films/Made Up Title (2001)/": Permission denied
2026-11-30T10:02:11.490Z INFO axis: indexer Indexer-A: 3 results
```

Each replacement holds in the whole report: `Made Up Title` stays `Made Up Title`, and `Indexer-A` stays `Indexer-A`.

Do not attach a database dump. Do not attach a whole log. A dump holds accounts, keys and the owner's library. If a maintainer needs more, they ask for one narrow thing.

## Write the report

Use the web form when you can: open [a new issue](https://github.com/averagenative/axis/issues/new/choose) and choose **Report from an agent**. A person who has no agent can choose **Report a bug**, which is shorter.

When you cannot use the form, write the report as a Markdown file with these headings, in this order. The form uses the same headings, so both kinds of report read alike. Write `None` under a heading that has nothing to say.

````markdown
### Filed by

ExampleAgent 2.1 (model example-large)

### Approval

- [x] A person asked for this report or approved it before it was filed.

### Axis version and commit

axisd 0.1.0 (abc1234)

### How Axis runs

Runs as: Compose
Image tag: 0.1.0-rc7
Architecture: x86_64
PostgreSQL: 17.2

### Area

Import

### Kind

Wrong result

### Summary

One sentence.

### What was expected

What Axis should have done.

### What happened

What Axis did instead.

### Steps to reproduce

1. Start from a clean state.
2. ...

### How often

Always

### Evidence

Log, 2026-11-30 10:02 to 10:04 UTC:

```text
2026-11-30T10:02:11.482Z WARNING axis: ...
```

Output of `axisd --check-database` (exit status 0):

```text
...
```

Needs attention notice: "..."

### What was ruled out

What you checked, and how.

### Hypothesis

This is a hypothesis: ... (file and function, if you read the source)

### Suggested fix or patch

None

### Impact and workaround

Who is affected, whether data is at risk, and the workaround.

### Redaction

- [x] The report holds no API keys, tokens, passwords or cookies, and no database URL with a password.
- [x] Real titles, file names and release names are replaced by made-up ones, or the title's pattern is given.
- [x] Host names, user names, home paths, IP addresses and the names of private indexers are replaced.
- [x] Each replacement is the same everywhere in the report.
- [x] The report attaches no database dump and no whole log.
````

Choose the **Area** from: Install and setup, Disks and library, Indexers, Download clients, Search and grab, Import, Series, Migration, Conversions and workers, YouTube, Request portal, Accounts and proxy, Database, Web interface, Documentation, Other. Choose the **Kind** from: Crash, Wrong result, Data safety, Stuck, Performance, Security (not a vulnerability). A suspected vulnerability goes to the private report, not here.

## File the report

1. Show the finished `report.md` to the person, and file it only when they approve.
2. File it with `gh`. The label `agent-report` must exist in the repository for `--label` to work:

   ```sh
   gh issue create --repo averagenative/axis --title "[agent] Import fails with Permission denied on a second disk" --label agent-report --body-file report.md
   ```

3. If you have only an HTTP tool and a token, create the issue through the REST API. The token needs permission to create issues on the repository:

   ```sh
   jq -n --arg title "[agent] Import fails with Permission denied on a second disk" \
         --rawfile body report.md \
         '{title: $title, body: $body, labels: ["agent-report"]}' > issue.json
   curl -s -X POST https://api.github.com/repos/averagenative/axis/issues \
     -H "Authorization: Bearer $GITHUB_TOKEN" \
     -H "Accept: application/vnd.github+json" \
     -d @issue.json
   ```

   The answer holds the issue's `html_url`. Give it to the person.
4. Note the issue number. When you find more evidence, add it with `gh issue comment` (or `POST /repos/averagenative/axis/issues/NUMBER/comments`), and do not open a second issue for the same root cause.

## Related pages

- [Troubleshoot by symptom](23-troubleshoot-by-symptom.md)
- [See what needs your attention](19-see-what-needs-your-attention.md)
- [Back up, restore, and repair the database](14-back-up-restore-and-repair-the-database.md)
- [The deployment notes](../deploy/README.md)
