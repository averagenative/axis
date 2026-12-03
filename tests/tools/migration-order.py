#!/usr/bin/env python3
# migration-order.py - the migrations reach main in the order of their names
# SPDX-License-Identifier: AGPL-3.0-or-later
#
#   migration-order.py check [--root DIR]      check the tree (default: this one)
#   migration-order.py new NAME [--root DIR]   write a new migration
#   migration-order.py --self-test             check the checker
#
# (migration-names-by-time; the `database` specification, "One order of
# migrations for every installation".)  A new installation applies the
# migrations of data/migrations in the order of their names.  An installation
# that follows main applies each one when the merge that brought it is
# deployed: in the order of the merges.  The two orders must be the same, or
# the migrator refuses the database of an installation that applied a later
# migration first (src/db/axis-db-migrate.c).
#
# data/migration-order.txt lists every migration in the order it reached
# main, and a change adds its migrations at the end.  Two pull requests that
# each add one so change the same place of the file, and git stops the second
# with a conflict.  `check` refuses:
#
#   1. a line that is not a migration file name, or a name or a version that
#      is there twice;
#   2. a file of data/migrations that the list leaves out, and a line that
#      names a file that is not there;
#   3. a list that is not in name order: the merge order must be the name
#      order;
#   4. where git can say what main holds: a migration on main that the tree
#      no longer has, and a migration of the tree that is not on main and does
#      not sort after every migration on main.  This catches a conflict in the
#      list resolved the wrong way (the pull request's line put before
#      main's), which 1 to 3 cannot see;
#   5. a migration that is not on main and is named more than a day after
#      the time now (UTC): every later migration would have to sort after it,
#      and an applied migration is never renamed.
#
# What main holds: the git revision in AXIS_MIGRATION_BASE, or, when it is
# not set, the merge base of HEAD and origin/main when git and that branch
# are there.  On GitHub it is HEAD^1: for a pull request, the first parent of
# its merge with main; for a push to main, main before the push.  A revision
# given there that git does not have, or that is HEAD itself (a comparison
# that cannot fail), is an error.  "none" makes no comparison.  Without a
# base (no git, no origin/main: a tarball), 4 is not made, and the check
# says so in one line.
#
# `new NAME` writes data/migrations/<the UTC time now>_NAME.sql with a header
# to fill in, and adds it to the end of the list.  It refuses a name that
# breaks the rule, a time that a file already has (run it again a second
# later), and a time that does not sort after the list's last line (a clock
# that is behind).
#
# The name rules are those of axis_db_migration_parse_filename(): NNNN_name.sql
# from 0001 to the last numbered migration (AXIS_DB_MIGRATION_MAX_NUMBERED in
# src/db/axis-db-migrate.h, read from there: 0103), or
# YYYYMMDDHHMMSS_name.sql, a UTC date and time from the year 2000 to 9999;
# name is 1 to 63 lower-case ASCII letters, digits or '_', starting with a
# letter.  A numbered name starts with '0' and a timed one with at least '2',
# so the names' order and the versions' order are the same.
#
# No network and no build.

import argparse
import datetime
import os
import re
import subprocess
import sys

DIRECTORY = "data/migrations"
LIST = "data/migration-order.txt"
CEILING_HEADER = "src/db/axis-db-migrate.h"
CEILING = re.compile(r"^#define AXIS_DB_MIGRATION_MAX_NUMBERED ([0-9]+)$", re.M)

# The last numbered migration (read_ceiling()).
max_numbered = None

# How far after the time now a new migration may be named (5).
FUTURE = datetime.timedelta(days=1)

NAME = re.compile(r"[a-z][a-z0-9_]{0,62}")
FILE = re.compile(r"([0-9]{4}|[0-9]{14})_([a-z][a-z0-9_]{0,62})\.sql")

