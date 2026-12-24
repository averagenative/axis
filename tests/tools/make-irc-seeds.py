#!/usr/bin/env python3
# make-irc-seeds.py - made-up seeds for the readers of the IRC source of books
# SPDX-License-Identifier: AGPL-3.0-or-later
#
#   python3 -I tests/tools/make-irc-seeds.py           writes them
#   python3 -I tests/tools/make-irc-seeds.py --check   checks that what is
#                                                      committed is what it writes
#
# Writes the seed corpora of fuzz-irc-line, fuzz-irc-dcc, fuzz-irc-list,
# fuzz-irc-visit and fuzz-irc-notice (add-books-module, design.md section 5b;
# tasks 11.4, 11.5, 11.7 and 11.8) from the made-up text below: the server's
# lines that the design names, every form of an offer, of a list's line, of a
# channel's names and of a bot's notice, and the hostile forms of each.
#
# Every title, author, nickname and host is made up; nothing was recorded
# from a channel.  The same run writes the same bytes: the ZIPs and their
# deflate streams are made by hand (make-raw-epub-seeds.py), so that no build
# of zlib changes a byte.

import importlib.util
import os
import sys

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.dirname(os.path.dirname(HERE))
CORPUS = "tests/fuzz/corpus"

sys.dont_write_bytecode = True
_spec = importlib.util.spec_from_file_location("raw_epub_seeds", os.path.join(HERE, "make-raw-epub-seeds.py"))
raw = importlib.util.module_from_spec(_spec)
_spec.loader.exec_module(raw)

SHELF = b":ShelfBot!shelf@bots.example.org"
SERVER = b":irc.example.org"


# ── Lines ──────────────────────────────────────────────────────────

def line_seeds():
    start = [
        SERVER + b" NOTICE * :*** Looking up your hostname",
        b"PING :1234567890",
        SERVER + b" 001 saltmere_reader :Welcome to the Example network saltmere_reader",
        SERVER + b" 005 saltmere_reader CHANTYPES=# NICKLEN=30 PREFIX=(ov)@+ :are supported by this server",
        SERVER + b" 372 saltmere_reader :- Be kind.",
        SERVER + b" 376 saltmere_reader :End of /MOTD command.",
        b":saltmere_reader!axis@home.example.net JOIN :#shelf",
        SERVER + b" 332 saltmere_reader #shelf :Search with @search, and be patient",
        SERVER + b" 353 saltmere_reader = #shelf :saltmere_reader +ShelfBot +LanternServ @Keeper",
        SERVER + b" 366 saltmere_reader #shelf :End of /NAMES list.",
        SHELF + b" PRIVMSG saltmere_reader :\x01VERSION\x01",
        b":SearchBot!search@bots.example.org NOTICE saltmere_reader :\x0304Your search for \"saltmere ledger example\""
        b" returned 12 matches",
        SHELF + b" PRIVMSG saltmere_reader :\x01DCC SEND \"Ledger.epub\" 16909060 5000 1300000\x01",
    ]
    refused = [
        SERVER + b" 433 * saltmere_reader :Nickname is already in use.",
        SERVER + b" 432 * saltmere_reader :Erroneous nickname",
        SERVER + b" 465 * :You are banned from this server",
        SERVER + b" 464 * :Password required",
        b"ERROR :Closing Link: too many connections from your address",
        SERVER + b" 474 saltmere_reader #shelf :Cannot join channel (+b)",
        SERVER + b" 471 saltmere_reader #shelf :Cannot join channel (+l)",
        SERVER + b" 404 saltmere_reader #shelf :Cannot send to channel",
        b":Keeper!keeper@staff.example.org KICK #shelf saltmere_reader :no scripts please",
        b":saltmere_reader!axis@home.example.net NICK :Guest12345",
        SHELF + b" INVITE saltmere_reader :#another",
    ]
    return {
        "session-start": b"\r\n".join(start) + b"\r\n",
        "refusals": b"\r\n".join(refused) + b"\r\n",
        "too-long-between": b"PING :one\r\nPING :" + b"x" * 600 + b"\r\nPING :two\r\n",
        "exactly-512": b"PING :" + b"x" * 504 + b"\r\nPING :" + b"y" * 505 + b"\r\n",
        "bare-line-feeds": b"\n\nPING :one\nPING :two\n\r\nPING :three",
        "sixteen-parameters": SERVER + b" X 1 2 3 4 5 6 7 8 9 10 11 12 13 14 15 16 :17\r\n",
        "no-lines": b":\r\n: \r\n:irc.example.org\r\n@tag=1 PING :x\r\n12 x\r\nP1NG\r\nPING :a\rb\r\nPING :a\x00b\r\n",
        "odd-nicknames": b":[a]\\`_^{|}-!u@h.example.org NOTICE a :b\r\n:Shelf.Bot!u@h.example.org NOTICE a :b\r\n"
                         b":ShelfBot NOTICE a :b\r\n:!@ NOTICE a :b\r\n",
        "not-utf-8": SHELF + b" NOTICE saltmere_reader :caf\xe9 \xff\xfe\r\n",
        "text-to-write": b"!ShelfBot Ann Example - The Saltmere Ledger.epub  ::INFO:: 1.3MB",
        "text-with-a-command": b"saltmere ledger\r\nQUIT :bye",
    }


