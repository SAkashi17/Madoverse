// DisplayPresenter where there is no local display path yet (Linux): --present is refused.
// macOS: display_presenter_macos.mm.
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
DisplayPresenter::Info DisplayPresenter::attach(void*, double) { throw std::runtime_error("--present is macOS only"); }
void DisplayPresenter::flush() {}
void DisplayPresenter::setControl(int, const std::string&) {}
void DisplayPresenter::alert(const std::string& title, const std::string& message) { std::cerr << title << ": " << message << "\n"; }

} // namespace madoverse
#endif
