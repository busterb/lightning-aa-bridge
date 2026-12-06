#pragma once
// Bitmap art loaded at run time: PNG (with alpha) or JPEG files from one directory (config art_dir), decoded with stb_image, scaled to fit, cached.
// A missing or bad file is simply "no art": callers keep drawing what they drew before. Files are read once per size; add new art, then restart aa-bridge.
//   truck.png          overhead truck for the Vehicle tab (nose up, about 0.48 wide : 1 long, transparent background)
//   station-<slug>.png icon for a radio station; <slug> = the station name lowercased, runs of non-alphanumerics -> "-" (KUT 90.5 -> station-kut-90-5.png)
#include <cstddef>
#include <string>
#include "Placeholder.h"   // Bitmap

namespace ui {

Bitmap decodeImage(const unsigned char* data, size_t n);              // empty Bitmap (w==0) when not PNG/JPEG, over 4096 px a side, or corrupt
Bitmap scaleFit(const Bitmap& src, int maxw, int maxh);                // aspect kept, alpha kept (premultiplied averaging); never enlarged beyond maxw x maxh
std::string stationArtName(const std::string& station);               // "station-<slug>"; "" when the name has no letters or digits

void setArtDir(const std::string& dir);
// Art `name` (file <art_dir>/<name>.png or .jpg) fitted into maxw x maxh, or nullptr when there is none. The pointer is valid until the next call.
const Bitmap* art(const std::string& name, int maxw, int maxh);

}  // namespace ui
