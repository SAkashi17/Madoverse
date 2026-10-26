// DisplayPresenter for macOS: AppKit windows + the renderer's CGL context (compiled with ARC).
#include "madoverse/display_presenter.hpp"
#include "madoverse/raster.hpp"
#include "madoverse/window_app.hpp"
#import "madoverse/app_ui_macos.h"

#define GL_SILENCE_DEPRECATION 1
// OpenGL in AppKit (NSOpenGLContext, the view's best-resolution surface) is deprecated since
// macOS 10.14 but works; the renderer is OpenGL 3.3 Core (the Window's, SPEC 3.1).
#pragma clang diagnostic ignored "-Wdeprecated-declarations"
#import <AppKit/AppKit.h>
#import <ApplicationServices/ApplicationServices.h>
#import <OpenGL/OpenGL.h>
#import <OpenGL/gl3.h>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <iostream>
#include <mutex>
#include <stdexcept>
#include <thread>

// A borderless window cannot become the key window by default, so it would get no key presses.
@interface MadoverseDisplayWindow : NSWindow
@end

@implementation MadoverseDisplayWindow
- (BOOL)canBecomeKeyWindow {
    return YES;
}
- (BOOL)canBecomeMainWindow {
    return YES;
}
@end

@interface MadoverseDisplayView : NSView
@end

@implementation MadoverseDisplayView
- (BOOL)acceptsFirstResponder {
    return YES;
}
- (BOOL)isOpaque {
    return YES;
}
- (void)keyDown:(NSEvent*)event {
    (void)event; // handled by the application's key monitor (below)
}
@end

namespace madoverse {
namespace {

int64_t monotonicNs() {
    return std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::steady_clock::now().time_since_epoch()).count();
}

std::string text(NSString* s) { return s ? std::string(s.UTF8String) : std::string(); }

uint32_t displayNumber(NSScreen* s) {
    NSNumber* number = s.deviceDescription[@"NSScreenNumber"];
    return number ? number.unsignedIntValue : 0;
}

// Main thread: one NSScreen as the Window describes it.
DisplayInfo describe(NSScreen* s) {
    DisplayInfo d;
    d.id = displayNumber(s);
    if (CFUUIDRef uuid = CGDisplayCreateUUIDFromDisplayID(d.id)) {
        CFStringRef string = CFUUIDCreateString(nullptr, uuid);
        d.uuid = text((__bridge NSString*)string);
        CFRelease(string);
        CFRelease(uuid);
    }
    d.name = text(s.localizedName);
    d.builtin = CGDisplayIsBuiltin(d.id);
    d.main = CGDisplayIsMain(d.id);
    d.x = s.frame.origin.x;
    d.y = s.frame.origin.y;
    d.pointWidth = s.frame.size.width;
    d.pointHeight = s.frame.size.height;
    d.pixelWidth = int(std::lround(s.frame.size.width * s.backingScaleFactor));
    d.pixelHeight = int(std::lround(s.frame.size.height * s.backingScaleFactor));
    d.safeAreaTopPt = s.safeAreaInsets.top;
    d.refreshHz = s.maximumFramesPerSecond > 0 ? double(s.maximumFramesPerSecond) : 60.0;
    const CGSize mm = CGDisplayScreenSize(d.id);
    d.physicalWidthMm = mm.width;
    d.physicalHeightMm = mm.height;
    return d;
}

std::vector<DisplayInfo> describeAll() {
    std::vector<DisplayInfo> out;
    for (NSScreen* s in NSScreen.screens) out.push_back(describe(s));
    return out;
}

// One display's window. Its view shows the renderer's own context (the primary display, which paces
// the loop) or a context of its own that shares the renderer's objects and reads its targets.
struct Screen {
    std::string key;                       // the display's UUID (else its number): it keeps its window when it comes back
    uint32_t displayId = 0;
    NSWindow* window = nil;
    MadoverseDisplayView* view = nil;
    NSOpenGLContext* glContext = nil;
    CGLContextObj own = nullptr;           // null while it shows the renderer's context
    GLuint readFbo = 0;                    // in own
    bool primary = false, used = false;
    bool ui = false;                       // the app's controls are attached to it: hidden, never closed
    int drawableWidth = 0, drawableHeight = 0;
    std::atomic<bool> alive{true};         // false from the moment its display went away (main thread)
};

std::string keyOf(const DisplayInfo& d) { return !d.uuid.empty() ? d.uuid : "display-" + std::to_string(d.id); }

} // namespace

