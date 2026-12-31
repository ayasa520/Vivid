from email.message import Message
import io
import json
from pathlib import Path
import tempfile
import unittest
from unittest import mock
from urllib.parse import parse_qs, urlsplit

import vivid_webui_server as webui
import vivid_workshop as workshop


ITEM = "9007199254740993"
ROW = {
    "publishedfileid": ITEM, "consumer_appid": 431960, "file_type": 0,
    "title": "Night sky", "tags": [{"tag": "Scene"}, {"tag": "3840 x 2160"}, {"tag": "Everyone"}],
    "preview_url": "https://images.steamusercontent.com/ugc/123/image/?arg=abc",
    "file_size": "1024", "creator": "private",
}


def browse_response(*rows, page=1):
    data = {"eresult": 1, "current_page": page, "total_pages": 2, "results": rows}
    query = {"queryKey": ["workshop_browse", {"appid": 431960}], "state": {"data": data}}
    document = {"renderContext": {"queryData": json.dumps({"queries": [query]})}}
    return f'<script id="valve-ssr-data" type="application/json">{json.dumps(document)}</script>'.encode()


def tagged_row(*tags):
    return {**ROW, "tags": [{"tag": tag} for tag in tags]}


class WorkshopCatalogTest(unittest.TestCase):
    def setUp(self):
        self.service = workshop.WorkshopCatalog()

    @mock.patch.object(workshop, "fetch")
    def test_public_browse_filters_supported_wallpapers_and_caches_results(self, fetch):
        fetch.return_value = browse_response(
            ROW, {**ROW, "consumer_appid": 42}, {**ROW, "banned": True},
            {**ROW, "file_type": 2}, {**ROW, "tags": [{"tag": "Application"}]},
        )
        query = {"text": "海 & 风", "kind": "scene"}
        result = self.service.search(query)
        params = parse_qs(urlsplit(fetch.call_args.args[0]).query)
        self.assertEqual(params["appid"], ["431960"])
        self.assertEqual(params["searchtext"], ["海 & 风"])
        self.assertEqual(params["requiredtags[]"], ["Everyone", "Scene"])
        self.assertTrue(result["more"])
        self.assertEqual(result["items"], [{
            "id": ITEM, "title": "Night sky", "description": "", "type": "scene",
            "resolution": "3840 x 2160", "size": 1024,
            "preview": "https://images.steamusercontent.com/ugc/123/image/",
        }])
        self.assertEqual(result, self.service.search(query))
        self.assertEqual(fetch.call_count, 1)
        self.service.search({**query, "refresh": True})
        self.assertEqual(fetch.call_count, 2)

    @mock.patch.object(workshop, "fetch")
    def test_multiple_choices_are_unioned_before_pagination_and_features_intersect(self, fetch):
        shared = ("Everyone", "Approved", "Audio responsive")
        fetch.return_value = browse_response(
            tagged_row(*shared, "Scene", "Nature", "3840 x 2160"),
            tagged_row(*shared, "Video", "Anime", "Portrait 1080 x 1920"),
            tagged_row(*shared, "Scene", "Anime", "Dynamic resolution"),
            tagged_row(*shared, "Web", "Anime", "3840 x 2160"),
            tagged_row(*shared, "Scene", "Vehicle", "3840 x 2160"),
            tagged_row("Everyone", "Approved", "Scene", "Nature", "3840 x 2160"),
            tagged_row("Mature", "Approved", "Audio responsive", "Scene", "Anime", "3840 x 2160"),
            page=2,
        )
        filters = {"features": ["Audio responsive", "Approved"], "types": ["Video", "Scene"],
                   "genres": ["Nature", "Anime"], "resolutions": ["3840 x 2160", "Portrait 1080 x 1920"]}
        query = {"text": "sky", "sort": "year", "page": 2, "filters": filters}
        result = self.service.search(query)
        params = parse_qs(urlsplit(fetch.call_args.args[0]).query)
        self.assertEqual(params["requiredtags[]"], ["Approved", "Audio responsive", "Everyone"])
        self.assertEqual(params["browsesort"], ["trend"])
        self.assertEqual(params["days"], ["365"])
        self.assertEqual(params["p"], ["2"])
        excluded = set(params["excludedtags[]"])
        self.assertTrue({"Application", "Web", "Vehicle", "Dynamic resolution"} <= excluded)
        self.assertFalse({"Anime", "Nature", "3840 x 2160", "Portrait 1080 x 1920"} & excluded)
        self.assertEqual(result["pages"], 2)
        self.assertFalse(result["more"])
        self.assertEqual([(row["type"], row["approved"], row["resolution"]) for row in result["items"]],
                         [("scene", True, "3840 x 2160"), ("video", True, "Portrait 1080 x 1920")])
        filters["genres"].reverse()
        self.assertEqual(self.service.search(query), result)
        self.assertEqual(fetch.call_count, 1)
        filters["genres"] = ["Nature"]
        self.assertEqual(len(self.service.search(query)["items"]), 1)
        self.assertEqual(fetch.call_count, 2)
        params = parse_qs(urlsplit(fetch.call_args.args[0]).query)
        self.assertIn("Nature", params["requiredtags[]"])
        self.assertNotIn("Anime", params["excludedtags[]"])

    @mock.patch.object(workshop, "fetch")
    def test_ratings_default_to_everyone_and_never_mix_cached_pages(self, fetch):
        fetch.return_value = browse_response(
            ROW, tagged_row("Scene", "Mature"), tagged_row("Scene", "Questionable"),
            tagged_row("Web", "Everyone", "Preset"), tagged_row("Scene", "Everyone", "Asset"),
        )
        self.assertEqual(len(self.service.search({})["items"]), 1)
        result = self.service.search({"filters": {"ratings": ["Everyone", "Questionable"]}})
        self.assertEqual(len(result["items"]), 2)
        params = parse_qs(urlsplit(fetch.call_args.args[0]).query)
        self.assertIn("Mature", params["excludedtags[]"])
        self.assertNotIn("requiredtags[]", params)
        self.assertEqual(len(self.service.search({"filters": {"ratings": ["Mature"]}})["items"]), 1)
        self.assertEqual(fetch.call_count, 3)

    @mock.patch.object(workshop, "fetch")
    def test_empty_or_invalid_selections_do_not_reach_steam(self, fetch):
        for group in ("ratings", "types", "genres", "resolutions"):
            self.assertFalse(self.service.search({"filters": {group: []}})["items"])
        for filters in (None, [], {"genres": "Anime"}, {"genres": ["Scene"]}, {"features": ["HDR", "HDR"]},
                        {"types": ["Application"]}, {"ratings": [False]}, {"resolutions": [{}]},
                        {"requiredtags[]": ["Anime"]}, {"genres": ["Nature&appid=1"]}):
            with self.subTest(filters=filters), self.assertRaisesRegex(workshop.WorkshopError, "invalid"):
                self.service.search({"filters": filters})
        fetch.assert_not_called()

    @mock.patch.object(workshop, "fetch")
    def test_public_sort_modes_and_keyword_relevance(self, fetch):
        fetch.return_value = browse_response(ROW)
        for sort, days in [("day", 1), ("trend", 7), ("month", 30), ("quarter", 90),
                           ("halfYear", 180), ("year", 365)]:
            self.service.search({"text": "sky", "sort": sort})
            params = parse_qs(urlsplit(fetch.call_args.args[0]).query)
            self.assertEqual((params["browsesort"], params["days"]), (["trend"], [str(days)]))
        for sort, order in [("rated", "toprated"), ("popular", "totaluniquesubscribers"),
                            ("latest", "mostrecent"), ("updated", "lastupdated"), ("relevance", "textsearch")]:
            self.service.search({"text": "sky", "sort": sort})
            params = parse_qs(urlsplit(fetch.call_args.args[0]).query)
            self.assertEqual(params["browsesort"], [order])
            self.assertNotIn("days", params)
        self.assertEqual(fetch.call_count, 11)

    @mock.patch.object(workshop, "fetch")
    def test_item_link_uses_fixed_endpoint_and_checks_the_returned_id(self, fetch):
        link = f"https://steamcommunity.com/sharedfiles/filedetails/?id={ITEM}&searchtext=test"
        row = {**ROW, "consumer_app_id": ROW["consumer_appid"], "result": 1}
        del row["consumer_appid"]
        fetch.return_value = json.dumps({"response": {"publishedfiledetails": [row]}}).encode()
        result = self.service.search({"text": link})
        self.assertFalse(result["more"])
        self.assertEqual(result["items"][0]["id"], ITEM)
        self.assertEqual(fetch.call_args.args, (workshop.DETAILS_URL,))
        self.assertEqual(parse_qs(fetch.call_args.kwargs["data"].decode())["publishedfileids[0]"], [ITEM])
        self.assertFalse(self.service.search({"text": "1234"})["items"])

    @mock.patch.object(workshop, "fetch")
    def test_public_item_fallback_requires_matching_app_and_item(self, fetch):
        html = b"""<a onclick="SubscribeItem( '123', '431960' );" id="SubscribeItemBtn" class="btn">
                   <div class="workshopItemTitle">A &amp; B</div>
                   <div class="workshopTags"><a href="/tag">Web</a></div>"""
        fetch.side_effect = [workshop.WorkshopError("network"), html, html, html.replace(b"431960", b"99")]
        self.assertEqual(workshop.published_file("123")[0]["title"], "A & B")
        self.assertEqual(workshop.community_file("999"), [])
        self.assertEqual(workshop.community_file("123"), [])

    @mock.patch.object(workshop, "fetch")
    def test_invalid_inputs_do_not_reach_steam(self, fetch):
        for value in ("0", "0007", "18446744073709551615", "-3", 12, False, None):
            self.assertFalse(workshop.valid_id(value))
        for request in ({"page": True}, {"page": -1}, {"sort": {}}, {"sort": "subscribed"}, {"kind": "application"},
                        {"text": "https://example.com/sharedfiles/filedetails/?id=1"}):
            with self.subTest(request=request), self.assertRaisesRegex(workshop.WorkshopError, "invalid"):
                self.service.search(request)
        for url in ("http://images.steamusercontent.com/ugc/file", "https://example.com/ugc/file",
                    "https://images.steamusercontent.com@localhost/ugc/file", "file:///tmp/img"):
            self.assertEqual(workshop.preview_url(url), "")
        fetch.assert_not_called()


