// designElectronics — Fritzing parts (.fzpz / .fzp): read a community part's
// breadboard artwork and connectors, then either add it as a new part or lend
// its look to a part that already has a simulation model ("skin").
//
// Everything is converted to the app's own vector primitives on import, so a
// design that uses the artwork stays self-contained (no SVG renderer needed to
// open it). Supported SVG: paths, basic shapes, groups, transforms, <use>,
// CSS classes, gradients (as their average colour) and simple text; embedded
// bitmaps, masks, clip paths and filters are skipped.
#pragma once
#include <map>
#include <set>
#include <string>
#include <vector>

#include "partlib.h"

struct FzConnector {
    std::string id, name, description;
    Vec2 bb;              // breadboard position (mils, artwork coordinates)
    bool hasBB = false;
};

struct FzPart {
    std::string file;      // file name it came from
    std::string moduleId, title, author, description, url, label = "U";
    std::vector<FzConnector> conns;
    std::vector<std::vector<std::string>> buses;  // connector ids joined inside the part
    std::vector<Prim> bbGfx;
    std::vector<std::string> warnings;            // what could not be converted
};

// path: a .fzpz archive, or a .fzp file next to Fritzing's svg/ folders.
bool loadFritzingPart(const std::string& path, FzPart& out, std::string* err);
// files: name -> contents (the members of a .fzpz).
bool parseFritzingPart(const std::map<std::string, std::string>& files, FzPart& out, std::string* err);

// A new part with the artwork as its breadboard look and a plain box symbol in
// the schematic (no simulation, no PCB footprint).
PartDef fritzingPartDef(const FzPart& fz);

// The artwork as a look for `base`: its connectors are matched to base's pins by
// name and position (the artwork may be turned by quarter turns). False when too
// few pins match; `report` says what matched and what didn't.
bool makeFritzingSkin(const FzPart& fz, const PartDef& base, PartSkin& out, std::string* report);

// ---- building blocks (exposed for tests) ----
bool unzipArchive(const std::string& data, std::map<std::string, std::string>& files, std::string* err);
bool inflateRaw(const std::string& in, std::string& out);
// Converts an SVG drawing to primitives in mils; also returns the bounds of the
// elements whose ids are in `ids` (connector positions).
std::vector<Prim> svgToPrims(const std::string& svg, const std::set<std::string>& ids, std::map<std::string, Rect>& idBounds,
                             std::vector<std::string>* warnings = nullptr);
