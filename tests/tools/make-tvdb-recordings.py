#!/usr/bin/env python3
# make-tvdb-recordings.py - writes the TheTVDB recordings of
# tests/fixtures/tvdb/recorded/ from made-up series
# SPDX-License-Identifier: AGPL-3.0-or-later
#
#   python3 -I tests/tools/make-tvdb-recordings.py [DIR]   write the files
#   python3 -I tests/tools/make-tvdb-recordings.py --check [DIR]
#                                   exit 1, naming each file, when a file is
#                                   not exactly what this writes
#
# A recording keeps the shape of TheTVDB's answers only: the member names
# and their order, the nesting, the types, which members are null, empty or
# absent, the envelope ("status", "data", "links") and the paging members.
# That shape is what the live session of 2026-11-30
# (openspec/changes/tvdb-keys-and-default-source/design.md) found, and it is
# written out below, one builder for each kind of record.  Every value is
# made up here: no title, date, count, number, genre, network, air day or
# identifier of a real series is in this file or in what it writes.
#
#  - The series are four made-up ones (TheTVDB 81011 to 81014, TMDb 7061 and
#    7062, IMDb tt0000001 to tt0000004) and a made-up film (6061), the
#    numbers tests/tools/made_up.py accepts.
#  - Dates are generated: each series starts on a date chosen here and runs
#    week by week, with breaks of invented lengths between seasons; nothing
#    is moved from a real date.  A date that is empty is kept empty.
#  - The long series that is paged has an invented season layout, long
#    enough for three pages of 500 (total_items below), with one special
#    that takes a number of the absolute sequence, which the regular
#    episodes skip, and one special that is a film.  Its pages are cut to
#    the episodes the tests read.
#  - Genres, networks, statuses, air days and times, content ratings and
#    tags are generic words or made-up names.
#
# The files are written in a fixed order with fixed indentation, so running
# this again writes the same bytes; `make check-made-up` runs --check.
#
# It writes files only, runs nothing it reads, and fetches nothing.

import datetime
import json
import os
import sys

sys.dont_write_bytecode = True

ROOT = os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__))))
DEFAULT_DIR = os.path.join(ROOT, "tests", "fixtures", "tvdb", "recorded")
ARTWORK = "https://artworks.thetvdb.com"
API = "https://api4.thetvdb.com/v4"
PAGE_SIZE = 500

ORDERS = {
    "official": (1, "Aired Order", None),
    "dvd": (2, "DVD Order", None),
    "absolute": (3, "Absolute Order", None),
    "alternate": (4, "Alternate Order", "Made-up Arc Order"),
    "regional": (5, "Regional Order", None),
    "altdvd": (6, "Alternate DVD Order", None),
    "alttwo": (7, "Alternate Order 2", "Made-up Web Order"),
}


class Clock:
    """The made-up "lastUpdated" times, each a little after the one
    before."""

    def __init__(self):
        self.at = datetime.datetime(2026, 3, 2, 9, 15, 0)

    def next(self):
        self.at += datetime.timedelta(days=3, hours=5, minutes=17, seconds=11)
        return self.at.strftime("%Y-%m-%d %H:%M:%S")


CLOCK = Clock()


def day(value):
    return value.strftime("%Y-%m-%d")


# ── The made-up series ─────────────────────────────────────────────────

class Episode:
    def __init__(self, season, number, aired, runtime, absolute):
        self.season = season
        self.number = number
        self.aired = aired
        self.runtime = runtime
        self.absolute = absolute
        self.id = None
        self.film = False
        self.before = None	# (season, number) of the regular one it airs before
        self.season_name = None


def weekly(start, season_lengths, breaks, runtimes):
    """Regular episodes, a week apart, @breaks weeks between seasons."""
    episodes = []
    aired = start
    for s, length in enumerate(season_lengths, 1):
        for n in range(1, length + 1):
            episodes.append(Episode(s, n, aired, runtimes(s, n), 0))
            aired += datetime.timedelta(weeks=1)
        if s <= len(breaks):
            aired += datetime.timedelta(weeks=breaks[s - 1])
    return episodes


