#!/usr/bin/env python3
# make-mobi-seeds.py - made-up Mobipocket and KF8 files for the MOBI converter
# SPDX-License-Identifier: AGPL-3.0-or-later
#
#   python3 -I tests/tools/make-mobi-seeds.py           writes them
#   python3 -I tests/tools/make-mobi-seeds.py --check   checks that what is
#                                                       committed is what it writes
#
# Writes, from nothing but the made-up text below (add-books-module,
# design.md section 6e; task 13.10):
#
#   tests/fuzz/corpus/fuzz-book-convert/   the seeds of the converter's fuzz
#       target, which test-book-convert and the sanitizer check also run:
#       a file of each header version (Mobipocket 6 in UTF-8 and in
#       windows-1252, KF8, a hybrid of both, PalmDOC-compressed text), the
#       forms the converter refuses (locked by each value of the encryption
#       field, a hybrid locked in its KF8 part only, a print replica, the
#       first bytes of a KFX container), the patch's seeds (an undefined byte
#       of windows-1252, a NUL inside the text, NULs at its end), and hostile
#       forms (records out of the file, a text length past its records, a
#       broken compression, a KF8 boundary that points nowhere); a font
#       kept without compression, whole and with less data than it declares
#       (patch 0002), and a PalmDOC pair of distance 0 (patch 0003); and two
#       inputs that fuzz-book-convert made of them, kept as they were found
#       (a KF8 record 0 too short to hold its own encryption field; a font
#       with less data than it declares and a pair of distance 0)
#   tests/fixtures/books/mobi/too-many-resources.mobi   10,001 resources
#       (the converter's bound of 10,000 entries: exit 13)
#   clients/book-convert/axis-book-convert-selftest.h   the two files the
#       converter's --self-test converts, as C arrays
#
# Every title, author and word is made up.  The same run writes the same
# bytes (fixed times and identifiers).

import base64
import os
import struct
import sys
import zlib

ROOT = os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__))))
CORPUS = "tests/fuzz/corpus/fuzz-book-convert"
FIXTURES = "tests/fixtures/books/mobi"
SELFTEST = "clients/book-convert/axis-book-convert-selftest.h"

NOTSET = 0xFFFFFFFF
TIME = 0x5F000000

GIF = bytes.fromhex("47494638396101000100800000000000ffffff21f90401000000002c00000000010001000002024401003b")


def png():
    def chunk(kind, body):
        return struct.pack(">I", len(body)) + kind + body + struct.pack(">I", zlib.crc32(kind + body) & 0xFFFFFFFF)
    raw = b"\x00\x00\x00\x00"	# one row: filter 0, one RGB pixel
    return (b"\x89PNG\r\n\x1a\n" + chunk(b"IHDR", struct.pack(">IIBBBBB", 1, 1, 8, 2, 0, 0, 0)) +
            chunk(b"IDAT", zlib.compress(raw, 9)) + chunk(b"IEND", b""))


JPEG = bytes.fromhex("ffd8ffe000104a46494600010100000100010000ffdb004300") + bytes(range(1, 65)) + \
    bytes.fromhex("ffc0000b080001000101011100ffc4001400010000000000000000000000000000000affc40014100100"
                  "000000000000000000000000000000ffda0008010100003f00d2cf20ffd9")


def palmdb(name, records, kind=b"BOOK", creator=b"MOBI"):
    n = len(records)
    head = name.encode("ascii")[:31].ljust(32, b"\0")
    head += struct.pack(">HHIIIIII4s4sIIH", 0, 0, TIME, TIME, 0, 0, 0, 0, kind, creator, 0x10, 0, n)
    offset = 78 + 8 * n + 2
    listing = b""
    for i, record in enumerate(records):
        listing += struct.pack(">II", offset, 2 * i)
        offset += len(record)
    return head + listing + b"\0\0" + b"".join(records)


def exth(records):
    body = b""
    for kind, value in records:
        if isinstance(value, int):
            value = struct.pack(">I", value)
        body += struct.pack(">II", kind, 8 + len(value)) + value
    data = b"EXTH" + struct.pack(">II", 12 + len(body), len(records)) + body
    return data + b"\0" * ((4 - len(data) % 4) % 4)


