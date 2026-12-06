"""scripts/aa-bridge-stations.py: record filtering, name and URL policy (kept equal to the C++ side), the output file, and that a bad answer never costs the existing list.
Offline: the directory's answer is a JSON file (--from-file). Run: python3 -I tests/stations_helper_test.py   (prints ALL PASSED)."""
import importlib.util
import io
import json
import os
import sys
import time
import tempfile
import unittest
from contextlib import redirect_stderr, redirect_stdout

HERE = os.path.dirname(os.path.abspath(__file__))
SPEC = importlib.util.spec_from_file_location("stations", os.path.join(HERE, "..", "scripts", "aa-bridge-stations.py"))
S = importlib.util.module_from_spec(SPEC)
SPEC.loader.exec_module(S)


def rec(name, url, codec="MP3", ok=1, **kw):
    r = {"name": name, "url": url, "url_resolved": url, "codec": codec, "lastcheckok": ok}
    r.update(kw)
    return r


def read(path):
    with open(path, encoding="utf-8") as f:
        return f.read()


class Policy(unittest.TestCase):
    def test_urls(self):
        for good in ["http://a.example/s", "https://a.example:8000/live.mp3?x=1"]:
            self.assertTrue(S.valid_url(good), good)
        for bad in ["", "file:///etc/passwd", "rtsp://a/b", "http://", "https:///x", "http://a b/", "http://a/\nb", "http://a/x|y", "/dev/x", None, 5, "http://" + "a" * 2100]:
            self.assertFalse(S.valid_url(bad), repr(bad)[:40])

    def test_names(self):
        self.assertEqual(S.clean_name("  KXYZ  |  Hits \t 101.5 "), "KXYZ Hits 101.5")
        self.assertEqual(S.clean_name("a\x00b\x7fc"), "a b c")
        self.assertEqual(S.clean_name(None), "")
        long = "é" * 100                                              # two bytes each: must be cut on a character boundary, never inside one
        cut = S.clean_name(long)
        self.assertLessEqual(len(cut.encode("utf-8")), S.MAX_NAME_BYTES)
        self.assertEqual(cut, "é" * len(cut))


class Picking(unittest.TestCase):
    def test_filters(self):
        self.assertEqual(S.pick(rec("A", "https://a.example/s")), ("A", "https://a.example/s"))
        self.assertIsNone(S.pick(rec("A", "https://a.example/s", ok=0)))                      # the directory's probe failed
        self.assertIsNone(S.pick(rec("A", "https://a.example/s", codec="OGG")))               # not decodable by the bundled plugins
        self.assertIsNotNone(S.pick(rec("A", "https://a.example/s", codec="UNKNOWN", hls=1)))  # HLS: accepted whatever it says
        self.assertIsNone(S.pick(rec("A", "ftp://a.example/s")))
        self.assertIsNone(S.pick(rec("", "https://a.example/s")))
        self.assertIsNone(S.pick(rec("|||", "https://a.example/s")))
        self.assertIsNone(S.pick("not a record"))
        self.assertIsNone(S.pick({"name": "A"}))
        r = rec("A", "http://old.example/s"); r["url_resolved"] = "https://new.example/s"
        self.assertEqual(S.pick(r)[1], "https://new.example/s")                                # the resolved URL wins
        r = rec("A", "http://old.example/s"); r["url_resolved"] = ""
        self.assertEqual(S.pick(r)[1], "http://old.example/s")

    def test_lines(self):
        rs = [rec("One", "https://1.example/s"), rec("one", "https://2.example/s"), rec("Two", "https://1.example/s"), rec("Three", "https://3.example/s", codec="AAC+"),
              rec("Four", "https://4.example/s")]
        self.assertEqual(S.to_lines(rs, 10), ["One | https://1.example/s", "Three | https://3.example/s", "Four | https://4.example/s"])   # dupes by URL and by name dropped
        self.assertEqual(len(S.to_lines(rs, 2)), 2)


