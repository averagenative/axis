# Stability of the API

What a client of `/api/v1/` may rely on.

- **Changes within v1 only add.** A new operation, a new optional parameter,
  a new member of an answer, a new error word, or a new word of an open list.
- **What exists keeps its meaning.** An operation, a parameter, a member or
  an error word keeps its name, its type and its meaning for as long as v1 is
  served.
- **A removal or a change goes to v2.** `/api/v2/` is then served beside v1
  for at least one minor release of Axis, and what v1 will lose carries the
  `Deprecation` and `Sunset` headers until then.
- **The description says which.** `info.version` of the OpenAPI
  description, `GET /api/v1/openapi.json`, is `1.N` and grows with each
  addition. Axis's own version is not the API's.
- **The readers are strict.** An older Axis refuses a member it does not
  know (400 `unknown-member`), so a client that uses something added later
  checks `info.version` first.
- **Open lists grow.** A state or a reason may gain words: a client accepts
  a word it does not know. Closed lists, such as an outcome, do not grow in
  v1, with the one exception below.
- **The list of scopes grew once.** This page said that it would not. Version
  1.2 added the scope `add`, for `add_movie` and `add_series`, because a
  token made to act on conversions must not gain the right to add titles. No
  scope that existed changed its meaning. A client that reads `scope` in the
  answer of `get_token` can meet the new word only when a person gives it a
  token of that scope.
- **The scope `add` grew once.** Version 1.3 added `add_book` and
  `add_album` to it, and every token that has the scope may call them. They add
  nothing until an administrator sets where requested books, and albums added
  through the API, go.