HEADER = """\
# data/migration-order.txt - every migration of data/migrations, in the
# order it reached main (migration-names-by-time)
# SPDX-License-Identifier: AGPL-3.0-or-later
#
# A new installation applies the migrations in the order of their names, and
# one that is upgraded applies them in the order they reached main: the two
# must be the same.  `make new-migration NAME=...` writes a new migration and
# adds its name at the end of this list.  Add lines at the end only, and
# never change or move one.
#
# When git reports a conflict here, another migration reached main first.
# Keep main's lines as they are, put yours after them, and run
# `make check-migration-order`.  If yours no longer sorts after the line
# before it, give it a later time (see "Add a migration" in README.md).
#
# `make check` refuses a list that leaves out a migration or names one that is
# not there, that is not in name order, or that does not keep main's
# migrations first (tests/tools/migration-order.py).  Never give this file a
# merge=union attribute: the conflict is what makes two migrations meet.
"""

TEMPLATE = """\
-- {file} - what it changes, in a line
-- SPDX-License-Identifier: AGPL-3.0-or-later
--
-- Why, and what each new table, column or rule holds.  Say whether it is safe
-- on a live database of realistic size: which locks it takes, and for how
-- long.  It runs in one transaction with its record; a migration that cannot
-- (CREATE INDEX CONCURRENTLY) starts with the line "-- axis:no-transaction"
-- and is one statement (src/db/axis-db-migrate.h).

"""


def read_ceiling(root):
    """Reads the last numbered migration from the header; False when it
    cannot."""
    global max_numbered
    try:
        with open(os.path.join(root, CEILING_HEADER), encoding="utf-8") as handle:
            match = CEILING.search(handle.read())
    except OSError:
        return False
    if match is None:
        return False
    max_numbered = int(match.group(1))
    return True


def version_of(file):
    """The version a migration file name spells, or None when the name is not
    one: four digits from 1 to the last numbered migration, or fourteen that
    are a UTC date and time from the year 2000 to 9999."""
    match = FILE.fullmatch(file)
    if match is None:
        return None
    digits = match.group(1)
    if len(digits) == 4:
        value = int(digits)
        return value if 1 <= value <= max_numbered else None
    try:
        when = datetime.datetime.strptime(digits, "%Y%m%d%H%M%S")
    except ValueError:
        return None
    if when.year < 2000 or when.strftime("%Y%m%d%H%M%S") != digits:
        return None
    return int(digits)


def read_list(root):
    """The list's lines that are not comments or blank, as (line number,
    text), or None when the file is not there."""
    try:
        with open(os.path.join(root, LIST), encoding="utf-8", newline="") as handle:
            text = handle.read()
    except FileNotFoundError:
        return None
    lines = []
    for number, line in enumerate(text.split("\n"), 1):
        if line == "" or line.startswith("#"):
            continue
        lines.append((number, line))
    return lines


def tree_files(root):
    try:
        return sorted(os.listdir(os.path.join(root, DIRECTORY)))
    except FileNotFoundError:
        return []


def time_of(file):
    """The UTC time a timed migration's name spells, or None."""
    if version_of(file) is None or len(file.split("_", 1)[0]) != 14:
        return None
    return datetime.datetime.strptime(file[:14], "%Y%m%d%H%M%S").replace(tzinfo=datetime.timezone.utc)