def record0(text, n_text, version, encoding, title, extra_exth=(), first_image=NOTSET, first_non_book=None,
            encryption=0, compression=1, author="Ann Example"):
    """Record 0: the PalmDOC header, the MOBI header (232 bytes for
    Mobipocket 6, 264 for KF8), EXTH and the full name."""
    kf8 = version == 8
    length = 264 if kf8 else 232
    h = bytearray(16 + length)
    struct.pack_into(">HHIHHHH", h, 0, compression, 0, len(text), n_text, 4096, encryption, 0)
    h[16:20] = b"MOBI"

    def put(offset, value, size=4):
        struct.pack_into(">I" if size == 4 else ">H", h, offset, value)

    put(20, length)
    put(24, 2)
    put(28, encoding)
    put(32, 0xC0FFEE)
    put(36, version)
    for offset in range(40, 80, 4):
        put(offset, NOTSET)
    put(80, first_non_book if first_non_book is not None else n_text + 1)
    put(92, 9)
    put(104, version)
    put(108, first_image)
    put(128, 0x50)
    put(164, NOTSET)
    put(168, NOTSET)
    if kf8:
        put(192, NOTSET)
    else:
        put(192, 1, 2)
        put(194, n_text, 2)
    put(196, 1)
    put(200, NOTSET)
    put(204, 1)
    put(208, NOTSET)
    put(212, 1)
    put(224, NOTSET)
    put(232, NOTSET)
    put(236, NOTSET)
    put(242, 0, 2)
    put(244, NOTSET)
    if kf8:
        for offset in range(248, 264, 4):
            put(offset, NOTSET)
        for offset in range(264, 280, 4):
            put(offset, NOTSET)
    records = [(100, author.encode()), (503, title.encode()), (524, b"en")] + list(extra_exth)
    ex = exth(records)
    name = title.encode() if encoding == 65001 else title.encode("cp1252")
    put(84, len(h) + len(ex))
    put(88, len(name))
    data = bytes(h) + ex + name
    return data + b"\0" * (2 + (4 - len(data) % 4) % 4)


def text_records(text, compression=1):
    out = []
    for i in range(0, len(text), 4096):
        piece = text[i:i + 4096]
        out.append(palmdoc_compress(piece) if compression == 2 else piece)
    return out or [b""]


def palmdoc_compress(data):
    """PalmDOC compression with literals only: each byte as itself when
    it reads as itself, else in a run of at most 8 escaped bytes."""
    out = bytearray()
    i = 0
    while i < len(data):
        b = data[i]
        if b == 0 or 0x09 <= b <= 0x7F:
            out.append(b)
            i += 1
        else:
            run = data[i:i + 8]
            out.append(len(run))
            out += run
            i += len(run)
    return bytes(out)


EOF_RECORD = b"\xe9\x8e\r\n"


def mobi6(title, body, encoding=65001, images=(), encryption=0, compression=1, extra_exth=(), version=6):
    text = body.encode("utf-8") if isinstance(body, str) and encoding == 65001 else (
        body.encode("cp1252") if isinstance(body, str) else body)
    texts = text_records(text, compression)
    first_image = 1 + len(texts) if images else NOTSET
    r0 = record0(text, len(texts), version, encoding, title, extra_exth, first_image, encryption=encryption,
                 compression=compression)
    return palmdb(title.replace(" ", "_"), [r0] + texts + list(images) + [EOF_RECORD])


def huffcdic_too_large():
    """A HUFF/CDIC book whose CDIC record claims 0xFFFFFFFF symbols with
    codes of 32 bits, past libmobi's bounds (16 bits, and 2^16 times its
    count of CDIC records)."""
    text = b"\x00" * 64
    r0 = bytearray(record0(text, 1, 6, 65001, "The Saltmere Ledger", compression=17480))
    struct.pack_into(">II", r0, 112, 2, 2)
    huff = b"HUFF" + struct.pack(">III", 24, 24, 24 + 1024) + b"\0" * 8 + b"\0" * 1024 + b"\xff" * 256
    cdic = b"CDIC" + struct.pack(">III", 16, 0xFFFFFFFF, 32) + b"\0" * 64
    return palmdb("The_Saltmere_Ledger", [bytes(r0), text, huff, cdic, EOF_RECORD])


def exth_record_too_long(data):
    """The first EXTH record (the author) says it is longer than the
    file."""
    at = data.index(b"EXTH") + 12
    return data[:at + 4] + struct.pack(">I", 0x7FFFFFF0) + data[at + 8:]


def kf8(title, body, images=(), encryption=0):
    text = body.encode("utf-8")
    texts = text_records(text)
    first_image = 1 + len(texts) if images else NOTSET
    r0 = record0(text, len(texts), 8, 65001, title, first_image=first_image, encryption=encryption)
    return palmdb(title.replace(" ", "_"), [r0] + texts + list(images) + [EOF_RECORD])


