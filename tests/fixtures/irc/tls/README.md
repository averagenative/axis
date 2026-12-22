# TLS certificate of a server that vouches for itself

`other.pem` and `other-key.pem` are a self-signed certificate for the made-up
name `irc.example.org` and its private key, made with `openssl req -x509` for
the tests of the connection helper (`/outbound/connect/...` in
`tests/test-outbound.c`). It is what a server presents that no authority
vouches for: it has no `subjectAltName`, and it ended on 2021-01-01, so that
it never verifies. The key protects nothing: it exists only in this repository
and is used only by a stand-in server on loopback.

## Certificates whose subject looks wrong

`subject-line-break.pem`, `subject-direction.pem`, `subject-long.pem` and
`subject-accents.pem`, each with its `-key.pem`, are self-signed certificates
for no host, valid for 100 years, made by
`tests/tools/make-irc-subject-certificates.py`. Their subjects are a line
break inside `CN`, a right-to-left override with an isolate and a zero-width
space, a subject of more than 200 characters, and letters with accents with a
pictograph. The tests of the connection helper take one at a time from a
stand-in server and check the one line that the helper keeps of it. The keys
protect nothing.
