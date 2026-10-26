#pragma once

// What the app's own screens on macOS share (Objective-C++, ARC): app_ui_macos.mm (the menus, the
// strip, the corners), library_window_macos.mm (the library and import window) and
// library_depth_macos.mm (the depth library). The loopback API with the session token (SPEC 7.2),
// small JSON helpers, the labels of the Studio's words, and controls in the theme
// (app_theme_macos.h). Every function runs on the main thread.
#import <AppKit/AppKit.h>

#include <string>

#import "madoverse/app_theme_macos.h"

namespace theme = madoverse::theme;

// ---- JSON from the API ---------------------------------------------------------------------------
inline NSString* Str(id v) {
    if ([v isKindOfClass:NSString.class]) return v;
    if ([v isKindOfClass:NSNumber.class]) return [v stringValue];
    return @"";
}
inline NSDictionary* Dict(id v) { return [v isKindOfClass:NSDictionary.class] ? v : nil; }
inline NSArray* Arr(id v) { return [v isKindOfClass:NSArray.class] ? v : @[]; }
inline BOOL Bool(id v) { return [v isKindOfClass:NSNumber.class] && [v boolValue]; }
inline double Num(id v, double fallback) {
    if ([v isKindOfClass:NSNumber.class] || [v isKindOfClass:NSString.class]) return [v doubleValue];
    return fallback;
}
inline NSString* Query(NSString* s) {
    NSMutableCharacterSet* allowed = [NSCharacterSet.URLQueryAllowedCharacterSet mutableCopy];
    [allowed removeCharactersInString:@"&=+?#"];
    NSString* q = [s stringByAddingPercentEncodingWithAllowedCharacters:allowed];
    return q ? q : @"";
}
inline std::string Utf8(NSString* s) {
    const char* c = s.UTF8String;
    return c ? c : "";
}
inline NSString* NS(const std::string& s) {
    NSString* n = [NSString stringWithUTF8String:s.c_str()];
    return n ? n : @"";
}

// ---- the loopback API ----------------------------------------------------------------------------
@interface MVApi : NSObject
@property(nonatomic) int port;
@property(nonatomic, copy) NSString* token;
@property(nonatomic, strong) NSURLSession* session;
- (BOOL)ready;
// done(status, JSON or nil, body) on the main thread; status 0: no answer.
- (void)request:(NSString*)method path:(NSString*)path body:(id)body done:(void (^)(NSInteger, id, NSData*))done;
- (void)get:(NSString*)path done:(void (^)(NSInteger, id, NSData*))done;
- (void)post:(NSString*)path body:(id)body done:(void (^)(NSInteger, id, NSData*))done;
@end
// A failed request in words.
NSString* Failure(NSInteger status, id json);

// ---- the Studio's and the Window's words ---------------------------------------------------------
NSDictionary<NSString*, NSString*>* StateLabels(void);  // job states
NSDictionary<NSString*, NSString*>* StageLabels(void);  // import stages I1..I7
NSDictionary<NSString*, NSString*>* ItemLabels(void);   // a photo's elements
NSDictionary<NSString*, NSString*>* EffectLabels(void); // effects and sounds
NSDictionary<NSString*, NSString*>* FieldLabels(void);  // what a decision asks
NSDictionary<NSString*, NSString*>* ChoiceLabels(void); // a decision's choices
NSDictionary<NSString*, NSString*>* EyeStates(void);    // the eye's states
NSString* SceneTitle(NSDictionary* scene);
NSString* DepthText(NSDictionary* scene);
NSString* ItemText(NSDictionary* item); // an element with what it moves and sounds
NSString* SceneKey(NSDictionary* scene); // "pack@version"

// ---- views and controls --------------------------------------------------------------------------
// A block as a control's action; the block lives as long as the control.
void OnAction(NSControl* control, void (^block)(void));
NSTextField* Label(NSString* text, CGFloat size, BOOL bold); // body text, one line
NSTextField* Wrapping(NSString* text, CGFloat width);
NSTextField* ThemeLabel(NSFont* font, NSColor* colour);
void Relabel(NSControl* control, NSString* label); // the tooltip and the accessibility label
NSImage* Symbol(NSString* name, CGFloat points);   // an SF Symbol, semibold
NSImage* Glyph(NSString* name, CGFloat points);    // an SF Symbol, medium, made once
NSStackView* Row(NSArray<NSView*>* views);
void ClearStack(NSStackView* stack);
// A vertical stack in a scroll view that grows downwards.
NSScrollView* ScrollingStack(NSStackView* __strong* out);
// The picture of a scene filling size with rounded corners, or a stand-in in the accent (the
// design's flat landscape) without one.
NSImage* SceneImage(NSImage* thumbnail, NSSize size, CGFloat radius);
// What a layer's contents takes for a picture (any format NSImage reads, HEIC too); nil for nil.
id LayerImage(NSImage* image);
// The mean luma of a picture (light or dark text over it).
double MeanLuma(NSImage* image);

