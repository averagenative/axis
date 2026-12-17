#!/usr/bin/env python3
# check-book-markup.py - no raw markup call in the reader's files
# SPDX-License-Identifier: AGPL-3.0-or-later
#
#   check-book-markup.py [--root DIR]     check the tree (default: this one)
#   check-book-markup.py --self-test      check the checker
#
# (add-books-module, stage 2b; design.md, section 6d, "From the EPUB to a
# chapter", step 7.)  A book is hostile input.  A chapter is rebuilt from
# Axis's table of elements, and the book's text reaches the page only as
# text: each run is an HtmxFragment whose text is set, which htmx-glib
# escapes.  htmx-glib also has calls that place a string as markup, and a
# template's {{{key}}} substitution does the same: none of them may appear in
# the files that build a book's pages, whatever the string, so that no
# string of a book's is ever placed as markup.  The files are the rebuild
# (src/import/axis-book-chapter.c and .h) and the reader's views
# (src/modules/books/axis-books-read.c and .h, and axis-books-read-page.c and
# .h, where the page's nodes are made).
#
# Three more ways in are refused (found in the review of the reader):
#
#  - htmx_response_set_content: it places a string as the body of a response,
#    and the string writer's output (axis_book_chapter_page_html, for tests
#    and the fuzz target, which the reader's files never call) is the string
#    most likely to be placed there;
#  - token pasting (##): a macro can build the name of a forbidden call that
#    no pattern above sees;
#  - htmx_element_set_attribute with a name that is not a string literal: a
#    name taken from a book would be an attribute of the book's choosing.
#    The one call whose name is a variable names Axis's own constant:
#    ATTRIBUTE_NAME_CALLS below.
#
# A comment or a string that names a call is no call: comments are taken
# out before the check, and so are string literals, so that a sentence such
# as this one does not fail it.

import argparse
import os
import re
import sys
import tempfile

FILES = (
    "src/import/axis-book-chapter.c",
    "src/import/axis-book-chapter.h",
    "src/modules/books/axis-books-read.c",
    "src/modules/books/axis-books-read.h",
    "src/modules/books/axis-books-read-page.c",
    "src/modules/books/axis-books-read-page.h",
)

# Every call that places a string as markup, and a template's raw
# substitution.
FORBIDDEN = (
    re.compile(r"\bhtmx_node_set_html_content\b"),
    re.compile(r"\bhtmx_node_append_html_content\b"),
    re.compile(r"\bhtmx_node_html\b"),
    re.compile(r"\bhtmx_builder_html\b"),
    re.compile(r"\bhtmx_builder_raw_html\b"),
    re.compile(r"\bhtmx_template\w*\b"),
    re.compile(r"\bhtmx_html_template\w*\b"),
    re.compile(r"\w*_html_content\b"),
    re.compile(r"\w*raw_html\w*\b"),
)


# The reader's files that may not call the string writer or place a response's
# content: all of them but the rebuild, which defines the writer.
STRING_WRITER = re.compile(r"\baxis_book_chapter_page_html\b")
RESPONSE_CONTENT = re.compile(r"\bhtmx_response_set_content\b")
READER_FILES = (
    "src/modules/books/axis-books-read.c",
    "src/modules/books/axis-books-read.h",
    "src/modules/books/axis-books-read-page.c",
    "src/modules/books/axis-books-read-page.h",
)

# The calls that set an attribute whose name is a variable, each one the
# name of an attribute that Axis wrote itself (AxisBookNode's
# attribute_names are constants of the rebuild, set by node_add_attribute
# with a literal name): the expression of the name, and the file.
ATTRIBUTE_CALLS = re.compile(r"\bhtmx_(?:element|node)_(?:set|add)_attribute\w*\s*\(")
ATTRIBUTE_NAME_CALLS = (
    ("src/modules/books/axis-books-read-page.c", "node->attribute_names[i]"),
)


def call_arguments(text, start):
    """The top-level arguments of the call whose '(' is just before @start in
    @text, as strings; stops at the matching ')'."""
    args = []
    depth = 0
    i = start
    cur = start
    while i < len(text):
        c = text[i]
        if c in "([{":
            depth += 1
        elif c in ")]}":
            if depth == 0:
                args.append(text[cur:i])
                return args
            depth -= 1
        elif c == "," and depth == 0:
            args.append(text[cur:i])
            cur = i + 1
        i += 1
    args.append(text[cur:])
    return args


def strip_c(text):
    """@text without its comments and string and character literals, each
    replaced by spaces (newlines kept, so that line numbers hold)."""
    out = []
    i = 0
    n = len(text)
    while i < n:
        c = text[i]
        if text.startswith("/*", i):
            end = text.find("*/", i + 2)
            end = n if end < 0 else end + 2
            out.append(re.sub(r"[^\n]", " ", text[i:end]))
            i = end
        elif text.startswith("//", i):
            end = text.find("\n", i)
            end = n if end < 0 else end
            out.append(" " * (end - i))
            i = end
        elif c == '"' or c == "'":
            j = i + 1
            while j < n and text[j] != c:
                if text[j] == "\\":
                    j += 1
                j += 1
            j = min(j + 1, n)
            out.append(c + re.sub(r"[^\n]", " ", text[i + 1:j - 1]) + c)
            i = j
        else:
            out.append(c)
            i += 1
    return "".join(out)


