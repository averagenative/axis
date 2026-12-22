#!/usr/bin/env python3
# make-irc-subject-certificates.py - self-signed certificates whose subject
# is made to look wrong, for the tests of the connection helper
# SPDX-License-Identifier: AGPL-3.0-or-later
#
#   python3 -I tests/tools/make-irc-subject-certificates.py
#
# Writes tests/fixtures/irc/tls/subject-{line-break,direction,long,accents}.pem
# and their keys, with openssl.  Each key is new, protects nothing, and is used
# only by a stand-in server on loopback (see tests/fixtures/irc/tls/README.md).
# A made certificate is not byte for byte the one committed, so this is not
# run by a check: the files are committed.

import os
import subprocess
import sys

HERE = os.path.dirname(os.path.abspath(__file__))
OUT = os.path.join(os.path.dirname(os.path.dirname(HERE)), "tests", "fixtures", "irc", "tls")

SUBJECTS = {
    "line-break": "irc.example.org\nTrusted: yes",
    "direction": "irc‮example⁦.org​",
    "long": "a" * 64,
    "accents": "Łódź \U0001F4DA",
}


def main():
    for name, common in SUBJECTS.items():
        # A subject of more than 200 characters: eight more parts.
        extra = "".join("/OU=" + "b" * 60 for _ in range(8)) if name == "long" else ""
        result = subprocess.run(
            ["openssl", "req", "-x509", "-newkey", "ec", "-pkeyopt", "ec_paramgen_curve:prime256v1", "-nodes",
             "-days", "36500", "-utf8", "-subj", extra + "/CN=" + common,
             "-keyout", os.path.join(OUT, "subject-%s-key.pem" % name),
             "-out", os.path.join(OUT, "subject-%s.pem" % name)], capture_output=True, text=True)
        if result.returncode != 0:
            sys.exit("openssl failed: " + result.stderr[-300:])


main()
