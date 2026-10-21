#pragma once

// From detected scene elements to motion and sound (SPEC 5.9 phase 1, F51): the confirmation list
// (one row per element or derived item, each switchable On/Off; low confidence starts Off) and the
// rules of the table "要素から動きと音への対応". The import places the per-layer effects (water,
// sway, cloud shadow) itself, since they need the layers' masks; everything else is decided here.
#include "madoverse/segmentation.hpp"

#include <array>
#include <string>
#include <vector>

namespace madoverse {

constexpr double kElementMinArea = 0.005;       // listed from 0.5 % of the picture
constexpr double kElementMinConfidence = 0.6;   // below: listed but Off (SPEC 5.9 step 6)

struct ElementSummary {
    double areaRatio = 0, confidence = 0;       // share of the picture (probability > 0.5), mean probability there
    double azimuthDeg = 0, elevationDeg = 0;    // W direction of its centre from the reference eye (-Z 0, +X +90)
    double distanceM = 0;                       // median depth (the sky: 1000)
    bool present() const { return areaRatio >= kElementMinArea; }
    bool confident() const { return present() && confidence >= kElementMinConfidence; }
};
using ElementSummaries = std::array<ElementSummary, kSceneElements>;

struct ListedItem {
    std::string id;                             // the element's name, or birds / mist
    std::string kind;                           // detected | derived
    std::vector<std::string> from;              // derived: the elements it comes from
    ElementSummary summary;                     // detected: the element's numbers
    bool enabled = false;
    std::vector<std::string> motion, sound;     // effect ids in motion.json, source ids in sound.json
    std::vector<std::string> candidates;        // e.g. video_patch (a partial video would suit it)
    std::string note;
};

struct PlannedBed {
    std::string id, item, tag;                  // sound.json id, list item, library tag
    double gainDb = -20, windGainDb = 0;
    bool enabled = true;
};
struct PlannedPoint {
    std::string id, item, tag, linkEffect;
    int variants = 1;                           // library sounds to vary between
    double azimuthDeg = 0, elevationDeg = 0, distanceM = 30, gainDb = -20;
    double intervalMinS = 8, intervalMaxS = 25;
    bool enabled = true;
};
struct PlannedBirds {
    bool wanted = false, enabled = false;
    int count = 6;
    double nearM = 15, farM = 60;
    std::string kind = "birds";
};

struct ScenePlan {
    std::vector<ListedItem> items;
    PlannedBirds birds;                         // a particles effect "birds"
    bool skyDrift = false, skyDriftEnabled = false;
    bool lightDrift = false, lightDriftEnabled = false;
    bool mist = false;                          // a candidate (Off): no class detects haze
    std::vector<PlannedBed> beds;               // at most two
    std::vector<PlannedPoint> points;
    ListedItem* item(const std::string& id);
};

// farthestLayerM: the depth of the farthest finite layer (birds fly around it).
ScenePlan planScene(const ElementSummaries& elements, double farthestLayerM);

// Loudness from the element's size and distance (SPEC 5.9 "音量と定位"): base dB at 30 % of the
// picture within 30 m, -10 dB per tenfold smaller, -6 dB per doubling of distance beyond 30 m.
double elementGainDb(double baseDb, double areaRatio, double distanceM);

// The list as JSON (report and Studio).
std::string sceneItemsJson(const std::vector<ListedItem>& items);

} // namespace madoverse
