# Tasks

## 1. A series search box on TV, Wanted

- [x] 1.1 `?q=` read from the address (at most 100 characters), filtering from 2; one statement for the series whose name contains it (`strpos(lower(title), lower($1))`), given to `axis_tv_store_overview()`.
- [x] 1.2 The form under the tabs (**Series**, **Filter**, **Clear**), keeping the tab, the reason and the series; the tabs, the reasons, the pages and the stop form keep `q`; the redirect after a post keeps it.
- [x] 1.3 Tests: `/web-attention/person/wanted-series-search`; the page's cost with a search in `/web/tv-scale/pages`.
- [x] 1.4 Guide 07.