struct DisplayPresenter::Impl {
    mutable std::mutex displaysMutex;
    std::vector<DisplayInfo> displays;     // main thread writes
    std::atomic<bool> changed{false};
    std::vector<std::unique_ptr<Screen>> screens; // changed on the main thread only (inside configure)
    struct Output {
        OutputStatus status;
        Screen* screen = nullptr;
    };
    std::vector<Output> outputs;           // render thread (replaced inside configure)
    CGLContextObj renderer = nullptr;
    bool uiAttached = false, cursorHidden = false;

    // Main thread.
    void refreshDisplays() {
        auto now = describeAll();
        std::lock_guard<std::mutex> lock(displaysMutex);
        displays = std::move(now);
    }
    bool ours(NSWindow* w) const {
        for (const auto& s : screens)
            if (s->window == w) return true;
        return false;
    }
    // Main thread: the screen's view without a context.
    void detach(Screen& s) {
        if (s.glContext) [s.glContext clearDrawable];
        s.glContext = nil;
        if (s.own) {
            CGLContextObj before = CGLGetCurrentContext();
            CGLSetCurrentContext(s.own);
            if (s.readFbo) glDeleteFramebuffers(1, &s.readFbo);
            CGLSetCurrentContext(before);
            CGLReleaseContext(s.own);
        }
        s.own = nullptr;
        s.readFbo = 0;
    }
    // Main thread: the screen's view shows the renderer's context (primary) or one of its own.
    void attach(Screen& s, bool primary) {
        if (s.glContext && s.primary == primary) {
            [s.glContext update];
            return;
        }
        detach(s);
        CGLContextObj context = renderer;
        if (!primary) {
            if (CGLCreateContext(CGLGetPixelFormat(renderer), renderer, &s.own) != kCGLNoError || !s.own)
                throw std::runtime_error("cannot create an OpenGL context for display " + s.key);
            const GLint noWait = 0; // only the primary display paces the loop
            CGLSetParameter(s.own, kCGLCPSwapInterval, &noWait);
            context = s.own;
        }
        s.glContext = [[NSOpenGLContext alloc] initWithCGLContextObj:context];
        s.glContext.view = s.view;
        [s.glContext update];
        s.primary = primary;
    }
};

DisplayPresenter::DisplayPresenter() : impl_(std::make_unique<Impl>()) {}
DisplayPresenter::~DisplayPresenter() = default;

std::vector<DisplayInfo> DisplayPresenter::listDisplays() {
    __block std::vector<DisplayInfo> out;
    auto list = ^{
        [NSApplication sharedApplication];
        out = describeAll();
    };
    if ([NSThread isMainThread]) list();
    else dispatch_sync(dispatch_get_main_queue(), list);
    return out;
}