# ── Offers ─────────────────────────────────────────────────────────

def dcc_seeds():
    name = b"Ann Example - The Saltmere Ledger.epub"
    under = name.replace(b" ", b"_")
    offers = {
        "quoted": b'"' + name + b'" 16909060 5000 1023990',
        "spaces": name + b" 16909060 5000 1023990",
        "underscores": under + b" 16909060 5000 1023990",
        "name-ends-in-numbers": b"Saltmere 1 2 3 16909060 5000 1023990",
        "quotes-inside": b'"The "Copper" Gate.epub" 16909060 5000 77',
        "path": b"../../etc/Ledger.epub 16909060 5000 77",
        "passive": name + b" 16909060 0 1023990",
        "passive-token": b'"' + name + b'" 16909060 0 1023990 42',
        "ipv6": name + b" 2001:db8::7 5000 1023990",
        "ipv6-quoted": b'"' + name + b'" 2001:db8::7 5000 1023990',
        "dotted": name + b" 192.0.2.7 5000 1023990",
        "address-loopback": name + b" 2130706433 5000 1023990",
        "address-32-bits": name + b" 4294967295 5000 1023990",
        "address-past-32-bits": name + b" 4294967296 5000 1023990",
        "address-negative": name + b" -1062731776 5000 1023990",
        "port-low": name + b" 16909060 80 1023990",
        "port-past": name + b" 16909060 65536 1023990",
        "size-zero": name + b" 16909060 5000 0",
        "size-missing": name + b" 16909060 5000",
        "size-past-63-bits": name + b" 16909060 5000 9223372036854775808",
        "size-half": name + b" 16909060 5000 512000",
        "size-past-twice": name + b" 16909060 5000 2048001",
        "only-a-name": name,
        "no-name": b'"" 16909060 5000 77',
        "list": b"SearchBot_results_for_saltmere_ledger_example.txt.zip 16909060 5000 9000",
        "list-too-large": b"SearchBot_results_for_saltmere_ledger_example.txt.zip 16909060 5000 4194305",
    }
    out = {key: b"\x01DCC SEND " + text + b"\x01" for key, text in offers.items()}
    out["cut-off"] = b"\x01DCC SEND " + name + b" 16909060 5000 10239"
    out["chat"] = b"\x01DCC CHAT chat 16909060 5000\x01"
    out["resume"] = b"\x01DCC RESUME " + under + b" 5000 77\x01"
    out["version"] = b"\x01VERSION\x01"
    out["version-without-end"] = b"\x01VERSION"
    out["control"] = b"\x01DCC SEND Led\x02ger.epub 16909060 5000 77\x01"
    return out


# ── Lists ──────────────────────────────────────────────────────────

