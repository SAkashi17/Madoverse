// The test presenter (display_presenter.hpp): displays from a list, nothing opened. "Showing" a
// surface reads its target back; with the timecode drawn, it checks that every display of a cycle
// shows that cycle's code (SPEC 7.3: one eye and one cycle for all surfaces).
#include "madoverse/display_presenter.hpp"
#include "madoverse/raster.hpp"
#include "madoverse/timecode.hpp"

#include <opencv2/imgproc.hpp>

#include <algorithm>
#include <chrono>
#include <map>
#include <mutex>
#include <sstream>

namespace madoverse {

struct FakePresenter::Impl {
    mutable std::mutex mutex;
    std::vector<DisplayInfo> displays;
    bool changed = false;
    std::vector<OutputStatus> outputs;     // render thread
    struct Counts {
        uint64_t presented = 0, checked = 0, mismatched = 0, unreadable = 0;
    };
    std::map<std::string, Counts> counts;  // by surface (mutex)
    uint64_t configures = 0, cycles = 0, mixedCycles = 0;
};

FakePresenter::FakePresenter(std::vector<DisplayInfo> displays) : impl_(std::make_unique<Impl>()) { impl_->displays = std::move(displays); }
FakePresenter::~FakePresenter() = default;

std::vector<DisplayInfo> FakePresenter::displays() const {
    std::lock_guard<std::mutex> lock(impl_->mutex);
    return impl_->displays;
}

bool FakePresenter::displaysChanged() {
    std::lock_guard<std::mutex> lock(impl_->mutex);
    const bool c = impl_->changed;
    impl_->changed = false;
    return c;
}

bool FakePresenter::replaceDisplays(const std::vector<DisplayInfo>& displays) {
    std::lock_guard<std::mutex> lock(impl_->mutex);
    impl_->displays = displays;
    impl_->changed = true;
    return true;
}

std::vector<OutputStatus> FakePresenter::configure(RasterSceneRenderer& renderer, const std::vector<DisplaySelector>& plan) {
    std::vector<OutputStatus> outputs = resolveOutputs(plan, displays());
    for (auto& o : outputs) {
        if (!o.shown()) continue;
        // The whole screen, at the display's pixels (no notch choice: nothing is shown).
        o.drawableWidth = o.display->pixelWidth;
        o.drawableHeight = o.display->pixelHeight;
        o.windowPointWidth = o.display->pointWidth;
        o.windowPointHeight = o.display->pointHeight;
        if (!renderer.surfaceImage(o.selector.surfaceId)) throw std::runtime_error("no render target for surface " + o.selector.surfaceId);
    }
    impl_->outputs = outputs;
    std::lock_guard<std::mutex> lock(impl_->mutex);
    ++impl_->configures;
    return outputs;
}

PresentTiming FakePresenter::present(RasterSceneRenderer& renderer, const PresentCycle& cycle) {
    PresentTiming timing;
    std::vector<std::optional<uint32_t>> codes;
    std::map<std::string, Impl::Counts> add;
    for (const auto& o : impl_->outputs) {
        const std::string& id = o.selector.surfaceId;
        if (!o.shown() || std::find(cycle.drawn.begin(), cycle.drawn.end(), id) == cycle.drawn.end()) continue;
        auto& c = add[id];
        ++c.presented;
        ++timing.shown;
        if (cycle.timecode < 0) continue;
        const RenderedSurface image = renderer.readSurface(id);
        cv::Mat rgba(image.height, image.width, CV_8UC4, const_cast<uint8_t*>(image.rgba.data())), grey, flipped;
        cv::cvtColor(rgba, grey, cv::COLOR_RGBA2GRAY);
        cv::flip(grey, flipped, 0); // OpenGL rows bottom first
        const auto code = readTimecodeStraight(flipped);
        codes.push_back(code);
        if (!code) ++c.unreadable;
        else if (*code != (uint32_t(cycle.timecode) & 0xffffu)) ++c.mismatched;
        else ++c.checked;
    }
    const int64_t now = std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::steady_clock::now().time_since_epoch()).count();
    timing.othersDoneNs = timing.primaryDoneNs = timing.shown > 0 ? now : 0;
    std::lock_guard<std::mutex> lock(impl_->mutex);
    ++impl_->cycles;
    for (size_t i = 1; i < codes.size(); ++i)
        if (codes[i] != codes[0]) {
            ++impl_->mixedCycles;
            break;
        }
    for (const auto& [id, c] : add) {
        auto& t = impl_->counts[id];
        t.presented += c.presented;
        t.checked += c.checked;
        t.mismatched += c.mismatched;
        t.unreadable += c.unreadable;
    }
    return timing;
}

std::string FakePresenter::checksJson() const {
    std::lock_guard<std::mutex> lock(impl_->mutex);
    std::ostringstream out;
    out << "{\"configures\":" << impl_->configures << ",\"cycles\":" << impl_->cycles << ",\"mixed_cycles\":" << impl_->mixedCycles << ",\"surfaces\":{";
    bool first = true;
    for (const auto& [id, c] : impl_->counts) {
        out << (first ? "" : ",") << '"' << id << "\":{\"presented\":" << c.presented << ",\"checked\":" << c.checked << ",\"mismatched\":" << c.mismatched
            << ",\"unreadable\":" << c.unreadable << '}';
        first = false;
    }
    out << "}}";
    return out.str();
}

} // namespace madoverse