def specials(regulars, after, runtime):
    """Specials S0E1, S0E2, ..., each three days after the regular episode
    at the index of @after."""
    out = []
    for k, index in enumerate(after, 1):
        regular = regulars[index]
        special = Episode(0, k, regular.aired + datetime.timedelta(days=3), runtime, 0)
        following = regulars[index + 1] if index + 1 < len(regulars) else None
        special.before = (following.season, following.number) if following is not None else None
        out.append(special)
    return out


# The series that ended: four seasons, three specials.
ENDED_START = datetime.date(2010, 2, 17)
ENDED = weekly(ENDED_START, [9, 11, 12, 10], [36, 41, 39],
               lambda s, n: 51 if (s, n) == (1, 1) else 44)
ENDED_SPECIALS = specials(ENDED, [14, 27, 40], 12)
ENDED_DVD_TOTAL = len(ENDED) + len(ENDED_SPECIALS) + 2	# two extras only on the discs

# The long series still airing: an invented layout of nineteen seasons.
RUNNING_START = datetime.date(2004, 4, 3)
RUNNING_LENGTHS = [26, 51, 48, 62, 39, 70, 57, 44, 66, 53, 61, 47, 74, 58, 65, 50, 69, 55, 43]
RUNNING_BREAKS = [2, 1, 3, 2, 4, 1, 2, 3, 1, 2, 5, 1, 2, 3, 2, 1, 4, 2]
RUNNING = weekly(RUNNING_START, RUNNING_LENGTHS, RUNNING_BREAKS, lambda s, n: 23 if s == 19 else 24)
# Specials after these regular episodes (by index); the second is a film, and
# the one after regular 640 takes a number of the absolute sequence.
RUNNING_AFTER = [9, 20, 61, 99, 140, 188, 230, 277, 301, 349, 388, 412, 455, 497, 533, 580, 612, 640, 668,
                 701, 733, 760, 802, 845, 871, 902, 944, 977, 1004, 1019, 1030]
RUNNING_SPECIALS = specials(RUNNING, RUNNING_AFTER, 24)
FILM = RUNNING_SPECIALS[1]
FILM.film = True
FILM.runtime = 97
NUMBERED_AFTER = 640
NUMBERED = RUNNING_SPECIALS[RUNNING_AFTER.index(NUMBERED_AFTER)]


def number_absolute(regulars, numbered_after, numbered):
    """Regular episodes 1, 2, ...; the special after regular @numbered_after
    takes the next number, which the regular episodes then skip."""
    for i, episode in enumerate(regulars):
        episode.absolute = i + 1 if i <= numbered_after else i + 2
    if numbered is not None:
        numbered.absolute = numbered_after + 2


number_absolute(ENDED, len(ENDED), None)
number_absolute(RUNNING, NUMBERED_AFTER, NUMBERED)
for e in RUNNING:
    e.season_name = "Made-up Arc %d" % e.season

# The aired order as TheTVDB pages it: by air date, five hundred a page.
RUNNING_ORDER = sorted(RUNNING + RUNNING_SPECIALS, key=lambda e: (e.aired, e.season == 0))
RUNNING_TOTAL = len(RUNNING_ORDER)
RUNNING_PAGES = (RUNNING_TOTAL + PAGE_SIZE - 1) // PAGE_SIZE
assert RUNNING_PAGES == 3, RUNNING_PAGES


def page_of(episode):
    return RUNNING_ORDER.index(episode) // PAGE_SIZE


def regular(regulars, season, number):
    return next(e for e in regulars if e.season == season and e.number == number)


def by_absolute(regulars, absolute):
    return next(e for e in regulars if e.absolute == absolute)


# What each page keeps: page 0 the film and the first three episodes; page 1
# the numbered special and the regular episodes around its number; page 2
# the last two.
CUT = [
    [FILM] + [regular(RUNNING, 1, n) for n in (1, 2, 3)],
    [NUMBERED] + [by_absolute(RUNNING, NUMBERED.absolute + d) for d in (-2, -1, 1, 2)],
    RUNNING[-2:],
]
for page, kept in enumerate(CUT):
    for episode in kept:
        assert page_of(episode) == page, (page, episode.season, episode.number)
for i, episode in enumerate([e for kept in CUT for e in kept], 1):
    episode.id = 81012000 + i

