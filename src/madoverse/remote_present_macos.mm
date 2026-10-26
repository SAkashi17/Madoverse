// The remote renderer's one window on macOS (remote_present.hpp). AppKit's OpenGL is deprecated but present
// on macOS 14 (the 2018 MacBook Air); the same calls as the Window's DisplayPresenter.
#define GL_SILENCE_DEPRECATION 1
#pragma clang diagnostic ignored "-Wdeprecated-declarations"
#include "madoverse/remote_present.hpp"

#import <AppKit/AppKit.h>
#import <OpenGL/OpenGL.h>
#import <OpenGL/gl3.h>

#include <atomic>
#include <stdexcept>
#include <thread>

static std::atomic<bool> gRemoteStop{false};

@interface MadoverseRemoteView : NSView
@end
@implementation MadoverseRemoteView
- (BOOL)acceptsFirstResponder {
    return YES;
}
- (void)keyDown:(NSEvent*)event {
    if (event.keyCode == 53) gRemoteStop = true; // Esc
}
@end

@interface MadoverseRemoteWindow : NSWindow
@end
@implementation MadoverseRemoteWindow
- (BOOL)canBecomeKeyWindow {
    return YES;
}
@end

namespace madoverse {

struct RemotePresenter::Impl {
    MadoverseRemoteWindow* window = nil;
    MadoverseRemoteView* view = nil;
    NSOpenGLContext* glContext = nil;
    CGLContextObj context = nullptr;
    int width = 0, height = 0;
};

RemotePresenter::RemotePresenter() : impl_(std::make_unique<Impl>()) {}
RemotePresenter::~RemotePresenter() = default;

int RemotePresenter::run(const std::function<int(RemotePresenter&)>& body) {
    int result = 0;
    @autoreleasepool {
        [NSApplication sharedApplication];
        [NSApp setActivationPolicy:NSApplicationActivationPolicyRegular];
        NSMenu* menu = [[NSMenu alloc] init];
        NSMenuItem* item = [[NSMenuItem alloc] init];
        NSMenu* appMenu = [[NSMenu alloc] init];
        [appMenu addItemWithTitle:@"Quit" action:@selector(terminate:) keyEquivalent:@"q"];
        item.submenu = appMenu;
        [menu addItem:item];
        NSApp.mainMenu = menu;
        RemotePresenter presenter;
        std::thread worker([&] {
            try {
                result = body(presenter);
            } catch (const std::exception& e) {
                fprintf(stderr, "madoverse-remote-renderer: %s\n", e.what());
                result = 1;
            }
            dispatch_async(dispatch_get_main_queue(), ^{
                [NSApp stop:nil];
                NSEvent* wake = [NSEvent otherEventWithType:NSEventTypeApplicationDefined location:NSZeroPoint modifierFlags:0 timestamp:0
                                               windowNumber:0 context:nil subtype:0 data1:0 data2:0];
                [NSApp postEvent:wake atStart:YES];
            });
        });
        [NSApp run];
        gRemoteStop = true;
        worker.join();
        if (presenter.impl_->window) [presenter.impl_->window close];
    }
    return result;
}

std::pair<int, int> RemotePresenter::show(RasterSceneRenderer& renderer, int display) {
    Impl& p = *impl_;
    p.context = static_cast<CGLContextObj>(renderer.nativeContext());
    if (!p.context) throw std::runtime_error("the renderer has no context to show");
    __block std::string failure;
    dispatch_sync(dispatch_get_main_queue(), ^{
        NSArray<NSScreen*>* screens = NSScreen.screens;
        if (display < 0 || NSUInteger(display) >= screens.count) {
            failure = "no display " + std::to_string(display);
            return;
        }
        NSScreen* target = screens[NSUInteger(display)];
        const NSRect frame = target.frame;
        p.window = [[MadoverseRemoteWindow alloc] initWithContentRect:frame styleMask:NSWindowStyleMaskBorderless backing:NSBackingStoreBuffered
                                                                defer:NO screen:target];
        p.window.level = NSScreenSaverWindowLevel; // over the menu bar and the Dock
        p.window.backgroundColor = NSColor.blackColor;
        p.window.opaque = YES;
        p.window.releasedWhenClosed = NO;
        p.window.collectionBehavior = NSWindowCollectionBehaviorCanJoinAllSpaces | NSWindowCollectionBehaviorFullScreenAuxiliary;
        p.view = [[MadoverseRemoteView alloc] initWithFrame:NSMakeRect(0, 0, frame.size.width, frame.size.height)];
        p.view.wantsBestResolutionOpenGLSurface = YES;
        p.window.contentView = p.view;
        [p.window makeKeyAndOrderFront:nil];
        [p.window makeFirstResponder:p.view];
        [NSApp activateIgnoringOtherApps:YES];
        [NSCursor hide];
        p.glContext = [[NSOpenGLContext alloc] initWithCGLContextObj:p.context];
        p.glContext.view = p.view;
        [p.glContext update];
        const NSRect backing = [p.view convertRectToBacking:p.view.bounds];
        p.width = int(backing.size.width);
        p.height = int(backing.size.height);
    });
    if (!failure.empty()) throw std::runtime_error(failure);
    const GLint swapInterval = 1; // one swap per refresh: the flush returns after the display took it
    CGLSetParameter(p.context, kCGLCPSwapInterval, &swapInterval);
    return {p.width, p.height};
}

void RemotePresenter::present(RasterSceneRenderer& renderer, const std::string& surfaceId) {
    Impl& p = *impl_;
    if (!p.window) return;
    renderer.present(surfaceId, p.width, p.height);
    CGLLockContext(p.context);
    CGLFlushDrawable(p.context);
    CGLUnlockContext(p.context);
}

bool RemotePresenter::stopRequested() const { return gRemoteStop; }

} // namespace madoverse
