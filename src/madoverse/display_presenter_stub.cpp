// DisplayPresenter where there is no local display path yet (Linux): --present is refused.
// macOS: display_presenter_macos.mm. The test presenter (FakePresenter) is fake_presenter.cpp.
#include "madoverse/display_presenter.hpp"

#if !defined(__APPLE__)
#include <iostream>
#include <stdexcept>

namespace madoverse {

struct DisplayPresenter::Impl {};
DisplayPresenter::DisplayPresenter() : impl_(std::make_unique<Impl>()) {}
DisplayPresenter::~DisplayPresenter() = default;
int DisplayPresenter::run(const std::function<int(DisplayPresenter&)>&) {
    throw std::runtime_error("--present (the Window's own display) is macOS only; use --serve and a browser");
}
std::vector<DisplayInfo> DisplayPresenter::listDisplays() { throw std::runtime_error("--list-displays is macOS only"); }
std::vector<DisplayInfo> DisplayPresenter::displays() const { return {}; }
std::vector<OutputStatus> DisplayPresenter::configure(RasterSceneRenderer&, const std::vector<DisplaySelector>&) {
    throw std::runtime_error("--present is macOS only");
}
bool DisplayPresenter::displaysChanged() { return false; }
PresentTiming DisplayPresenter::present(RasterSceneRenderer&, const PresentCycle&) { return {}; }
void DisplayPresenter::setControl(int, const std::string&) {}
void DisplayPresenter::alert(const std::string& title, const std::string& message) { std::cerr << title << ": " << message << "\n"; }

} // namespace madoverse
#endif