int DisplayPresenter::run(const std::function<int(DisplayPresenter&)>& body) {
    int result = 0;
    @autoreleasepool {
        [NSApplication sharedApplication];
        [NSApp setActivationPolicy:NSApplicationActivationPolicyRegular];
        // The app's own controls (menu bar, library window, control strip; app_ui_macos.mm) and
        // files dropped on the Dock icon.
        NSApp.delegate = [MVAppUI shared];
        DisplayPresenter presenter;
        Impl* impl = presenter.impl_.get();
        impl->refreshDisplays();
        // A display connected, gone or rearranged (Sidecar, AirPlay): the windows of a display that is
        // gone are hidden at once (macOS would move them onto another display), and the render thread
        // shows the surfaces again where their displays are (configure, at a cycle boundary).
        id observer = [NSNotificationCenter.defaultCenter addObserverForName:NSApplicationDidChangeScreenParametersNotification
                                                                      object:nil
                                                                       queue:NSOperationQueue.mainQueue
                                                                  usingBlock:^(NSNotification* note) {
                                                                      (void)note;
                                                                      impl->refreshDisplays();
                                                                      std::vector<uint32_t> present;
                                                                      for (NSScreen* s in NSScreen.screens) present.push_back(displayNumber(s));
                                                                      for (auto& s : impl->screens)
                                                                          if (std::find(present.begin(), present.end(), s->displayId) == present.end()) {
                                                                              s->alive = false;
                                                                              [s->window orderOut:nil];
                                                                          }
                                                                      impl->changed = true;
                                                                  }];
        // Keys on the display windows. Cmd-Q anywhere stops the Window (it then closes the windows);
        // the library window's keys (text fields, Esc in its sheets) are its own.
        [NSEvent addLocalMonitorForEventsMatchingMask:NSEventMaskKeyDown
                                              handler:^NSEvent*(NSEvent* event) {
                                                  const bool quit = (event.modifierFlags & NSEventModifierFlagCommand) &&
                                                                    [event.charactersIgnoringModifiers isEqualToString:@"q"];
                                                  if (quit) {
                                                      madoverse::requestWindowStop();
                                                      return nil;
                                                  }
                                                  if (!event.window || !impl->ours(event.window)) return event;
                                                  if (event.keyCode == 53 && [[MVAppUI shared] handleDisplayKey:event]) return nil; // Esc closes a card first
                                                  if (event.keyCode == 53) { // Esc
                                                      madoverse::requestWindowStop();
                                                      return nil;
                                                  }
                                                  if ([[MVAppUI shared] handleDisplayKey:event]) return nil; // Tab: the control strip
                                                  // The start-up alignment: Space or Return skips it, R starts it again.
                                                  const bool plain = !(event.modifierFlags & (NSEventModifierFlagCommand | NSEventModifierFlagControl |
                                                                                             NSEventModifierFlagOption));
                                                  if (plain && (event.keyCode == 49 || event.keyCode == 36 || event.keyCode == 76)) {
                                                      madoverse::requestAlignmentSkip();
                                                      return nil;
                                                  }
                                                  if (plain && [event.charactersIgnoringModifiers.lowercaseString isEqualToString:@"r"]) {
                                                      madoverse::requestAlignmentRestart();
                                                      return nil;
                                                  }
                                                  // D: the processing view at the top left (the window mode's camera, face, eye and view).
                                                  if (plain && [event.charactersIgnoringModifiers.lowercaseString isEqualToString:@"d"]) {
                                                      madoverse::requestDebugViewToggle();
                                                      return nil;
                                                  }
                                                  // Scenes of the library: N or the right arrow for the next, P or the left arrow for the previous.
                                                  NSString* key = event.charactersIgnoringModifiers.lowercaseString;
                                                  if ((plain && [key isEqualToString:@"n"]) || event.keyCode == 124) {
                                                      madoverse::requestSceneStep(1);
                                                      return nil;
                                                  }
                                                  if ((plain && [key isEqualToString:@"p"]) || event.keyCode == 123) {
                                                      madoverse::requestSceneStep(-1);
                                                      return nil;
                                                  }
                                                  return event;
                                              }];
        std::thread worker([&] {
            try {
                result = body(presenter);
            } catch (...) {
                result = 5;
            }
            dispatch_async(dispatch_get_main_queue(), ^{
                for (auto& s : impl->screens) [s->window orderOut:nil];
                [NSCursor unhide];
                [NSApp stop:nil];
                // stop: takes effect after the next event: post one.
                [NSApp postEvent:[NSEvent otherEventWithType:NSEventTypeApplicationDefined location:NSZeroPoint modifierFlags:0
                                                   timestamp:0 windowNumber:0 context:nil subtype:0 data1:0 data2:0]
                         atStart:YES];
            });
        });
        [NSApp run];
        worker.join();
        [NSNotificationCenter.defaultCenter removeObserver:observer];
        for (auto& s : impl->screens) {
            if (s->glContext) [s->glContext clearDrawable];
            if (s->own) CGLReleaseContext(s->own); // its framebuffer goes with it
            s->own = nullptr;
        }
    }
    return result;
}

void DisplayPresenter::alert(const std::string& title, const std::string& message) {
    NSString* t = [NSString stringWithUTF8String:title.c_str()];
    NSString* m = [NSString stringWithUTF8String:message.c_str()];
    auto show = ^{
        [NSApplication sharedApplication];
        [NSApp activateIgnoringOtherApps:YES];
        NSAlert* a = [[NSAlert alloc] init];
        a.messageText = t ? t : @"Madoverse";
        a.informativeText = m ? m : @"";
        a.alertStyle = NSAlertStyleWarning;
        [a runModal];
    };
    if ([NSThread isMainThread]) show();
    else dispatch_sync(dispatch_get_main_queue(), show);
}

std::vector<DisplayInfo> DisplayPresenter::displays() const {
    std::lock_guard<std::mutex> lock(impl_->displaysMutex);
    return impl_->displays;
}

bool DisplayPresenter::displaysChanged() { return impl_->changed.exchange(false); }