NAME = b"Ann Example - The Saltmere Ledger"
LONG_ID = b"AbCdEfGhIjKlMnOpQrStUv"

FORMS = [
    b"!ShelfBot " + NAME + b".epub  ::INFO:: 1.3MB",
    b"!LanternServ " + NAME + b" (Retail).epub",
    b"!CopperBot 0123456789ab | " + NAME + b".epub ::INFO:: 1.32MB",
    b"!GateServ %0123456789AB% " + NAME + b".epub  ::INFO:: 302.09 KB",
    b"!HarbourBot " + LONG_ID + b" - " + NAME + b": A Novel [eng]  (EPUB) 5.1 MB",
    b"!MillBot " + NAME + b".epub  ::INFO:: 302KB ::HASH:: 0123456789abcdef",
]
OTHERS = [
    b"!ShelfBot " + NAME + b"- A Novel (2021).epub",
    b"!CopperBot " + NAME + b"_ A Novel (2021).epub  ::INFO:: 2 MB",
    b"!ShelfBot Ann Example - [Saltmere Cycle 03] - The Copperfen Gate.kepub.epub ::INFO:: 700B",
    b"!GateServ Example, Ann - Copper Lanterns.azw3 ::INFO:: 4M",
    b"!GateServ Ann_Example-Copper_Lanterns.mobi",
    b"!MillBot Caf\xc3\xa9 Saltmere.pdf ::INFO:: 0.5 G",
]
DROPPED = [
    b"!ShelfBot " + NAME + b".rar ::INFO:: 5MB",
    b"!ShelfBot " + NAME + b" (audiobook).zip ::INFO:: 512.5MB",
    b"!ShelfBot " + NAME + b".mp3",
    b"!ShelfBot " + NAME,
    b"!ShelfBot " + NAME + b".epub ::INFO:: more at shop.example.com",
    b"!ShelfBot " + NAME + b".epub ::INFO:: 5MB ::HASH:: more at shop.example.com",
    b"!ShelfBot " + NAME + b".epub ::HASH:: 0123456789abcdef",
    b"!HarbourBot " + LONG_ID + b" - " + NAME + b" [eng]  (EPUB) 5.1 MB - [Harbours, Ledgers]",
    b"!ShelfBot Caf\xe9 Saltmere.epub",
    b"!ShelfBot Salt\x01mere.epub",
    b"!ShelfBot Salt\x00mere.epub",
    b"!ShelfBot " + b"a" * 336 + b".epub",
    b"!Shelf.Bot " + NAME + b".epub",
    b"!ShelfBot It.epub",
]


def deflated(name, data, stated=None):
    """An entry whose deflate stream is one block of fixed codes."""
    return (name, data, 8, stated, raw.bomb_stream(data, 0))


def bomb(name, prefix, repeats, stated=None):
    return (name, raw.bomb_data(prefix, repeats), 8, stated, raw.bomb_stream(prefix, repeats))