def check_file(path, shown):
    """The problems of @path, each "file:line: ..."."""
    problems = []
    try:
        with open(path, encoding="utf-8") as f:
            text = f.read()
    except OSError as e:
        return ["%s: cannot be read: %s" % (shown, e.strerror)]
    # A template's raw substitution, in a string or not.
    for number, line in enumerate(text.splitlines(), 1):
        if "{{{" in line:
            problems.append("%s:%d: a template's raw substitution ({{{...}}})" % (shown, number))
    code = strip_c(text)
    for number, line in enumerate(code.splitlines(), 1):
        for pattern in FORBIDDEN:
            m = pattern.search(line)
            if m:
                problems.append("%s:%d: %s places a string as markup" % (shown, number, m.group(0)))
        if "##" in line:
            problems.append("%s:%d: token pasting (##) can build a call that no pattern sees" % (shown, number))
        m = RESPONSE_CONTENT.search(line)
        if m:
            problems.append("%s:%d: %s places a string as a response's content" % (shown, number, m.group(0)))
        if shown in READER_FILES:
            m = STRING_WRITER.search(line)
            if m:
                problems.append("%s:%d: %s is for tests; a page is written as nodes" % (shown, number, m.group(0)))
    # An attribute's name is a literal, or one of Axis's own constants named
    # above.  The arguments are read from the text as written (its strings
    # are in it), at the offsets found in the text without them.
    for m in ATTRIBUTE_CALLS.finditer(code):
        args = call_arguments(text, m.end())
        number = code.count("\n", 0, m.start()) + 1
        name = args[1].strip() if len(args) > 1 else ""
        if re.fullmatch(r'"[A-Za-z][A-Za-z0-9-]*"', name):
            continue
        if (shown, name) in ATTRIBUTE_NAME_CALLS:
            continue
        problems.append("%s:%d: an attribute's name that is not a string literal (%s)" % (shown, number, name))
    return problems


def check(root):
    problems = []
    for name in FILES:
        problems += check_file(os.path.join(root, name), name)
    return problems


def self_test():
    good = (
        "/* htmx_node_set_html_content() is never called here */\n"
        "static void f(void) {\n"
        "\thtmx_node_set_text_content(n, \"htmx_node_html is only words\");\n"
        "}\n"
    )
    bad_calls = (
        "\thtmx_node_set_html_content(n, text);\n",
        "\thtmx_node_append_html_content(n, text);\n",
        "\tx = htmx_node_html(\"p\");\n",
        "\thtmx_builder_raw_html(b, text);\n",
        "\thtmx_builder_html(b);\n",
        "\tt = htmx_template_new(\"{{{body}}}\");\n",
        "\tmy_html_content(n, text);\n",
        # The three that the review of the reader found to pass.
        "\tg_autofree gchar *h = axis_book_chapter_page_html(c, x); htmx_response_set_content(r, h);\n",
        "\t#define PASTE(a) htmx_node_set_##a\n",
        "\thtmx_element_set_attribute(HTMX_ELEMENT(p), t, t);\n",
        "\thtmx_response_set_content(r, h);\n",
        # A variable name is allowed only where ATTRIBUTE_NAME_CALLS says.
        "\thtmx_element_set_attribute(HTMX_ELEMENT(e), node->attribute_names[i], v);\n",
    )
    with tempfile.TemporaryDirectory() as root:
        def write(text):
            for name in FILES:
                path = os.path.join(root, name)
                os.makedirs(os.path.dirname(path), exist_ok=True)
                with open(path, "w", encoding="utf-8") as f:
                    f.write(text)

        write(good)
        if check(root):
            print("check-book-markup: self-test: a clean file failed: %s" % check(root), file=sys.stderr)
            return 1
        for bad in bad_calls:
            write(good + "static void g(void) {\n" + bad + "}\n")
            if not check(root):
                print("check-book-markup: self-test: a raw markup call passed: %s" % bad.strip(), file=sys.stderr)
                return 1
    return 0


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("--root", default=os.path.join(os.path.dirname(os.path.abspath(__file__)), "..", ".."))
    parser.add_argument("--self-test", action="store_true")
    args = parser.parse_args()
    if args.self_test:
        return self_test()
    problems = check(args.root)
    for p in problems:
        print("check-book-markup: %s" % p, file=sys.stderr)
    if problems:
        print("check-book-markup: a book's pages place text only as text (design.md, section 6d, step 7)",
              file=sys.stderr)
        return 1
    return 0


if __name__ == "__main__":
    sys.exit(main())