def check(root, base, now=None):
    """What is wrong, one sentence each.  @base: the file names of
    data/migrations on main, or None for no comparison; @now: the time now
    (a datetime in UTC), by default the clock's."""
    if now is None:
        now = datetime.datetime.now(datetime.timezone.utc)
    complaints = []
    lines = read_list(root)
    files = tree_files(root)
    if lines is None:
        return ["%s is not there: it lists every migration of %s in the order it reached main" % (LIST, DIRECTORY)]

    # 1. Names, each once, each version once.
    seen = {}
    versions = {}
    valid = []
    for number, text in lines:
        where = "%s:%d" % (LIST, number)
        version = version_of(text)
        if version is None:
            complaints.append("%s: '%s' is not a migration file name (YYYYMMDDHHMMSS_name.sql, or NNNN_name.sql "
                              "from before timed names)" % (where, text))
            continue
        if text in seen:
            complaints.append("%s: %s is also on line %d: each migration is listed once" % (where, text, seen[text]))
            continue
        if version in versions:
            complaints.append("%s: %s has the version of %s on line %d: each version is used once"
                              % (where, text, versions[version][1], versions[version][0]))
        seen[text] = number
        versions[version] = (number, text)
        valid.append((number, text))

    # 2. The list is the directory.
    for file in files:
        if file not in seen:
            complaints.append("%s/%s is not in %s: add it at the end (make new-migration NAME=... does)"
                              % (DIRECTORY, file, LIST))
    present = set(files)
    for number, text in valid:
        if text not in present:
            complaints.append("%s:%d: %s is not in %s" % (LIST, number, text, DIRECTORY))

    # 3. The merge order is the name order.
    for (before_number, before), (number, text) in zip(valid, valid[1:]):
        if text <= before:
            complaints.append("%s:%d: %s does not sort after %s on line %d: a migration that reaches main must sort "
                              "after every migration already there; give it a later time (make new-migration "
                              "NAME=..., then move its SQL into the new file and delete the old one)"
                              % (LIST, number, text, before, before_number))

    # 4. Main's migrations first.
    if base is not None:
        on_main = sorted(name for name in base if version_of(name) is not None)
        for name in on_main:
            if name not in present:
                complaints.append("%s/%s is on main but not in this tree: a migration that reached main is never "
                                  "renamed or removed" % (DIRECTORY, name))
        if on_main:
            newest = on_main[-1]
            main_names = set(on_main)
            for file in files:
                if file not in main_names and version_of(file) is not None and file <= newest:
                    complaints.append("%s/%s is not on main and does not sort after %s, the newest migration on "
                                      "main: give it a later time (make new-migration NAME=...), and keep main's "
                                      "lines first in %s" % (DIRECTORY, file, newest, LIST))

    # 5. Not named in the future.
    main_names = set(base) if base is not None else set()
    for file in files:
        when = time_of(file)
        if file not in main_names and when is not None and when > now + FUTURE:
            complaints.append("%s/%s is named more than a day after the time now (%s UTC): every later migration "
                              "would have to sort after it; name it by the time it was made (make new-migration "
                              "NAME=...)" % (DIRECTORY, file, now.strftime("%Y-%m-%d %H:%M:%S")))
    return complaints


def git(root, *args):
    """git's output, or None when git is not there or fails."""
    try:
        done = subprocess.run(["git", "-C", root] + list(args), stdout=subprocess.PIPE, stderr=subprocess.DEVNULL,
                              universal_newlines=True, check=False)
    except OSError:
        return None
    return done.stdout if done.returncode == 0 else None


def base_files(root, revision):
    """The file names of data/migrations at @revision, or None."""
    listing = git(root, "ls-tree", "--name-only", "--full-tree", revision, DIRECTORY + "/")
    if listing is None:
        return None
    return [path.rsplit("/", 1)[-1] for path in listing.splitlines() if path]