GIF = b"GIF89a\x01\x00\x01\x00\x80\x00\x00\xff\x00\x00\x00\x00\x00,\x00\x00\x00\x00\x01\x00\x01\x00\x00\x02\x02D\x01\x00;"
PNG = b"\x89PNG\r\n\x1a\n" + b"x" * 20


class Exclusion(unittest.TestCase):
    def test_word_list(self):
        S.EXCLUDE[:] = list(S.DEFAULT_EXCLUDE)
        ok = rec("Jazz 88", "https://j.example/s")
        self.assertIsNotNone(S.pick(ok))
        self.assertIsNone(S.pick(rec("Infowars Network", "https://x.example/s")))                       # by name
        self.assertIsNone(S.pick(rec("Talk 1", "https://y.example/s", tags="news,talk,Conservative")))   # by tag, any case
        self.assertIsNone(S.pick(rec("Radio Z", "https://z.example/s", homepage="https://www.newsmax.com/")))   # by homepage
        self.assertIsNotNone(S.pick(rec("Conservatory Classics", "https://c.example/s")))                 # a longer word is not a match
        S.EXCLUDE.append("jazz"); self.assertIsNone(S.pick(ok)); S.EXCLUDE[:] = list(S.DEFAULT_EXCLUDE)   # the user's own words work the same way


class Logos(unittest.TestCase):
    def test_slug_matches_the_cpp_rule(self):
        self.assertEqual(S.art_slug("KUT 90.5"), "station-kut-90-5")
        self.assertEqual(S.art_slug("../x"), "station-x")
        self.assertEqual(S.art_slug(" -- "), "")
        self.assertEqual(S.art_slug("Radio \u00c9lan"), "station-radio-lan")

    def test_only_png_and_jpeg_are_kept(self):
        self.assertEqual(S.sniff(PNG), ".png")
        self.assertEqual(S.sniff(b"\xff\xd8\xff\xe0abc"), ".jpg")
        self.assertIsNone(S.sniff(b"\x00\x00\x01\x00ico")); self.assertIsNone(S.sniff(b"<svg"))

    def test_save_icons(self):
        data = {"https://a/x.png": PNG, "https://a/x.ico": b"\x00\x00\x01\x00", "https://a/x.gif": GIF}
        S.fetch_bytes = lambda url, timeout: data[url]
        with tempfile.TemporaryDirectory() as d:
            n = S.save_icons([("KUT 90.5", "https://a/x.png"), ("Ico FM", "https://a/x.ico"), ("Bad", "ftp://a/x.png"), ("", "https://a/x.png")], d, 1, time.monotonic() + 60)
            want = ["station-kut-90-5.png"]
            if S.to_png(GIF):                                   # Pillow present: the gif becomes a png too
                want.append("station-gif-fm.png")
                S.save_icons([("Gif FM", "https://a/x.gif")], d, 1, time.monotonic() + 60); n += 1
            self.assertEqual(n, len(want)); self.assertEqual(sorted(os.listdir(d)), sorted(want))
            if len(want) > 1: self.assertEqual(S.sniff(open(os.path.join(d, "station-gif-fm.png"), "rb").read()), ".png")
            S.fetch_bytes = lambda url, timeout: (_ for _ in ()).throw(AssertionError("already have it"))
            self.assertEqual(S.save_icons([("KUT 90.5", "https://a/x.png")], d, 1, time.monotonic() + 60), 0)    # no second download

    def test_logo_of(self):
        recs = [{"name": "Other", "url": "https://o/s", "favicon": "https://o/f.png"}, {"name": "KUT 90.5", "url": "https://k/s", "url_resolved": "https://k/r", "favicon": "https://k/f.png"}]
        self.assertEqual(S.logo_of(recs, "x", "https://k/r"), "https://k/f.png")
        self.assertEqual(S.logo_of(recs, "kut 90.5", "https://other"), "https://k/f.png")
        self.assertIsNone(S.logo_of(recs, "nope", "https://nope")); self.assertIsNone(S.logo_of("junk", "a", "https://a"))


