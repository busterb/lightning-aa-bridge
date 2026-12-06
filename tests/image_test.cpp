// Image loader: PNG alpha decode, fit scaling (alpha kept, colour not darkened by transparent pixels), station slugs, art() from a directory (hit, miss, path escape).
#include <cassert>
#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <unistd.h>
#include "../src/ui/Image.h"
using namespace ui;
static const unsigned char kPng[] = {137,80,78,71,13,10,26,10,0,0,0,13,73,72,68,82,0,0,0,4,0,0,0,4,8,6,0,0,0,169,241,158,126,0,0,0,19,73,68,65,84,120,156,99,248,207,192,240,31,132,25,96,128,116,1,0,94,2,15,241,100,246,126,124,0,0,0,0,73,69,78,68,174,66,96,130};   // 4x4: left half opaque red, right half transparent
int main() {
    Bitmap b = decodeImage(kPng, sizeof kPng);
    assert(b.w == 4 && b.h == 4 && b.rgba[3] == 255 && b.rgba[3 * 4 + 3] == 0);
    assert(decodeImage(kPng, 20).w == 0 && decodeImage(nullptr, 0).w == 0);          // truncated / empty
    Bitmap s = scaleFit(b, 2, 8);                                                    // 4x4 into 2x8 -> 2x2
    assert(s.w == 2 && s.h == 2);
    assert(s.rgba[0] == 255 && s.rgba[1] == 0 && s.rgba[3] == 255 && s.rgba[4 + 3] == 0);
    Bitmap h = scaleFit(b, 1, 1);                                                    // half transparent: alpha ~128, colour still pure red
    assert(h.w == 1 && h.rgba[0] == 255 && h.rgba[3] >= 127 && h.rgba[3] <= 128);
    assert(stationArtName("KUT 90.5") == "station-kut-90-5" && stationArtName(" -- ") == "" && stationArtName("../x") == "station-x");
    char dir[] = "/tmp/imgtestXXXXXX"; assert(mkdtemp(dir));
    { std::ofstream f(std::string(dir) + "/truck.png", std::ios::binary); f.write((const char*)kPng, sizeof kPng); }
    assert(art("truck", 8, 8) == nullptr);                                           // no dir set yet
    setArtDir(dir);
    const Bitmap* t = art("truck", 2, 2); assert(t && t->w == 2);
    assert(art("nope", 2, 2) == nullptr && art("../truck", 2, 2) == nullptr);
    std::remove((std::string(dir) + "/truck.png").c_str()); rmdir(dir);
    puts("image_test ok");
}
