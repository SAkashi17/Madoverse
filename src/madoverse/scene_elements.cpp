#include "madoverse/scene_elements.hpp"

#include "madoverse/http.hpp"

#include <algorithm>
#include <cmath>
#include <iomanip>
#include <sstream>

namespace madoverse {

ListedItem* ScenePlan::item(const std::string& id) {
    for (auto& i : items)
        if (i.id == id) return &i;
    return nullptr;
}

double elementGainDb(double baseDb, double areaRatio, double distanceM) {
    const double size = 10 * std::log10(std::clamp(areaRatio / 0.3, 0.01, 1.0));
    const double far = -6 * std::log2(std::clamp(distanceM / 30, 1.0, 32.0));
    return std::clamp(baseDb + size + far, -45.0, -8.0);
}

ScenePlan planScene(const ElementSummaries& e, double farthestLayerM) {
    ScenePlan p;
    auto at = [&](SceneElement x) -> const ElementSummary& { return e[size_t(x)]; };
    for (int k = 0; k < kSceneElements; ++k) {
        const SceneElement x = SceneElement(k);
        const ElementSummary& s = at(x);
        if (!s.present()) continue;
        ListedItem item;
        item.id = toString(x);
        item.kind = "detected";
        item.summary = s;
        item.enabled = s.confident();
        if (!item.enabled) item.note = "low confidence: off until switched on";
        if (x == SceneElement::movers) {
            item.enabled = false;
            item.candidates.push_back("video_patch");
            item.note = "people, animals and vehicles are not moved; a partial video could be";
        }
        if (x == SceneElement::waterfall || x == SceneElement::fire) item.candidates.push_back("video_patch");
        p.items.push_back(item);
    }
    const ElementSummary &sky = at(SceneElement::sky), &sea = at(SceneElement::sea), &beach = at(SceneElement::beach), &trees = at(SceneElement::trees),
                         &mountain = at(SceneElement::mountain), &town = at(SceneElement::town);
    if (sky.present()) {
        p.skyDrift = true;
        p.skyDriftEnabled = sky.confident();
        p.item("sky")->motion.push_back("clouds");
    }
    if (town.present()) {
        p.lightDrift = true;
        p.lightDriftEnabled = town.confident();
        p.item("town")->motion.push_back("daylight");
    }
    if (mountain.present()) {
        p.mist = true;
        ListedItem mist;
        mist.id = "mist";
        mist.kind = "derived";
        mist.from = {"mountain"};
        mist.motion = {"haze"};
        mist.note = "a candidate: haze is not detected in phase 1";
        p.items.push_back(mist);
    }
    // Birds where birds are likely (SPEC 5.9): over the sea or a beach, a forest, or mountains,
    // when there is sky to fly in.
    const bool seaside = sea.present() || beach.present(), forest = trees.areaRatio >= 0.05;
    if (sky.areaRatio >= 0.05 && (seaside || forest || mountain.present())) {
        p.birds.wanted = true;
        const bool habitat = seaside ? (sea.confident() || beach.confident()) : forest ? trees.confident() : mountain.confident();
        p.birds.enabled = sky.confident() && habitat;
        p.birds.count = 4 + int(std::lround(4 * std::min(1.0, sky.areaRatio / 0.3)));
        p.birds.nearM = std::clamp(0.5 * farthestLayerM, 8.0, 150.0);
        p.birds.farM = std::max(p.birds.nearM + 10, std::clamp(1.5 * farthestLayerM, 20.0, 300.0));
        ListedItem birds;
        birds.id = "birds";
        birds.kind = "derived";
        birds.from = seaside ? std::vector<std::string>{sea.present() ? "sea" : "beach", "sky"}
                             : std::vector<std::string>{forest ? "trees" : "mountain", "sky"};
        birds.enabled = p.birds.enabled;
        birds.motion = {"birds"};
        p.items.push_back(birds);
        PlannedPoint calls;
        calls.id = "bird_calls";
        calls.item = "birds";
        calls.tag = seaside ? "gull" : "songbird";
        calls.variants = seaside ? 3 : 4;
        calls.linkEffect = "birds";
        calls.gainDb = seaside ? -24 : -26;
        calls.intervalMinS = seaside ? 6 : 4;
        calls.intervalMaxS = seaside ? 18 : 12;
        calls.enabled = p.birds.enabled;
        p.points.push_back(calls);
    }
    // Beds: the two loudest-looking sources of a steady sound.
    struct Candidate {
        std::string item, tag;
        ElementSummary s;
        double base, wind, weight;
    };
    std::vector<Candidate> candidates;
    auto add = [&](SceneElement x, const std::string& tag, double base, double wind, double weight) {
        if (at(x).present()) candidates.push_back({toString(x), tag, at(x), base, wind, weight});
    };
    add(SceneElement::sea, "sea", -14, 3, 1.2);
    add(SceneElement::lake, "lake", -18, 2, 1.0);
    add(SceneElement::river, "river", -16, 2, 1.1);
    add(SceneElement::waterfall, "waterfall", -12, 0, 1.3);
    {
        // Trees and plants rustle together; the bed belongs to the larger.
        const ElementSummary& plants = at(SceneElement::plants);
        if (trees.present() || plants.present()) {
            ElementSummary s = trees.areaRatio >= plants.areaRatio ? trees : plants;
            s.areaRatio = trees.areaRatio + plants.areaRatio;
            candidates.push_back({trees.areaRatio >= plants.areaRatio ? "trees" : "plants", "leaves", s, -18, 6, 0.9});
        }
    }
    add(SceneElement::town, "town", -20, 0, 0.8);
    add(SceneElement::fire, "fire", -16, 0, 1.0);
    std::stable_sort(candidates.begin(), candidates.end(),
                     [](const Candidate& a, const Candidate& b) { return a.s.areaRatio * a.s.confidence * a.weight > b.s.areaRatio * b.s.confidence * b.weight; });
    for (const auto& c : candidates) {
        if (p.beds.size() == 2) break;
        PlannedBed bed;
        bed.id = c.tag + "_bed";
        bed.item = c.item;
        bed.tag = c.tag == "sea" ? "sea" : c.tag;
        bed.gainDb = elementGainDb(c.base, c.s.areaRatio, c.s.distanceM);
        bed.windGainDb = c.wind;
        bed.enabled = p.item(c.item)->enabled;
        p.beds.push_back(bed);
    }
    const bool anyBed = std::any_of(p.beds.begin(), p.beds.end(), [](const PlannedBed& b) { return b.enabled; });
    if (!anyBed && p.beds.size() < 2 && (sky.present() || mountain.present())) {
        // Open country with nothing else to hear: the wind (SPEC 5.9: the sky's sound is the wind's).
        PlannedBed bed;
        bed.id = "wind_bed";
        bed.item = sky.present() ? "sky" : "mountain";
        bed.tag = "wind";
        bed.gainDb = -26;
        bed.windGainDb = 6;
        bed.enabled = p.item(bed.item)->enabled;
        p.beds.push_back(bed);
    }
    // Point sources fixed in the scene.
    if (sea.present()) {
        PlannedPoint waves;
        waves.id = "waves";
        waves.item = "sea";
        waves.tag = "wave_crash";
        waves.variants = 2;
        waves.azimuthDeg = sea.azimuthDeg;
        waves.elevationDeg = sea.elevationDeg;
        waves.distanceM = sea.distanceM;
        waves.gainDb = elementGainDb(-20, sea.areaRatio, sea.distanceM);
        waves.intervalMinS = 7;
        waves.intervalMaxS = 16;
        waves.enabled = sea.confident();
        p.points.push_back(waves);
    }
    if (town.present()) {
        PlannedPoint bell;
        bell.id = "bell";
        bell.item = "town";
        bell.tag = "bell";
        bell.azimuthDeg = town.azimuthDeg;
        bell.elevationDeg = town.elevationDeg;
        bell.distanceM = std::max(town.distanceM, 200.0); // a bell is heard from beyond the view
        bell.gainDb = -28;
        bell.intervalMinS = 60;
        bell.intervalMaxS = 180;
        bell.enabled = town.confident();
        p.points.push_back(bell);
    }
    for (const auto& b : p.beds) p.item(b.item)->sound.push_back(b.id);
    for (const auto& s : p.points) p.item(s.item)->sound.push_back(s.id);
    return p;
}

std::string sceneItemsJson(const std::vector<ListedItem>& items) {
    std::ostringstream o;
    o << std::setprecision(6) << '[';
    auto list = [&](const std::vector<std::string>& v) {
        o << '[';
        for (size_t i = 0; i < v.size(); ++i) o << (i ? "," : "") << jsonQuote(v[i]);
        o << ']';
    };
    for (size_t i = 0; i < items.size(); ++i) {
        const ListedItem& it = items[i];
        o << (i ? "," : "") << "{\"id\":" << jsonQuote(it.id) << ",\"kind\":" << jsonQuote(it.kind) << ",\"enabled\":" << (it.enabled ? "true" : "false");
        if (it.kind == "detected")
            o << ",\"area_ratio\":" << it.summary.areaRatio << ",\"confidence\":" << it.summary.confidence << ",\"azimuth_deg\":" << it.summary.azimuthDeg
              << ",\"elevation_deg\":" << it.summary.elevationDeg << ",\"distance_m\":" << it.summary.distanceM;
        else {
            o << ",\"from\":";
            list(it.from);
        }
        o << ",\"motion\":";
        list(it.motion);
        o << ",\"sound\":";
        list(it.sound);
        o << ",\"candidates\":";
        list(it.candidates);
        o << ",\"note\":" << jsonQuote(it.note) << '}';
    }
    o << ']';
    return o.str();
}

} // namespace madoverse