def hybrid(title, body6, body8, images=(), encryption6=0, encryption8=0, boundary_shift=0, form="four"):
    """A Mobipocket 6 part, its images, a BOUNDARY record, then the KF8
    part; EXTH 121 names the KF8 record 0.  FORM is how: "four" bytes (the
    usual form), "three" bytes (libmobi reads 1 to 4 bytes, big-endian), or
    "two" records, the first naming the KF8 record 0 and the second 0
    (libmobi takes the first)."""
    text6 = body6.encode("utf-8")
    text8 = body8.encode("utf-8")
    t6 = text_records(text6)
    t8 = text_records(text8)
    first_image = 1 + len(t6) if images else NOTSET
    kf8_record0 = 1 + len(t6) + len(images) + 1
    named = kf8_record0 + boundary_shift
    if form == "three":
        records121 = [(121, struct.pack(">I", named)[1:])]
    elif form == "two":
        records121 = [(121, named), (121, 0)]
    else:
        records121 = [(121, named)]
    r6 = record0(text6, len(t6), 6, 65001, title, records121, first_image,
                 first_non_book=1 + len(t6), encryption=encryption6)
    r8 = record0(text8, len(t8), 8, 65001, title, first_image=NOTSET, first_non_book=1 + len(t8),
                 encryption=encryption8)
    records = [r6] + t6 + list(images) + [b"BOUNDARY"] + [r8] + t8 + [EOF_RECORD]
    return palmdb(title.replace(" ", "_"), records)


def old_markup(marker, extra=""):
    """Old Mobipocket markup: no namespace, a guide, page breaks, recindex
    images and filepos links (the offset fixed to ten digits)."""
    head = "<html><head><guide><reference type=\"toc\" title=\"Contents\" filepos=%010d /></guide></head><body>"
    chapter_one = ("<h1>Chapter One</h1><p>The lamplighter of Saltmere counted %s lanterns along the quay, "
                   "and none of them was lit.</p>" % marker)
    rest = ("<mbp:pagebreak/><h1>Chapter Two</h1><p>Wren Example found the ledger under a loose board."
            "<br>It held three columns of numbers and a drawing:</p><p><img recindex=\"00001\" "
            "alt=\"A made-up drawing of a quay\"></p><P>Back to <a filepos=%010d>the first chapter</a>.</P>"
            + extra + "</body></html>")
    probe = head % 0
    at = len((probe).encode("utf-8"))
    return (head % at) + chapter_one + (rest % at)


def new_markup(marker, image=True):
    return ("<?xml version=\"1.0\" encoding=\"utf-8\"?><html xmlns=\"http://www.w3.org/1999/xhtml\">"
            "<head><title>The Saltmere Ledger</title></head><body><h1>One</h1><p>The tide came in twice "
            "that morning, said %s.</p>%s<h2>Two</h2><p>A second made-up part of the made-up book.</p>"
            "</body></html>" % (marker, "<p><img src=\"kindle:embed:0001?mime=image/gif\" alt=\"A gull\"/></p>"
                                 if image else ""))


