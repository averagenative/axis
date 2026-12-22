# Tasks: the lists show the viewer's languages

One slice. Tests use the fake TMDb, the stand-in daemon of `tests/test-portal.c` and made-up titles only (The Brass Orchard, Paper Tide).

## 1. The header

- [x] 1.1 `src/core/axis-accept-language.c` and `.h`: the reader, shared by the daemon and the portal (`PORTAL_SHARED_SOURCES`), and the checks of a code and of a list of codes.
- [x] 1.2 `src/meta/axis-meta-model.c`: `axis_meta_language_name()`, the names of the language codes; the title page uses it.

## 2. Discover

- [x] 2.1 `src/discover/axis-discover-read.c`: `AxisDiscoverQuery.languages` in the statement that reads a page of a list of the provider, a list of codes checked again; `axis_discover_languages()` for the box.
- [x] 2.2 `src/web/axis-web-discover.c`: `language` as a query parameter, kept by the tabs, the paging and the way back; the box "Original language"; the empty page that offers every language.
- [x] 2.3 `discover.pages` defaults to 5; the setting's text says why.

## 3. The portal

- [x] 3.1 `src/api/axis-portal-proto.c`: the optional member `languages` of `browse`, checked as strictly as the header's reader gives it; `axis-portal-api.c` passes it on.
- [x] 3.2 `clients/portal/axis-portal-wire.c`: the body of `browse` carries it, and is not written for anything else.
- [x] 3.3 `clients/portal/axis-portal-app.c` and `axis-portal-view.c`: the header is read for the main page only; `language=all`; the links and the empty page.

## 5. Tests

- [x] 5.1 `tests/test-accept-language.c`: the reader with usual and hostile headers.
- [x] 5.2 `tests/test-discover.c`: the filter with paging and counts, a title with no language, the list of languages, the codes refused, the default of the pages.
- [x] 5.3 `tests/test-web-discover.c`: the default and the choice, paging, the way back, the empty list.
- [x] 5.4 `tests/test-portal.c`, `tests/test-portal-api.c`: the wire with good codes, bad codes and none; the portal's pages with the header, with hostile headers, with the choice, and the log.
- [x] 5.5 `tests/fuzz/fuzz-portal-form.c`: the header as input, and the body that the codes make.

## 6. Documentation

- [x] 6.1 The three pages of the guide, with their **Verified** notes.
