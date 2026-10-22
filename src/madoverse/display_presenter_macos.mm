// DisplayPresenter for macOS: AppKit window + the renderer's CGL context (compiled with ARC).
#include "madoverse/display_presenter.hpp"
#include "madoverse/window_app.hpp"
#import "madoverse/app_ui_macos.h"

#define GL_SILENCE_DEPRECATION 1
// OpenGL in AppKit (NSOpenGLContext, the view's best-resolution surface) is deprecated since
// macOS 10.14 but works; the renderer is OpenGL 3.3 Core (the Window's, SPEC 3.1).
#pragma clang diagnostic ignored "-Wdeprecated-declarations"
#import <AppKit/AppKit.h>
#import <OpenGL/OpenGL.h>

#include <cmath>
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

struct DisplayPresenter::Impl {
    NSWindow* window = nil;
    MadoverseDisplayView* view = nil;
    NSOpenGLContext* glContext = nil;
    CGLContextObj cgl = nullptr;
};

DisplayPresenter::DisplayPresenter() : impl_(std::make_unique<Impl>()) {}
DisplayPresenter::~DisplayPresenter() = default;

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
        // Keys on the display window. Cmd-Q anywhere stops the Window (it then closes the window);
        // the library window's keys (text fields, Esc in its sheets) are its own.
        [NSEvent addLocalMonitorForEventsMatchingMask:NSEventMaskKeyDown
                                              handler:^NSEvent*(NSEvent* event) {
                                                  const bool quit = (event.modifierFlags & NSEventModifierFlagCommand) &&
                                                                    [event.charactersIgnoringModifiers isEqualToString:@"q"];
                                                  if (quit) {
                                                      madoverse::requestWindowStop();
                                                      return nil;
                                                  }
                                                  if (!impl->window || event.window != impl->window) return event;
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
                [impl->window orderOut:nil];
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
        if (impl->glContext) [impl->glContext clearDrawable];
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

DisplayPresenter::Info DisplayPresenter::attach(void* nativeContext, double surfaceAspect) {
    auto& p = *impl_;
    p.cgl = static_cast<CGLContextObj>(nativeContext);
    __block Info info;
    __block std::string failure;
    CGLContextObj cgl = p.cgl;
    Impl* impl = &p;
    dispatch_sync(dispatch_get_main_queue(), ^{
        NSScreen* builtin = nil;
        for (NSScreen* s in NSScreen.screens) {
            NSNumber* number = s.deviceDescription[@"NSScreenNumber"];
            if (number && CGDisplayIsBuiltin(number.unsignedIntValue)) builtin = s;
        }
        if (!builtin) {
            failure = "no built-in display (the Window's screen is the MacBook's own)";
            return;
        }
        // The whole panel, over the menu bar and the notch (screens-mbp14-full.json), or below the
        // notch as in a full-screen browser (screens-mbp14.json): whichever the screens file describes.
        NSRect frame = builtin.frame;
        const double whole = frame.size.width / frame.size.height;
        const double below = frame.size.width / (frame.size.height - builtin.safeAreaInsets.top);
        if (surfaceAspect > 0 && std::abs(surfaceAspect - below) < std::abs(surfaceAspect - whole)) frame.size.height -= builtin.safeAreaInsets.top;
        impl->window = [[MadoverseDisplayWindow alloc] initWithContentRect:frame styleMask:NSWindowStyleMaskBorderless
                                                                   backing:NSBackingStoreBuffered defer:NO screen:builtin];
        impl->window.level = NSScreenSaverWindowLevel; // over the Dock and every other window
        impl->window.backgroundColor = NSColor.blackColor;
        impl->window.opaque = YES;
        impl->window.releasedWhenClosed = NO;
        impl->window.collectionBehavior = NSWindowCollectionBehaviorCanJoinAllSpaces | NSWindowCollectionBehaviorFullScreenAuxiliary;
        impl->view = [[MadoverseDisplayView alloc] initWithFrame:NSMakeRect(0, 0, frame.size.width, frame.size.height)];
        impl->view.wantsBestResolutionOpenGLSurface = YES;
        impl->window.contentView = impl->view;
        [impl->window setFrame:frame display:YES];
        impl->glContext = [[NSOpenGLContext alloc] initWithCGLContextObj:cgl];
        [impl->window makeKeyAndOrderFront:nil];
        [impl->window makeFirstResponder:impl->view];
        [NSApp activateIgnoringOtherApps:YES];
        impl->glContext.view = impl->view;
        [impl->glContext update];
        [[MVAppUI shared] attachDisplayWindow:impl->window];
        const NSRect backing = [impl->view convertRectToBacking:impl->view.bounds];
        info.drawableWidth = int(backing.size.width);
        info.drawableHeight = int(backing.size.height);
        info.pointWidth = frame.size.width;
        info.pointHeight = frame.size.height;
        info.refreshHz = builtin.maximumFramesPerSecond > 0 ? double(builtin.maximumFramesPerSecond) : 60.0;
        [NSCursor hide];
    });
    if (!failure.empty()) throw std::runtime_error(failure);
    const GLint swapInterval = 1; // one swap per display refresh
    CGLSetParameter(p.cgl, kCGLCPSwapInterval, &swapInterval);
    return info;
}

void DisplayPresenter::setControl(int port, const std::string& sessionToken) {
    NSString* token = [NSString stringWithUTF8String:sessionToken.c_str()];
    dispatch_async(dispatch_get_main_queue(), ^{
        [[MVAppUI shared] setPort:port token:token];
    });
}

void DisplayPresenter::flush() {
    auto& p = *impl_;
    if (!p.cgl) return;
    CGLLockContext(p.cgl);
    CGLFlushDrawable(p.cgl);
    CGLUnlockContext(p.cgl);
}

} // namespace madoverse
