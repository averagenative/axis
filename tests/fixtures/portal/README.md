# What the portal API answered before it knew books

`before-books.txt` is a talk between a request portal and the daemon, one call
on two lines: `>` with the operation and its body, and `<` with the status and
the answer. The daemon of the code before the portal API learned books gave
these answers, with the Books module on, a made-up book in its store, and a
request for that book by the same person. Every title and name is made up. What
is random, or a number of the test's database, is written as a name in capital
letters.

`/portal/api/books/p2-portal-of-before` in `tests/test-portal-api.c` makes the
same calls and compares the answers to the byte: a portal that does not say
that it knows books is told what it was told before. Do not record the file
again to make that test pass. To see how it was made, run the test on commit
b2d98c3 with `AXIS_TEST_PORTAL_RECORD` set to the name of a new file.