std::vector<OutputStatus> DisplayPresenter::configure(RasterSceneRenderer& renderer, const std::vector<DisplaySelector>& plan) {
    Impl* impl = impl_.get();
    impl->renderer = static_cast<CGLContextObj>(renderer.nativeContext());
    // Each surface's shape (its target's width / height) for the notch choice.
    std::vector<double> aspects;
    for (const auto& s : plan) {
        const auto image = renderer.surfaceImage(s.surfaceId);
        aspects.push_back(image && image->height > 0 ? double(image->width) / image->height : 0);
    }
    __block std::vector<Impl::Output> outputs;
    __block std::string failure;
    dispatch_sync(dispatch_get_main_queue(), ^{
        try {
            impl->refreshDisplays();
            std::vector<DisplayInfo> now;
            {
                std::lock_guard<std::mutex> lock(impl->displaysMutex);
                now = impl->displays;
            }
            const std::vector<OutputStatus> statuses = resolveOutputs(plan, now);
            for (auto& s : impl->screens) s->used = false;
            // Which screen each shown surface goes to (a display keeps its window when it comes back).
            std::vector<Screen*> chosen(statuses.size(), nullptr);
            for (size_t i = 0; i < statuses.size(); ++i) {
                if (!statuses[i].shown()) continue;
                const std::string key = keyOf(*statuses[i].display);
                Screen* found = nullptr;
                for (auto& s : impl->screens)
                    if (s->key == key) found = s.get();
                if (!found) {
                    impl->screens.push_back(std::make_unique<Screen>());
                    found = impl->screens.back().get();
                    found->key = key;
                }
                found->used = true;
                chosen[i] = found;
            }
            // The renderer's context leaves its old screen before it goes onto the new primary.
            for (auto& s : impl->screens) {
                bool primaryNow = false;
                for (size_t i = 0; i < statuses.size(); ++i)
                    if (chosen[i] == s.get() && statuses[i].primary) primaryNow = true;
                if (s->glContext && s->primary && !primaryNow) impl->detach(*s);
            }
            for (size_t i = 0; i < statuses.size(); ++i) {
                Impl::Output o;
                o.status = statuses[i];
                o.screen = chosen[i];
                if (Screen* s = chosen[i]) {
                    const DisplayInfo& d = *o.status.display;
                    NSScreen* target = nil;
                    for (NSScreen* candidate in NSScreen.screens)
                        if (displayNumber(candidate) == d.id) target = candidate;
                    if (!target) throw std::runtime_error("display " + d.name + " went away while its window was made");
                    // The whole screen; on a display with a notch, the whole panel (over the menu bar and
                    // the notch, screens-mbp14-full.json) or below the notch (screens-mbp14.json), whichever
                    // the surface's shape is nearer to.
                    NSRect frame = target.frame;
                    if (target.safeAreaInsets.top > 0 && aspects[i] > 0) {
                        const double whole = frame.size.width / frame.size.height;
                        const double below = frame.size.width / (frame.size.height - target.safeAreaInsets.top);
                        if (std::abs(aspects[i] - below) < std::abs(aspects[i] - whole)) frame.size.height -= target.safeAreaInsets.top;
                    }
                    if (!s->window) {
                        s->window = [[MadoverseDisplayWindow alloc] initWithContentRect:frame styleMask:NSWindowStyleMaskBorderless
                                                                                backing:NSBackingStoreBuffered defer:NO screen:target];
                        s->window.level = NSScreenSaverWindowLevel; // over the Dock and every other window
                        s->window.backgroundColor = NSColor.blackColor;
                        s->window.opaque = YES;
                        s->window.releasedWhenClosed = NO;
                        s->window.collectionBehavior = NSWindowCollectionBehaviorCanJoinAllSpaces | NSWindowCollectionBehaviorFullScreenAuxiliary;
                        s->view = [[MadoverseDisplayView alloc] initWithFrame:NSMakeRect(0, 0, frame.size.width, frame.size.height)];
                        s->view.wantsBestResolutionOpenGLSurface = YES;
                        s->window.contentView = s->view;
                    }
                    s->displayId = d.id;
                    if (!NSEqualRects(s->window.frame, frame)) [s->window setFrame:frame display:YES];
                    // On screen first: a view gets its OpenGL drawable once its window is shown.
                    if (o.status.primary) {
                        [s->window makeKeyAndOrderFront:nil];
                        [s->window makeFirstResponder:s->view];
                        [NSApp activateIgnoringOtherApps:YES];
                    } else
                        [s->window orderFrontRegardless];
                    impl->attach(*s, o.status.primary);
                    s->alive = true;
                    const NSRect backing = [s->view convertRectToBacking:s->view.bounds];
                    s->drawableWidth = int(backing.size.width);
                    s->drawableHeight = int(backing.size.height);
                    o.status.drawableWidth = s->drawableWidth;
                    o.status.drawableHeight = s->drawableHeight;
                    o.status.windowPointWidth = frame.size.width;
                    o.status.windowPointHeight = frame.size.height;
                    if (o.status.primary && !impl->uiAttached) {
                        [[MVAppUI shared] attachDisplayWindow:s->window];
                        s->ui = impl->uiAttached = true;
                    }
                }
                outputs.push_back(o);
            }
            // Screens no surface uses now: closed, except the one the app's controls live on (hidden).
            for (auto it = impl->screens.begin(); it != impl->screens.end();) {
                Screen& s = **it;
                if (s.used) {
                    ++it;
                    continue;
                }
                impl->detach(s);
                [s.window orderOut:nil];
                if (s.ui) {
                    ++it;
                    continue;
                }
                [s.window close];
                it = impl->screens.erase(it);
            }
            if (!impl->cursorHidden) [NSCursor hide]; // once: the app's controls show and hide it from here on
            impl->cursorHidden = true;
        } catch (const std::exception& e) {
            failure = e.what();
        }
    });
    if (!failure.empty()) throw std::runtime_error(failure);
    impl->outputs = outputs;
    // One swap per display refresh on the primary display: its flush paces the render loop.
    const GLint swapInterval = 1;
    CGLSetParameter(impl->renderer, kCGLCPSwapInterval, &swapInterval);
    std::vector<OutputStatus> out;
    for (const auto& o : outputs) out.push_back(o.status);
    return out;
}