# An input that fuzz-book-convert made of the seeds below, kept as it was
# found on 2026-12-25 (only their made-up words are in it).  Its EXTH 121
# names record 3, which the record list makes 8 bytes long, and no BOUNDARY
# record comes before it, so libmobi reads it as a Mobipocket file alone.
# The import reads the encryption field of that KF8 record 0 at its start
# + 12, which is in the record after it and not 0, and refuses the file as
# locked; the converter reads the field from the same place and exits 10.
FOUND_KF8_RECORD_TOO_SHORT = base64.b64decode(
    "VGhlX1NhbHRtZXJlX0xlZGdlcgAAAAAAAAAAAAAAAAAAAAAAXwAAAF8AAAAAAAAAAAAAAAAAAAAAAAAAQk9PS01PQkkAAAAQ"
    "AAAAAAAHAAAAiAAAAAAAAAHmAAAAAgAAA9wAAAAEAAAEBwAAAAYAAAQPAAAACAAABYEAAAAKAAAGmAAAAAwAAAABAAAAAAH2"
    "AAEQAAAAAABNT0JJAAAA6AAAAAIAAP3pAMD/7gAAAAb/////////////////////////////////////////////////////"
    "AAAAAgAAAUgAAAATAAAACQAAAAAAAAAAAAAABgAAAAIAAAAAAAAAAAAAAAAAAAAAAAAAUAAAAAAAAAAAAAAAAAAAAAAAAAAA"
    "AAAAAAAAAAAAAAAA//////////8AAAAAAAAAAAAAAAAAAAAAAAAAAAABAAEAAAAB/////wAAAAH/////AAAAAQAAAAAAAAAA"
    "/////wAAAAD//////////wAAAAD/////RVhUSAAAAFAAAAAEAAAAZAAAABNBbm4gRXhhbXBsZQAQAfcAAAAbVGhlIFNhbHRt"
    "ZXJlIExlZGdlcgAAAgwAAAAKZW4AAAB5AAAADAAAAAMAAABkAAAAE0FubiBFeGFtcGxlAAAB9wAAABtUaGUgU2FsdG1lcmUg"
    "TGVkZ2VyAAACDAAAAAplblRoZSBTYWx0bWVyZSBMZWRnZXIAAAA8aHRtbD48aGVhZD48Z3VpZGU+PHJlZmVyZW5jZSB0eXBl"
    "PSJ0b2MiIHRpdGxlPSJDb250ZW50cyIgZo+Tmo9vcz0wMDAwMDAwMTAwIC8+PC9ndWlkZT48L2hlYWQ+PGJvZHk+PGgxPkNo"
    "YXB0ZXIgT25lPC9oMT48cD5UaGUgbGFtcGxpZ2h0ZXIgb2YgU2FsdG1lcmUgY291bnRlZCBlbGV2ZW4gCMOpdMOpIGxhbnRl"
    "cm5zIGFsb25nIHRoZSBxdWF5LCBhbmQgbm9uZSBvZiB0aGVtIHdhcyBsaXQuPC9wPjxtYnA6cGFnZWJyZWFrLz48aDE+Q2hh"
    "cHRlciBUd288L2gxPjxwPldyZW4gRXhhbXBsZSBmb3VuZCB0aGUgbGVkZ2VyIHVuZGVyIGEgbG9vc2UgYm9hcmQuPGJyPmNp"
    "bmRleD0iMDAwMDEiIGFsdD0iQSBtYWRlLXVw////////////////////////////////////////////////////////////"
    "//////////8gZHJhd2luZyBvZiBhIHF1YXkiPjwvcD48UD5CYWNrIHRvIDxhIGZpbGVwb3M9MDAwMDAwMDEwMD50aGUgZmly"
    "c3QgY2hhcHRlcjwvYT4uPC9QPjwvYm9keT48L2h0bWw+R0lGODlhAQABAIAAAAAAAP///yH5BAEAAAAALAAAAAABAAEAAAIC"
    "RAEAO0JPVU5EQVJZAAEAAAAAARcAARAAAAIAAE1PQkkAAAEIAAAAAgAA/ekAwP/uAAAACP//////////////////////////"
    "//////////////////////////8AAAACAAABXAAAABMAAAAJAAAAAAAAAAAAAAAI/////wAAAAAAAAAAAAAAAAAAAAAAAABQ"
    "AAAAAAAAAAAAAAAAAAAAAP//AAAAAAAAAAAAAAAAAAD//////////wAAAAAAAAAAAAAAAAAAAAAAAAAA/////wAAAAH/////"
    "AAAAAf////8AAAABAAAAAAAAAAD/////AAAAAP//////////AAAAAP//////////////////////////////////////////"
    "/////0VYVEgAAABEAAAAAwAAAGQAAAATQW5uIEV4YW1wbGUAAAH3AABCTQAbVGhlIFNhbHRtZXJlIExlZGdlcgAAAgwAAAAK"
    "ZW5UaGUgU2FsdG1lAAAAAAAAAAAAXwAAAF8AAAAAAAAAAAAAAAAAAAAAAAAAQk9PS01PQkkAAAAQAAAAAAAEAAAAcAAAAAAA"
    "AAHCAAAAAgAAA70AAAAEAAAD6AAAAAYAAAACAAAAAAH6AAEQAAAAAABNT0JJAAAA6AAAAAIAAP3pAMD/7gAAAAb/////////"
    "////////////////////////////////////////////AAAAAgAAATwAAAATAAAACQAAAAAAAAAAAAAABgAAAAIAAAAAAAAA"
    "AAAAAAAAAAAAAAAAUAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAA//////////8AAAAAAAAAAAAAAAAAAAAAAAAA"
    "AAABAAEAAAAB/////wAAAAH/////AAAAAQAAAAAAAAAA/////wAAAAD//////////wAAAAD/////RVhUSAAAAEQAAAADAAAA"
    "ZAAAABNBbm4gRXhhbXBsZQAAAfcAAAAbVGhlIFNhbHRtZXJlIExlZGdlcgAAAgwAAAAKZW5UaGUgU2FsdG1lcmUgTGVkZ2Vy"
    "AAAAPGh0bWw+PGhlYWQ+PGd1aWRlPjxyZWZlcmVuY2UgdHlwZT0idG9jIiB0aXRsZT0iQ29udGVudHMiIGaPk5qPb3M9MDAw"
    "MDAwMDEwMCAvPjwvZ3VpZGU+PC9oZWFkPjxib2R5PjxoMT5DaGFwdGVyIE9uZTwvaDE+PHA+VGhlIGxhbXBsaWdodGVyIG9m"
    "IFNhbHRtZXJlIGNvdW50ZWQgZWxldmVuIAjDqXTDqSBsYW50ZXJucyBhbG9uZyB0aGUgcXVheSwgYW5kIG5vbmUgb2YgdGhl"
    "bSB3YXMgbGl0LjwvcD48bWJwOnBhZ2VicmVhay8+PGgxPkNoYXB0ZXIgVHdvPC9oMT48cD5XcmVuIEV4YW1wbGUgZm91bmQg"
    "dGhlIGxlZGdlciB1bmRlciBhIGxvb3NlIGJvYXJkLjxicj5JdCBoZWxkIHRocmVlIGNvbHVtbnMgb2YgbnVtYmVycyBhbmQg"
    "YSBkcmF3aW5nOjwvcD48cD48aW1nIHJlY2luZGV4PSIwMDAwMSIgYWx0PSJyZSBMZWRnZXIAAAA8P3htbCB2ZXJzaW9uPSIx"
    "LjAiIGVuY29kaW5nPSJ1dGYtOCI/PjxodG1sIHhtbG5zPSJodHRwOi8vd3d3LnczLm9yZy8xOTk5L3hodG1sIj48aGVhZD48"
    "dGl0bGU+VGhlIFNhbHRtZXJlIExlZGdlcjwvdGl0bGU+PC9oZWFkPjxib2R5PjxoMD5PbmU8L2gxPjxwPlRoZSB0aWRlIGNh"
    "bWUgaW4gdHdpY2UgdGhhdCBtb3JuaW5nLCBzYWlkIEtGOC1QQVJULjwvcD48aDI+VHdvPC9oMj48cD5BIHNlY29uZCBtYWRl"
    "LXVwIHBhcnQgb2YgdGhlIG1hZGUtdXAgYm9vay48L3A+PC9ib2R5PjwvaHRtbD7pjg0K")