class LocalWorkshopTest(unittest.TestCase):
    def test_only_ready_items_in_configured_libraries_are_recognized(self):
        with tempfile.TemporaryDirectory() as directory:
            steam = Path(directory) / "steam"
            apps = steam / "SteamApps"
            apps.mkdir(parents=True)
            sources = [{"type": "steam", "path": "/missing"}, {"type": "steam", "path": str(steam)}]
            self.assertEqual(webui.installed_workshop_items(sources, [ITEM]), [])
            root = apps / "Workshop" / "Content" / "431960"
            project = root / ITEM
            project.mkdir(parents=True)
            (project / "project.json").write_text('{"type":"scene","file":"scene.json"}')
            self.assertEqual(webui.installed_workshop_items(sources, [ITEM]), [])
            (project / "scene.pkg").touch()
            self.assertEqual(webui.installed_workshop_items(sources, [ITEM, "2"]), [ITEM])
            folder = [{"type": "folder", "path": str(root)}]
            self.assertEqual(webui.installed_workshop_items(folder, [ITEM]), [ITEM])
            self.assertEqual(webui.installed_workshop_items(folder, ["42"]), [])
            other = Path(directory) / ITEM
            project.rename(other)
            self.assertEqual(webui.installed_workshop_items(
                [{"type": "folder", "path": directory}], [ITEM]), [])


