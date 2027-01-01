<!-- Written by `make api-docs` from src/api/axis-api-ops.c. Do not edit. -->

# The Axis API reference

Version 1.3 of the API. Every operation, its parameters, its answer and its errors. Read [the conventions](conventions.md) first, and [stability](stability.md) for what may change. The same description, as OpenAPI 3.1, is [openapi.json](openapi.json); Axis serves it at `GET /api/v1/openapi.json`.

How to make a token and drive Axis from an agent or a script is in the guide: [Let an agent or a script drive Axis](../drive-axis-from-an-agent-or-script.md).

## The API itself

| Operation | Method and path | Scope | What it does |
|---|---|---|---|
| [get_token](get_token.md) | `GET /api/v1/token` | `read` | Read the token this request presents. |
| [get_openapi](get_openapi.md) | `GET /api/v1/openapi.json` | `read` | Read the OpenAPI 3.1 description of this API. |

## Conversions

| Operation | Method and path | Scope | What it does |
|---|---|---|---|
| [list_profiles](list_profiles.md) | `GET /api/v1/profiles` | `read` | List the conversion profiles. |
| [get_profile](get_profile.md) | `GET /api/v1/profiles/{profile_id}` | `read` | Read a conversion profile and where proving it stands. |
| [copy_profile](copy_profile.md) | `POST /api/v1/profiles/{profile_id}/copy` | `act` | Copy a conversion profile. |
| [edit_profile](edit_profile.md) | `POST /api/v1/profiles/{profile_id}/edit` | `act` | Edit a conversion profile's definition. |
| [list_trials](list_trials.md) | `GET /api/v1/profiles/{profile_id}/trials` | `read` | List the trials of a profile's current version. |
| [prove_profile](prove_profile.md) | `POST /api/v1/profiles/{profile_id}/prove` | `replace` | Prove a profile's current version by its trials. |
| [list_library_folders](list_library_folders.md) | `GET /api/v1/library-folders` | `read` | List the library folders. |
| [accept_folder_verdict](accept_folder_verdict.md) | `POST /api/v1/library-folders/{root_id}/accept-verdict` | `replace` | Accept the unknown playback verdict of a folder no media server maps. |
| [withdraw_folder_verdict](withdraw_folder_verdict.md) | `POST /api/v1/library-folders/{root_id}/withdraw-verdict` | `act` | Withdraw a folder's acceptance of its unknown verdict. |
| [plan_conversion_run](plan_conversion_run.md) | `POST /api/v1/conversion-runs` | `act` | Plan a conversion run. |
| [get_conversion_run](get_conversion_run.md) | `GET /api/v1/conversion-runs/{run_id}` | `read` | Read a conversion run. |
| [start_conversion_run](start_conversion_run.md) | `POST /api/v1/conversion-runs/{run_id}/start` | `act` | Start or resume a conversion run. |
| [resume_conversion_work](resume_conversion_work.md) | `POST /api/v1/conversion-work/resume` | `act` | Resume conversion work. |
| [pause_conversion_run](pause_conversion_run.md) | `POST /api/v1/conversion-runs/{run_id}/pause` | `act` | Pause a running conversion run. |
| [cancel_conversion_run](cancel_conversion_run.md) | `POST /api/v1/conversion-runs/{run_id}/cancel` | `act` | Cancel a conversion run. |
| [list_conversion_run_units](list_conversion_run_units.md) | `GET /api/v1/conversion-runs/{run_id}/units` | `read` | List a conversion run's movies and series. |
| [list_conversion_run_files](list_conversion_run_files.md) | `GET /api/v1/conversion-runs/{run_id}/units/{position}/files` | `read` | List the files of a movie or series in a conversion run. |
| [take_out_of_conversion_run](take_out_of_conversion_run.md) | `POST /api/v1/conversion-runs/{run_id}/take-out` | `act` | Take movies, series or files out of a conversion run. |
| [list_conversion_settings](list_conversion_settings.md) | `GET /api/v1/conversion-settings` | `read` | List the conversion settings. |
| [set_conversion_setting](set_conversion_setting.md) | `POST /api/v1/conversion-settings` | `act` | Change a conversion setting. |

## Titles

| Operation | Method and path | Scope | What it does |
|---|---|---|---|
| [add_movie](add_movie.md) | `POST /api/v1/movies` | `add` | Add a movie by its TMDb number, and search for it. |
| [add_series](add_series.md) | `POST /api/v1/series` | `add` | Add a series, or seasons of one, by its TMDb number, and search for them. |
| [list_request_kinds](list_request_kinds.md) | `GET /api/v1/titles/kinds` | `read` | Say which kinds of title can be searched for and added now. |
| [search_titles](search_titles.md) | `GET /api/v1/titles` | `read` | Search for titles of one kind by name, with where each stands in the library. |
| [get_title](get_title.md) | `GET /api/v1/titles/{title_id}` | `read` | Read one stored title, with a series' seasons. |
| [add_book](add_book.md) | `POST /api/v1/books` | `add` | Add a book by its stored title, and search for it. |
| [add_album](add_album.md) | `POST /api/v1/albums` | `add` | Add an album by its stored title, and get it. |