def find_base(root, environ):
    """(file names on main or None, a sentence on what was compared, whether
    that is an error)."""
    given = environ.get("AXIS_MIGRATION_BASE", "")
    if given == "none":
        return None, "not compared with main: AXIS_MIGRATION_BASE=none", False
    if given:
        # A base that is HEAD makes a comparison that cannot fail: given by
        # mistake (a push compared with itself), it must not pass as one.
        commit = (git(root, "rev-parse", "--verify", "--quiet", given + "^{commit}") or "").strip()
        if not commit:
            return None, "AXIS_MIGRATION_BASE=%s: git has no such commit here (is the history fetched?)" % given, True
        if commit == (git(root, "rev-parse", "--verify", "--quiet", "HEAD^{commit}") or "").strip():
            return None, ("AXIS_MIGRATION_BASE=%s is HEAD itself, which cannot show a migration out of order: give "
                          "main before this change (HEAD^1 for a merge into main)" % given), True
        files = base_files(root, given)
        if files is None:
            return None, "AXIS_MIGRATION_BASE=%s: git cannot read %s there" % (given, DIRECTORY), True
        return files, "compared with %s (AXIS_MIGRATION_BASE, %s), which has %d" % (given, commit[:12], len(files)), \
            False
    if git(root, "rev-parse", "--is-inside-work-tree") is None:
        return None, "not compared with main: not a git work tree", False
    if git(root, "rev-parse", "--verify", "--quiet", "origin/main^{commit}") is None:
        return None, "not compared with main: there is no origin/main", False
    merge_base = git(root, "merge-base", "HEAD", "origin/main")
    if merge_base is None:
        return None, "not compared with main: HEAD and origin/main have no merge base", False
    merge_base = merge_base.strip()
    files = base_files(root, merge_base)
    if files is None:
        return None, "not compared with main: git cannot read %s at %s" % (DIRECTORY, merge_base[:12]), False
    if merge_base == (git(root, "rev-parse", "--verify", "--quiet", "HEAD^{commit}") or "").strip():
        # On main, or behind it: only what is not committed can differ.
        return files, "compared with HEAD, which is on origin/main, which has %d: only migrations not committed " \
            "can differ" % len(files), False
    return files, "compared with %s, the merge base with origin/main, which has %d" % (merge_base[:12], len(files)), False


def new_migration(root, name, now):
    """Writes the migration NAME at the time @now (a datetime in UTC);
    returns (its file name or None, a sentence)."""
    if NAME.fullmatch(name or "") is None:
        return None, ("NAME must be 1 to 63 lower-case letters, digits or '_', starting with a letter, such as "
                      "made_up_names: make new-migration NAME=made_up_names")
    stamp = now.strftime("%Y%m%d%H%M%S")
    file = "%s_%s.sql" % (stamp, name)
    if version_of(file) is None:
        return None, "%s is not a migration file name: is this machine's clock right?" % file
    for existing in tree_files(root):
        if existing.startswith(stamp + "_"):
            return None, "%s/%s already has the time %s: run it again a second later" % (DIRECTORY, existing, stamp)
    lines = read_list(root)
    if lines is None:
        return None, "%s is not there" % LIST
    if lines and file <= lines[-1][1]:
        return None, ("%s does not sort after %s, the last line of %s: is this machine's clock right?"
                      % (file, lines[-1][1], LIST))
    path = os.path.join(root, DIRECTORY, file)
    with open(path, "x", encoding="utf-8") as handle:
        handle.write(TEMPLATE.format(file=file))
    with open(os.path.join(root, LIST), "r+", encoding="utf-8", newline="") as handle:
        text = handle.read()
        if text and not text.endswith("\n"):
            handle.write("\n")
        handle.write(file + "\n")
    return file, ("wrote %s/%s and added it to the end of %s. Write its SQL, run make schema-manifest, and commit "
                  "the three files together." % (DIRECTORY, file, LIST))


