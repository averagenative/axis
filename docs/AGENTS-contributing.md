# Work in this repository: notes for agents

This page is for an AI agent that changes the code or the documents of Axis.
It collects what the project expects of a change and the mistakes that cost
the most time. It adds to two documents that you read first:

- The Contributing section of [the README](../README.md#contributing): how a
  change is proposed, checked and merged.
- [The project record](../openspec/project.md): what Axis is, its decisions,
  its conventions and its known limits.

If you install or look after Axis for a person, read
[Set up Axis for a person](AGENTS-setup.md) instead.

## What never goes into the repository

- **Nothing from a real installation.** Titles, host names, addresses, user
  names, paths, log lines and keys in code, tests, fixtures, documents,
  commit messages, pull requests and issues are made up. Use the reserved
  example names, such as `matrix.example.com`. `make check-made-up` refuses a
  host name in a fixture or a fuzz corpus that is not a reserved example.
- **No secret.** Not in a file, not in a commit message, not in a test.
- **No frontend build.** Pages are HTML rendered by the daemon through
  `htmx-glib`. Do not add Node, a JavaScript framework or hand-written
  frontend JavaScript.
- **No second database.** PostgreSQL only.

## The shape of a change

1. Make a branch from `main`. Nobody pushes to `main`.
2. Keep to one subject. A change built in slices is one pull request for each
   slice.
3. A change of behavior has an OpenSpec change under `openspec/changes/` with a
   proposal, tasks and a spec delta. Check it:

   ```sh
   openspec validate <change-name> --strict
   ```

4. A change has tests. A finding from a review is fixed with a test.
5. A change that the person reads has its page of the guide updated, with what
   can go wrong and the **Verified** note.
6. A change of the schema is a migration made with `make new-migration`, as
   [the README](../README.md#add-a-migration) describes. Say in the commit
   message whether there is a migration.
7. The commit names the agent as a co-author. The pull request says what ran
   and what did not.
8. A change that writes or deletes media, or that touches security, is
   reviewed by someone who did not write it before it is merged.

## Build and test

Clone with `--recurse-submodules`. A new git worktree has empty submodules:
run `git submodule update --init --recursive` in it before you build.

The four gates are in [the README](../README.md#build-from-source). They are
long, and they run on GitHub for every pull request. While you work, run the
test program you changed and nothing more:

```sh
sh tests/with-postgres.sh sh -c 'make -j12 DEBUG=1 ASAN=1 UBSAN=1 \
  build/gcc-debug-asan-ubsan/tests/test-import \
  && build/gcc-debug-asan-ubsan/tests/test-import'
```

`tests/with-postgres.sh` starts a throwaway PostgreSQL for the command it is
given. Without it, a test that needs the database is skipped, and a run that
skips everything looks like a run that passed: count the tests that ran.

Before you push, run the two checks that build nothing:

```sh
make check-documents
make check-made-up
```

Mistakes that have cost time:

- **A test that loads plugins needs the plugins built.** Run
  `make DEBUG=1 ASAN=1 UBSAN=1 all` first, or the test loads a stale plugin, or
  none.
- **A test that touches the database skips first.** The image build runs the
  tests with no database. Call `SKIP_WITHOUT_DB(fx)` before the test touches
  the session or anything else the fixture makes only with a database.
- **A fuzz target writes new inputs into the first corpus folder it is given.**
  When you run one by hand, give it a scratch folder first, then the seed
  corpus. Commit only a seed that you named and that still stops the old code.
- **Run a gate alone.** One at a time, with nothing else heavy on the
  machine, as the README says.
- **A check that fails on a test you did not touch** is said in the pull
  request, with the issue of the test if it has one, and run again. It is not
  passed over.

## The code

- C, `-std=gnu89`, with GLib, GObject and GIO. Follow the file you are in: its
  naming, its error handling with `GError`, its `g_autoptr` and `g_autofree`.
- The core of a pipeline knows nothing of a media type. What is specific to
  movies or TV is in its module under `src/modules/`.
- Text that arrives from outside (a site, a download client, a file name, a
  header) is untrusted. Check it, bound its length, and never follow a
  redirect or open a path because it says so.
- A parser of outside input gets a fuzz target and seeds.

## What a person reads

- **One plain sentence.** A message says what happened and what to do, in
  words a person who does not know the code understands. It names the thing:
  the folder, the file, the indexer.
- **A notice links to where it can be acted on.** Not to an overview that the
  person must search.
- **Axis says why.** When Axis chooses, refuses or waits, the page says the
  reason, and the title's history keeps it.
- **Axis does not act on a file by itself beyond what the person set.** By
  default it never replaces a file with a better release, and never deletes at
  once what it can put in the recycle folder.
  A change that moves these lines needs the owner's decision first.

## The documents

Write the guide and the deployment notes in the Google developer documentation
style: second person, present tense, active voice, and plain ASCII with no
typographic quotes, dashes or arrows. A page of the guide is a worked example
for one thing a person wants to do. Its **Verified** note says what ran on a
real server and what ran only in tests; keep it true.

## When you report back

Say, in this order: what you changed, what you ran and how many tests passed,
what you did not run, and anything you decided that the brief did not say. A
result that you did not see yourself is not reported as seen.
