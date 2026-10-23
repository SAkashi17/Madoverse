// Which display shows which surface (display_map.hpp).
#include "madoverse/display_map.hpp"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <iomanip>
#include <sstream>
#include <stdexcept>

namespace madoverse {
namespace {

std::string quote(const std::string& s) {
    std::ostringstream out;
    out << '"';
    for (unsigned char c : s) {
        if (c == '"' || c == '\\') out << '\\' << c;
        else if (c < 0x20) out << "\\u" << std::hex << std::setw(4) << std::setfill('0') << int(c) << std::dec;
        else out << c;
    }
    out << '"';
    return out.str();
}

std::string upper(std::string s) {
    for (char& c : s) c = char(std::toupper(static_cast<unsigned char>(c)));
    return s;
}

// The display as people know it: its name, else what the selector says.
std::string displayLabel(const OutputStatus& o) {
    if (o.display && !o.display->name.empty()) return o.display->name;
    return describeSelector(o.selector);
}

} // namespace

std::vector<DisplaySelector> presentationPlan(const Screens& screens) {
    if (!screens.displays.empty()) return screens.displays;
    return {{screens.anchorSurfaceId, "builtin", ""}};
}

bool defaultPresentationPlan(const Screens& screens) { return screens.displays.empty(); }

bool displayMatches(const DisplaySelector& s, const DisplayInfo& d) {
    if (s.kind == "builtin") return d.builtin;
    if (s.kind == "uuid") return !d.uuid.empty() && upper(s.value) == upper(d.uuid);
    if (s.kind == "name") return s.value == d.name;
    return false;
}

std::string describeSelector(const DisplaySelector& s) {
    if (s.kind == "builtin") return "内蔵ディスプレイ";
    if (s.kind == "uuid") return "UUID " + s.value + " のディスプレイ";
    return "「" + s.value + "」";
}

std::vector<OutputStatus> resolveOutputs(const std::vector<DisplaySelector>& plan, const std::vector<DisplayInfo>& displays) {
    std::vector<OutputStatus> out;
    std::vector<uint32_t> used;
    for (const auto& s : plan) {
        OutputStatus o;
        o.selector = s;
        std::vector<const DisplayInfo*> found;
        for (const auto& d : displays)
            if (displayMatches(s, d)) found.push_back(&d);
        if (found.empty()) {
            o.state = "missing";
            o.reason = "面" + s.surfaceId + "の表示先（" + describeSelector(s) + "）がつながっていません";
        } else if (found.size() > 1) {
            o.state = "ambiguous";
            o.reason = "面" + s.surfaceId + "の表示先（" + describeSelector(s) + "）が" + std::to_string(found.size()) +
                       "台あります。UUIDで指定してください";
        } else if (std::find(used.begin(), used.end(), found.front()->id) != used.end()) {
            o.state = "taken";
            o.display = *found.front();
            o.reason = "面" + s.surfaceId + "の表示先（" + describeSelector(s) + "）は別の面を表示しています";
        } else {
            o.state = "shown";
            o.display = *found.front();
            used.push_back(found.front()->id);
        }
        out.push_back(std::move(o));
    }
    const int primary = primaryOutput(out);
    if (primary >= 0) out[size_t(primary)].primary = true;
    return out;
}

int primaryOutput(const std::vector<OutputStatus>& outputs) {
    for (size_t i = 0; i < outputs.size(); ++i)
        if (outputs[i].shown() && outputs[i].display->builtin) return int(i);
    for (size_t i = 0; i < outputs.size(); ++i)
        if (outputs[i].shown()) return int(i);
    return -1;
}

std::string missingDisplaysReason(const std::vector<OutputStatus>& outputs) {
    std::string out;
    for (const auto& o : outputs)
        if (!o.shown()) out += (out.empty() ? "" : "。") + o.reason;
    return out;
}

std::vector<DisplayEvent> displayEvents(const std::vector<OutputStatus>& before, const std::vector<OutputStatus>& after) {
    std::vector<DisplayEvent> events;
    for (const auto& a : after) {
        const OutputStatus* b = nullptr;
        for (const auto& o : before)
            if (o.selector.surfaceId == a.selector.surfaceId) b = &o;
        const std::string from = b ? b->state : "none";
        const bool sameDisplay = b && b->display && a.display && b->display->id == a.display->id;
        if (b && from == a.state && (sameDisplay || !a.shown())) continue;
        DisplayEvent e;
        e.surfaceId = a.selector.surfaceId;
        e.from = from;
        e.to = a.state;
        e.display = !a.display && b && b->display ? displayLabel(*b) : displayLabel(a); // a display that went: its name
        if (a.shown()) e.text = "面" + e.surfaceId + "を" + e.display + "に表示します";
        else if (from == "shown") e.text = "面" + e.surfaceId + "の表示先（" + displayLabel(*b) + "）が外れました。残りの面で続けます";
        else e.text = a.reason;
        events.push_back(std::move(e));
    }
    for (const auto& b : before) {
        bool kept = false;
        for (const auto& a : after) kept = kept || a.selector.surfaceId == b.selector.surfaceId;
        if (!kept && b.shown()) events.push_back({b.selector.surfaceId, "shown", "none", displayLabel(b), "面" + b.selector.surfaceId + "の表示を閉じます"});
    }
    return events;
}

std::string displayInfoJson(const DisplayInfo& d) {
    std::ostringstream out;
    out << std::setprecision(10);
    out << "{\"id\":" << d.id << ",\"uuid\":" << quote(d.uuid) << ",\"name\":" << quote(d.name) << ",\"builtin\":" << (d.builtin ? "true" : "false")
        << ",\"main\":" << (d.main ? "true" : "false") << ",\"origin_pt\":[" << d.x << ',' << d.y << "],\"size_pt\":[" << d.pointWidth << ','
        << d.pointHeight << "],\"size_px\":[" << d.pixelWidth << ',' << d.pixelHeight << "],\"safe_area_top_pt\":" << d.safeAreaTopPt
        << ",\"refresh_hz\":" << d.refreshHz << ",\"os_size_mm\":[" << d.physicalWidthMm << ',' << d.physicalHeightMm << "]}";
    return out.str();
}

std::string displayListJson(const std::vector<DisplayInfo>& displays) {
    std::string out = "{\"displays\":[";
    for (size_t i = 0; i < displays.size(); ++i) out += (i ? ",\n  " : "\n  ") + displayInfoJson(displays[i]);
    return out + "\n]}\n";
}

std::vector<DisplayInfo> parseDisplayList(const Json& root) {
    auto bad = [](const std::string& what) { throw std::runtime_error("display list: " + what); };
    const Json* list = root.isObject() ? root.find("displays") : nullptr;
    if (!list || !list->isArray()) bad("expected {\"displays\": [...]}");
    std::vector<DisplayInfo> out;
    for (const auto& item : list->items()) {
        if (!item.isObject()) bad("a display must be an object");
        DisplayInfo d;
        auto number = [&](const char* key, double fallback) {
            const Json* v = item.find(key);
            if (!v) return fallback;
            if (!v->isNumber()) bad(std::string(key) + " must be a number");
            return v->number();
        };
        auto pair = [&](const char* key, double& a, double& b) {
            const Json* v = item.find(key);
            if (!v) return;
            if (!v->isArray() || v->items().size() != 2 || !v->items()[0].isNumber() || !v->items()[1].isNumber())
                bad(std::string(key) + " must be [number, number]");
            a = v->items()[0].number();
            b = v->items()[1].number();
        };
        auto text = [&](const char* key) {
            const Json* v = item.find(key);
            if (!v) return std::string();
            if (!v->isString()) bad(std::string(key) + " must be a string");
            return v->string();
        };
        auto flag = [&](const char* key) {
            const Json* v = item.find(key);
            if (!v) return false;
            if (!v->isBool()) bad(std::string(key) + " must be true or false");
            return v->boolean();
        };
        const double id = number("id", 0);
        if (id < 0 || id > 4294967295.0 || std::floor(id) != id) bad("id must be a display number");
        d.id = uint32_t(id);
        d.uuid = text("uuid");
        d.name = text("name");
        d.builtin = flag("builtin");
        d.main = flag("main");
        pair("origin_pt", d.x, d.y);
        pair("size_pt", d.pointWidth, d.pointHeight);
        double pw = 0, ph = 0;
        pair("size_px", pw, ph);
        d.pixelWidth = int(pw);
        d.pixelHeight = int(ph);
        d.safeAreaTopPt = number("safe_area_top_pt", 0);
        d.refreshHz = number("refresh_hz", 60);
        pair("os_size_mm", d.physicalWidthMm, d.physicalHeightMm);
        if (!(d.pointWidth > 0 && d.pointHeight > 0)) bad("size_pt must be positive");
        if (d.pixelWidth <= 0 || d.pixelHeight <= 0) {
            d.pixelWidth = int(d.pointWidth);
            d.pixelHeight = int(d.pointHeight);
        }
        if (!(d.refreshHz > 0 && d.refreshHz <= 1000)) bad("refresh_hz must be 0..1000");
        for (const auto& other : out)
            if (other.id == d.id) bad("two displays with id " + std::to_string(d.id));
        out.push_back(std::move(d));
    }
    return out;
}

std::string selectorJson(const DisplaySelector& s) {
    if (s.kind == "builtin") return "{\"builtin\":true}";
    return "{" + quote(s.kind) + ":" + quote(s.value) + "}";
}

std::string outputStatusJson(const OutputStatus& o) {
    std::ostringstream out;
    out << std::setprecision(10);
    out << "{\"surface\":" << quote(o.selector.surfaceId) << ",\"display\":" << selectorJson(o.selector) << ",\"state\":" << quote(o.state)
        << ",\"reason\":" << quote(o.reason) << ",\"primary\":" << (o.primary ? "true" : "false");
    if (o.display)
        out << ",\"name\":" << quote(o.display->name) << ",\"uuid\":" << quote(o.display->uuid) << ",\"builtin\":" << (o.display->builtin ? "true" : "false")
            << ",\"refresh_hz\":" << o.display->refreshHz;
    out << ",\"drawable_px\":[" << o.drawableWidth << ',' << o.drawableHeight << "]}";
    return out.str();
}

} // namespace madoverse
