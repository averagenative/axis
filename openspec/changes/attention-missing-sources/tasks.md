# Tasks

## 1. Sources

- [x] 1.1 Indexers: `keys_source()` (`indexer.no_key`, `indexer.caps`) in `src/web/axis-web-indexers.c`; the failing source skips an indexer without the key its kind takes, and one refused by the outbound binding while its interface is not up.
- [x] 1.2 Details providers: `keys_source()` (`meta.no_key`) in `src/web/axis-web-meta.c`, one `EXISTS` over the referenced titles while a primary provider's key is missing; the secondary provider from `axis_meta_provider_followed()`.
- [x] 1.3 Grabs by hand that failed: `AXIS_ACQUIRE_HAND_FAILED_SQL`; `hand_source()` in `src/modules/movies/axis-movies-web.c` (`movies.hand_failed`) and `src/modules/tv/axis-tv-web.c` (`tv.hand_failed`, by episode); `data/migrations/0089_hand_grab_failures.sql` and `make schema-manifest`.
- [x] 1.4 YouTube: `axis_youtube_get_trouble()` (the switch, the binding, the last look at yt-dlp's program and folders), the look made whatever else holds the work back and once at the module's start; `blocked_source()` (`youtube.blocked`) in `src/web/axis-web-youtube.c`.
- [x] 1.5 Conversions: `axis_conversions_held_work()` and `held_source()` (`conversion.held`); `axis_conversions_versions_waiting()` and `versions_source()` (`conversion.provable`, `conversion.trial_rejected`) in `src/web/axis-web-conversions.c`.
- [x] 1.6 The outbound interface: since when it has not been up, and `axis_outbound_get_last()`, in `src/core/axis-outbound.c`; `attention_source()` (`outbound.down`) in `src/web/axis-web-outbound-page.c`, with `AXIS_ATTENTION_OUTBOUND_WAIT_S`.
- [x] 1.7 A reverse proxy that should be trusted: the forwarding hint's state under a lock (`axis_web_auth_forwarding_state()`); `attention_source()` (`web.proxy`) in `src/web/axis-web-auth-proxies.c`.
- [x] 1.8 A library scan that ended incomplete: `incomplete_source()` (`library.incomplete`) in `src/web/axis-web-browser-dashboard.c`.

## 2. Tests

- [x] 2.1 `/web-attention/n3/indexer-keys`: without a key, alone ("Not working") and beside a working indexer ("Worth a look"), refused without a key (no "refused its API key"), a keyless indexer that works (none), capabilities not read; the key added and the capabilities read end both.
- [x] 2.2 `/web-attention/n3/provider-key-missing`: no title (none), a movie (TMDb's stand-in, "Not working"), the movie removed (none), a series following TheTVDB ("Worth a look"), the keys set (none).
- [x] 2.3 `/web-attention/n3/hand-grabs-failed`: one movie, two, a grab by hand that worked and an ordinary grab that failed (none), a manual search (kept), a later grab and an automatic search (ended); a series, another episode grabbed (kept), its season searched (ended).
- [x] 2.4 `/web-attention/n3/outbound-interface`: missing for less than the wait (none), for 11 minutes ("Not working"), the refused indexer not counted meanwhile and counted once the binding is gone.
- [x] 2.5 `/web-attention/n3/proxy-to-trust`: nine forwarded requests (not known), ten ("Worth a look"), one from another address (ended).
- [x] 2.6 `/web-youtube/cannot-run`: switched off (none), bound ("Not working"), a proxy set (ended), yt-dlp not found (raised at the next look), paused (none), found again (ended).
- [x] 2.7 `/web/conversion-runs/attention/held-work`: held with nothing waiting (none), a job, a job and a run, resumed (ended).
- [x] 2.8 `/web/conversion-runs/attention/versions-waiting`: one passed trial (none), two (provable), a rejected one (rejected, not provable), set aside (provable again), proven (ended).
- [x] 2.9 `/web/browser/last-scan-incomplete`: complete (none), cut short by a stop (none), the folder empty (raised, with the reason and the folder's link), scanned again (kept), complete again (ended).

## 3. Records

- [x] 3.1 `docs/19-see-what-needs-your-attention.md`: the notices in the second table, what can go wrong, what the tests cover; `docs/03-connect-indexers-and-download-clients.md`: an indexer without its key.
- [x] 3.2 `openspec/project.md`: item 13 of the 1.0 table built, the attention row, the roadmap's "Needs attention", the known limits of "Needs attention" and of YouTube.