# A second input that fuzz-book-convert made of the seeds below, kept as it
# was found on 2026-12-25 (only their made-up words are in it), on which two
# conversions of the same bytes gave two EPUBs.  Its record 3 is a FONT
# record that keeps its font without compression and declares 71,424 bytes
# of it, with 921 bytes of data in the record: libmobi made a font of the
# declared size from what the memory held after those 921 bytes (patch
# 0002).  Its text record ends in the first bytes of a GIF, which read as
# PalmDOC hold the pair 0x80 0x00, whose distance is 0: libmobi copied three
# bytes that it had not written into the text (patch 0003).  With the
# patches the converter refuses the text and exits 12.
FOUND_FONT_SHORT_DISTANCE_ZERO = base64.b64decode(
    "VGhlX1NhbHRtZXJlX0xlZGdlcgAAAAAAAAAAAAAAAAAAAAAAXwAAAF8AAAAAAAAAAAAAAAAAAAAAAAAAQk9PS01PQkkAAAAQ"
    "AAAAAAAEAAAAcAAAAAAAAAHCAAAAAgAAA70AAAAEAAAD6AAAAAYAAAACAAAAAAH6AAEQAAAAAABNT0JJAAAA6AAAAAIAAP3p"
    "AMD/7gAAAAb/////////////////////////////////////////////////////AAAAAgAAATwAAAATAAAACQAAAAAAAAAA"
    "AAAABgAAAAIAAAAAAAAAAAAAAAAAAAAAAAAAUAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAA//////////8AAAAA"
    "AAAAAAAAAAAAAAAAAAAAAAABAAEAAAAB/////wAAAAH/////AAAAAQAAAAAAAAAA/////wAAAAD//////////wAAAAD/////"
    "RVhUSAAAAEQAAAADAAAAZAAAABNBbm4gRXhhbXBsZQAAAfcAAAAbVGhlIFNhbHRtZXJlIExlZGdlcgAAAgwAAAAKZW5UaGUg"
    "U2FsdG1lcmUgTGVkZ2VyAAAAPGh0bWw+PGhlYWQ+PGd1aWRlPjxyZWZlcmVuY2UgdHlwZT0idG9jIiB0aXRsZT0iQ29udGVu"
    "dHMiIGZpbGVwb3M9MDAwMDAwMDEwMCAvPjwvZ3VpZGU+PC9oZWFkPjxib2R5PjxoMT5DaGFwdGVyIE9uZTwvaDE+PHA+VGhl"
    "IGxhbXBsaWdodGVyIG9mIFNhbHRtZXJlIGNvdW50ZWQgZWxldmVuIAjDqXTDqSBsYW50ZXJucyBhbG9uZyB0aGUgcXVheSwg"
    "YW5kIG5vbmUgb2YgdGhlbSB3YXMgbGl0LjwvcD48bWJwOnBhZ2VicmVhay8+PGgxPkNoYXB0ZXIgVHdvPC9oMXBsZSBmb3Vu"
    "ZCB0aGUgbGVkZ2VyIHVuZGVyIGEgbG9vc2UgYm9hcmQuPGJyPkl0IGhlbGQgdGhyZWUgY29sdW1ucyBvZiBudW1iZXJzIGFu"
    "ZCBhIGRyYXdpbmc6PC9wPjxwPjxpbWcgcmVjaW5kZXg9IjAwMDAxIiBhbHQ9IkEgbWFkZS11cCBkcmF3aW5nIG9mIGEgcXVh"
    "eSI+PC9wPjxQPkJhY2sgdG8gPGEgZmlsZXBvcz0wMDAwMDAwMTAwPnRoZSBmaXJzdCBjaGFwdGVyPC9hPi48L1A+PC9ib2R5"
    "PjwvaHRtbD5HSUY4OWEBAAEAgAAAAAAA////IfkEAQAAAAAsAAAAAAEAAQAAAgJEAQA7Qk9VTkRBUlkAAQAAAEZPTlQAARcA"
    "ARAAAAAAAE1PQkkAAAEIAAAA+v//AukAwP/uAAAACP////////////////////////////////////////////////////8A"
    "AAACAAABXAAAABMAAAAJAAAAAAAAAAAAAAAI/////wAAAAAAAAAAAAAAAAAAAAAAAABQAAAAAAAAAAAAAAAAAAAAAAAAAAAA"
    "AAAAAAAAAAAAAAD//////////wAAAAAAAAAAAAAAAAAAAAAAAAAA/////wAAAAH/////AAAAAf////8AAAABAAAAAAAAAAD/"
    "////AAAAAP//////////AAAAAP///////////////////////////////////wEAfF0pQ2yJ////////////RVhUSAAAAEQA"
    "AAADAAAAZAAAABNBbm4gRXhhbXBsZQAAAfcAAAAbVGhlIFNhbHRtZXJlIExlZGdlcgAAAgwAAAAKZW5UaGUgU2FsdG1lcmUg"
    "TGVkZ2VyAAAAPD94bWwgdmVyc2lvbj0iMS4wIiBlbmNvZGluZz0idXRmLTgiPz48aHRtbCB4bWtpbmRsZTplWVlZWVlZWVlZ"
    "WVlZWVlZWVlZWVlZWVlZWVlZWVlZWVlZWVlZWVlZWVlZWVlZWVlZWVlZWVlZWVlZbWJlZDpsbnM9Imh0dHA6Ly93d3cudzMu"
    "b3JnLzE5OTkveGh0bWwiPjxoZWFkPjx0aXRsZT5UaGUgU2FsdG1lcmUgTGVkZ2VyPC90aXRsZT48L2hlYWQ+PGJvZHk+PGgx"
    "Pk9uZTwvaDE+PHA+VGhlIHRpZGUgY2FtZSBpbiB0d2ljZSB0aGF0IG1vcm5pbmcsIHNhaWQgS0Y4LVBBUlQuPC9wPjxoMj5U"
    "d288L2gyPjxwPkEgc2Vjb25kIG1hZGUtdXAgcGFydCBvZiB0aGUgbWFkZS11cCBib28+PHA+V3JlbiBFeGFtcGxlIGZvdW5k"
    "IHRoZSBsZWRnZXIgdW5kZXIgYSBsb29zZSBib2FyZC48YnI+SXQgaGVsZCB0aHJlZSBjb2x1bW5zIG9mIG51bWJlcnMgYW5k"
    "IGEgZHJhd2luZzo8L3A+PHA+PGltZyByZWNpbmRleD0iMDAwMDEiIGFsdD0iQSBtYWRlLXVwIGRyYXdpbmcgb2YgYSBxdWF5"
    "Ij48L3A+PFA+QmFjayB0byA8YSBmaWxlcG9zPTAwMDAwMDAxMDA+dGhlIGZpcnN0IGNoYXB0ZXI8L2E+LjwvUD48L2JvZHk+"
    "PC9odG1sPkdJRjg5YQEAAQCAAAAAAAD///8h+QQBAAAAACwAAAAAAQABAAACAkQBADvpjg0K")