def self_test():
    import shutil
    import tempfile

    failures = []
    numbered = ["0001_schema_baseline.sql", "0002_job_queue.sql", "0003_made_up.sql"]
    # The time now, for 5: a week after the times below.
    now = datetime.datetime(2026, 12, 10, 12, 0, 0, tzinfo=datetime.timezone.utc)

    def tree(files, listed=None, header=True):
        root = tempfile.mkdtemp(prefix="migration-order.")
        os.makedirs(os.path.join(root, DIRECTORY))
        for file in files:
            with open(os.path.join(root, DIRECTORY, file), "w", encoding="utf-8") as handle:
                handle.write("SELECT 1;\n")
        with open(os.path.join(root, LIST), "w", encoding="utf-8") as handle:
            handle.write((HEADER if header else "") + "".join(line + "\n" for line in (files if listed is None
                                                                                    else listed)))
        return root

    def expect(name, root, count, base=None, needle=None):
        got = check(root, base, now)
        if len(got) != count:
            failures.append("%s: expected %d complaints, got %d: %s" % (name, count, len(got), got))
        elif needle is not None and not any(needle in complaint for complaint in got):
            failures.append("%s: no complaint says '%s': %s" % (name, needle, got))
        shutil.rmtree(root)

    # The names.
    for good, version in [("0001_a.sql", 1), ("0103_z9_.sql", 103), ("20261203162159_made_up.sql", 20261203162159),
                          ("20000101000000_a.sql", 20000101000000), ("99991231235959_a.sql", 99991231235959),
                          ("20280229120000_leap.sql", 20280229120000)]:
        if version_of(good) != version:
            failures.append("version_of(%r) is %r, not %r" % (good, version_of(good), version))
    # 0104 and on: no new migration is numbered (the header's ceiling, 0103).
    for bad in ["0000_a.sql", "0104_a.sql", "0999_a.sql", "1000_a.sql", "001_a.sql", "00001_a.sql", "19991231235959_a.sql",
                "00261203162159_a.sql", "20261303162159_a.sql", "20261232162159_a.sql", "20270229120000_a.sql",
                "20261203242159_a.sql", "20261203166159_a.sql", "20261203162160_a.sql", "2026120316215_a.sql",
                "202612031621590_a.sql", "20261203162159-a.sql", "20261203162159_A.sql", "20261203162159_9a.sql",
                "20261203162159_a.sql\n", "20261203162159_a.sql ", "\u0661\u0662\u0663\u0664_a.sql",
                "20261203162159_a.SQL", "20261203162159_.sql"]:
        if version_of(bad) is not None:
            failures.append("version_of(%r) took it" % bad)
    if not all(a < b for a, b in zip(["0101_z.sql", "0999_z.sql", "20000101000000_a.sql"],
                                     ["0999_z.sql", "20000101000000_a.sql", "99991231235959_a.sql"])):
        failures.append("the names' order is not the versions' order")

    later = "20261203162159_migration_names_by_time.sql"
    after = "20261204090000_made_up_later.sql"
    early = "20261203120000_made_up_early.sql"

    # 1 to 3.
    expect("in order", tree(numbered + [later, after]), 0)
    expect("no header", tree(numbered + [later], header=False), 0)
    expect("left out", tree(numbered + [later, after], numbered + [later]), 1, needle=after + " is not in")
    expect("not there", tree(numbered + [later], numbered + [later, after]), 1, needle=after + " is not in " + DIRECTORY)
    expect("twice", tree(numbered + [later], numbered + [later, later]), 1, needle="is also on line")
    expect("same time", tree(numbered + [later, later.replace("migration_names", "other")]), 1,
           needle="each version is used once")
    expect("out of order", tree(numbered + [after, early]), 1, needle="does not sort after")
    expect("numbered after timed", tree(numbered + [later, "0004_made_up.sql"]), 1, needle="does not sort after")
    expect("a bad line", tree(numbered, numbered + ["0004-made-up.sql"]), 1, needle="is not a migration file name")
    root = tree(numbered)
    os.remove(os.path.join(root, LIST))
    expect("no list", root, 1, needle="is not there")

    # 4. A conflict resolved the wrong way: sorted and complete, and still
    # wrong, because main had `after` before this tree's `early`.
    expect("wrong resolution, no base", tree(numbered + [early, after]), 0)
    expect("wrong resolution", tree(numbered + [early, after]), 1, base=numbered + [after],
           needle=early + " is not on main and does not sort after " + after)
    expect("right resolution", tree(numbered + [after, later.replace("20261203162159", "20261205000000")]), 0,
           base=numbered + [after])
    expect("removed from main", tree(numbered + [later]), 1, base=numbered + [later, after],
           needle=after + " is on main but not in this tree")
    expect("renamed from main", tree(numbered + [after]), 1, base=numbered + [early],
           needle=early + " is on main but not in this tree")
    expect("a base before the list", tree(numbered + [later]), 0, base=numbered)
    expect("a base with nothing", tree(numbered + [later]), 0, base=[])

    # 5. A name in the future: more than a day after now, refused, with a
    # base or without; up to a day, taken; already on main, not judged.
    future = "20261211120001_made_up_future.sql"
    expect("future", tree(numbered + [later, future]), 1, needle=future + " is named more than a day after")
    expect("future, with a base", tree(numbered + [later, future]), 1, base=numbered + [later],
           needle=future + " is named more than a day after")
    expect("a day ahead", tree(numbered + [later, "20261211120000_made_up_soon.sql"]), 0)
    expect("future, on main", tree(numbered + [later, future]), 0, base=numbered + [later, future])

    # The base from git: an explicit revision, the merge base with
    # origin/main, none.
    if shutil.which("git") is not None:
        root = tree(numbered)
        quiet = {"stdout": subprocess.DEVNULL, "stderr": subprocess.DEVNULL, "check": True}
        environ = dict(os.environ, GIT_AUTHOR_NAME="t", GIT_AUTHOR_EMAIL="t@example.com", GIT_COMMITTER_NAME="t",
                       GIT_COMMITTER_EMAIL="t@example.com", GIT_CONFIG_NOSYSTEM="1", HOME=root,
                       XDG_CONFIG_HOME=root)
        subprocess.run(["git", "-C", root, "init", "-q", "-b", "main"], env=environ, **quiet)
        subprocess.run(["git", "-C", root, "add", "-A"], env=environ, **quiet)
        subprocess.run(["git", "-C", root, "commit", "-q", "-m", "main"], env=environ, **quiet)
        subprocess.run(["git", "-C", root, "update-ref", "refs/remotes/origin/main", "HEAD"], env=environ, **quiet)
        files, said, error = find_base(root, {})
        if error or files != numbered or "only migrations not committed" not in said:
            failures.append("merge base at HEAD: %r %r %r" % (files, said, error))
        # A base that is HEAD itself, by name or not, and one git does not
        # have: errors, not a comparison that passes.
        for given in ["HEAD", "main", "no-such-revision", "HEAD^1"]:
            files, said, error = find_base(root, {"AXIS_MIGRATION_BASE": given})
            if not error or files is not None:
                failures.append("AXIS_MIGRATION_BASE=%s was not an error: %r %r" % (given, files, said))
        # One commit more (a migration, as a push to main brings): HEAD^1 is
        # main before it, and the merge base is no longer HEAD.
        with open(os.path.join(root, DIRECTORY, later), "w", encoding="utf-8") as handle:
            handle.write("SELECT 1;\n")
        subprocess.run(["git", "-C", root, "add", "-A"], env=environ, **quiet)
        subprocess.run(["git", "-C", root, "commit", "-q", "-m", "later"], env=environ, **quiet)
        files, said, error = find_base(root, {"AXIS_MIGRATION_BASE": "HEAD^1"})
        if error or files != numbered:
            failures.append("AXIS_MIGRATION_BASE=HEAD^1: %r %r %r" % (files, said, error))
        files, said, error = find_base(root, {})
        if error or files != numbered or "the merge base with origin/main" not in said:
            failures.append("merge base: %r %r %r" % (files, said, error))
        files, said, error = find_base(root, {"AXIS_MIGRATION_BASE": "none"})
        if error or files is not None:
            failures.append("AXIS_MIGRATION_BASE=none: %r %r" % (files, said))
        subprocess.run(["git", "-C", root, "update-ref", "-d", "refs/remotes/origin/main"], env=environ, **quiet)
        files, said, error = find_base(root, {})
        if error or files is not None or "origin/main" not in said:
            failures.append("no origin/main: %r %r %r" % (files, said, error))
        shutil.rmtree(root)
    root = tempfile.mkdtemp(prefix="migration-order.")
    files, said, error = find_base(root, {})
    if error or files is not None:
        failures.append("not a work tree: %r %r %r" % (files, said, error))
    shutil.rmtree(root)

    # new.
    at = datetime.datetime(2026, 12, 4, 9, 0, 0, tzinfo=datetime.timezone.utc)
    root = tree(numbered + [later])
    file, said = new_migration(root, "made_up_later", at)
    if file != after or check(root, None, at) != [] or read_list(root)[-1][1] != after:
        failures.append("new: %r %r %r" % (file, said, check(root, None, at)))
    else:
        with open(os.path.join(root, DIRECTORY, after), encoding="utf-8") as handle:
            if not handle.read().startswith("-- " + after + " - "):
                failures.append("new: the header does not name the file")
    for name, when, needle in [("Made_Up", at, "NAME must be"), ("", at, "NAME must be"),
                               ("9lives", at, "NAME must be"), ("made-up", at, "NAME must be"),
                               ("a" * 64, at, "NAME must be"),
                               ("another", at, "already has the time"),
                               ("behind", datetime.datetime(2026, 12, 3, 0, 0, 0), "clock")]:
        before = sorted(os.listdir(os.path.join(root, DIRECTORY)))
        file, said = new_migration(root, name, when)
        if file is not None or needle not in said or sorted(os.listdir(os.path.join(root, DIRECTORY))) != before \
                or read_list(root)[-1][1] != after:
            failures.append("new %r at %s: %r %r" % (name, when, file, said))
    shutil.rmtree(root)
    # A list whose last line has no line feed.
    root = tree(numbered)
    with open(os.path.join(root, LIST), "a", encoding="utf-8") as handle:
        handle.write(later)
    with open(os.path.join(root, DIRECTORY, later), "w", encoding="utf-8") as handle:
        handle.write("SELECT 1;\n")
    file, said = new_migration(root, "made_up_later", at)
    if file != after or check(root, None, at) != []:
        failures.append("new after a line without a line feed: %r %r %r" % (file, said, check(root, None, at)))
    shutil.rmtree(root)

    for failure in failures:
        print("migration-order self-test: " + failure, file=sys.stderr)
    return 1 if failures else 0