ENDED_DVD_CUT = [ENDED_SPECIALS[0]] + ENDED[:3]
for i, episode in enumerate(ENDED_DVD_CUT, 1):
    episode.id = 81011000 + i

SERIES = {
    81011: {
        "name": "Made-up Ended Series", "slug": "made-up-ended-series", "tmdb": "7061", "imdb": "tt0000001",
        "first": day(ENDED[0].aired), "last": day(ENDED[-1].aired), "status": (2, "Ended", False),
        "country": "usa", "language": "eng", "runtime": 44, "score": 4821, "network": "Made-up Network North",
        "aliases": [("deu", "Made-up Alias One"), ("eng", "Made-up Alias Two")],
        "translations": ["deu", "eng", "fra"], "genres": [(31, "Comedy"), (32, "Mystery")],
        "airs": ("wednesday", "20:30"), "rating": ("12", "deu"),
    },
    81012: {
        "name": "Made-up Running Series", "slug": "made-up-running-series", "tmdb": "7062", "imdb": "tt0000002",
        "first": day(RUNNING[0].aired), "last": day(RUNNING[-1].aired), "status": (1, "Continuing", True),
        "country": "jpn", "language": "jpn", "runtime": 24, "score": 3907, "network": "Made-up Network East",
        "aliases": [("jpn", "Made-up Alias Three"), ("eng", "Made-up Alias Four")],
        "translations": ["eng", "fra", "jpn"],
        "genres": [(33, "Animation"), (34, "Science Fiction"), (35, "Family")],
        "airs": ("saturday", "18:30"), "rating": ("7", "fra"),
    },
}


# ── TheTVDB's records, in the shape the session found ──────────────────

def poster(series_id):
    return "%s/banners/v4/series/%d/posters/made-up-poster.jpg" % (ARTWORK, series_id)


def series_status(series, empty=False):
    if empty:	# the remote-id lookup's brief record has an empty status
        return {"id": None, "name": None, "recordType": "", "keepUpdated": False}
    sid, name, keep = series["status"]
    return {"id": sid, "name": name, "recordType": "series", "keepUpdated": keep}


def brief(series_id, empty_status=False, episodes=None):
    """A series' base record: the members of the remote-id lookup's
    "series", and of an episode page's "data" before "episodes"."""
    s = SERIES[series_id]
    record = {
        "id": series_id,
        "name": s["name"],
        "slug": s["slug"],
        "image": poster(series_id),
        "nameTranslations": list(s["translations"]),
        "overviewTranslations": list(s["translations"]),
        "aliases": [{"language": lang, "name": name} for lang, name in s["aliases"]],
        "firstAired": s["first"],
        "lastAired": s["last"],
        "nextAired": "",
        "score": s["score"],
        "status": series_status(s, empty_status),
        "originalCountry": s["country"],
        "originalLanguage": s["language"],
        "defaultSeasonType": 1,
        "isOrderRandomized": False,
        "lastUpdated": CLOCK.next(),
        "averageRuntime": s["runtime"],
        "episodes": episodes,
        "overview": "A made-up overview of %s." % s["name"],
        "year": s["first"][:4],
    }
    return record


def company(company_id, name, country, tags):
    return {
        "id": company_id,
        "name": name,
        "slug": name.lower().replace(" ", "-"),
        "nameTranslations": ["eng"],
        "overviewTranslations": [],
        "aliases": [],
        "country": country,
        "primaryCompanyType": 1,
        "activeDate": None,
        "inactiveDate": None,
        "companyType": {"companyTypeId": 1, "companyTypeName": "Network"},
        "parentCompany": {"id": None, "name": None, "relation": {"id": None, "typeName": None}},
        "tagOptions": [{"id": 9001 + i, "tag": 24, "tagName": "Made-up Tag Group", "name": "Made-up Tag %d" % i,
                        "helpText": "A made-up help text."} for i in range(tags)] if tags else None,
    }


def season_type(kind, of_series=True):
    """An order; a series' alternate orders carry a name an editor gave
    (made up here), TheTVDB's own list none."""
    tid, name, alternate = ORDERS[kind]
    return {"id": tid, "name": name, "type": kind, "alternateName": alternate if of_series else None}