class Command(unittest.TestCase):
    def run_main(self, args):
        o, e = io.StringIO(), io.StringIO()
        with redirect_stdout(o), redirect_stderr(e):
            code = S.main(args)
        return code, o.getvalue(), e.getvalue()

    def setUp(self):
        self.d = tempfile.TemporaryDirectory()
        self.out = os.path.join(self.d.name, "sub", "stations.nearby")
        self.src = os.path.join(self.d.name, "answer.json")

    def tearDown(self):
        self.d.cleanup()

    def answer(self, obj):
        with open(self.src, "w") as f:
            f.write(obj if isinstance(obj, str) else json.dumps(obj))

    def test_writes_and_replaces_atomically(self):
        self.answer([rec("A", "https://a.example/s"), rec("B", "http://b.example/s")])
        code, out, _ = self.run_main(["--conf", "/nonexistent", "--country", "us", "--from-file", self.src, "--out", self.out])
        self.assertEqual(code, 0, out)
        text = read(self.out)
        self.assertIn("A | https://a.example/s\nB | http://b.example/s\n", text)
        self.assertTrue(text.startswith("#"))
        self.assertEqual(os.listdir(os.path.dirname(self.out)), ["stations.nearby"])           # no temp file left over
        self.assertEqual(oct(os.stat(self.out).st_mode & 0o777), "0o644")

    def test_failures_keep_the_old_list(self):
        os.makedirs(os.path.dirname(self.out))
        with open(self.out, "w") as f:
            f.write("Old | https://old.example/s\n")
        for body, want in [([rec("X", "file:///etc/passwd"), rec("Y", "https://y.example/s", ok=0)], 3), ("not json", 1), ({"not": "a list"}, 1), ([], 3)]:
            self.answer(body)
            code, _, err = self.run_main(["--conf", "/nonexistent", "--region", "Texas", "--from-file", self.src, "--out", self.out])
            self.assertEqual(code, want, err)
            self.assertEqual(read(self.out), "Old | https://old.example/s\n")
        code, _, _ = self.run_main(["--conf", "/nonexistent", "--region", "Texas", "--from-file", os.path.join(self.d.name, "missing.json"), "--out", self.out])
        self.assertEqual(code, 1)

    def test_arguments(self):
        self.answer([rec("A", "https://a.example/s")])
        self.assertEqual(self.run_main(["--conf", "/nonexistent", "--from-file", self.src, "--out", self.out])[0], 2)                 # nothing to search for
        self.assertEqual(self.run_main(["--conf", "/nonexistent", "--country", "USA", "--from-file", self.src, "--out", self.out])[0], 2)
        self.assertFalse(os.path.exists(self.out))

    def test_config_supplies_the_search_and_the_output(self):
        conf = os.path.join(self.d.name, "aa.conf")
        with open(conf, "w") as f:
            f.write("# c\nradio_region=Texas\nradio_nearby=%s\nother=1\n" % self.out)
        self.answer([rec("A", "https://a.example/s")])
        code, _, err = self.run_main(["--conf", conf, "--from-file", self.src])
        self.assertEqual(code, 0, err)
        self.assertTrue(os.path.exists(self.out))

    def test_query_is_only_what_was_asked(self):
        q = S.query("us", "New York", "jazz fm", 40)
        self.assertTrue(q.startswith("/json/stations/search?"))
        for part in ["countrycode=US", "state=New+York", "name=jazz+fm", "hidebroken=true"]:
            self.assertIn(part, q)
        self.assertNotIn("lat", q)
        self.assertNotIn("geo", q)


if __name__ == "__main__":
    r = unittest.main(exit=False, verbosity=0).result
    print("ALL PASSED" if r.wasSuccessful() else "FAILED")
    sys.exit(0 if r.wasSuccessful() else 1)