# A made-up font: a TrueType file's first four bytes, then made-up words.
FONT_DATA = b"\x00\x01\x00\x00" + b"Made-up glyphs of a made-up font for a made-up book. " * 4


def font_record(data, declared=None):
    """A FONT record that keeps DATA without compression or obfuscation
    (flags 0, the data after the 24 bytes of its header); its header
    declares DECLARED bytes, the length of DATA when None."""
    return b"FONT" + struct.pack(">IIIII", len(data) if declared is None else declared, 0, 24, 0, 0) + data


def lz77_distance_zero():
    """A Mobipocket 6 book whose PalmDOC text holds the pair 0x80 0x00 in
    place of the three letters QQQ: its distance is 0, which names the byte
    about to be written, not one written before it.  The text's length is
    the same either way."""
    text = old_markup("QQQ").encode("utf-8")
    packed = palmdoc_compress(text)
    assert len(text) <= 4096 and packed.count(b"QQQ") == 1
    r0 = record0(text, 1, 6, 65001, "The Saltmere Ledger", first_image=2, compression=2)
    return palmdb("The_Saltmere_Ledger", [r0, packed.replace(b"QQQ", b"\x80\x00"), GIF, EOF_RECORD])


def seeds():
    """name -> bytes of every seed."""
    s = {}
    s["ok-v6-utf8"] = mobi6("The Saltmere Ledger", old_markup("SELFTEST-SIX"), images=[GIF])
    s["ok-v6-images"] = mobi6("The Copper Lanterns", old_markup("forty", "<p><img recindex=\"00002\"/>"
                              "<img recindex=\"00003\" alt=\"Rope\"></p>"), images=[GIF, png(), JPEG])
    s["ok-v6-compressed"] = mobi6("The Saltmere Ledger", old_markup("eleven été"), images=[GIF],
                                  compression=2)
    s["ok-v6-cp1252"] = mobi6("The Saltmere Ledger",
                              old_markup("twelve").encode("cp1252").replace(b"quay,", b"quay\x92s \x93edge\x94,"),
                              encoding=1252, images=[GIF])
    s["ok-v6-long"] = mobi6("The Copper Lanterns", old_markup("many", "".join(
        "<mbp:pagebreak/><h2>Part %d</h2><p>%s</p>" % (i, "Made-up words of a made-up page. " * 40)
        for i in range(1, 30))), images=[GIF])
    # Header versions 4 and 7: the same made-up book, its MOBI header's
    # version fields 4 and 7.
    s["ok-v4"] = mobi6("The Saltmere Ledger", old_markup("version four"), images=[GIF], version=4)
    s["ok-v7"] = mobi6("The Saltmere Ledger", old_markup("version seven"), images=[GIF], version=7)
    s["ok-kf8"] = kf8("The Saltmere Ledger", new_markup("SELFTEST-EIGHT"), images=[GIF])
    s["ok-hybrid"] = hybrid("The Saltmere Ledger", old_markup("KF7-PART"), new_markup("KF8-PART", image=False),
                            images=[GIF])
    for value, name in ((1, "1"), (2, "2"), (3, "3"), (0xFFFF, "ffff")):
        s["locked-v6-encryption-" + name] = mobi6("The Saltmere Ledger", old_markup("locked"), images=[GIF],
                                                  encryption=value)
    s["locked-hybrid-kf8-part"] = hybrid("The Saltmere Ledger", old_markup("KF7-PART"),
                                         new_markup("KF8-PART", image=False), images=[GIF], encryption8=2)
    # EXTH 121 as libmobi reads it and the usual form does not: three bytes,
    # and two records (the first counts).  Each is locked in its KF8 part.
    s["locked-hybrid-exth-three-bytes"] = hybrid("The Saltmere Ledger", old_markup("KF7-PART"),
                                                 new_markup("KF8-PART", image=False), images=[GIF], encryption8=2,
                                                 form="three")
    s["locked-hybrid-exth-two-records"] = hybrid("The Saltmere Ledger", old_markup("KF7-PART"),
                                                 new_markup("KF8-PART", image=False), images=[GIF], encryption8=2,
                                                 form="two")
    s["notconvertible-kfx-locked"] = b"\xeaDRMION\xee" + bytes(range(64))
    s["notconvertible-kfx"] = b"CONT" + struct.pack(">HI", 2, 18) + bytes(range(64))
    s["notconvertible-replica"] = mobi6("The Saltmere Ledger", "%MOP" + "made-up page data " * 8)
    s["patch-cp1252-undefined-byte"] = mobi6("The Saltmere Ledger",
                                             old_markup("undefined").encode("cp1252").replace(b"quay,", b"quay\x81,"),
                                             encoding=1252)
    s["patch-cp1252-nul-inside"] = mobi6("The Saltmere Ledger",
                                         old_markup("nul").encode("cp1252").replace(b"quay,", b"quay\x00,"),
                                         encoding=1252)
    s["patch-cp1252-nul-at-end"] = mobi6("The Saltmere Ledger", old_markup("padded").encode("cp1252") + b"\x00" * 6,
                                         encoding=1252)
    ok = s["ok-v6-utf8"]
    # Hostile forms of the good file.
    s["hostile-record-outside"] = ok[:78] + struct.pack(">I", 0x7FFFFFF0) + ok[82:]
    # Record 2 begins before record 1: libmobi would take record 1's size
    # as a number near 4 GiB (found by fuzz-book-convert).
    s["hostile-record-before-previous"] = ok[:94] + struct.pack(">I", _record0_at(ok)) + ok[98:]
    s["hostile-text-past-records"] = _set_text_length(ok, 0x00FFFFFF)
    # The PalmDB says 65,535 records, far past the end of the file.
    s["hostile-record-count-past-bound"] = ok[:76] + struct.pack(">H", 0xFFFF) + ok[78:]
    # The NCX index names record 0 itself, which holds the header that
    # names it.
    s["hostile-index-self"] = ok[:_record0_at(ok) + 244] + struct.pack(">I", 0) + ok[_record0_at(ok) + 248:]
    s["hostile-huffcdic-too-large"] = huffcdic_too_large()
    s["hostile-exth-record-too-long"] = exth_record_too_long(ok)
    s["hostile-bad-compression"] = _set_compression(mobi6("The Saltmere Ledger", "\x05\x81\xff\xc0" * 50), 2)
    s["hostile-huffcdic-no-tables"] = _set_compression(ok, 17480)
    s["hostile-boundary-nowhere"] = hybrid("The Saltmere Ledger", old_markup("A"), new_markup("B", image=False),
                                           boundary_shift=40)
    s["hostile-cut-short"] = ok[:len(ok) // 2]
    s["locked-kf8-record-too-short"] = FOUND_KF8_RECORD_TOO_SHORT
    # A font kept without compression, whole (libmobi keeps it), and with
    # less data than its header declares (patch 0002: libmobi leaves it out).
    s["ok-v6-font"] = mobi6("The Saltmere Ledger", old_markup("font"), images=[GIF, font_record(FONT_DATA)])
    s["patch-font-data-short"] = mobi6("The Saltmere Ledger", old_markup("short font"),
                                       images=[GIF, font_record(FONT_DATA, declared=8192)])
    s["patch-lz77-distance-zero"] = lz77_distance_zero()
    s["patch-found-font-short-distance-zero"] = FOUND_FONT_SHORT_DISTANCE_ZERO
    return s


def _record0_at(data):
    return struct.unpack(">I", data[78:82])[0]


def _set_text_length(data, length):
    at = _record0_at(data) + 4
    return data[:at] + struct.pack(">I", length) + data[at + 4:]


def _set_compression(data, value):
    at = _record0_at(data)
    return data[:at] + struct.pack(">H", value) + data[at + 2:]


def too_many_resources():
    return mobi6("The Copper Lanterns", old_markup("resources"), images=[b"GIF89a\0\0"] * 10001)


def c_array(name, data):
    lines = ["static const guint8 %s[] = {" % name]
    for i in range(0, len(data), 16):
        lines.append("\t" + ", ".join("0x%02x" % b for b in data[i:i + 16]) + ",")
    lines.append("};")
    return "\n".join(lines)


def selftest_header(s):
    return """/*
 * axis-book-convert-selftest.h - the made-up files of the converter's
 * --self-test: written by tests/tools/make-mobi-seeds.py; do not edit
 * SPDX-License-Identifier: AGPL-3.0-or-later
 *
 * A Mobipocket 6 file and a KF8 file, made up, the same as the seeds
 * ok-v6-utf8 and ok-kf8 of tests/fuzz/corpus/fuzz-book-convert.  Each must
 * convert, and its first part must hold its marker.
 */

#ifndef AXIS_BOOK_CONVERT_SELFTEST_H
#define AXIS_BOOK_CONVERT_SELFTEST_H

#define AXIS_BOOK_CONVERT_SELFTEST_SIX_MARKER   "SELFTEST-SIX"
#define AXIS_BOOK_CONVERT_SELFTEST_EIGHT_MARKER "SELFTEST-EIGHT"

%s

%s

#endif /* AXIS_BOOK_CONVERT_SELFTEST_H */
""" % (c_array("axis_book_convert_selftest_six", s["ok-v6-utf8"]),
       c_array("axis_book_convert_selftest_eight", s["ok-kf8"]))


def files():
    s = seeds()
    out = {}
    for name, data in s.items():
        out[os.path.join(CORPUS, name)] = data
    out[os.path.join(FIXTURES, "too-many-resources.mobi")] = too_many_resources()
    out[SELFTEST] = selftest_header(s).encode("ascii")
    return out


def write(root, contents):
    for path, data in sorted(contents.items()):
        full = os.path.join(root, path)
        os.makedirs(os.path.dirname(full), exist_ok=True)
        with open(full, "wb") as out:
            out.write(data)


def main(argv):
    contents = files()
    if len(argv) == 2 and argv[1] == "--check":
        failures = 0
        for path, data in sorted(contents.items()):
            try:
                with open(os.path.join(ROOT, path), "rb") as source:
                    if source.read() == data:
                        continue
            except OSError:
                pass
            print("make-mobi-seeds.py: %s is not what this script writes: run it" % path)
            failures += 1
        corpus = os.path.join(ROOT, CORPUS)
        if os.path.isdir(corpus):
            for name in sorted(os.listdir(corpus)):
                if os.path.join(CORPUS, name) not in contents:
                    print("make-mobi-seeds.py: %s/%s is not one of its seeds" % (CORPUS, name))
                    failures += 1
        return 1 if failures else 0
    if len(argv) != 1:
        sys.stderr.write("usage: make-mobi-seeds.py [--check]\n")
        return 2
    write(ROOT, contents)
    return 0


if __name__ == "__main__":
    sys.exit(main(sys.argv))