def season(series_id, kind, number, index, name=None, image=True, image_type=7, languages=None):
    """A season of the extended record: no name unless an editor gave one,
    and no image for some orders."""
    record = {"id": series_id * 100 + index, "seriesId": series_id, "type": season_type(kind)}
    if name is not None:
        record["name"] = name
    record["number"] = number
    record["nameTranslations"] = [languages] if name is not None and languages else []
    record["overviewTranslations"] = [languages] if languages else []
    if image:
        record["image"] = "%s/banners/v4/series/%d/seasons/made-up-%d.jpg" % (ARTWORK, series_id, index)
        record["imageType"] = image_type
    record["companies"] = {"studio": None, "network": None, "production": None, "distributor": None,
                           "special_effects": None}
    record["lastUpdated"] = CLOCK.next()
    return record


def remote_ids(series_id, extra):
    s = SERIES[series_id]
    ids = [{"id": s["imdb"], "type": 2, "sourceName": "IMDB"},
           {"id": "https://www.example.invalid/made-up", "type": 4, "sourceName": "Official Website"},
           {"id": s["tmdb"], "type": 12, "sourceName": "TheMovieDB.com"}]
    return ids + extra


def extended(series_id, seasons, kinds, extra_ids):
    """A series' extended record (/series/N/extended?meta=translations&short=true)."""
    s = SERIES[series_id]
    record = brief(series_id)
    record["artworks"] = None
    record["companies"] = [company(series_id * 10 + 1, s["network"], s["country"], 0)]
    record["originalNetwork"] = company(series_id * 10 + 2, s["network"], s["country"], 1)
    record["latestNetwork"] = company(series_id * 10 + 3, s["network"], s["country"], 1)
    record["genres"] = [{"id": gid, "name": name, "slug": name.lower().replace(" ", "-")} for gid, name in s["genres"]]
    record["trailers"] = []
    record["lists"] = [{
        "id": 4101, "name": "Made-up List", "overview": "A made-up list.", "url": "made-up-list", "isOfficial": False,
        "nameTranslations": ["eng"], "overviewTranslations": None, "aliases": [], "score": 17, "image": "",
        "imageIsFallback": False, "remoteIds": None, "tags": None,
    }]
    record["remoteIds"] = remote_ids(series_id, extra_ids)
    record["characters"] = None
    airs_day, airs_time = s["airs"]
    record["airsDays"] = {d: d == airs_day for d in ("sunday", "monday", "tuesday", "wednesday", "thursday",
                                                       "friday", "saturday")}
    record["airsTime"] = airs_time
    record["seasons"] = seasons
    record["translations"] = {
        "nameTranslations": [dict([("name", s["name"]), ("language", lang)] +
                                  ([("isPrimary", True)] if lang == "eng" else []))
                             for lang in s["translations"]],
        "overviewTranslations": [dict([("overview", "A made-up overview of %s, in %s." % (s["name"], lang)),
                                       ("language", lang)] + ([("isPrimary", True)] if lang == "eng" else []))
                                 for lang in s["translations"]],
        "aliases": [name for _, name in s["aliases"]],
    }
    record["tags"] = [{"id": 9101, "tag": 7, "tagName": "Made-up Tag Group", "name": "Made-up Tag",
                       "helpText": None}]
    rating, country = s["rating"]
    record["contentRatings"] = [{"id": 9201, "name": rating, "country": country,
                                 "description": "A made-up rating.", "contentType": "", "order": 0,
                                 "fullname": None}]
    record["seasonTypes"] = [season_type(kind) for kind in kinds]
    return {"status": "success", "data": record}


def episode(series_id, e):
    record = {
        "id": e.id,
        "seriesId": series_id,
        "name": "Made-up Episode %d" % e.id,
        "aired": day(e.aired),
        "runtime": e.runtime,
        "nameTranslations": None,
        "overview": "A made-up overview of episode %d." % e.id,
        "overviewTranslations": None,
        "image": "/banners/episodes/%d/%d.jpg" % (series_id, e.id),
        "imageType": 11,
        "isMovie": 1 if e.film else 0,
        "seasons": None,
        "number": e.number,
        "absoluteNumber": e.absolute,
        "seasonNumber": e.season,
    }
    if e.season_name is not None:
        record["seasonName"] = e.season_name
    record["lastUpdated"] = CLOCK.next()
    record["finaleType"] = None
    if e.season == 0 and e.before is not None:
        record["airsBeforeSeason"], record["airsBeforeEpisode"] = e.before
    record["year"] = day(e.aired)[:4]
    if e.film:
        record["linkedMovie"] = 6061
    return record