PresentTiming DisplayPresenter::present(RasterSceneRenderer& renderer, const PresentCycle& cycle) {
    auto& p = *impl_;
    PresentTiming timing;
    auto drawn = [&](const std::string& id) { return std::find(cycle.drawn.begin(), cycle.drawn.end(), id) != cycle.drawn.end(); };
    const Impl::Output* primary = nullptr;
    bool others = false;
    for (const auto& o : p.outputs) {
        if (!o.screen || !o.screen->alive || !drawn(o.status.selector.surfaceId)) continue;
        if (o.status.primary) primary = &o;
        else others = true;
    }
    if (others) {
        // The other displays' contexts read the renderer's targets: its commands go first.
        CGLSetCurrentContext(p.renderer);
        glFlush();
        for (const auto& o : p.outputs) {
            Screen* s = o.screen;
            if (!s || o.status.primary || !s->own || !s->alive || !drawn(o.status.selector.surfaceId)) continue;
            const auto image = renderer.surfaceImage(o.status.selector.surfaceId);
            if (!image || s->drawableWidth <= 0 || s->drawableHeight <= 0) continue;
            CGLSetCurrentContext(s->own);
            CGLLockContext(s->own);
            if (!s->readFbo) glGenFramebuffers(1, &s->readFbo);
            glBindFramebuffer(GL_READ_FRAMEBUFFER, s->readFbo);
            // Attached again every cycle: the renderer may have replaced the target, and binding it
            // again is how a shared object's new contents reach this context.
            glFramebufferRenderbuffer(GL_READ_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_RENDERBUFFER, image->renderbuffer);
            glBindFramebuffer(GL_DRAW_FRAMEBUFFER, 0);
            glDisable(GL_FRAMEBUFFER_SRGB); // the stored bytes are sRGB-coded already
            glViewport(0, 0, s->drawableWidth, s->drawableHeight);
            glBlitFramebuffer(0, 0, image->width, image->height, 0, 0, s->drawableWidth, s->drawableHeight, GL_COLOR_BUFFER_BIT, GL_LINEAR);
            glBindFramebuffer(GL_FRAMEBUFFER, 0);
            CGLFlushDrawable(s->own);
            CGLUnlockContext(s->own);
            ++timing.shown;
        }
        CGLSetCurrentContext(p.renderer);
        timing.othersDoneNs = monotonicNs();
    }
    if (primary) {
        Screen* s = primary->screen;
        renderer.present(primary->status.selector.surfaceId, s->drawableWidth, s->drawableHeight);
        const int64_t started = monotonicNs();
        CGLLockContext(p.renderer);
        CGLFlushDrawable(p.renderer);
        CGLUnlockContext(p.renderer);
        timing.primaryDoneNs = monotonicNs();
        timing.primaryFlushMs = double(timing.primaryDoneNs - started) * 1e-6;
        ++timing.shown;
    }
    return timing;
}

void DisplayPresenter::setControl(int port, const std::string& sessionToken) {
    NSString* token = [NSString stringWithUTF8String:sessionToken.c_str()];
    dispatch_async(dispatch_get_main_queue(), ^{
        [[MVAppUI shared] setPort:port token:token];
    });
}

} // namespace madoverse