class WorkshopHandlerTest(unittest.TestCase):
    def setUp(self):
        handler = webui.VividWebUIHandler.__new__(webui.VividWebUIHandler)
        handler.server = mock.Mock()
        handler.client_address = ("127.0.0.1", 50000)
        handler.headers = Message()
        handler.headers["Host"] = "127.0.0.1:8765"
        handler.headers["Origin"] = "http://127.0.0.1:8765"
        handler.headers["Content-Type"] = "application/json"
        handler._send_json = mock.Mock()
        handler._producer_state = mock.Mock(return_value=(None, {"global": {}}))
        self.handler = handler

    def post(self, action, request):
        handler = self.handler
        handler.path = "/api/workshop/" + action
        body = json.dumps(request).encode()
        del handler.headers["Content-Length"]
        handler.headers["Content-Length"] = str(len(body))
        handler.rfile = io.BytesIO(body)
        handler.do_POST()
        return handler._send_json.call_args.args

    def test_search_requires_local_same_origin_json(self):
        for header, value in (("Origin", "http://127.0.0.1:4567"), ("Host", "example.org"),
                              ("Content-Type", "text/plain")):
            previous = self.handler.headers[header]
            self.handler.headers.replace_header(header, value)
            self.assertEqual(self.post("search", {})[0], 403)
            self.handler.headers.replace_header(header, previous)
        self.assertEqual(self.post("search", {"text": "x" * 8192})[0], 400)
        self.handler.server.workshop.search.assert_not_called()
        self.handler.server.workshop.search.return_value = {"items": [], "more": False}
        self.assertEqual(self.post("search", {}), (200, {"ok": True, "items": [], "more": False}))

    def test_filter_controls_share_the_catalog_allowlist_without_a_network_request(self):
        status, result = self.post("filters", {})
        self.assertEqual(status, 200)
        self.assertEqual(result["groups"]["types"], ("Scene", "Video", "Web"))
        self.assertEqual(result["defaults"]["ratings"], ("Everyone",))
        for group, values in result["defaults"].items():
            self.assertTrue(set(values) <= set(result["groups"][group]))
        self.handler.server.workshop.search.assert_not_called()
        self.handler._producer_state.assert_not_called()

    @mock.patch.object(workshop, "fetch")
    def test_local_detection_rejects_invalid_ids_and_never_fetches_public_data(self, fetch):
        for ids in ([], [ITEM] * 33, [42], ["../123"], ["18446744073709551615"], ITEM, None):
            self.assertEqual(self.post("installed", {"ids": ids})[0], 400)
        self.handler._producer_state.assert_not_called()
        self.assertEqual(self.post("installed", {"ids": [ITEM]}), (200, {"ok": True, "ids": []}))
        self.handler._producer_state.assert_called_once()
        fetch.assert_not_called()

    def test_controller_has_no_client_or_account_operations(self):
        for action in ("setup", "status", "subscribe", "download", "unsubscribe"):
            self.assertEqual(self.post(action, {"id": ITEM})[0], 404)
        self.handler._producer_state.assert_not_called()
        self.handler.server.workshop.search.assert_not_called()
