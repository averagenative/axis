# scrub_tvdb.py - the TheTVDB mode of scrub-fixture.py (--tvdb): an answer
# of TheTVDB's API version 4 with its shape kept and every value made up
# SPDX-License-Identifier: AGPL-3.0-or-later
#
# Loaded by path by tests/tools/scrub-fixture.py, which runs under
# python3 -I.  `scrub-fixture.py --self-test` runs self_test() below.
#
# What is kept is the answer's shape only: the member names, their order,
# the nesting, the types, which members are null, empty or absent, and the
# words that are TheTVDB's own vocabulary (VOCABULARY below: the envelope's
# "status", a record's state, an order's name and type, a remote id's
# source, a language or country code, a company type).  Everything else is
# made up, whatever the member:
#
#  - every string of a member not in the vocabulary, known or not (names,
#    slugs, overviews, taglines, directors, people, characters, a search's
#    "extended_title", the string lists "aliases", "companies", "studios",
#    "posters"), and a vocabulary member whose value is not in its list;
#  - dates (YYYY-MM-DD, with or without a time) are generated: their order is
#    kept, and a date after the day of the scrub stays after it, but nothing
#    of the real date is (no offset: the n-th date of the answer becomes the
#    n-th of a made-up series); a year follows its record's made-up date;
#  - identifiers are mapped, the same real one to the same made-up one in
#    every place of the answer: a series to TheTVDB 81050 and on, its
#    episodes to the series' number and three digits, a film to 6050 and on,
#    a TMDb number to 7050 and on, IMDb's to tt0000001 and on, every other id
#    (seasons, companies, tags, lists, people) to 90001 and on; "series-N"
#    and the numbers in links and image paths follow the same maps;
#  - season numbers, absolute numbers and running times keep their order
#    only (the n-th smallest becomes the n-th of a made-up sequence; 0 stays
#    0), an episode's number in its season is kept, and a page's total count
#    is made up keeping the number of pages;
#  - links ("self", "next", "prev") keep their path and paging, with ids
#    mapped and a search's query made up; air days and times are made up.
#
# What it replaced in a member it does not know is listed, so that a person
# can add the member to the right list; the vocabulary it kept is listed too,
# for a person to look over.

import datetime
import json
import re
import urllib.parse

DATE = re.compile(r"^(\d{4})-(\d{2})-(\d{2})$")
STAMP = re.compile(r"^(\d{4})-(\d{2})-(\d{2})[ T](\d{2}):(\d{2}):(\d{2})(\.\d+)?Z?$")
IMDB = re.compile(r"^tt\d{7,8}$")
LANGUAGES = re.compile(r"^[a-z]{2,3}(?:,[a-z]{2,3})*$")
DIGITS = re.compile(r"\d+")
SERIES_REF = re.compile(r"^series-(\d+)$")
SERIES_PATH = re.compile(r"/(series|episodes)/(\d+)")
ARTWORK = "https://artworks.thetvdb.com"

# TheTVDB's own words, kept where they are a member's value.  A value of
# such a member that is not in its list is made up like any other.
STATES = ("Ended", "Continuing", "Upcoming", "Released", "Announced", "Pilot", "Post Production", "In Production",
          "Planned", "Canceled", "Cancelled")
ORDER_NAMES = ("Aired Order", "DVD Order", "Absolute Order", "Alternate Order", "Regional Order",
               "Alternate DVD Order", "Alternate Order 2")
ORDER_TYPES = ("official", "dvd", "absolute", "alternate", "regional", "altdvd", "alttwo")
VOCABULARY = {
    "status": ("success", "failure") + STATES,
    "recordtype": ("series", "movie", "episode", "season", "people", "company", "list", "artwork", ""),
    "primary_type": ("series", "movie", "person", "company", "list"),
    "type": ("series", "movie", "person", "company", "list", "episode") + ORDER_TYPES,
    "companytypename": ("Network", "Studio", "Production Company", "Distributor", "Special Effects"),
    "finaletype": ("season", "series", "midseason", "", None),
    "contenttype": ("",),
}
# Members whose value is a remote id's source, a language or a country:
# vocabulary by their form.
SOURCE_KEYS = ("sourcename",)
CODE_KEYS = ("language", "primary_language", "originallanguage", "country", "originalcountry", "nametranslations",
             "overviewtranslations")
