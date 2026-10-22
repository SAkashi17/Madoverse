#pragma once

// The app's own controls on macOS (docs/madoverse/app-ui.md, 2026-10-23), Objective-C++ only: the
// menu bar item and the application menu with their shortcuts, the library and import window, and
// the control strip and tracking mark the mouse or Tab calls over the full-screen display. Every
// method runs on the main thread.
#import <AppKit/AppKit.h>

@interface MVAppUI : NSObject <NSApplicationDelegate>
+ (instancetype)shared;
// Once the display window exists (DisplayPresenter::attach).
- (void)attachDisplayWindow:(NSWindow*)window;
// Once the Window's loopback API listens (DisplayPresenter::setControl).
- (void)setPort:(int)port token:(NSString*)token;
// A key pressed on the display window; YES when the controls took it (Tab: the control strip).
- (BOOL)handleDisplayKey:(NSEvent*)event;
// Photos, videos and panoramas to import (dropped on the Dock icon or the library window).
- (void)importFiles:(NSArray<NSURL*>*)urls;
@end