@interface MVFlippedView : NSView
@end

// An On/Off switch in the design's colours (the accent when On); NSSwitch would take the system's.
@interface MVSwitch : NSControl
@property(nonatomic) BOOL on;
@end
MVSwitch* Switch(BOOL on, NSString* label, void (^changed)(BOOL));

// A round button (44 pt): clear or filled, a faint fill under the pointer.
@interface MVRoundButton : NSButton
@property(nonatomic, strong) NSColor* fill; // nil: clear
@property(nonatomic, strong) NSColor* hoverFill;
@property(nonatomic, strong) NSColor* rim;  // nil: none (the library's outlined buttons)
@end
MVRoundButton* RoundButton(NSString* symbol, CGFloat points, NSString* label, id target, SEL action);

// A text pill (Library.dc.html, Import.dc.html, Align.dc.html): tabs, filters and choices, the
// black button, the one blue button, and quiet outlined ones (library_window_macos.mm).
typedef NS_ENUM(NSInteger, MVPillStyle) {
    MVPillTab,     // ink when chosen, clear otherwise
    MVPillFilter,  // ink when chosen, outlined otherwise
    MVPillPrimary, // black
    MVPillAccent,  // ultramarine (approve: the one strong blue of the screen)
    MVPillOutline, // outlined
};
@interface MVPillButton : NSButton
@property(nonatomic) MVPillStyle pillStyle;
@property(nonatomic) BOOL chosen;
+ (instancetype)pill:(NSString*)title style:(MVPillStyle)style;
@end
MVPillButton* Pill(NSString* title, MVPillStyle style, void (^action)(void));

// ---- the depth library (library_depth_macos.mm), the library window's second view -----------------
@interface MVDepthLibraryView : NSView
@property(nonatomic, weak) MVApi* api;                 // the eye, from the status
@property(nonatomic, copy) void (^onPick)(NSString* key); // a print chosen (its SceneKey)
// The prints: each {key, pack_id, title, line, image (NSImage or none), active, in_filter, new}.
- (void)setPrints:(NSArray<NSDictionary*>*)prints chosen:(NSString*)chosen;
- (void)choose:(NSString*)key;
- (void)start; // 30 Hz while shown
- (void)stop;
@end

// ---- the globe (library_globe_macos.mm), the library window's third view ---------------------------
// ui-design-brief.md 6 C, design/IdeaGlobe.dc.html: the scenes at their places on an orthographic
// earth (Natural Earth's land, madoverse/globe.hpp), those without a place below. No place is kept or
// logged here: the controller has the Studio keep them (library.json).
@interface MVGlobeLibraryView : NSView
@property(nonatomic, copy) void (^onPick)(NSString* key); // a scene chosen: a pin, a row, or one without a place
@property(nonatomic, copy) void (^onOpen)(NSString* key); // its card's 「この窓をひらく」
// The scenes: each {key, title, image (NSImage or none), active, lat, lon, source}; no lat and lon: no place.
- (void)setPlaces:(NSArray<NSDictionary*>*)places chosen:(NSString*)chosen;
- (void)choose:(NSString*)key; // turns its place to the front
- (void)start;                 // 30 Hz while shown
- (void)stop;
@end
// The scene panel's small globe that sets a place: drag it until the place is under the cross.
@interface MVGlobePicker : NSView
@property(nonatomic, copy) void (^onTurn)(void);
- (void)showPlace:(NSDictionary*)place; // {lat, lon}, or nil for none
- (NSDictionary*)centre;                // {lat, lon} under the cross, to 0.01 degree
@end

// ---- the library and import window (library_window_macos.mm) -------------------------------------
@interface MVLibraryController : NSWindowController
@property(nonatomic, weak) MVApi* api;
@property(nonatomic, copy) void (^onClose)(void);
- (instancetype)initWithApi:(MVApi*)api;
// 0 the library, 1 import, 2 the trash.
- (void)showTab:(NSInteger)tab;
// Photos, videos and panoramas to import: the rights first (SPEC 15.5).
- (void)importURLs:(NSArray<NSURL*>*)urls;
// Reads the scenes again while shown (another experience mode lists other packs, SPEC 6.9).
- (void)refresh;
@end