def main(argv):
    parser = argparse.ArgumentParser(description="The migrations reach main in the order of their names.")
    parser.add_argument("--self-test", action="store_true", help="check the checker")
    parser.add_argument("--root", default=".", help="the tree (default: this one)")
    parser.add_argument("command", nargs="?", choices=["check", "new"])
    parser.add_argument("name", nargs="?")
    args = parser.parse_args(argv[1:])
    if not read_ceiling(args.root):
        print("migration order: cannot read the last numbered migration (AXIS_DB_MIGRATION_MAX_NUMBERED) from %s"
              % os.path.join(args.root, CEILING_HEADER), file=sys.stderr)
        return 1
    if args.self_test:
        return self_test()
    if args.command == "new":
        file, said = new_migration(args.root, args.name, datetime.datetime.now(datetime.timezone.utc))
        print(said, file=sys.stdout if file else sys.stderr)
        return 0 if file else 1
    if args.command != "check":
        parser.print_usage(sys.stderr)
        return 2

    base, said, error = find_base(args.root, os.environ)
    if error:
        print("migration order: " + said, file=sys.stderr)
        return 1
    complaints = check(args.root, base)
    for complaint in complaints:
        print("migration order: " + complaint, file=sys.stderr)
    if complaints:
        print("migration order: %d problem%s (%s)" % (len(complaints), "" if len(complaints) == 1 else "s", said),
              file=sys.stderr)
        return 1
    print("  migration order: %d migrations in name order; %s" % (len(tree_files(args.root)), said))
    return 0


if __name__ == "__main__":
    sys.exit(main(sys.argv))