# Members whose numbers are the answer's structure, kept as they are.
KEPT_NUMBERS = ("number", "imagetype", "ismovie", "defaultseasontype", "primarycompanytype", "order", "page_size",
                "type", "companytypeid", "page", "airsbeforeepisode", "airsafterepisode")
SEASON_NUMBERS = ("seasonnumber", "airsbeforeseason", "airsafterseason")
RANKED = {"absolutenumber": (1, 1), "runtime": (9, 12), "averageruntime": (9, 12)}
IMAGE_KEYS = ("image", "thumbnail", "image_url", "personimgurl", "poster", "banner", "fanart", "imageurl", "url")
MADE_UP_GENRES = ("Comedy", "Drama", "Family", "Mystery", "Animation", "Science Fiction", "Adventure",
                  "Documentary", "Sport", "Travel")
MADE_UP_DAYS = ("wednesday", "friday", "monday", "saturday", "tuesday", "sunday", "thursday")


class Scrub:
    def __init__(self, today):
        self.today = today
        self.series = {}
        self.episodes = {}
        self.films = {}
        self.tmdb = {}
        self.imdb = {}
        self.others = {}
        self.images = {}
        self.ranks = {}
        self.words = {}
        self.unknown = set()
        self.kept = set()

    # ── Maps ─────────────────────────────────────────────────────────

    @staticmethod
    def _map(table, real, first):
        if real not in table:
            table[real] = first + len(table)
        return table[real]

    def series_id(self, real):
        return self._map(self.series, int(real), 81050)

    def episode_id(self, real, series):
        made_series = self.series_id(series) if series is not None else 81099
        if real not in self.episodes:
            self.episodes[real] = made_series * 1000 + 1 + sum(1 for v in self.episodes.values()
                                                               if v // 1000 == made_series)
        return self.episodes[real]

    def other_id(self, real):
        return self._map(self.others, real, 90001)

    def text(self, value, kind):
        key = (kind, value)
        if key not in self.words:
            n = len(self.words) + 1
            self.words[key] = {"overview": "A made-up overview %d." % n, "slug": "made-up-name-%d" % n,
                               "genre": MADE_UP_GENRES[n % len(MADE_UP_GENRES)]}.get(kind, "Made-up name %d" % n)
        return self.words[key]

    def unknown_text(self, key, value):
        self.unknown.add(key)
        return self.text(value, "name")

    # ── Ranked values: their order kept, nothing else ────────────────

    def collect(self, node, key=""):
        if isinstance(node, dict):
            season = is_season(node)
            for k, v in node.items():
                folded = k.lower()
                if isinstance(v, str) and (DATE.match(v) or STAMP.match(v)):
                    self.ranks.setdefault("stamp" if STAMP.match(v) else "date", set()).add(v)
                elif isinstance(v, int) and not isinstance(v, bool):
                    if folded in SEASON_NUMBERS or (season and folded == "number"):
                        self.ranks.setdefault("season", set()).add(v)
                    elif folded in RANKED:
                        self.ranks.setdefault(folded, set()).add(v)
                self.collect(v, folded)
        elif isinstance(node, list):
            for item in node:
                self.collect(item, key)

    def ranked(self, kind, value):
        values = sorted(v for v in self.ranks.get(kind, ()) if v != 0)
        if value == 0 or value not in values:
            return value
        first, step = RANKED.get(kind, (1, 1))
        return first + step * values.index(value)

    def date(self, value):
        """The n-th date of the answer, in order; one after the day of the
        scrub stays after it."""
        stamp = STAMP.match(value)
        kind = "stamp" if stamp else "date"
        values = sorted(self.ranks.get(kind, ()))
        today = self.today.strftime("%Y-%m-%d")
        if value[:10] > today:
            later = [v for v in values if v[:10] > today]
            made = self.today + datetime.timedelta(days=400 + 9 * later.index(value))
        else:
            earlier = [v for v in values if v[:10] <= today]
            made = datetime.date(2001, 3, 5) + datetime.timedelta(days=11 * earlier.index(value))
            if made > self.today:
                made = self.today
        if stamp:
            at = datetime.datetime(made.year, made.month, made.day, 9, 0, 0) + datetime.timedelta(minutes=7 *
                                                                                                    values.index(value))
            return at.strftime("%Y-%m-%d %H:%M:%S")
        return made.strftime("%Y-%m-%d")

    # ── Addresses ────────────────────────────────────────────────────

    def path_ids(self, path):
        def one(m):
            return "/%s/%d" % (m.group(1), self.series_id(m.group(2)))
        path = SERIES_PATH.sub(one, path)
        return DIGITS.sub(lambda m: str(self.other_id(int(m.group(0)))) if len(m.group(0)) >= 4 and
                          not 81050 <= int(m.group(0)) < 81100 else m.group(0), path)

    def image(self, value):
        if value == "" or value is None:
            return value
        if "/banners/images/missing/" in value:
            return value[value.index("/banners/images/missing/"):] if value.startswith("/") else value
        dot = value.rfind(".")
        ext = value[dot:] if dot > value.rfind("/") and len(value) - dot <= 5 else ".jpg"
        thumb = "_t" if value[:dot].endswith("_t") else ""
        n = self._map(self.images, value, 1)
        series = SERIES_PATH.search(value)
        owner = self.series_id(series.group(2)) if series else 81099
        path = "/banners/v4/series/%d/posters/made-up-%d%s%s" % (owner, n, thumb, ext)
        return ARTWORK + path if "://" in value else path

    def link(self, value):
        if not isinstance(value, str):
            return value
        parts = urllib.parse.urlsplit(value)
        query = []
        for name, real in urllib.parse.parse_qsl(parts.query, keep_blank_values=True):
            if name in ("page", "limit", "type", "offset"):
                query.append((name, real if real.isdigit() or real in VOCABULARY["type"] else "series"))
            else:
                query.append((name, "made-up"))
        made = "%s%s" % (self.path_ids(parts.path), ("?" + "&".join("%s=%s" % q for q in query)) if query else "")
        return ("https://api4.thetvdb.com" + made) if parts.scheme else made

    # ── The walk ─────────────────────────────────────────────────────

    def remote_id(self, node):
        source = str(node.get("sourceName", ""))
        real = node.get("id")
        if not isinstance(real, str):
            return
        if IMDB.match(real):
            node["id"] = "tt%07d" % self._map(self.imdb, real, 1)
        elif source.startswith("TheMovieDB"):
            node["id"] = str(self._map(self.tmdb, real, 7050))
        elif source.lower().startswith("thetvdb") and real.isdigit():
            node["id"] = str(self.series_id(real))
        elif "://" in real:
            node["id"] = "https://www.example.invalid/made-up"
        else:
            node["id"] = "made-up-%s-%d" % (re.sub(r"[^a-z0-9]+", "-", source.lower()).strip("-") or "id",
                                            self.other_id(("remote", real)))

    def walk(self, node, key="", owner=None):
        if isinstance(node, list):
            for i, item in enumerate(node):
                if isinstance(item, (dict, list)):
                    self.walk(item, key, owner)
                elif isinstance(item, str):
                    node[i] = self.string(key, item, owner, listed=True)
                elif isinstance(item, int) and not isinstance(item, bool):
                    node[i] = self.other_id(item)
            return
        if not isinstance(node, dict):
            return
        if key in ("remoteids", "remote_ids") and "sourceName" in node:
            self.remote_id(node)
            for k in node:
                if k != "id" and k != "sourceName" and k != "type":
                    node[k] = self.string(k.lower(), node[k], owner) if isinstance(node[k], str) else node[k]
            if "sourceName" in node:
                self.kept.add(node["sourceName"])
            return
        season = is_season(node)
        order = is_order(node)
        # Whose record this is: a series' own, a film's, an episode's.
        if key in ("data", "series") and isinstance(node.get("id"), int) and ("slug" in node or "episodes" in node):
            owner = node["id"]
            node["id"] = self.series_id(owner)
        elif key == "movie" and isinstance(node.get("id"), int):
            node["id"] = self._map(self.films, node["id"], 6050)
        elif key == "episodes" and isinstance(node.get("id"), int):
            node["id"] = self.episode_id(node["id"], node.get("seriesId", owner))
        elif order and isinstance(node.get("id"), int) and node["id"] < 20:
            pass	# an order's id is TheTVDB's vocabulary (1 to 7)
        for k in list(node):
            value = node[k]
            folded = k.lower()
            if value is None or isinstance(value, bool) or value == "":
                continue
            if folded == "id" and k in node and (key in ("data", "series", "movie", "episodes") or order):
                if isinstance(value, str):
                    node[k] = self.string(folded, value, owner)
                continue
            if isinstance(value, (dict, list)):
                if folded in ("links",) and isinstance(value, dict):
                    self.links(value, node)
                elif folded == "airsdays" and isinstance(value, dict):
                    n = sum(1 for v in value.values() if v is True)
                    days = [d for d in MADE_UP_DAYS if d in value] + [d for d in value if d not in MADE_UP_DAYS]
                    for day in value:
                        value[day] = day in days[:n]
                else:
                    self.walk(value, folded, owner)
                continue
            if isinstance(value, int):
                node[k] = self.number(folded, value, season, owner)
            elif isinstance(value, str):
                if folded == "name" and order:
                    node[k] = value if value in ORDER_NAMES else self.text(value, "name")
                elif folded == "name" and key == "status":
                    node[k] = value if value in STATES else self.text(value, "name")
                elif key in ("translations", "overviews") and LANGUAGES.match(folded):
                    node[k] = self.text(value, "overview" if key == "overviews" else "name")
                elif folded == "name" and key == "genres":
                    node[k] = self.text(value, "genre")
                else:
                    node[k] = self.string(folded, value, owner)
        if "year" in node and isinstance(node["year"], (str, int)):
            for k in ("firstAired", "aired", "first_air_time", "firstRelease"):
                if isinstance(node.get(k), str) and DATE.match(node[k][:10]):
                    node["year"] = node[k][:4] if isinstance(node["year"], str) else int(node[k][:4])
                    break

    def number(self, folded, value, season, owner):
        if folded in ("seriesid",):
            return self.series_id(value)
        if folded in ("linkedmovie", "movieid"):
            return self._map(self.films, value, 6050)
        if folded in ("tvdb_id",):
            return self.series_id(value)
        if folded in SEASON_NUMBERS or (season and folded == "number"):
            return self.ranked("season", value)
        if folded in RANKED:
            return self.ranked(folded, value)
        if folded in KEPT_NUMBERS:
            return value
        if folded == "total_items":
            return value	# set with its page (links())
        return self.other_id(value) if folded == "id" else self.other_id(("number", folded, value))

    def string(self, folded, value, owner, listed=False):
        if DATE.match(value) or STAMP.match(value):
            return self.date(value)
        if folded in VOCABULARY and value in VOCABULARY[folded]:
            self.kept.add(value)
            return value
        if folded in SOURCE_KEYS:
            self.kept.add(value)
            return value
        if folded in CODE_KEYS and LANGUAGES.match(value):
            return value
        m = SERIES_REF.match(value)
        if m:
            return "series-%d" % self.series_id(m.group(1))
        if folded in ("tvdb_id",) and value.isdigit():
            return str(self.series_id(value))
        if folded in ("year",) and value.isdigit():
            return value	# set from its record's date when it has one
        if IMDB.match(value):
            return "tt%07d" % self._map(self.imdb, value, 1)
        if folded in IMAGE_KEYS or folded in ("posters",) or value.startswith(("http://", "https://", "/banners/")):
            if folded == "url" and "://" not in value:
                return self.text(value, "slug")
            return self.image(value)
        if folded == "token":
            return "fake.tvdb-token-made-up.not-real"
        if folded == "airstime":
            return "20:00"
        if folded in ("slug", "objectid"):
            return self.text(value, "slug")
        if folded in ("overview", "description", "helptext", "tagline", "biography"):
            return self.text(value, "overview")
        if folded in ("name", "title", "seasonname", "tagname", "fullname", "extended_title", "director", "personname",
                      "aliases", "companies", "studios", "network", "alternatename", "translations",
                      "name_translated", "overview_translated", "message", "sort", "peopletype", "url"):
            return self.text(value, "overview" if folded.startswith("overview") else "name")
        if value.isdigit():
            return str(self.other_id(("text", folded, value)))
        return self.unknown_text(folded + (" (in a list)" if listed else ""), value)

    def links(self, links, parent):
        pages = None
        size = links.get("page_size")
        total = links.get("total_items")
        if isinstance(size, int) and size > 0 and isinstance(total, int):
            pages = (total + size - 1) // size
            data = parent.get("data")
            if pages <= 1 and isinstance(data, list):
                links["total_items"] = len(data)
            elif pages <= 1:
                links["total_items"] = max(1, min(total, size // 3 + 1))
            else:
                links["total_items"] = (pages - 1) * size + size // 3 + 7
        for k in ("self", "next", "prev", "first", "last"):
            if k in links:
                links[k] = self.link(links[k])


def is_season(node):
    """A season of a series' record: its number is a season number."""
    return isinstance(node.get("type"), dict) and "seriesId" in node and "number" in node


def is_order(node):
    """An order's description ({"id", "name", "type", "alternateName"})."""
    return "alternateName" in node and node.get("type") in ORDER_TYPES


def scrub(document, today=None):
    """@document (parsed JSON) scrubbed in place; returns (unknown members,
    kept vocabulary)."""
    s = Scrub(today or datetime.date.today())
    s.collect(document)
    s.walk(document)
    return sorted(s.unknown), sorted(v for v in s.kept if v)


# ── The self-test ──────────────────────────────────────────────────────

# A made-up answer with every kind of member the scrubber must not let
# through.  Each value that must not survive carries "zq" (or a number
# listed in LEAK_NUMBERS), so that the test can look for it in the output.
SAMPLE = {
    "status": "success",
    "data": {
        "id": 81077,
        "name": "Zq Lantern Fairway",
        "slug": "zq-lantern-fairway",
        "image": "https://artworks.thetvdb.com/banners/v4/series/81077/posters/zq-5551.jpg",
        "firstAired": "2003-04-05",
        "lastAired": "2031-06-07",
        "nextAired": "",
        "year": "2003",
        "averageRuntime": 47,
        "score": 4242,
        "status": {"id": 2, "name": "Zq Cancelled In Spirit", "recordType": "series", "keepUpdated": False},
        "originalCountry": "usa",
        "originalLanguage": "eng",
        "lastUpdated": "2024-08-09 10:11:12",
        "airsDays": {"sunday": True, "monday": False},
        "airsTime": "21:45",
        "tagline": "Zq the tide keeps time",
        "genres": [{"id": 4317, "name": "Zq Western", "slug": "zq-western"}],
        "remoteIds": [{"id": "tt0000777", "type": 2, "sourceName": "IMDB"},
                      {"id": "7088", "type": 12, "sourceName": "TheMovieDB.com"},
                      {"id": "https://zq.example/official", "type": 4, "sourceName": "Official Website"},
                      {"id": "zq-eidr-4243", "type": 13, "sourceName": "EIDR"}],
        "characters": [{"id": 4244, "name": "Zq Keeper", "personName": "Zq Person Name",
                        "personImgURL": "https://artworks.thetvdb.com/banners/person/4245/zq.jpg",
                        "peopleType": "Actor", "sort": 1}],
        "seasons": [{"id": 4246, "seriesId": 81077, "number": 17,
                     "type": {"id": 4, "name": "Zq Order Name", "type": "alternate", "alternateName": "Zq Story"},
                     "image": "/banners/seasons/81077-17.jpg"}],
        "seasonTypes": [{"id": 1, "name": "Aired Order", "type": "official", "alternateName": None},
                        {"id": 4, "name": "Alternate Order", "type": "alternate", "alternateName": "Zq Arc Order"}],
        "aMemberNobodyListed": "Zq something nobody listed",
        "episodes": [{"id": 4247, "seriesId": 81077, "name": "Zq Episode", "aired": "2009-10-11", "runtime": 58,
                      "seasonNumber": 17, "number": 3, "absoluteNumber": 590, "overview": "Zq overview.",
                      "image": "/banners/episodes/81077/4247.jpg", "linkedMovie": 6088, "year": "2009"},
                     {"id": 4248, "seriesId": 81077, "name": "Zq Episode Two", "aired": "2009-10-04", "runtime": 47,
                      "seasonNumber": 17, "number": 2, "absoluteNumber": 589, "year": "2009"}],
    },
    "search": [{"objectID": "series-81077", "id": "series-81077", "tvdb_id": "81077",
                "extended_title": "Zq Lantern Fairway (2003)", "director": "Zq Director",
                "name_translated": "{\"eng\": \"Zq\"}", "first_air_time": "2003-04-05",
                "companies": ["Zq Network Company"], "studios": ["Zq Studio"],
                "posters": ["https://artworks.thetvdb.com/banners/posters/81077-1.jpg"],
                "aliases": ["Zq Alias"], "year": "2003"}],
    "links": {"prev": "https://api4.thetvdb.com/v4/search?query=zq lantern&type=series&page=0",
              "self": "https://api4.thetvdb.com/v4/series/81077/episodes/official/eng?page=1",
              "next": "https://api4.thetvdb.com/v4/series/81077/episodes/official/eng?page=2",
              "total_items": 1242, "page_size": 500},
}
LEAK_NUMBERS = ("81077", "4242", "4243", "4244", "4245", "4246", "4247", "4248", "4317", "5551", "6088", "7088",
                "tt0000777", "1242", "590", "589", "2003", "2009", "2031", "21:45", "Western")


def self_test():
    """Returns a list of what failed (empty: all passed)."""
    failures = []
    document = json.loads(json.dumps(SAMPLE))
    unknown, kept = scrub(document, today=datetime.date(2026, 11, 30))
    text = json.dumps(document)
    if "zq" in text.lower():
        failures.append("a marked value survived: %s" % ", ".join(sorted(set(
            m.group(0) for m in re.finditer(r"[^\"]*[Zz]q[^\"]*", text)))))
    for number in LEAK_NUMBERS:
        if re.search(r"(?<![\d])%s(?![\d])" % re.escape(number), text):
            failures.append("%s survived" % number)

    def shape(node):
        if isinstance(node, dict):
            return {k: shape(v) for k, v in node.items()}
        if isinstance(node, list):
            return [shape(v) for v in node]
        return type(node).__name__ if node is not None and node != "" else repr(node)
    if shape(document) != shape(SAMPLE):
        failures.append("the shape changed")
    data = document["data"]
    episodes = data["episodes"]
    if not episodes[1]["aired"] < episodes[0]["aired"] or not data["firstAired"] < episodes[1]["aired"]:
        failures.append("the dates' order is lost")
    if not data["lastAired"] > "2026-11-30" or not data["firstAired"] < "2026-11-30":
        failures.append("a date to come is no longer to come, or a past one is")
    if episodes[0]["absoluteNumber"] <= episodes[1]["absoluteNumber"] or episodes[0]["number"] != 3:
        failures.append("the absolute numbers' order, or an episode's number, is lost")
    if data["seasons"][0]["seriesId"] != data["id"] or episodes[0]["seriesId"] != data["id"] or \
            document["search"][0]["id"] != "series-%d" % data["id"] or str(data["id"]) not in document["links"]["self"]:
        failures.append("the series' id is not the same made-up one everywhere")
    if episodes[0]["seasonNumber"] != data["seasons"][0]["number"]:
        failures.append("a season's number is not the same made-up one everywhere")
    if data["seasonTypes"][0] != {"id": 1, "name": "Aired Order", "type": "official", "alternateName": None}:
        failures.append("an order's vocabulary was not kept")
    if document["links"]["total_items"] <= 1000 or document["links"]["total_items"] > 1500:
        failures.append("the number of pages changed")
    if "query=made-up" not in document["links"]["prev"]:
        failures.append("a search's query was kept")
    if data["remoteIds"][0]["sourceName"] != "IMDB" or not re.match(r"^tt0000\d{3}$", data["remoteIds"][0]["id"]):
        failures.append("a remote id's source or IMDb id")
    if data["year"] != data["firstAired"][:4] or episodes[0]["year"] != episodes[0]["aired"][:4]:
        failures.append("a year does not follow its made-up date")
    # Every member of the sample but one is known; that one is listed.
    if unknown != ["amembernobodylisted"]:
        failures.append("the members it did not know: %r" % unknown)
    return failures
