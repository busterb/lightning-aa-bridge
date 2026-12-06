// Station lists and the radio config keys: the line format, what is refused, merging, and that what scripts/aa-bridge-stations.py writes is what the bridge reads.
// Pure header code (no GStreamer). Built by CMake as radio-stations-test; prints ALL PASSED.
#include <cstdio>
#include <fstream>
#include <string>
#include "../src/Config.h"
#include "../src/radio/Stations.h"
using namespace radio;
static int fails = 0;
#define CHECK(c) do { if (!(c)) { std::printf("FAIL line %d: %s\n", __LINE__, #c); ++fails; } } while (0)
static void put(const std::string& p, const std::string& s) { std::ofstream f(p, std::ios::binary); f << s; }

int main() {
    // URL policy (the same table as tests/stations_helper_test.py)
    for (const char* u : {"http://a.example/s", "https://a.example:8000/live.mp3?x=1"}) CHECK(validStreamUrl(u));
    for (const char* u : {"", "file:///etc/passwd", "rtsp://a/b", "http://", "https:///x", "http://a b/", "http://a/\nb", "http://a/x|y", "/dev/x"}) CHECK(!validStreamUrl(u));
    CHECK(!validStreamUrl("http://" + std::string(2100, 'a')));

    // parsing: names, comments, CRLF, blank lines, a bare URL named after its host
    {
        auto v = parseStations("# my stations\r\nKXYZ Hits | https://a.example/live\r\n\r\n   Jazz   24 |http://b.example:8000/j.mp3  \n  https://c.example/x?y=1  \n#| http://nope.example/\n");
        CHECK(v.size() == 3);
        CHECK(v.size() == 3 && v[0].name == "KXYZ Hits" && v[0].url == "https://a.example/live");
        CHECK(v.size() == 3 && v[1].name == "Jazz 24" && v[1].url == "http://b.example:8000/j.mp3");
        CHECK(v.size() == 3 && v[2].name == "c.example" && v[2].url == "https://c.example/x?y=1");
    }
    // what is refused: bad URLs, an empty URL, duplicates (by URL), control characters in names, junk
    {
        auto v = parseStations("A | file:///etc/passwd\nB | \nC | https://c.example/s\nD | https://c.example/s\nE\x01\x7f F | https://e.example/s\n| https://g.example/s\nnot a url at all\nH | ftp://h.example/s\n");
        CHECK(v.size() == 3);
        CHECK(v.size() == 3 && v[0].name == "C" && v[1].name == "E F" && v[2].name == "g.example");
    }
    // a long name is cut on a UTF-8 character boundary, a long list is capped
    {
        std::string two; for (int i = 0; i < 100; ++i) two += "\xc3\xa9";                 // 100 x e-acute, 2 bytes each
        auto v = parseStations(two + " | https://a.example/s\n");
        CHECK(v.size() == 1 && v[0].name.size() <= kMaxNameBytes && v[0].name.size() % 2 == 0);
        std::string many; for (int i = 0; i < 700; ++i) many += "S" + std::to_string(i) + " | https://h" + std::to_string(i) + ".example/s\n";
        CHECK(parseStations(many).size() == kMaxStations);
        CHECK(parseStations(many, 5).size() == 5);
    }
    // merging: the first list wins, duplicates by URL are dropped, the cap holds
    {
        auto a = parseStations("A | https://1.example/s\nB | https://2.example/s\n"), b = parseStations("B2 | https://2.example/s\nC | https://3.example/s\n");
        auto m = mergeStations(a, b);
        CHECK(m.size() == 3 && m[1].name == "B" && m[2].name == "C");
        CHECK(mergeStations(a, b, 2).size() == 2);
    }
    // files: missing = empty list; the formatted line reads back as itself
    {
        CHECK(loadStations("/nonexistent/stations.conf").empty());
        Station s{"KXYZ Hits", "https://a.example/live"};
        auto v = parseStations(formatStation(s) + "\n"); CHECK(v.size() == 1 && v[0].name == s.name && v[0].url == s.url);
        put("/tmp/radio-stations-test.conf", "One | https://1.example/s\nTwo | https://2.example/s\n");
        CHECK(loadStations("/tmp/radio-stations-test.conf").size() == 2);
        std::remove("/tmp/radio-stations-test.conf");
    }
    // what scripts/aa-bridge-stations.py wrote in a real run (a sample of its output): every line reads
    {
        auto v = parseStations("# written by aa-bridge-stations.py from the Radio Browser directory; replaced on every Nearby lookup\n"
                               "Classic Vinyl HD | https://icecast.walmradio.com:8443/classic\n101 SMOOTH JAZZ | http://jking.cdnstream1.com/b22139_128mp3\n"
                               "Fox News Radio | https://live.amperwave.net/direct/foxnewsradio-foxnewsradioaac-imc?source=fnr.web\nSomaFM Groove Salad (128k MP3) | https://ice2.somafm.com/groovesalad-128-mp3\n");
        CHECK(v.size() == 4 && v[2].url.find("?source=fnr.web") != std::string::npos && v[3].name == "SomaFM Groove Salad (128k MP3)");
    }
    // config keys: off by default, paths and region read from the file
    {
        Config d; CHECK(!d.radio_enable && d.radio_country.empty() && d.radio_region.empty() && !d.radio_stations.empty() && !d.radio_nearby.empty());
        put("/tmp/radio-stations-test-cfg.conf", "radio_enable=1\nradio_stations=/x/s.conf\nradio_nearby=/x/n\nradio_country=US\nradio_region=Texas\n");
        Config c = Config::load("/tmp/radio-stations-test-cfg.conf");
        CHECK(c.radio_enable && c.radio_stations == "/x/s.conf" && c.radio_nearby == "/x/n" && c.radio_country == "US" && c.radio_region == "Texas");
        std::remove("/tmp/radio-stations-test-cfg.conf");
    }
    std::printf(fails ? "FAILED: %d\n" : "ALL PASSED\n", fails);
    return fails ? 1 : 0;
}