def episode_page(series_id, kind, page, pages, total, episodes):
    def link(n):
        return "%s/series/%d/episodes/%s/eng?page=%d" % (API, series_id, kind, n) if 0 <= n < pages else None
    return {
        "status": "success",
        "data": brief(series_id, episodes=[episode(series_id, e) for e in episodes]),
        "links": {"prev": link(page - 1), "self": link(page), "next": link(page + 1), "total_items": total,
                  "page_size": PAGE_SIZE},
    }


def search_result(series_id, tvdb, first, status, country, image, thumbnail, aliases, remote, translations):
    result = {"objectID": "series-%d" % series_id}
    if aliases:
        result["aliases"] = aliases
    result.update({
        "country": country,
        "id": "series-%d" % series_id,
        "image_url": image,
        "name": tvdb["name"],
        "first_air_time": first,
        "overview": "A made-up overview of %s." % tvdb["name"],
        "primary_language": "eng",
        "primary_type": "series",
        "status": status,
        "type": "series",
        "tvdb_id": str(series_id),
        "year": first[:4],
        "slug": tvdb["slug"],
        "overviews": {lang: "A made-up overview of %s, in %s." % (tvdb["name"], lang) for lang in translations},
        "translations": {lang: tvdb["name"] if lang == "eng" else "%s (%s)" % (tvdb["name"], lang)
                         for lang in translations},
        "network": tvdb["network"],
        "remote_ids": remote,
    })
    if thumbnail is not None:
        result["thumbnail"] = thumbnail
    return result


def search():
    ended = SERIES[81011]
    others = {
        81013: {"name": "Made-up Placeholder Series", "slug": "made-up-placeholder-series",
                "network": "Made-up Network West"},
        81014: {"name": "Made-up Newer Series", "slug": "made-up-newer-series", "network": "Made-up Network South"},
    }
    results = [
        search_result(81011, ended, ended["first"], "Ended", ended["country"],
                      "%s/banners/posters/81011-1.jpg" % ARTWORK, "%s/banners/posters/81011-1_t.jpg" % ARTWORK,
                      [name for _, name in ended["aliases"]], remote_ids(81011, [])[:3], ["eng", "fra", "deu"]),
        search_result(81013, others[81013], "2012-05-08", "Ended", "can",
                      "%s/banners/images/missing/series.jpg" % ARTWORK, None, None,
                      [{"id": "tt0000003", "type": 2, "sourceName": "IMDB"},
                       {"id": "made-up-tms-81013", "type": 3, "sourceName": "TMS (Zap2It)"}], ["eng"]),
        search_result(81014, others[81014], "2016-10-02", "Continuing", "gbr", poster(81014),
                      "%s/banners/v4/series/81014/posters/made-up-poster_t.jpg" % ARTWORK,
                      ["Made-up Alias Five"], [{"id": "tt0000004", "type": 2, "sourceName": "IMDB"}], ["eng", "fra"]),
    ]
    return {
        "status": "success",
        "data": results,
        "links": {"prev": None, "self": "%s/search?query=made-up series&type=series&limit=50&page=0" % API,
                  "next": None, "total_items": len(results), "page_size": 50},
    }


def film():
    return {
        "id": 6061,
        "name": "Made-up Film",
        "slug": "made-up-film",
        "image": "%s/banners/v4/movie/6061/posters/made-up-poster.jpg" % ARTWORK,
        "nameTranslations": ["eng", "fra"],
        "overviewTranslations": ["eng"],
        "aliases": [],
        "score": 211,
        "runtime": FILM.runtime,
        "status": {"id": 5, "name": "Released", "recordType": "movie", "keepUpdated": True},
        "lastUpdated": CLOCK.next(),
        "year": day(FILM.aired)[:4],
    }