def list_seeds():
    header = b"Search results from the made-up channel #shelf\r\n\r\n"
    text = header + b"\r\n".join(FORMS + OTHERS) + b"\r\n"
    name = "SearchBot_results_for_saltmere_ledger_example.txt"
    one = raw.zip_bytes([deflated(name, text)])
    return {
        "text-every-form": text,
        "text-dropped": b"\n".join(DROPPED) + b"\n",
        "text-350-bytes": b"!ShelfBot " + b"a" * 335 + b".epub  \r\n",
        "text-nine-bots": b"".join(b"!Bot%d " % n + NAME + b".epub ::INFO:: %dKB\n" % (n + 1) for n in range(9)),
        "text-2001-kept": b"".join(b"!a a%04d.pdf\n" % n for n in range(2001)),
        "text-no-end": FORMS[0],
        "zip-deflated": one,
        "zip-stored": raw.zip_bytes([raw.stored(name, text)]),
        "zip-second-is-text": raw.zip_bytes([raw.stored("read.nfo", b"hello"), deflated("LIST.TXT", text)]),
        "zip-16-entries": raw.zip_bytes([raw.stored("%d.nfo" % n, b"x") for n in range(15)] + [raw.stored("l.txt", text)]),
        "zip-17-entries": raw.zip_bytes([raw.stored("%d.nfo" % n, b"x") for n in range(16)] + [raw.stored("l.txt", text)]),
        "zip-no-text": raw.zip_bytes([raw.stored("list.nfo", text)]),
        "zip-dotdot": raw.zip_bytes([raw.stored("../list.txt", text)]),
        "zip-20001-lines": raw.zip_bytes([bomb("l.txt", b"\n", 78)]),
        "zip-past-16-mib": raw.zip_bytes([bomb("l.txt", b"x", 10, 16 * 1024 * 1024 + 1)]),
        "zip-lying": raw.zip_bytes([bomb("l.txt", b"x", 4000, 100)]),
        "zip-cut-short": one[:len(one) // 2],
        "zip-empty": b"PK\x05\x06" + bytes(18),
    }


# ── Messages and names ─────────────────────────────────────────────

def visit_seeds():
    return {
        "colours": b"\x0304Your search for \x02\"saltmere ledger example\"\x02\x03 returned \x0312,0112\x0f matches",
        "colour-before-digits": b"\x03" b"04" b"12 matches, \x034,12 and \x03,5 and \x03123",
        "hex-colour": b"\x04ff0000Sorry\x04, no match \x0400ff00,000000for it",
        "every-code": b"\x02b\x02 \x0fo\x0f \x11m\x11 \x16r\x16 \x1di\x1d \x1es\x1e \x1fu\x1f",
        "only-codes": b"\x02\x03\x0f\x1f\x0304\x0304,12",
        "white-space": b"  Search \t accepted \xc2\xa0 now \xe2\x80\xa8 ",
        "not-seen": b"so\xe2\x80\x8brry \xe2\x80\xaeyrros\xe2\x80\xac \xef\xbb\xbfx \xc2\xad",
        "not-utf-8": b"caf\xe9 \xff\xfe \x03" b"4\xe9",
        "topic": b"\x02#shelf\x02 | Search with @search | \x0304Be patient\x03 | Rules: www.example.org/rules",
        "names": b"saltmere_reader +ShelfBot +LanternServ @Keeper %Warden &Steward ~Founder !Owner",
        "names-many-marks": b"~&@%+Founder @+Keeper ++ShelfBot @ + ~&",
        "names-with-hosts": b"@Keeper!keeper@staff.example.org +ShelfBot!shelf@bots.example.org",
        "names-odd": b"+[a]\\`_^{|}- +Shelf.Bot +caf\xe9 " + b"+" + b"a" * 30 + b" +" + b"a" * 31 + b"  +Last ",
    }


# ── Notices ────────────────────────────────────────────────────────

def notice_seeds():
    line = b"!ShelfBot Ann Example - The Saltmere Ledger.epub  ::INFO:: 1.3MB"

    def one(notice, title=b"The Saltmere Ledger: A Novel", family=b"Example", file=line):
        return b"\n".join((title, family, file, notice))

    question = b"The Saltmere Ledger Example"
    return {
        "accepted": one(b"Your search for \"" + question + b"\" has been accepted. Searching..."),
        "found": one(b"\x0304Your search for \"@search " + question + b"\" returned \x0212\x02 matches"),
        "found-nothing": one(b"Sorry, your search for \"" + question + b"\" returned 0 matches"),
        "found-nothing-bare": one(b"No matches for " + question.lower() + b"."),
        "denied": one(b"Search denied. You have an earlier list to collect."),
        # What a server says as it closes the connection.
        "closed-killed": one(b"Closing Link: saltmere_reader[home.example.net] (Killed (Warden (no bots please)))"),
        "closed-glined": one(b"Closing Link: saltmere_reader[home.example.net] (G-lined: programs are not allowed)"),
        "closed-timeout": one(b"Closing Link: the_banned_reader[home.example.net] (Ping timeout: 240 seconds)"),
        # The usual words of a ban, with the nickname and the address in them
        # (task 12.2.2); the third part is taken as Axis's nickname too.
        "kept-ban-words": one(b"Closing Link: saltmere_reader[~axis@198.51.100.23] (G-lined: no bots from 198.51.100.23"
                              b" or 2001:db8::23)", file=b"saltmere_reader"),
        # The nickname and the address where they stand alone, with no bracket
        # and no "@": only the rules of the words kept blank them.
        "kept-nick-words": one(b"You were kicked from #shelf by Warden: no bots, SALTMERE_READER, not from 198.51.100.23 "
                               b"or 2001:db8::23", file=b"saltmere_reader"),
        "too-many": one(b"Sorry, too many searches are running. Try again later."),
        "earlier-question": one(b"Sorry, your search for \"copper lanterns sample\" returned 0 matches"),
        "earlier-question-alike": one(b"Sorry, your search for \"search for copper\" returned 0 matches", b"Search For", b""),
        "single-quotes": one(b"Sorry, no match for 'copper lanterns sample'"),
        "curly-quotes": one(b"Your search for \xe2\x80\x9c" + question + b"\xe2\x80\x9d has been accepted"),
        "title-sorry": one(b"Your search for \"Sorry We're Closed Sample\" has been accepted", b"Sorry, We're Closed",
                           b"Sample"),
        "title-denied": one(b"Your search for Access Denied Sample has been accepted", b"Access Denied", b"Sample"),
        "title-too-many": one(b"Your search for \"Too Many Lanterns Sa...\" has been accepted", b"Too Many Lanterns",
                              b"Sample"),
        "title-accents": one(b"Your search for \"Caf_ Saltmere Sample\" returned 3 matches", b"Caf\xc3\xa9 Saltmere",
                             b"Sample"),
        "title-long": one(b"accepted", b"A Very Long Ledger of Every Harbour " * 6, b"Example-Sample"),
        "title-apostrophes": one(b"accepted", b"'Tis the Keeper's 'Ledger'", b"O\xe2\x80\x99Example"),
        "title-one-word": one(b"accepted", b"Embers", b""),
        "title-short": one(b"accepted", b"It", b""),
        "file-queued": one(b"You are number 2 in the queue. Sending: Ann_Example_-_The_Saltmere_Ledger.epub"),
        "file-refused": one(b"Sorry, I do not have Ann Example - The Saltmere Ledger.epub"),
        "file-another": one(b"Access denied, please try another server"),
        "file-named-sorry": one(b"Sending you Ann Example - Sorry_ Denied.epub", file=b"!ShelfBot Ann Example - Sorry_ "
                                b"Denied.epub"),
    }


def files():
    out = {}
    for target, seeds in (("fuzz-irc-line", line_seeds()), ("fuzz-irc-dcc", dcc_seeds()),
                          ("fuzz-irc-list", list_seeds()), ("fuzz-irc-visit", visit_seeds()),
                          ("fuzz-irc-notice", notice_seeds())):
        for name, data in seeds.items():
            out[os.path.join(CORPUS, target, name)] = data
    return out


def check(contents):
    failures = []
    for path, data in sorted(contents.items()):
        try:
            with open(os.path.join(ROOT, path), "rb") as source:
                if source.read() == data:
                    continue
        except OSError:
            pass
        failures.append("%s is not what this script writes: run it" % path)
    for folder in sorted({os.path.dirname(path) for path in contents}):
        full = os.path.join(ROOT, folder)
        for name in sorted(os.listdir(full)) if os.path.isdir(full) else ():
            if os.path.join(folder, name) not in contents:
                failures.append("%s/%s is not one of its seeds" % (folder, name))
    for failure in failures:
        print("make-irc-seeds.py: " + failure)
    return 1 if failures else 0


def main(argv):
    if len(argv) == 2 and argv[1] == "--check":
        return check(files())
    if len(argv) != 1:
        sys.stderr.write("usage: make-irc-seeds.py [--check]\n")
        return 2
    raw.write(ROOT, files())
    return 0


if __name__ == "__main__":
    sys.exit(main(sys.argv))
