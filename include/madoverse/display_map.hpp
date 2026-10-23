#pragma once

// Which display shows which surface on the Window's own screens (--present; docs/madoverse/stereo-displays.md).
// A screens file names a display per surface ("display": builtin, uuid or name; geometry.hpp); without
// any, the anchor surface goes to the built-in display (the window mode as before). A surface is shown
// only on the display it names: when that display is not connected the surface is "missing" (it is
// still drawn and published), and it is never moved to another display. Plain C++: tested without a
// display (tests/madoverse_display_test.cpp).
#include "madoverse/geometry.hpp"
#include "madoverse/json.hpp"

#include <cstdint>
#include <optional>
#include <string>
#include <vector>

namespace madoverse {

// A connected display, as the OS describes it (macOS: NSScreen and Core Graphics).
struct DisplayInfo {
    uint32_t id = 0;                   // CGDirectDisplayID: changes when a display connects again
    std::string uuid;                  // CGDisplayCreateUUIDFromDisplayID
    std::string name;                  // NSScreen.localizedName
    bool builtin = false;
    bool main = false;                 // the display with the menu bar
    double x = 0, y = 0;               // origin in the desktop arrangement (points)
    double pointWidth = 0, pointHeight = 0;
    int pixelWidth = 0, pixelHeight = 0; // backing pixels
    double safeAreaTopPt = 0;          // the notch band (built-in MacBook displays)
    double refreshHz = 60;
    double physicalWidthMm = 0, physicalHeightMm = 0; // CGDisplayScreenSize: the OS's estimate, measure instead
};

// The surfaces to show and where: the screens' displays, or the anchor surface on the built-in display.
std::vector<DisplaySelector> presentationPlan(const Screens& screens);
// Whether the plan is the default (no surface names a display).
bool defaultPresentationPlan(const Screens& screens);

bool displayMatches(const DisplaySelector& selector, const DisplayInfo& display);
std::string describeSelector(const DisplaySelector& selector); // for people (Japanese)

// One surface of the plan against the displays connected now.
struct OutputStatus {
    DisplaySelector selector;
    std::string state;                 // shown | missing | ambiguous | taken
    std::string reason;                // why not shown (Japanese)
    std::optional<DisplayInfo> display;
    bool primary = false;              // the display whose refresh paces the render loop
    int drawableWidth = 0, drawableHeight = 0; // the window's framebuffer (set by the presenter)
    double windowPointWidth = 0, windowPointHeight = 0;
    bool shown() const { return state == "shown"; }
};
// Resolves every selector; the primary is the built-in display's output, else the first shown.
std::vector<OutputStatus> resolveOutputs(const std::vector<DisplaySelector>& plan, const std::vector<DisplayInfo>& displays);
int primaryOutput(const std::vector<OutputStatus>& outputs); // -1: none shown

// The plan's displays that are not connected, for the mode check (empty when all are).
std::string missingDisplaysReason(const std::vector<OutputStatus>& outputs);

// A change between two resolutions of the same surfaces, for the log and the status.
struct DisplayEvent {
    std::string surfaceId, from, to;   // states
    std::string display;               // the display's name (or the selector)
    std::string text;                  // for people (Japanese)
};
std::vector<DisplayEvent> displayEvents(const std::vector<OutputStatus>& before, const std::vector<OutputStatus>& after);

// JSON: --list-displays and the test presenter's list ({"displays": [...]}), and the status.
std::string displayInfoJson(const DisplayInfo& display);
std::string displayListJson(const std::vector<DisplayInfo>& displays);
std::vector<DisplayInfo> parseDisplayList(const Json& root); // throws on malformed input
std::string selectorJson(const DisplaySelector& selector);   // {"builtin": true} | {"uuid": ...} | {"name": ...}
std::string outputStatusJson(const OutputStatus& output);

} // namespace madoverse