def recordings():
    """The files, by name, in the order they are written (which is the
    order the made-up times are taken in)."""
    out = {}
    out["login.json"] = {"status": "success", "data": {"token": "fake.tvdb-token-recorded.not-real"}}
    out["seasons-types.json"] = {"status": "success", "data": [season_type(kind, False) for kind in ORDERS]}
    out["search-series.json"] = search()
    ended_seasons = [season(81011, "official", n, n + 1, languages="eng,deu,fra" if n else None) for n in range(5)]
    ended_seasons += [season(81011, "dvd", 0, 6), season(81011, "dvd", 1, 7, image_type=6, languages="eng"),
                      season(81011, "absolute", 1, 8, image=False)]
    out["series-ended.json"] = extended(81011, ended_seasons, ["official", "dvd", "absolute"],
                                        [{"id": "made-up-tms-81011", "type": 3, "sourceName": "TMS (Zap2It)"}])
    running_seasons = [
        season(81012, "official", 0, 1),
        season(81012, "official", 1, 2, name="Made-up Arc 1", languages="eng,fra,jpn"),
        season(81012, "official", 2, 3, name="Made-up Arc 2", languages="eng,jpn"),
        season(81012, "dvd", 0, 4),
        season(81012, "absolute", 1, 5, name="Made-up Absolute Season", image=False, languages="eng"),
        season(81012, "alternate", 1, 6, name="Made-up Alternate Season", image=False, languages="eng,jpn"),
        season(81012, "alttwo", 0, 7, image=False),
    ]
    out["series-continuing.json"] = extended(
        81012, running_seasons, ["official", "dvd", "absolute", "alternate", "alttwo"],
        [{"id": "made-up-eidr-81012", "type": 13, "sourceName": "EIDR"},
         {"id": "81012", "type": 19, "sourceName": "TV Maze"}])
    for page, kept in enumerate(CUT):
        out["episodes-official-%d.json" % page] = episode_page(81012, "official", page, RUNNING_PAGES,
                                                               RUNNING_TOTAL, kept)
    out["episodes-dvd-0.json"] = episode_page(81011, "dvd", 0, 1, ENDED_DVD_TOTAL, ENDED_DVD_CUT)
    out["remoteid-imdb.json"] = {"status": "success", "data": [{"series": brief(81011, empty_status=True)}]}
    out["remoteid-tmdb.json"] = {"status": "success",
                                 "data": [{"series": brief(81011, empty_status=True)}, {"movie": film()}]}
    out["not-found.json"] = {"status": "failure", "message": "NotFoundException: not found", "data": None}
    out["refused-login.json"] = {"status": "failure", "message": "InvalidAPIKey: apikey invalid", "data": None}
    out["unauthorized.json"] = {"message": "Unauthorized"}
    return out


def text_of(document):
    return json.dumps(document, ensure_ascii=False, indent=1) + "\n"


def main(argv):
    check = len(argv) > 1 and argv[1] == "--check"
    args = argv[2:] if check else argv[1:]
    if len(args) > 1 or (args and args[0].startswith("-")):
        sys.stderr.write("usage: make-tvdb-recordings.py [--check] [DIR]\n")
        return 2
    directory = args[0] if args else DEFAULT_DIR
    files = recordings()
    if check:
        stale = []
        for name, document in files.items():
            path = os.path.join(directory, name)
            try:
                with open(path, "r", encoding="utf-8") as source:
                    same = source.read() == text_of(document)
            except OSError:
                same = False
            if not same:
                stale.append(name)
        present = set(n for n in os.listdir(directory) if n.endswith(".json")) if os.path.isdir(directory) else set()
        stale += sorted(present - set(files))
        for name in stale:
            print("%s: not what tests/tools/make-tvdb-recordings.py writes" % os.path.join(directory, name))
        return 1 if stale else 0
    os.makedirs(directory, exist_ok=True)
    for name, document in files.items():
        with open(os.path.join(directory, name), "w", encoding="utf-8") as out:
            out.write(text_of(document))
    sys.stderr.write("written: %d files in %s (the long series: %d episodes in %d pages; the numbered special "
                     "S00E%02d is %d)\n" % (len(files), directory, RUNNING_TOTAL, RUNNING_PAGES, NUMBERED.number,
                                             NUMBERED.absolute))
    return 0


if __name__ == "__main__":
    sys.exit(main(sys.argv))
