# TLS certificate of a server that vouches for itself

`other.pem` and `other-key.pem` are a self-signed certificate for the made-up
name `irc.example.org` and its private key, made with `openssl req -x509` for
the tests of the connection helper (`/outbound/connect/...` in
`tests/test-outbound.c`). It is what a server presents that no authority
vouches for: it has no `subjectAltName`, and it ended on 2021-01-01, so that
it never verifies. The key protects nothing: it exists only in this repository
and is used only by a stand-in server on loopback.
