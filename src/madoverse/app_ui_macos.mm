// The app's own controls on macOS (docs/madoverse/app-ui.md, the user's decisions of 2026-10-22;
// first version 2026-10-23), compiled with ARC:
//   - a menu bar item and the application menu: scenes, the display window (Cmd-O), tracking
//     (Cmd-T), the start-up alignment again (Cmd-R), volume, the library and import (Cmd-L), the
//     control page in a browser for settings and diagnostics (Cmd-,), quit (Cmd-Q);
//   - the control strip over the full-screen display, only when called (the mouse, a click or
//     Tab) and gone after 3 s untouched, with labels in the display's corners while it shows (the
//     logo, the scene, tracking, the keys, what moves and sounds; the tracking one also while the
//     face is lost), as in the design (docs/madoverse/ui-design-brief.md 4.1, design/Main.dc.html);
//   - the library and import window: thumbnails, switching, favourites, the trash and a photo's
//     elements On/Off; files dropped on it or on the Dock icon go to the Studio's import folder
//     after the rights confirmation (SPEC 15.5), then progress, decisions, the preview and approval.
// They hold no logic of their own: every state comes from the Window's loopback API (/api/v1/...)
// and the Studio's through the Window's relay (/studio/api/v1/...), and every action is a request
// with the session token handed over inside this process (SPEC 7.2). The Web control page stays for
// browsers and other devices. Colours, type, radii and motion come from the theme
// (app_theme_macos.h).
#import "madoverse/app_ui_macos.h"
#import "madoverse/app_theme_macos.h"

#import <CoreText/CoreText.h>
#import <QuartzCore/QuartzCore.h>
#import <objc/runtime.h>

// a ?: b, the usual Objective-C fallback.
#pragma clang diagnostic ignored "-Wgnu-conditional-omitted-operand"

#include <cmath>
#include <optional>
#include <string>
#include <vector>

#include "madoverse/app_strip.hpp"
#include "madoverse/window_app.hpp"

namespace theme = madoverse::theme;

// A block as a control's action: the target lives as long as the control.
@interface MVBlockTarget : NSObject
@property(nonatomic, copy) void (^block)(void);
- (void)fire:(id)sender;
@end
@implementation MVBlockTarget
- (void)fire:(id)sender {
    (void)sender;
    if (self.block) self.block();
}
@end
static char kBlockTargetKey;
static void OnAction(NSControl* control, void (^block)(void)) {
    MVBlockTarget* target = [[MVBlockTarget alloc] init];
    target.block = block;
    objc_setAssociatedObject(control, &kBlockTargetKey, target, OBJC_ASSOCIATION_RETAIN_NONATOMIC);
    control.target = target;
    control.action = @selector(fire:);
}

#pragma mark - small helpers

static NSString* Str(id v) {
    if ([v isKindOfClass:NSString.class]) return v;
    if ([v isKindOfClass:NSNumber.class]) return [v stringValue];
    return @"";
}
static NSDictionary* Dict(id v) { return [v isKindOfClass:NSDictionary.class] ? v : nil; }
static NSArray* Arr(id v) { return [v isKindOfClass:NSArray.class] ? v : @[]; }
static BOOL Bool(id v) { return [v isKindOfClass:NSNumber.class] && [v boolValue]; }
static double Num(id v, double fallback) {
    if ([v isKindOfClass:NSNumber.class] || [v isKindOfClass:NSString.class]) return [v doubleValue];
    return fallback;
}
static NSString* Query(NSString* s) {
    NSMutableCharacterSet* allowed = [NSCharacterSet.URLQueryAllowedCharacterSet mutableCopy];
    [allowed removeCharactersInString:@"&=+?#"];
    return [s stringByAddingPercentEncodingWithAllowedCharacters:allowed] ?: @"";
}

static NSTextField* Label(NSString* text, CGFloat size, BOOL bold) {
    NSTextField* l = [NSTextField labelWithString:text ?: @""];
    l.font = theme::body(size, bold ? 700 : 400);
    l.lineBreakMode = NSLineBreakByTruncatingTail;
    return l;
}
static NSTextField* Wrapping(NSString* text, CGFloat width) {
    NSTextField* l = [NSTextField wrappingLabelWithString:text ?: @""];
    l.preferredMaxLayoutWidth = width;
    l.selectable = NO;
    return l;
}
static NSImage* Symbol(NSString* name, CGFloat points) {
    NSImage* image = [NSImage imageWithSystemSymbolName:name accessibilityDescription:nil];
    return [image imageWithSymbolConfiguration:[NSImageSymbolConfiguration configurationWithPointSize:points weight:NSFontWeightSemibold]];
}

static NSDictionary<NSString*, NSString*>* StateLabels(void) {
    return @{@"queued" : @"待機中", @"running" : @"処理中", @"suspended" : @"再開待ち", @"needs_decision" : @"確認が必要",
             @"preview_ready" : @"プレビュー確認待ち", @"installed" : @"登録済み", @"failed" : @"失敗", @"cancelled" : @"取消",
             @"discarded" : @"破棄", @"rejected" : @"取り込めません", @"expired" : @"期限切れ"};
}
static NSDictionary<NSString*, NSString*>* StageLabels(void) {
    return @{@"I1" : @"調査", @"I2" : @"区間選択", @"I3" : @"正規化", @"I4" : @"画角と向き", @"I5" : @"奥行き化・補完", @"I7" : @"検査・プレビュー"};
}
static NSDictionary<NSString*, NSString*>* ItemLabels(void) {
    return @{@"sky" : @"空・雲", @"sea" : @"海", @"lake" : @"湖・水面", @"river" : @"川", @"waterfall" : @"滝", @"trees" : @"木",
             @"plants" : @"草・植物・花", @"fire" : @"火", @"town" : @"町・通り", @"mountain" : @"山", @"beach" : @"砂浜",
             @"movers" : @"人・動物・車", @"birds" : @"鳥", @"mist" : @"かすみ"};
}
static NSDictionary<NSString*, NSString*>* EffectLabels(void) {
    return @{@"clouds" : @"雲の流れ", @"shade" : @"雲の影", @"sea" : @"波", @"lake" : @"さざ波", @"river" : @"流れ", @"waterfall" : @"滝の流れ",
             @"trees" : @"木の揺れ", @"plants" : @"草花の揺れ", @"birds" : @"鳥", @"daylight" : @"光の変化", @"haze" : @"かすみ",
             @"sea_bed" : @"波の音", @"lake_bed" : @"水音", @"river_bed" : @"せせらぎ", @"waterfall_bed" : @"滝の音", @"leaves_bed" : @"葉ずれ",
             @"town_bed" : @"町のざわめき", @"fire_bed" : @"焚き火", @"wind_bed" : @"風", @"waves" : @"打ち寄せる波", @"bird_calls" : @"鳥の声",
             @"bell" : @"鐘"};
}
static NSDictionary<NSString*, NSString*>* FieldLabels(void) {
    return @{@"loop_length_s" : @"ループの長さ（秒）", @"segment_start_s" : @"開始位置（秒）", @"front_azimuth_deg" : @"正面の方位（度、右が+）",
             @"projection" : @"写真の種類", @"hfov_deg" : @"水平画角（度）", @"vfov_deg" : @"垂直画角（度）", @"save_as" : @"残し方"};
}
static NSDictionary<NSString*, NSString*>* ChoiceLabels(void) {
    return @{@"perspective" : @"普通の写真", @"cylindrical" : @"円筒パノラマ", @"equirectangular" : @"360度パノラマ",
             @"d0" : @"平面の動画として残す（奥行きなし）", @"d2" : @"奥行き付き（開始位置を選び直す）"};
}
static NSDictionary<NSString*, NSString*>* EyeStates(void) {
    return @{@"tracking" : @"追跡中", @"holding" : @"直前の視点を保持", @"outside_eyebox" : @"観察範囲の外", @"unacquired" : @"顔を探しています",
             @"waiting" : @"追跡を待っています", @"recovering" : @"復帰中"};
}

static NSString* SceneTitle(NSDictionary* scene) {
    NSString* t = Str(scene[@"title"]);
    return t.length ? t : Str(scene[@"pack_id"]);
}
static NSString* DepthText(NSDictionary* scene) {
    if (Bool(scene[@"builtin"]) || [Str(scene[@"pack_id"]) isEqualToString:@"foundation_lab"]) return @"基準シーン";
    NSString* level = Str(scene[@"depth_level"]);
    if (Bool(scene[@"depth_window"])) return [NSString stringWithFormat:@"奥行きあり %@", level];
    if ([level isEqualToString:@"D0"]) return @"平面動画（奥行きなし）";
    if ([level isEqualToString:@"D1"]) return @"全方位（並進の奥行きなし）";
    return level.length ? level : @"基準シーン";
}
// An element of a photo with what it moves and sounds (SPEC 5.9's confirmation list).
static NSString* ItemText(NSDictionary* item) {
    NSString* name = ItemLabels()[Str(item[@"id"])] ?: Str(item[@"id"]);
    NSMutableOrderedSet* what = [NSMutableOrderedSet orderedSet];
    for (id m in Arr(item[@"motion"])) {
        NSString* key = [Str(m) stringByTrimmingCharactersInSet:NSCharacterSet.decimalDigitCharacterSet];
        [what addObject:EffectLabels()[key] ?: Str(m)];
    }
    for (id s in Arr(item[@"sound"])) [what addObject:EffectLabels()[Str(s)] ?: Str(s)];
    if (!what.count) return [name stringByAppendingString:@"（動き・音なし）"];
    return [NSString stringWithFormat:@"%@：%@", name, [what.array componentsJoinedByString:@"・"]];
}

#pragma mark - the loopback API

@interface MVApi : NSObject
@property(nonatomic) int port;
@property(nonatomic, copy) NSString* token;
@property(nonatomic, strong) NSURLSession* session;
@end

@implementation MVApi
- (instancetype)init {
    if ((self = [super init])) {
        NSURLSessionConfiguration* c = NSURLSessionConfiguration.ephemeralSessionConfiguration;
        c.timeoutIntervalForRequest = 60;
        c.HTTPShouldSetCookies = NO;
        c.URLCache = nil;
        c.requestCachePolicy = NSURLRequestReloadIgnoringLocalCacheData;
        c.connectionProxyDictionary = @{}; // loopback: never through a proxy
        _session = [NSURLSession sessionWithConfiguration:c];
    }
    return self;
}
- (BOOL)ready {
    return self.port > 0 && self.token.length > 0;
}
// done(status, JSON or nil, body) on the main thread; status 0: no answer.
- (void)request:(NSString*)method path:(NSString*)path body:(id)body done:(void (^)(NSInteger, id, NSData*))done {
    if (!self.ready) {
        if (done) done(0, nil, nil);
        return;
    }
    NSURL* url = [NSURL URLWithString:[NSString stringWithFormat:@"http://127.0.0.1:%d%@", self.port, path]];
    NSMutableURLRequest* r = [NSMutableURLRequest requestWithURL:url];
    r.HTTPMethod = method;
    if (![method isEqualToString:@"GET"]) {
        [r setValue:self.token forHTTPHeaderField:@"X-Madoverse-Token"];
        if (body) {
            r.HTTPBody = [NSJSONSerialization dataWithJSONObject:body options:0 error:nil];
            [r setValue:@"application/json" forHTTPHeaderField:@"Content-Type"];
        }
    }
    [[self.session dataTaskWithRequest:r
                     completionHandler:^(NSData* data, NSURLResponse* response, NSError* error) {
                         NSHTTPURLResponse* http = [response isKindOfClass:NSHTTPURLResponse.class] ? (NSHTTPURLResponse*)response : nil;
                         const NSInteger status = error || !http ? 0 : http.statusCode;
                         id json = nil;
                         if (data.length && [[http valueForHTTPHeaderField:@"Content-Type"] hasPrefix:@"application/json"])
                             json = [NSJSONSerialization JSONObjectWithData:data options:0 error:nil];
                         dispatch_async(dispatch_get_main_queue(), ^{
                             if (done) done(status, json, data);
                         });
                     }] resume];
}
- (void)get:(NSString*)path done:(void (^)(NSInteger, id, NSData*))done {
    [self request:@"GET" path:path body:nil done:done];
}
- (void)post:(NSString*)path body:(id)body done:(void (^)(NSInteger, id, NSData*))done {
    [self request:@"POST" path:path body:body ?: @{} done:done];
}
@end

static NSString* Failure(NSInteger status, id json) {
    NSString* e = Str(Dict(json)[@"error"]);
    if (status == 0) return @"窓（Window）が応答しません";
    if (status == 503) return @"Studioが起動していません";
    return e.length ? e : [NSString stringWithFormat:@"%ld", (long)status];
}

#pragma mark - views

@interface MVFlippedView : NSView
@end
@implementation MVFlippedView
- (BOOL)isFlipped {
    return YES;
}
@end

// A vertical stack in a scroll view that grows downwards.
static NSScrollView* ScrollingStack(NSStackView* __strong* out) {
    NSScrollView* scroll = [[NSScrollView alloc] init];
    scroll.hasVerticalScroller = YES;
    scroll.drawsBackground = NO;
    scroll.translatesAutoresizingMaskIntoConstraints = NO;
    MVFlippedView* document = [[MVFlippedView alloc] init];
    document.translatesAutoresizingMaskIntoConstraints = NO;
    NSStackView* stack = [[NSStackView alloc] init];
    stack.orientation = NSUserInterfaceLayoutOrientationVertical;
    stack.alignment = NSLayoutAttributeLeading;
    stack.spacing = 8;
    stack.edgeInsets = NSEdgeInsetsMake(14, 14, 14, 14);
    stack.translatesAutoresizingMaskIntoConstraints = NO;
    [document addSubview:stack];
    scroll.documentView = document;
    [NSLayoutConstraint activateConstraints:@[
        [document.leadingAnchor constraintEqualToAnchor:scroll.contentView.leadingAnchor],
        [document.trailingAnchor constraintEqualToAnchor:scroll.contentView.trailingAnchor],
        [document.topAnchor constraintEqualToAnchor:scroll.contentView.topAnchor],
        [stack.leadingAnchor constraintEqualToAnchor:document.leadingAnchor],
        [stack.trailingAnchor constraintEqualToAnchor:document.trailingAnchor],
        [stack.topAnchor constraintEqualToAnchor:document.topAnchor],
        [stack.bottomAnchor constraintEqualToAnchor:document.bottomAnchor],
    ]];
    *out = stack;
    return scroll;
}
static void ClearStack(NSStackView* stack) {
    for (NSView* v in [stack.arrangedSubviews copy]) {
        [stack removeArrangedSubview:v];
        [v removeFromSuperview];
    }
}
static NSStackView* Row(NSArray<NSView*>* views) {
    NSStackView* row = [NSStackView stackViewWithViews:views];
    row.orientation = NSUserInterfaceLayoutOrientationHorizontal;
    row.spacing = 8;
    return row;
}

// Drop files here (or click to choose them).
@interface MVDropView : NSView
@property(nonatomic, copy) void (^onFiles)(NSArray<NSURL*>*);
@property(nonatomic, copy) void (^onClick)(void);
@property(nonatomic) BOOL enabled;
@property(nonatomic) BOOL highlighted;
@property(nonatomic, strong) NSTextField* label;
@end

@implementation MVDropView
- (instancetype)initWithFrame:(NSRect)frame {
    if ((self = [super initWithFrame:frame])) {
        _enabled = YES;
        [self registerForDraggedTypes:@[ NSPasteboardTypeFileURL ]];
        _label = Label(@"", 14, NO);
        _label.alignment = NSTextAlignmentCenter;
        _label.textColor = NSColor.secondaryLabelColor;
        _label.translatesAutoresizingMaskIntoConstraints = NO;
        [self addSubview:_label];
        [NSLayoutConstraint activateConstraints:@[
            [_label.centerXAnchor constraintEqualToAnchor:self.centerXAnchor], [_label.centerYAnchor constraintEqualToAnchor:self.centerYAnchor]
        ]];
    }
    return self;
}
- (void)drawRect:(NSRect)rect {
    (void)rect;
    NSBezierPath* path = [NSBezierPath bezierPathWithRoundedRect:NSInsetRect(self.bounds, 3, 3) xRadius:12 yRadius:12];
    const CGFloat dash[] = {8, 5};
    [path setLineDash:dash count:2 phase:0];
    path.lineWidth = 2;
    if (self.highlighted) {
        [theme::accent(0.12) setFill];
        [path fill];
    }
    [(self.highlighted ? theme::accent() : (self.enabled ? NSColor.tertiaryLabelColor : NSColor.quaternaryLabelColor)) setStroke];
    [path stroke];
}
- (NSArray<NSURL*>*)urls:(id<NSDraggingInfo>)info {
    return [info.draggingPasteboard readObjectsForClasses:@[ NSURL.class ] options:@{NSPasteboardURLReadingFileURLsOnlyKey : @YES}] ?: @[];
}
- (NSDragOperation)draggingEntered:(id<NSDraggingInfo>)info {
    if (!self.enabled || ![self urls:info].count) return NSDragOperationNone;
    self.highlighted = YES;
    [self setNeedsDisplay:YES];
    return NSDragOperationCopy;
}
- (void)draggingExited:(id<NSDraggingInfo>)info {
    (void)info;
    self.highlighted = NO;
    [self setNeedsDisplay:YES];
}
- (BOOL)performDragOperation:(id<NSDraggingInfo>)info {
    self.highlighted = NO;
    [self setNeedsDisplay:YES];
    NSArray* urls = [self urls:info];
    if (urls.count && self.onFiles) self.onFiles(urls);
    return urls.count > 0;
}
- (void)mouseUp:(NSEvent*)event {
    (void)event;
    if (self.enabled && self.onClick) self.onClick();
}
@end

// A library tile: double-click shows the scene.
@interface MVTileView : NSView
@property(nonatomic, copy) void (^onDoubleClick)(void);
@end
@implementation MVTileView
- (void)mouseDown:(NSEvent*)event {
    [super mouseDown:event];
    if (event.clickCount == 2 && self.onDoubleClick) self.onDoubleClick();
}
@end

@interface MVSceneItem : NSCollectionViewItem
@property(nonatomic, strong) NSImageView* thumb;
@property(nonatomic, strong) NSTextField* titleLabel;
@property(nonatomic, strong) NSTextField* badgeLabel;
@property(nonatomic, strong) NSTextField* activeLabel;
@end

@implementation MVSceneItem
- (void)loadView {
    MVTileView* v = [[MVTileView alloc] initWithFrame:NSMakeRect(0, 0, 216, 194)];
    v.wantsLayer = YES;
    v.layer.cornerRadius = 10;
    v.layer.masksToBounds = YES;
    v.layer.backgroundColor = [NSColor colorWithWhite:0.5 alpha:0.12].CGColor;
    self.thumb = [[NSImageView alloc] initWithFrame:NSMakeRect(0, 54, 216, 140)];
    self.thumb.imageScaling = NSImageScaleProportionallyUpOrDown;
    self.thumb.wantsLayer = YES;
    self.thumb.layer.backgroundColor = [NSColor colorWithWhite:0.12 alpha:1].CGColor;
    [v addSubview:self.thumb];
    self.titleLabel = Label(@"", 13, YES);
    self.titleLabel.frame = NSMakeRect(10, 28, 196, 20);
    [v addSubview:self.titleLabel];
    self.badgeLabel = Label(@"", 11, NO);
    self.badgeLabel.textColor = NSColor.secondaryLabelColor;
    self.badgeLabel.frame = NSMakeRect(10, 8, 196, 16);
    [v addSubview:self.badgeLabel];
    self.activeLabel = Label(@" 表示中 ", 11, YES);
    self.activeLabel.textColor = NSColor.whiteColor;
    self.activeLabel.drawsBackground = YES;
    self.activeLabel.backgroundColor = NSColor.systemGreenColor;
    self.activeLabel.frame = NSMakeRect(8, 168, 52, 18);
    self.activeLabel.alignment = NSTextAlignmentCenter;
    self.activeLabel.hidden = YES;
    [v addSubview:self.activeLabel];
    self.view = v;
}
- (void)setSelected:(BOOL)selected {
    [super setSelected:selected];
    self.view.layer.borderWidth = selected ? 3 : 0;
    self.view.layer.borderColor = theme::accent().CGColor;
}
@end

#pragma mark - the library and import window

@interface MVLibraryController : NSWindowController <NSCollectionViewDataSource, NSCollectionViewDelegate, NSTableViewDataSource, NSTableViewDelegate, NSWindowDelegate>
@property(nonatomic, weak) MVApi* api;
@property(nonatomic, copy) void (^onClose)(void);
@property(nonatomic, strong) NSSegmentedControl* tabs;
@property(nonatomic, strong) NSView* libraryPane;
@property(nonatomic, strong) NSView* importPane;
@property(nonatomic, strong) NSCollectionView* collection;
@property(nonatomic, strong) NSStackView* sceneDetail;
@property(nonatomic, strong) NSTextField* libraryNote;
@property(nonatomic, strong) NSArray* scenes;                    // the Window's /api/v1/scenes
@property(nonatomic, strong) NSDictionary* studioPacks;          // pack_id -> the Studio's library entry
@property(nonatomic, strong) NSDictionary* studioStatus;
@property(nonatomic) BOOL studioUp;
@property(nonatomic, copy) NSString* selectedKey;
@property(nonatomic, copy) NSString* detailKey;
@property(nonatomic, strong) NSArray* detailItems;               // the selected pack's elements
@property(nonatomic, strong) NSMutableDictionary<NSString*, NSImage*>* thumbnails;
@property(nonatomic, strong) NSMutableDictionary<NSString*, NSNumber*>* thumbnailTries;
@property(nonatomic, strong) MVDropView* drop;
@property(nonatomic, strong) NSTextField* studioLine;
@property(nonatomic, strong) NSTableView* jobsTable;
@property(nonatomic, strong) NSArray* jobs;
@property(nonatomic, copy) NSString* selectedJob;
@property(nonatomic, copy) NSString* jobSignature;
@property(nonatomic, strong) NSStackView* jobDetail;
@property(nonatomic, strong) NSMutableArray<NSURL*>* pending;    // files waiting for their rights confirmation
@property(nonatomic, strong) NSTimer* timer;
@property(nonatomic, strong) NSTextField* message;
@end

@implementation MVLibraryController

- (instancetype)initWithApi:(MVApi*)api {
    NSWindow* w = [[NSWindow alloc] initWithContentRect:NSMakeRect(0, 0, 1040, 680)
                                              styleMask:NSWindowStyleMaskTitled | NSWindowStyleMaskClosable | NSWindowStyleMaskResizable |
                                                        NSWindowStyleMaskMiniaturizable
                                                backing:NSBackingStoreBuffered
                                                  defer:YES];
    if ((self = [super initWithWindow:w])) {
        _api = api;
        _thumbnails = [NSMutableDictionary dictionary];
        _thumbnailTries = [NSMutableDictionary dictionary];
        _pending = [NSMutableArray array];
        _scenes = @[];
        _jobs = @[];
        w.title = @"ライブラリと取込";
        w.minSize = NSMakeSize(820, 520);
        w.releasedWhenClosed = NO;
        w.delegate = self;
        [self build];
        [w center];
    }
    return self;
}

- (void)build {
    NSView* root = self.window.contentView;
    self.tabs = [NSSegmentedControl segmentedControlWithLabels:@[ @"ライブラリ", @"取込" ]
                                                  trackingMode:NSSegmentSwitchTrackingSelectOne
                                                        target:self
                                                        action:@selector(tabChanged:)];
    self.tabs.selectedSegment = 0;
    self.tabs.translatesAutoresizingMaskIntoConstraints = NO;
    [root addSubview:self.tabs];
    self.message = Label(@"", 12, NO);
    self.message.textColor = NSColor.systemOrangeColor;
    self.message.translatesAutoresizingMaskIntoConstraints = NO;
    [root addSubview:self.message];

    // Library: the tiles on the left, the chosen scene on the right.
    self.libraryPane = [[NSView alloc] init];
    self.libraryPane.translatesAutoresizingMaskIntoConstraints = NO;
    [root addSubview:self.libraryPane];
    NSCollectionViewFlowLayout* layout = [[NSCollectionViewFlowLayout alloc] init];
    layout.itemSize = NSMakeSize(216, 194);
    layout.minimumInteritemSpacing = 14;
    layout.minimumLineSpacing = 14;
    layout.sectionInset = NSEdgeInsetsMake(16, 16, 16, 16);
    self.collection = [[NSCollectionView alloc] initWithFrame:NSMakeRect(0, 0, 700, 600)];
    self.collection.collectionViewLayout = layout;
    self.collection.dataSource = self;
    self.collection.delegate = self;
    self.collection.selectable = YES;
    self.collection.allowsMultipleSelection = NO;
    self.collection.backgroundColors = @[ NSColor.clearColor ];
    self.collection.autoresizingMask = NSViewWidthSizable;
    [self.collection registerClass:MVSceneItem.class forItemWithIdentifier:@"scene"];
    NSScrollView* tiles = [[NSScrollView alloc] init];
    tiles.documentView = self.collection;
    tiles.hasVerticalScroller = YES;
    tiles.drawsBackground = NO;
    tiles.translatesAutoresizingMaskIntoConstraints = NO;
    [self.libraryPane addSubview:tiles];
    NSStackView* detail = nil;
    NSScrollView* detailScroll = ScrollingStack(&detail);
    self.sceneDetail = detail;
    [self.libraryPane addSubview:detailScroll];
    self.libraryNote = Label(@"", 11, NO);
    self.libraryNote.textColor = NSColor.secondaryLabelColor;
    self.libraryNote.translatesAutoresizingMaskIntoConstraints = NO;
    [self.libraryPane addSubview:self.libraryNote];
    [NSLayoutConstraint activateConstraints:@[
        [tiles.leadingAnchor constraintEqualToAnchor:self.libraryPane.leadingAnchor],
        [tiles.topAnchor constraintEqualToAnchor:self.libraryPane.topAnchor],
        [tiles.bottomAnchor constraintEqualToAnchor:self.libraryNote.topAnchor constant:-6],
        [detailScroll.leadingAnchor constraintEqualToAnchor:tiles.trailingAnchor],
        [detailScroll.trailingAnchor constraintEqualToAnchor:self.libraryPane.trailingAnchor],
        [detailScroll.topAnchor constraintEqualToAnchor:self.libraryPane.topAnchor],
        [detailScroll.bottomAnchor constraintEqualToAnchor:self.libraryPane.bottomAnchor],
        [detailScroll.widthAnchor constraintEqualToConstant:300],
        [self.libraryNote.leadingAnchor constraintEqualToAnchor:self.libraryPane.leadingAnchor constant:16],
        [self.libraryNote.trailingAnchor constraintLessThanOrEqualToAnchor:detailScroll.leadingAnchor constant:-8],
        [self.libraryNote.bottomAnchor constraintEqualToAnchor:self.libraryPane.bottomAnchor constant:-8],
    ]];

    // Import: the drop area, the Studio's state, the jobs and the chosen job.
    self.importPane = [[NSView alloc] init];
    self.importPane.translatesAutoresizingMaskIntoConstraints = NO;
    self.importPane.hidden = YES;
    [root addSubview:self.importPane];
    self.drop = [[MVDropView alloc] initWithFrame:NSZeroRect];
    self.drop.translatesAutoresizingMaskIntoConstraints = NO;
    self.drop.label.stringValue = @"写真・動画・パノラマをここにドロップ（クリックで選ぶ）";
    __weak MVLibraryController* weakSelf = self;
    self.drop.onFiles = ^(NSArray<NSURL*>* urls) {
        [weakSelf importURLs:urls];
    };
    self.drop.onClick = ^{
        [weakSelf chooseFiles];
    };
    [self.importPane addSubview:self.drop];
    self.studioLine = Label(@"", 11, NO);
    self.studioLine.textColor = NSColor.secondaryLabelColor;
    self.studioLine.translatesAutoresizingMaskIntoConstraints = NO;
    [self.importPane addSubview:self.studioLine];
    self.jobsTable = [[NSTableView alloc] init];
    NSTableColumn* column = [[NSTableColumn alloc] initWithIdentifier:@"job"];
    column.title = @"取込";
    column.width = 320;
    [self.jobsTable addTableColumn:column];
    self.jobsTable.headerView = nil;
    self.jobsTable.rowHeight = 42;
    self.jobsTable.dataSource = self;
    self.jobsTable.delegate = self;
    self.jobsTable.style = NSTableViewStyleInset;
    NSScrollView* jobsScroll = [[NSScrollView alloc] init];
    jobsScroll.documentView = self.jobsTable;
    jobsScroll.hasVerticalScroller = YES;
    jobsScroll.translatesAutoresizingMaskIntoConstraints = NO;
    [self.importPane addSubview:jobsScroll];
    NSStackView* jd = nil;
    NSScrollView* jobDetailScroll = ScrollingStack(&jd);
    self.jobDetail = jd;
    [self.importPane addSubview:jobDetailScroll];
    [NSLayoutConstraint activateConstraints:@[
        [self.drop.leadingAnchor constraintEqualToAnchor:self.importPane.leadingAnchor constant:16],
        [self.drop.trailingAnchor constraintEqualToAnchor:self.importPane.trailingAnchor constant:-16],
        [self.drop.topAnchor constraintEqualToAnchor:self.importPane.topAnchor constant:4],
        [self.drop.heightAnchor constraintEqualToConstant:96],
        [self.studioLine.leadingAnchor constraintEqualToAnchor:self.importPane.leadingAnchor constant:18],
        [self.studioLine.trailingAnchor constraintLessThanOrEqualToAnchor:self.importPane.trailingAnchor constant:-16],
        [self.studioLine.topAnchor constraintEqualToAnchor:self.drop.bottomAnchor constant:6],
        [jobsScroll.leadingAnchor constraintEqualToAnchor:self.importPane.leadingAnchor constant:8],
        [jobsScroll.topAnchor constraintEqualToAnchor:self.studioLine.bottomAnchor constant:8],
        [jobsScroll.bottomAnchor constraintEqualToAnchor:self.importPane.bottomAnchor constant:-8],
        [jobsScroll.widthAnchor constraintEqualToConstant:340],
        [jobDetailScroll.leadingAnchor constraintEqualToAnchor:jobsScroll.trailingAnchor constant:8],
        [jobDetailScroll.trailingAnchor constraintEqualToAnchor:self.importPane.trailingAnchor],
        [jobDetailScroll.topAnchor constraintEqualToAnchor:jobsScroll.topAnchor],
        [jobDetailScroll.bottomAnchor constraintEqualToAnchor:self.importPane.bottomAnchor],
    ]];

    for (NSView* pane in @[ self.libraryPane, self.importPane ])
        [NSLayoutConstraint activateConstraints:@[
            [pane.leadingAnchor constraintEqualToAnchor:root.leadingAnchor],
            [pane.trailingAnchor constraintEqualToAnchor:root.trailingAnchor],
            [pane.topAnchor constraintEqualToAnchor:self.tabs.bottomAnchor constant:10],
            [pane.bottomAnchor constraintEqualToAnchor:root.bottomAnchor],
        ]];
    [NSLayoutConstraint activateConstraints:@[
        [self.tabs.topAnchor constraintEqualToAnchor:root.topAnchor constant:12],
        [self.tabs.centerXAnchor constraintEqualToAnchor:root.centerXAnchor],
        [self.message.centerYAnchor constraintEqualToAnchor:self.tabs.centerYAnchor],
        [self.message.trailingAnchor constraintEqualToAnchor:root.trailingAnchor constant:-16],
        [self.message.leadingAnchor constraintGreaterThanOrEqualToAnchor:self.tabs.trailingAnchor constant:12],
    ]];
}

- (void)say:(NSString*)text {
    self.message.stringValue = text ?: @"";
    NSString* shown = self.message.stringValue;
    dispatch_after(dispatch_time(DISPATCH_TIME_NOW, 6 * NSEC_PER_SEC), dispatch_get_main_queue(), ^{
        if ([self.message.stringValue isEqualToString:shown]) self.message.stringValue = @"";
    });
}

- (void)showTab:(NSInteger)tab {
    [self showWindow:nil];
    self.tabs.selectedSegment = tab;
    [self tabChanged:self.tabs];
    [self.window makeKeyAndOrderFront:nil];
    [NSApp activateIgnoringOtherApps:YES];
    if (!self.timer) {
        self.timer = [NSTimer scheduledTimerWithTimeInterval:1.5 target:self selector:@selector(refresh) userInfo:nil repeats:YES];
        self.timer.tolerance = 0.3;
    }
    [self refresh];
}
- (void)tabChanged:(NSSegmentedControl*)sender {
    self.libraryPane.hidden = sender.selectedSegment != 0;
    self.importPane.hidden = sender.selectedSegment != 1;
    [self refresh];
}
- (void)windowWillClose:(NSNotification*)note {
    (void)note;
    [self.timer invalidate];
    self.timer = nil;
    if (self.onClose) self.onClose();
}
- (BOOL)isOpen {
    return self.window.isVisible;
}

#pragma mark refresh

- (void)refresh {
    if (!self.window.isVisible) return;
    __weak MVLibraryController* weakSelf = self;
    [self.api get:@"/api/v1/scenes"
             done:^(NSInteger status, id json, NSData* data) {
                 (void)data;
                 if (status != 200 || !Dict(json)) return;
                 [weakSelf scenesArrived:json];
             }];
    [self.api get:@"/studio/api/v1/status"
             done:^(NSInteger status, id json, NSData* data) {
                 (void)data;
                 MVLibraryController* s = weakSelf;
                 s.studioUp = status == 200 && Dict(json);
                 s.studioStatus = s.studioUp ? json : nil;
                 [s studioArrived];
             }];
    [self.api get:@"/studio/api/v1/library"
             done:^(NSInteger status, id json, NSData* data) {
                 (void)data;
                 if (status != 200) return;
                 NSMutableDictionary* packs = [NSMutableDictionary dictionary];
                 for (NSDictionary* p in Arr(Dict(json)[@"packs"]))
                     if (Dict(p)) packs[Str(p[@"pack_id"])] = p;
                 weakSelf.studioPacks = packs;
                 [weakSelf renderSceneDetail:NO];
             }];
    if (!self.importPane.hidden)
        [self.api get:@"/studio/api/v1/jobs?limit=50"
                 done:^(NSInteger status, id json, NSData* data) {
                     (void)data;
                     if (status != 200) {
                         weakSelf.jobs = @[];
                     } else
                         weakSelf.jobs = Arr(Dict(json)[@"jobs"]);
                     [weakSelf jobsArrived];
                 }];
}

static NSString* SceneKey(NSDictionary* scene) {
    return [NSString stringWithFormat:@"%@@%@", Str(scene[@"pack_id"]), Str(scene[@"version"])];
}

- (void)scenesArrived:(NSDictionary*)json {
    NSArray* scenes = Arr(json[@"scenes"]);
    self.libraryNote.stringValue = [NSString stringWithFormat:@"ライブラリ：%@（ダブルクリックで表示）", Str(json[@"library_dir"])];
    BOOL same = scenes.count == self.scenes.count;
    for (NSUInteger i = 0; same && i < scenes.count; ++i)
        same = [SceneKey(scenes[i]) isEqualToString:SceneKey(self.scenes[i])] && Bool(scenes[i][@"active"]) == Bool(self.scenes[i][@"active"]) &&
               [Str(scenes[i][@"title"]) isEqualToString:Str(self.scenes[i][@"title"])];
    self.scenes = scenes;
    if (same) return;
    [self.collection reloadData];
    for (NSUInteger i = 0; i < scenes.count; ++i)
        if (self.selectedKey && [SceneKey(scenes[i]) isEqualToString:self.selectedKey])
            self.collection.selectionIndexPaths = [NSSet setWithObject:[NSIndexPath indexPathForItem:NSInteger(i) inSection:0]];
    [self renderSceneDetail:NO];
}

- (void)studioArrived {
    NSDictionary* s = self.studioStatus;
    self.drop.enabled = self.studioUp;
    self.drop.label.stringValue = self.studioUp ? @"写真・動画・パノラマをここにドロップ（クリックで選ぶ）"
                                                : @"Studioが起動していません：取込はできません（表示・切替・追跡は使えます）";
    [self.drop setNeedsDisplay:YES];
    if (self.studioUp) {
        NSDictionary* lib = Dict(s[@"library"]);
        self.studioLine.stringValue =
            [NSString stringWithFormat:@"取込フォルダー：%@　　ライブラリ %.0f MB／空き %.1f GB", Str(s[@"import_dir"]), Num(lib[@"used_bytes"], 0) / 1048576.0,
                                       Num(lib[@"free_bytes"], 0) / 1073741824.0];
    } else
        self.studioLine.stringValue = @"";
}

#pragma mark library tiles

- (NSInteger)collectionView:(NSCollectionView*)cv numberOfItemsInSection:(NSInteger)section {
    (void)cv;
    (void)section;
    return NSInteger(self.scenes.count);
}
- (NSCollectionViewItem*)collectionView:(NSCollectionView*)cv itemForRepresentedObjectAtIndexPath:(NSIndexPath*)path {
    MVSceneItem* item = [cv makeItemWithIdentifier:@"scene" forIndexPath:path];
    NSDictionary* scene = self.scenes[NSUInteger(path.item)];
    item.titleLabel.stringValue = SceneTitle(scene);
    NSString* problem = Str(scene[@"problem"]);
    item.badgeLabel.stringValue = problem.length ? @"読めません" : DepthText(scene);
    item.activeLabel.hidden = !Bool(scene[@"active"]);
    NSString* key = SceneKey(scene);
    item.thumb.image = self.thumbnails[key] ?: Symbol(Bool(scene[@"builtin"]) ? @"square.grid.3x3" : @"photo", 34);
    item.thumb.contentTintColor = NSColor.tertiaryLabelColor;
    if (!self.thumbnails[key] && !Bool(scene[@"builtin"]) && !problem.length) [self fetchThumbnail:scene];
    __weak MVLibraryController* weakSelf = self;
    ((MVTileView*)item.view).onDoubleClick = ^{
        [weakSelf activate:scene];
    };
    return item;
}
- (void)collectionView:(NSCollectionView*)cv didSelectItemsAtIndexPaths:(NSSet<NSIndexPath*>*)paths {
    (void)cv;
    NSIndexPath* p = paths.anyObject;
    if (!p || NSUInteger(p.item) >= self.scenes.count) return;
    self.selectedKey = SceneKey(self.scenes[NSUInteger(p.item)]);
    [self renderSceneDetail:YES];
}

- (void)fetchThumbnail:(NSDictionary*)scene {
    NSString* key = SceneKey(scene);
    const int tries = self.thumbnailTries[key].intValue;
    if (tries < 0 || tries > 90) return; // in flight, or given up
    self.thumbnailTries[key] = @(-1);
    NSString* path = [NSString stringWithFormat:@"/api/v1/scenes/thumbnail?pack_id=%@&version=%@", Query(Str(scene[@"pack_id"])), Query(Str(scene[@"version"]))];
    __weak MVLibraryController* weakSelf = self;
    [self.api get:path
             done:^(NSInteger status, id json, NSData* data) {
                 (void)json;
                 MVLibraryController* s = weakSelf;
                 if (!s) return;
                 if (status == 200 && data.length) {
                     NSImage* image = [[NSImage alloc] initWithData:data];
                     if (image) s.thumbnails[key] = image;
                     s.thumbnailTries[key] = @(1000);
                     [s.collection reloadData];
                     [s restoreSelection];
                     return;
                 }
                 if (status == 202) { // being rendered: ask again
                     s.thumbnailTries[key] = @(tries + 1);
                     dispatch_after(dispatch_time(DISPATCH_TIME_NOW, int64_t(1.5 * NSEC_PER_SEC)), dispatch_get_main_queue(), ^{
                         if (s.window.isVisible) [s fetchThumbnail:scene];
                         else s.thumbnailTries[key] = @(0);
                     });
                     return;
                 }
                 s.thumbnailTries[key] = @(1000); // cannot be made: keep the placeholder
             }];
}
- (void)restoreSelection {
    for (NSUInteger i = 0; i < self.scenes.count; ++i)
        if (self.selectedKey && [SceneKey(self.scenes[i]) isEqualToString:self.selectedKey])
            self.collection.selectionIndexPaths = [NSSet setWithObject:[NSIndexPath indexPathForItem:NSInteger(i) inSection:0]];
}

- (NSDictionary*)selectedScene {
    for (NSDictionary* s in self.scenes)
        if ([SceneKey(s) isEqualToString:self.selectedKey ?: @""]) return s;
    return nil;
}

// The chosen scene: what it is, show it, favourite, trash, and its elements (photos).
- (void)renderSceneDetail:(BOOL)selectionChanged {
    NSDictionary* scene = [self selectedScene];
    NSDictionary* pack = scene ? Dict(self.studioPacks[Str(scene[@"pack_id"])]) : nil;
    NSString* signature = scene ? [NSString stringWithFormat:@"%@|%d|%d|%d|%@|%ld", SceneKey(scene), Bool(scene[@"active"]), Bool(pack[@"favorite"]),
                                                             pack[@"trashed_at"] != nil && pack[@"trashed_at"] != NSNull.null, @(self.studioUp),
                                                             self.detailItems ? (long)self.detailItems.count : -1L]
                                : @"";
    if (!selectionChanged && [signature isEqualToString:self.detailKey ?: @""]) return;
    if (selectionChanged) self.detailItems = nil;
    self.detailKey = signature;
    NSStackView* d = self.sceneDetail;
    ClearStack(d);
    if (!scene) {
        [d addArrangedSubview:Wrapping(@"風景を選ぶと、ここに詳しい情報と操作が出ます。ダブルクリックで表示します。", 270)];
        return;
    }
    [d addArrangedSubview:Wrapping(SceneTitle(scene), 270)];
    ((NSTextField*)d.arrangedSubviews.lastObject).font = [NSFont boldSystemFontOfSize:16];
    NSString* problem = Str(scene[@"problem"]);
    NSMutableArray* lines = [NSMutableArray array];
    [lines addObject:problem.length ? [@"読めません：" stringByAppendingString:problem] : DepthText(scene)];
    if (!Bool(scene[@"builtin"])) [lines addObject:[NSString stringWithFormat:@"%@（版 %@）", Str(scene[@"pack_id"]), Str(scene[@"version"])]];
    NSString* origin = Str(scene[@"origin"]);
    if (origin.length) [lines addObject:[@"出所：" stringByAppendingString:origin]];
    if (pack && Num(pack[@"size_bytes"], 0) > 0) [lines addObject:[NSString stringWithFormat:@"大きさ：%.0f MB", Num(pack[@"size_bytes"], 0) / 1048576.0]];
    if (Bool(scene[@"active"])) [lines addObject:@"いま窓に表示中"];
    NSTextField* info = Wrapping([lines componentsJoinedByString:@"\n"], 270);
    info.textColor = NSColor.secondaryLabelColor;
    [d addArrangedSubview:info];
    NSButton* show = [NSButton buttonWithTitle:@"この風景を表示" target:self action:@selector(showSelected:)];
    show.keyEquivalent = @"\r";
    show.enabled = !problem.length && !Bool(scene[@"active"]);
    [d addArrangedSubview:show];
    if (Bool(scene[@"builtin"])) return;
    if (!self.studioUp || !pack) {
        NSTextField* note = Wrapping(self.studioUp ? @"Studioのライブラリにない風景です" : @"お気に入り・ゴミ箱・要素の切替にはStudioが必要です", 270);
        note.textColor = NSColor.tertiaryLabelColor;
        [d addArrangedSubview:note];
        return;
    }
    const BOOL trashed = pack[@"trashed_at"] && pack[@"trashed_at"] != NSNull.null;
    NSButton* favourite = [NSButton buttonWithTitle:Bool(pack[@"favorite"]) ? @"★ お気に入りを外す" : @"☆ お気に入り" target:self action:@selector(toggleFavourite:)];
    NSButton* trash = [NSButton buttonWithTitle:trashed ? @"ゴミ箱から戻す" : @"ゴミ箱へ" target:self action:@selector(toggleTrash:)];
    [d addArrangedSubview:Row(@[ favourite, trash ])];
    if (trashed) {
        NSTextField* note = Wrapping(@"ゴミ箱の中です（30日後に消えます）", 270);
        note.textColor = NSColor.systemOrangeColor;
        [d addArrangedSubview:note];
    }
    // Elements (SPEC 5.9): only imported photos have them.
    NSTextField* heading = Label(@"要素（動き・音）", 13, YES);
    [d addArrangedSubview:heading];
    if (!self.detailItems) {
        [d addArrangedSubview:Label(@"読み込み中…", 12, NO)];
        NSString* path = [NSString stringWithFormat:@"/studio/api/v1/library/%@/%@/items", Query(Str(scene[@"pack_id"])), Query(Str(scene[@"version"]))];
        __weak MVLibraryController* weakSelf = self;
        NSString* key = SceneKey(scene);
        [self.api get:path
                 done:^(NSInteger status, id json, NSData* data) {
                     (void)data;
                     MVLibraryController* s = weakSelf;
                     if (![key isEqualToString:s.selectedKey ?: @""]) return;
                     s.detailItems = status == 200 ? Arr(Dict(json)[@"items"]) : @[];
                     [s renderSceneDetail:NO];
                 }];
        return;
    }
    if (!self.detailItems.count) {
        NSTextField* none = Wrapping(@"要素の一覧はありません（写真の取込で作られます）", 270);
        none.textColor = NSColor.tertiaryLabelColor;
        [d addArrangedSubview:none];
        return;
    }
    for (NSUInteger i = 0; i < self.detailItems.count; ++i) {
        NSDictionary* it = Dict(self.detailItems[i]);
        NSButton* box = [NSButton checkboxWithTitle:ItemText(it) target:self action:@selector(toggleSceneItem:)];
        box.state = Bool(it[@"enabled"]) ? NSControlStateValueOn : NSControlStateValueOff;
        box.enabled = Arr(it[@"motion"]).count + Arr(it[@"sound"]).count > 0;
        box.tag = NSInteger(i);
        [d addArrangedSubview:box];
    }
}

- (void)activate:(NSDictionary*)scene {
    if (!scene || Str(scene[@"problem"]).length) return;
    NSMutableDictionary* body = [@{@"pack_id" : Str(scene[@"pack_id"])} mutableCopy];
    if (!Bool(scene[@"builtin"])) body[@"version"] = @(Num(scene[@"version"], 1));
    __weak MVLibraryController* weakSelf = self;
    [self.api post:@"/api/v1/scenes/activate"
              body:body
              done:^(NSInteger status, id json, NSData* data) {
                  (void)data;
                  [weakSelf say:status == 202 ? [NSString stringWithFormat:@"%@ を準備しています", SceneTitle(scene)]
                                              : [@"表示できませんでした：" stringByAppendingString:Failure(status, json)]];
                  [weakSelf refresh];
              }];
}
- (void)showSelected:(id)sender {
    (void)sender;
    [self activate:[self selectedScene]];
}
- (void)toggleFavourite:(id)sender {
    (void)sender;
    NSDictionary* scene = [self selectedScene];
    NSDictionary* pack = Dict(self.studioPacks[Str(scene[@"pack_id"])]);
    if (!pack) return;
    NSString* path = [NSString stringWithFormat:@"/studio/api/v1/library/%@/meta", Query(Str(scene[@"pack_id"]))];
    __weak MVLibraryController* weakSelf = self;
    [self.api post:path
              body:@{@"favorite" : @(!Bool(pack[@"favorite"]))}
              done:^(NSInteger status, id json, NSData* data) {
                  (void)data;
                  if (status != 200) [weakSelf say:[@"できませんでした：" stringByAppendingString:Failure(status, json)]];
                  [weakSelf refresh];
              }];
}
- (void)toggleTrash:(id)sender {
    (void)sender;
    NSDictionary* scene = [self selectedScene];
    NSDictionary* pack = Dict(self.studioPacks[Str(scene[@"pack_id"])]);
    if (!pack) return;
    const BOOL trashed = pack[@"trashed_at"] && pack[@"trashed_at"] != NSNull.null;
    NSString* path = [NSString stringWithFormat:@"/studio/api/v1/library/%@/%@", Query(Str(scene[@"pack_id"])), trashed ? @"restore" : @"trash"];
    __weak MVLibraryController* weakSelf = self;
    void (^send)(void) = ^{
        [weakSelf.api post:path
                      body:@{}
                      done:^(NSInteger status, id json, NSData* data) {
                          (void)data;
                          [weakSelf say:status == 200 ? (trashed ? @"ゴミ箱から戻しました" : @"ゴミ箱へ移しました（30日後に消えます）")
                                                      : [@"できませんでした：" stringByAppendingString:Failure(status, json)]];
                          [weakSelf refresh];
                      }];
    };
    if (trashed) {
        send();
        return;
    }
    NSAlert* alert = [[NSAlert alloc] init];
    alert.messageText = [NSString stringWithFormat:@"「%@」をゴミ箱へ移しますか？", SceneTitle(scene)];
    alert.informativeText = @"30日間はゴミ箱から戻せます。";
    [alert addButtonWithTitle:@"ゴミ箱へ"];
    [alert addButtonWithTitle:@"やめる"];
    [alert beginSheetModalForWindow:self.window
                  completionHandler:^(NSModalResponse r) {
                      if (r == NSAlertFirstButtonReturn) send();
                  }];
}
- (void)toggleSceneItem:(NSButton*)box {
    NSDictionary* scene = [self selectedScene];
    if (!scene || NSUInteger(box.tag) >= self.detailItems.count) return;
    NSDictionary* it = Dict(self.detailItems[NSUInteger(box.tag)]);
    const BOOL want = box.state == NSControlStateValueOn;
    NSString* path = [NSString stringWithFormat:@"/studio/api/v1/library/%@/%@/items", Query(Str(scene[@"pack_id"])), Query(Str(scene[@"version"]))];
    __weak MVLibraryController* weakSelf = self;
    [self.api post:path
              body:@{Str(it[@"id"]) : @(want)}
              done:^(NSInteger status, id json, NSData* data) {
                  (void)data;
                  MVLibraryController* s = weakSelf;
                  if (status != 200) {
                      box.state = want ? NSControlStateValueOff : NSControlStateValueOn;
                      [s say:[@"切り替えられませんでした：" stringByAppendingString:Failure(status, json)]];
                      return;
                  }
                  s.detailItems = Arr(Dict(json)[@"items"]);
                  // Shown now: show it again so the change is seen and heard (SPEC 14.1).
                  if (Bool(scene[@"active"])) [s activate:scene];
              }];
}

#pragma mark import

- (void)chooseFiles {
    NSOpenPanel* panel = [NSOpenPanel openPanel];
    panel.allowsMultipleSelection = YES;
    panel.canChooseDirectories = NO;
    panel.message = @"取り込む写真・動画・パノラマを選んでください";
    panel.prompt = @"選ぶ";
    [panel beginSheetModalForWindow:self.window
                  completionHandler:^(NSModalResponse r) {
                      if (r == NSModalResponseOK) [self importURLs:panel.URLs];
                  }];
}

- (void)importURLs:(NSArray<NSURL*>*)urls {
    static NSSet* const kExtensions = [NSSet setWithArray:@[ @"mp4", @"mov", @"m4v", @"mkv", @"webm", @"avi", @"jpg", @"jpeg", @"png", @"heic", @"heif", @"tif", @"tiff", @"webp" ]];
    NSMutableArray* refused = [NSMutableArray array];
    for (NSURL* u in urls) {
        if (u.isFileURL && [kExtensions containsObject:u.pathExtension.lowercaseString]) [self.pending addObject:u];
        else [refused addObject:u.lastPathComponent ?: @"?"];
    }
    if (refused.count) [self say:[@"写真・動画ではないので取り込みません：" stringByAppendingString:[refused componentsJoinedByString:@"、"]]];
    if (!self.window.attachedSheet) [self nextRights];
}

// The rights confirmation for the next file (SPEC 15.5): never skipped.
- (void)nextRights {
    if (!self.pending.count || self.window.attachedSheet) return;
    if (!self.studioUp) { // not known yet (the window just opened), or down: ask once more
        __weak MVLibraryController* weakSelf = self;
        [self.api get:@"/studio/api/v1/status"
                 done:^(NSInteger status, id json, NSData* data) {
                     (void)data;
                     MVLibraryController* s = weakSelf;
                     s.studioUp = status == 200 && Dict(json);
                     s.studioStatus = s.studioUp ? json : nil;
                     [s studioArrived];
                     if (s.studioUp) [s nextRights];
                     else {
                         [s say:@"Studioが起動していないので取り込めません"];
                         [s.pending removeAllObjects];
                     }
                 }];
        return;
    }
    NSURL* file = self.pending.firstObject;
    [self.pending removeObjectAtIndex:0];
    NSWindow* sheet = [[NSWindow alloc] initWithContentRect:NSMakeRect(0, 0, 600, 420) styleMask:NSWindowStyleMaskTitled backing:NSBackingStoreBuffered defer:YES];
    NSStackView* form = [[NSStackView alloc] init];
    form.orientation = NSUserInterfaceLayoutOrientationVertical;
    form.alignment = NSLayoutAttributeLeading;
    form.spacing = 10;
    form.edgeInsets = NSEdgeInsetsMake(20, 20, 20, 20);
    form.translatesAutoresizingMaskIntoConstraints = NO;
    [sheet.contentView addSubview:form];
    [NSLayoutConstraint activateConstraints:@[
        [form.leadingAnchor constraintEqualToAnchor:sheet.contentView.leadingAnchor],
        [form.trailingAnchor constraintEqualToAnchor:sheet.contentView.trailingAnchor],
        [form.topAnchor constraintEqualToAnchor:sheet.contentView.topAnchor],
        [form.bottomAnchor constraintLessThanOrEqualToAnchor:sheet.contentView.bottomAnchor],
    ]];
    [form addArrangedSubview:Label(@"取り込む素材の権利の確認", 15, YES)];
    [form addArrangedSubview:Label(file.lastPathComponent, 12, NO)];
    NSPopUpButton* origin = [[NSPopUpButton alloc] initWithFrame:NSZeroRect pullsDown:NO];
    [origin addItemsWithTitles:@[ @"自分で撮影した素材", @"利用の許諾を得た素材" ]];
    NSTextField* author = [NSTextField textFieldWithString:NSFullUserName() ?: @""];
    NSTextField* license = [NSTextField textFieldWithString:@"自分で撮影"];
    NSTextField* url = [NSTextField textFieldWithString:@""];
    NSTextField* title = [NSTextField textFieldWithString:@""];
    author.placeholderString = @"撮影者・作者";
    license.placeholderString = @"利用条件（例：自分で撮影、CC BY 4.0）";
    url.placeholderString = @"出典のURL（任意）";
    title.placeholderString = @"風景の名前（任意）";
    for (NSTextField* f in @[ author, license, url, title ]) [f.widthAnchor constraintEqualToConstant:330].active = YES;
    __block NSPopUpButton* originRef = origin;
    __block NSTextField* licenseRef = license;
    NSGridView* grid = [NSGridView gridViewWithViews:@[
        @[ Label(@"素材", 12, NO), origin ], @[ Label(@"撮影者・作者", 12, NO), author ], @[ Label(@"利用条件", 12, NO), license ],
        @[ Label(@"出典URL", 12, NO), url ], @[ Label(@"名前", 12, NO), title ]
    ]];
    grid.rowSpacing = 8;
    grid.columnSpacing = 10;
    [grid columnAtIndex:0].xPlacement = NSGridCellPlacementTrailing;
    [form addArrangedSubview:grid];
    NSButton* confirmed = [NSButton checkboxWithTitle:@"この素材を使ってよいことを確認しました" target:nil action:nil];
    [form addArrangedSubview:confirmed];
    NSTextField* why = Wrapping(@"自分で撮影した物か、利用の許諾がある物だけを取り込めます。作者と利用条件はパックの来歴に残ります。", 540);
    why.textColor = NSColor.secondaryLabelColor;
    [form addArrangedSubview:why];
    NSTextField* problem = Label(@"", 12, NO);
    problem.textColor = NSColor.systemRedColor;
    [form addArrangedSubview:problem];
    __weak MVLibraryController* weakSelf = self;
    __weak NSWindow* weakSheet = sheet;
    NSButton* cancel = [NSButton buttonWithTitle:@"やめる" target:nil action:nil];
    cancel.keyEquivalent = @"\033";
    NSButton* ok = [NSButton buttonWithTitle:@"取り込む" target:nil action:nil];
    ok.keyEquivalent = @"\r";
    NSStackView* buttons = Row(@[ cancel, ok ]);
    [form addArrangedSubview:buttons];
    [buttons.trailingAnchor constraintEqualToAnchor:form.trailingAnchor constant:-20].active = YES;
    // Blocks as button actions: a small target object keeps each alive with the sheet.
    void (^onOrigin)(void) = ^{
        if (originRef.indexOfSelectedItem == 0 && licenseRef.stringValue.length == 0) licenseRef.stringValue = @"自分で撮影";
        if (originRef.indexOfSelectedItem == 1 && [licenseRef.stringValue isEqualToString:@"自分で撮影"]) licenseRef.stringValue = @"";
    };
    void (^onCancel)(void) = ^{
        [weakSelf.window endSheet:weakSheet returnCode:NSModalResponseCancel];
    };
    void (^onOk)(void) = ^{
        if (confirmed.state != NSControlStateValueOn) {
            problem.stringValue = @"素材を使ってよいことを確認してください";
            return;
        }
        NSString* a = [author.stringValue stringByTrimmingCharactersInSet:NSCharacterSet.whitespaceCharacterSet];
        NSString* u = [url.stringValue stringByTrimmingCharactersInSet:NSCharacterSet.whitespaceCharacterSet];
        NSString* l = [license.stringValue stringByTrimmingCharactersInSet:NSCharacterSet.whitespaceCharacterSet];
        if (!a.length && !u.length) {
            problem.stringValue = @"撮影者・作者か出典URLを入れてください";
            return;
        }
        if (!l.length) {
            problem.stringValue = @"利用条件を入れてください（自分で撮影した物なら「自分で撮影」）";
            return;
        }
        NSDictionary* rights = @{@"confirmed" : @YES, @"author" : a, @"url" : u, @"license" : l,
                                 @"origin" : originRef.indexOfSelectedItem == 0 ? @"own_recording" : @"licensed"};
        NSString* t = [title.stringValue stringByTrimmingCharactersInSet:NSCharacterSet.whitespaceCharacterSet];
        NSDictionary* params = t.length ? @{@"title" : t} : @{};
        [weakSelf.window endSheet:weakSheet returnCode:NSModalResponseOK];
        [weakSelf startImport:file rights:rights params:params];
    };
    OnAction(origin, onOrigin);
    OnAction(cancel, onCancel);
    OnAction(ok, onOk);
    sheet.initialFirstResponder = author;
    [self.window beginSheet:sheet
          completionHandler:^(NSModalResponse r) {
              (void)r;
              dispatch_async(dispatch_get_main_queue(), ^{
                  [weakSelf nextRights];
              });
          }];
}

// The file goes into the Studio's import folder (a copy; the original stays), then the import starts.
- (void)startImport:(NSURL*)file rights:(NSDictionary*)rights params:(NSDictionary*)params {
    NSString* folder = Str(self.studioStatus[@"import_dir"]);
    if (!folder.length) {
        [self say:@"Studioの取込フォルダーが分かりません"];
        return;
    }
    [self say:[NSString stringWithFormat:@"%@ を取込フォルダーへコピーしています…", file.lastPathComponent]];
    self.tabs.selectedSegment = 1;
    [self tabChanged:self.tabs];
    __weak MVLibraryController* weakSelf = self;
    dispatch_async(dispatch_get_global_queue(QOS_CLASS_USER_INITIATED, 0), ^{
        NSFileManager* fm = NSFileManager.defaultManager;
        [fm createDirectoryAtPath:folder withIntermediateDirectories:YES attributes:nil error:nil];
        NSString* stem = file.lastPathComponent.stringByDeletingPathExtension, *ext = file.pathExtension;
        NSString* name = file.lastPathComponent;
        for (int k = 2; [fm fileExistsAtPath:[folder stringByAppendingPathComponent:name]]; ++k)
            name = [NSString stringWithFormat:@"%@ %d.%@", stem, k, ext];
        NSError* error = nil;
        const BOOL copied = [fm copyItemAtURL:file toURL:[NSURL fileURLWithPath:[folder stringByAppendingPathComponent:name]] error:&error];
        dispatch_async(dispatch_get_main_queue(), ^{
            MVLibraryController* s = weakSelf;
            if (!copied) {
                [s say:[@"コピーできませんでした：" stringByAppendingString:error.localizedDescription ?: @"?"]];
                return;
            }
            [s.api post:@"/studio/api/v1/imports"
                   body:@{@"candidate" : name, @"rights" : rights, @"params" : params}
                   done:^(NSInteger status, id json, NSData* data) {
                       (void)data;
                       if (status == 201) {
                           s.selectedJob = Str(Dict(json)[@"id"]);
                           [s say:[NSString stringWithFormat:@"%@ の取込を始めました", name]];
                       } else
                           [s say:[@"取込を始められませんでした：" stringByAppendingString:Failure(status, json)]];
                       [s refresh];
                   }];
        });
    });
}

#pragma mark jobs

- (void)jobsArrived {
    [self.jobsTable reloadData];
    NSInteger row = -1;
    for (NSUInteger i = 0; i < self.jobs.count; ++i)
        if ([Str(self.jobs[i][@"id"]) isEqualToString:self.selectedJob ?: @""]) row = NSInteger(i);
    if (row < 0 && self.jobs.count && !self.selectedJob) {
        row = 0;
        self.selectedJob = Str(self.jobs[0][@"id"]);
    }
    if (row >= 0) [self.jobsTable selectRowIndexes:[NSIndexSet indexSetWithIndex:NSUInteger(row)] byExtendingSelection:NO];
    [self renderJobDetail];
}
- (NSInteger)numberOfRowsInTableView:(NSTableView*)table {
    (void)table;
    return NSInteger(self.jobs.count);
}
- (NSView*)tableView:(NSTableView*)table viewForTableColumn:(NSTableColumn*)column row:(NSInteger)row {
    (void)column;
    NSTextField* cell = [table makeViewWithIdentifier:@"jobcell" owner:self];
    if (!cell) {
        cell = [NSTextField labelWithString:@""];
        cell.identifier = @"jobcell";
        cell.maximumNumberOfLines = 2;
        cell.lineBreakMode = NSLineBreakByTruncatingTail;
    }
    NSDictionary* job = Dict(self.jobs[NSUInteger(row)]);
    NSString* state = StateLabels()[Str(job[@"state"])] ?: Str(job[@"state"]);
    NSString* stage = StageLabels()[Str(job[@"stage"])];
    if ([@[ @"running", @"suspended" ] containsObject:Str(job[@"state"])] && stage) state = [NSString stringWithFormat:@"%@（%@）", state, stage];
    NSMutableAttributedString* text = [[NSMutableAttributedString alloc] initWithString:Str(Dict(job[@"source"])[@"name"])
                                                                            attributes:@{NSFontAttributeName : [NSFont boldSystemFontOfSize:12]}];
    [text appendAttributedString:[[NSAttributedString alloc] initWithString:[@"\n" stringByAppendingString:state]
                                                                 attributes:@{NSFontAttributeName : [NSFont systemFontOfSize:11],
                                                                              NSForegroundColorAttributeName : NSColor.secondaryLabelColor}]];
    cell.attributedStringValue = text;
    return cell;
}
- (void)tableViewSelectionDidChange:(NSNotification*)note {
    (void)note;
    const NSInteger row = self.jobsTable.selectedRow;
    if (row >= 0 && NSUInteger(row) < self.jobs.count) {
        self.selectedJob = Str(self.jobs[NSUInteger(row)][@"id"]);
        [self renderJobDetail];
    }
}
- (NSDictionary*)job:(NSString*)jobId {
    for (NSDictionary* j in self.jobs)
        if ([Str(j[@"id"]) isEqualToString:jobId ?: @""]) return j;
    return nil;
}

- (void)renderJobDetail {
    NSDictionary* job = [self job:self.selectedJob];
    NSString* signature = job ? [NSString stringWithFormat:@"%@|%@|%@|%@", Str(job[@"id"]), Str(job[@"state"]), Str(job[@"stage"]), Str(job[@"updated_at"])]
                              : (self.studioUp ? @"none" : @"down");
    if ([signature isEqualToString:self.jobSignature ?: @""]) return;
    self.jobSignature = signature;
    NSStackView* d = self.jobDetail;
    ClearStack(d);
    if (!job) {
        [d addArrangedSubview:Wrapping(self.studioUp ? @"上の枠にファイルをドロップすると取込が始まります。進み具合とプレビューがここに出ます。"
                                                     : @"Studioが起動していません。",
                                       560)];
        return;
    }
    NSString* state = Str(job[@"state"]);
    [d addArrangedSubview:Label(Str(Dict(job[@"source"])[@"name"]), 15, YES)];
    NSMutableString* line = [NSMutableString stringWithString:StateLabels()[state] ?: state];
    NSString* stage = StageLabels()[Str(job[@"stage"])];
    if ([@[ @"running", @"suspended", @"queued" ] containsObject:state] && stage) [line appendFormat:@"（%@）", stage];
    if (Str(job[@"reason"]).length && [@[ @"failed", @"cancelled", @"rejected", @"suspended" ] containsObject:state]) [line appendFormat:@"　%@", Str(job[@"reason"])];
    NSTextField* stateLine = Wrapping(line, 560);
    stateLine.textColor = NSColor.secondaryLabelColor;
    [d addArrangedSubview:stateLine];
    if ([@[ @"queued", @"running", @"suspended" ] containsObject:state]) {
        NSProgressIndicator* spinner = [[NSProgressIndicator alloc] init];
        spinner.style = NSProgressIndicatorStyleBar;
        spinner.indeterminate = YES;
        [spinner.widthAnchor constraintEqualToConstant:320].active = YES;
        [spinner startAnimation:nil];
        [d addArrangedSubview:spinner];
    }
    if ([state isEqualToString:@"needs_decision"]) [self addDecision:job to:d];
    if ([state isEqualToString:@"preview_ready"]) [self addPreview:job to:d];
    NSMutableArray* buttons = [NSMutableArray array];
    if ([@[ @"queued", @"running", @"suspended", @"needs_decision" ] containsObject:state])
        [buttons addObject:[NSButton buttonWithTitle:@"取消" target:self action:@selector(cancelJob:)]];
    if ([state isEqualToString:@"installed"] && Dict(job[@"result"])[@"pack_id"])
        [buttons addObject:[NSButton buttonWithTitle:@"この風景を表示" target:self action:@selector(showInstalled:)]];
    if (buttons.count) [d addArrangedSubview:Row(buttons)];
}

// What the import asks (loop length, the front of a 360 video, a photo's kind, failed image checks).
- (void)addDecision:(NSDictionary*)job to:(NSStackView*)d {
    NSDictionary* decision = Dict(job[@"decision"]);
    [d addArrangedSubview:Wrapping(Str(decision[@"message"]), 560)];
    NSMutableArray* rows = [NSMutableArray array];
    NSMutableDictionary* inputs = [NSMutableDictionary dictionary];
    NSDictionary* choices = Dict(decision[@"choices"]);
    for (id f in Arr(decision[@"fields"])) {
        NSString* field = Str(f);
        id value = Dict(decision[@"defaults"])[field];
        NSView* input = nil;
        if (Arr(choices[field]).count) {
            NSPopUpButton* popup = [[NSPopUpButton alloc] initWithFrame:NSZeroRect pullsDown:NO];
            for (id c in Arr(choices[field])) {
                [popup addItemWithTitle:ChoiceLabels()[Str(c)] ?: Str(c)];
                popup.lastItem.representedObject = Str(c);
                if ([Str(c) isEqualToString:Str(value)]) [popup selectItem:popup.lastItem];
            }
            input = popup;
        } else {
            NSTextField* text = [NSTextField textFieldWithString:value ? Str(value) : @""];
            [text.widthAnchor constraintEqualToConstant:120].active = YES;
            input = text;
        }
        inputs[field] = input;
        [rows addObject:@[ Label(FieldLabels()[field] ?: field, 12, NO), input ]];
    }
    if (rows.count) [d addArrangedSubview:[NSGridView gridViewWithViews:rows]];
    for (NSDictionary* c in Arr(decision[@"checks"]))
        [d addArrangedSubview:Label([NSString stringWithFormat:@"・%@：%.3g（基準 %@）", Str(c[@"name"]), Num(c[@"value"], 0), Str(c[@"threshold"])], 12, NO)];
    NSButton* go = [NSButton buttonWithTitle:@"この内容で続ける" target:nil action:nil];
    __weak MVLibraryController* weakSelf = self;
    NSString* jobId = Str(job[@"id"]);
    OnAction(go, ^{
        NSMutableDictionary* values = [NSMutableDictionary dictionary];
        for (NSString* field in inputs) {
            id input = inputs[field];
            if ([input isKindOfClass:NSPopUpButton.class]) values[field] = Str([input selectedItem].representedObject);
            else if ([input stringValue].length) values[field] = @([input stringValue].doubleValue);
        }
        [weakSelf postJob:jobId action:@"decision" body:values done:nil];
    });
    [d addArrangedSubview:go];
}

// The preview from the centre and the quality, the elements, approve or discard.
- (void)addPreview:(NSDictionary*)job to:(NSStackView*)d {
    NSDictionary* r = Dict(job[@"result"]);
    NSString* jobId = Str(job[@"id"]);
    [d addArrangedSubview:Label([NSString stringWithFormat:@"%@（%@）", Str(r[@"title"]), Str(r[@"depth_level"])], 13, YES)];
    NSArray* points = Arr(Dict(r[@"previews"])[@"p7"]);
    NSDictionary* point = nil;
    for (NSDictionary* p in points)
        if ([Str(p[@"name"]) isEqualToString:@"center"]) point = p;
    if (!point && points.count) point = Dict(points[0]);
    if (point && Arr(point[@"surfaces"]).count) {
        NSImageView* image = [[NSImageView alloc] init];
        image.imageScaling = NSImageScaleProportionallyUpOrDown;
        [image.widthAnchor constraintEqualToConstant:520].active = YES;
        [image.heightAnchor constraintEqualToConstant:320].active = YES;
        [d addArrangedSubview:image];
        NSString* path = [NSString stringWithFormat:@"/studio/api/v1/jobs/%@/preview/p7/%@/%@.png", Query(jobId), Query(Str(point[@"name"])),
                                                    Query(Str(Arr(point[@"surfaces"])[0]))];
        [self.api get:path
                 done:^(NSInteger status, id json, NSData* data) {
                     (void)json;
                     if (status == 200) image.image = [[NSImage alloc] initWithData:data];
                 }];
    }
    NSDictionary* q = Dict(r[@"quality"]);
    NSMutableArray* lines = [NSMutableArray array];
    if (q[@"coverage_ratio"])
        [lines addObject:[NSString stringWithFormat:@"被覆率 %.0f%%（視差あり %.0f%%）", 100 * Num(q[@"coverage_ratio"], 0), 100 * Num(q[@"parallax_coverage_ratio"], 0)]];
    if (r[@"hfov_deg"]) [lines addObject:[NSString stringWithFormat:@"水平画角 %.1f°", Num(r[@"hfov_deg"], 0)]];
    if (r[@"loop_s"]) [lines addObject:[NSString stringWithFormat:@"ループ %.1f 秒", Num(r[@"loop_s"], 0)]];
    if (lines.count) {
        NSTextField* quality = Wrapping([lines componentsJoinedByString:@"　"], 560);
        quality.textColor = NSColor.secondaryLabelColor;
        [d addArrangedSubview:quality];
    }
    NSArray* items = Arr(r[@"scene_items"]);
    if (items.count) {
        [d addArrangedSubview:Label(@"要素（動き・音）", 13, YES)];
        for (NSDictionary* it in items) {
            NSButton* box = [NSButton checkboxWithTitle:ItemText(Dict(it)) target:nil action:nil];
            box.state = Bool(it[@"enabled"]) ? NSControlStateValueOn : NSControlStateValueOff;
            box.enabled = Arr(it[@"motion"]).count + Arr(it[@"sound"]).count > 0;
            __weak MVLibraryController* weakSelf = self;
            __weak NSButton* weakBox = box;
            NSString* itemId = Str(it[@"id"]);
            OnAction(box, ^{
                const BOOL want = weakBox.state == NSControlStateValueOn;
                [weakSelf postJob:jobId
                           action:@"items"
                             body:@{itemId : @(want)}
                             done:^(BOOL ok) {
                                 if (!ok) weakBox.state = want ? NSControlStateValueOff : NSControlStateValueOn;
                             }];
            });
            [d addArrangedSubview:box];
        }
    }
    NSButton* approve = [NSButton buttonWithTitle:@"承認して表示" target:self action:@selector(approveJob:)];
    approve.keyEquivalent = @"\r";
    NSButton* discard = [NSButton buttonWithTitle:@"破棄" target:self action:@selector(discardJob:)];
    [d addArrangedSubview:Row(@[ approve, discard ])];
}

- (void)postJob:(NSString*)jobId action:(NSString*)action body:(NSDictionary*)body done:(void (^)(BOOL))done {
    NSString* path = [NSString stringWithFormat:@"/studio/api/v1/jobs/%@/%@", Query(jobId), action];
    __weak MVLibraryController* weakSelf = self;
    [self.api post:path
              body:body ?: @{}
              done:^(NSInteger status, id json, NSData* data) {
                  (void)data;
                  MVLibraryController* s = weakSelf;
                  const BOOL ok = status == 200;
                  if (!ok) [s say:[@"できませんでした：" stringByAppendingString:Failure(status, json)]];
                  if (ok && [action isEqualToString:@"approve"]) {
                      NSDictionary* r = Dict(Dict(json)[@"result"]);
                      if (r[@"pack_id"]) [s activate:@{@"pack_id" : Str(r[@"pack_id"]), @"version" : Str(r[@"version"]), @"title" : Str(r[@"title"])}];
                  }
                  if (done) done(ok);
                  s.jobSignature = nil;
                  [s refresh];
              }];
}
- (void)cancelJob:(id)sender {
    (void)sender;
    [self postJob:self.selectedJob action:@"cancel" body:nil done:nil];
}
- (void)approveJob:(id)sender {
    (void)sender;
    [self postJob:self.selectedJob action:@"approve" body:nil done:nil];
}
- (void)discardJob:(id)sender {
    (void)sender;
    [self postJob:self.selectedJob action:@"discard" body:nil done:nil];
}
- (void)showInstalled:(id)sender {
    (void)sender;
    NSDictionary* r = Dict([self job:self.selectedJob][@"result"]);
    if (r[@"pack_id"]) [self activate:@{@"pack_id" : Str(r[@"pack_id"]), @"version" : Str(r[@"version"]), @"title" : Str(r[@"title"])}];
}

@end

#pragma mark - the menus, the control strip and the corner labels

// A borderless see-through panel over the display (the strip, one corner's labels), faded in and out.
@interface MVOverlayPanel : NSPanel
@property(nonatomic, readonly) BOOL shown;
- (void)show:(BOOL)shown;
@end

@implementation MVOverlayPanel
- (void)show:(BOOL)shown {
    if (shown == _shown) return;
    _shown = shown;
    [NSAnimationContext
        runAnimationGroup:^(NSAnimationContext* context) {
            context.duration = shown ? theme::kStripFadeInS : theme::kStripFadeOutS;
            self.animator.alphaValue = shown ? 1 : 0;
        }
        completionHandler:nil];
}
@end

// A round button of the strip (44 pt): clear or filled, a faint fill under the pointer.
@interface MVRoundButton : NSButton
@property(nonatomic, strong) NSColor* fill; // nil: clear
@property(nonatomic, strong) NSColor* hoverFill;
@end

@implementation MVRoundButton {
    NSTrackingArea* _area;
    BOOL _inside;
}
- (void)updateTrackingAreas {
    [super updateTrackingAreas];
    if (_area) [self removeTrackingArea:_area];
    // Always: the strip's panel never becomes the key window.
    _area = [[NSTrackingArea alloc] initWithRect:NSZeroRect
                                         options:NSTrackingMouseEnteredAndExited | NSTrackingActiveAlways | NSTrackingInVisibleRect
                                           owner:self
                                        userInfo:nil];
    [self addTrackingArea:_area];
}
- (void)mouseEntered:(NSEvent*)event {
    (void)event;
    _inside = YES;
    [self paint];
}
- (void)mouseExited:(NSEvent*)event {
    (void)event;
    _inside = NO;
    [self paint];
}
- (void)setFill:(NSColor*)fill {
    _fill = fill;
    [self paint];
}
- (void)paint {
    NSColor* c = _inside ? (self.hoverFill ?: self.fill) : self.fill;
    self.layer.backgroundColor = (c ?: NSColor.clearColor).CGColor;
}
@end

// The strip's symbols, made once each (the strip is refreshed at 10 Hz while it shows).
static NSImage* Glyph(NSString* name, CGFloat points) {
    static NSMutableDictionary<NSString*, NSImage*>* made = [NSMutableDictionary dictionary];
    NSString* key = [NSString stringWithFormat:@"%@@%g", name, points];
    NSImage* image = made[key];
    if (!image) {
        image = [[NSImage imageWithSystemSymbolName:name accessibilityDescription:nil]
            imageWithSymbolConfiguration:[NSImageSymbolConfiguration configurationWithPointSize:points weight:NSFontWeightMedium]];
        if (image) made[key] = image;
    }
    return image;
}
static void Relabel(NSControl* control, NSString* label) {
    control.toolTip = label;
    control.accessibilityLabel = label;
}
static MVRoundButton* RoundButton(NSString* symbol, CGFloat points, NSString* label, id target, SEL action) {
    MVRoundButton* b = [MVRoundButton buttonWithImage:Glyph(symbol, points) target:target action:action];
    b.bordered = NO;
    b.imagePosition = NSImageOnly;
    b.wantsLayer = YES;
    b.layer.cornerRadius = theme::kStripButton / 2;
    b.contentTintColor = theme::ink();
    b.hoverFill = theme::hover();
    Relabel(b, label);
    [b.widthAnchor constraintEqualToConstant:theme::kStripButton].active = YES;
    [b.heightAnchor constraintEqualToConstant:theme::kStripButton].active = YES;
    return b;
}
static NSView* Divider(void) {
    NSView* v = [[NSView alloc] init];
    v.wantsLayer = YES;
    v.layer.backgroundColor = theme::divider().CGColor;
    [v.widthAnchor constraintEqualToConstant:1].active = YES;
    [v.heightAnchor constraintEqualToConstant:theme::kStripDividerHeight].active = YES;
    return v;
}
static NSTextField* ThemeLabel(NSFont* font, NSColor* colour) {
    NSTextField* l = [NSTextField labelWithString:@""];
    l.font = font;
    l.textColor = colour;
    l.lineBreakMode = NSLineBreakByTruncatingTail;
    return l;
}
// Text over the scene itself: monospaced, coloured by the scene's brightness, with a faint halo.
static void SetSceneText(NSTextField* label, NSString* text, NSColor* colour, BOOL dark) {
    NSShadow* halo = [[NSShadow alloc] init];
    halo.shadowColor = theme::sceneHalo(dark);
    halo.shadowBlurRadius = theme::kSceneHaloRadius;
    halo.shadowOffset = NSZeroSize;
    NSAttributedString* s = [[NSAttributedString alloc]
        initWithString:text ?: @""
            attributes:@{NSFontAttributeName : theme::mono(theme::kLabelSize), NSForegroundColorAttributeName : colour, NSShadowAttributeName : halo}];
    if (![label.attributedStringValue isEqualToAttributedString:s]) label.attributedStringValue = s;
}
static std::string Utf8(NSString* s) {
    const char* c = s.UTF8String;
    return c ? c : "";
}
static NSString* NS(const std::string& s) {
    return [NSString stringWithUTF8String:s.c_str()] ?: @"";
}
// The mean luma of a picture, drawn small (the shown scene's thumbnail: light or dark labels).
static double MeanLuma(NSImage* image) {
    if (!image) return 0.5;
    const int w = 32, h = 24;
    NSBitmapImageRep* rep = [[NSBitmapImageRep alloc] initWithBitmapDataPlanes:NULL
                                                                    pixelsWide:w
                                                                    pixelsHigh:h
                                                                 bitsPerSample:8
                                                               samplesPerPixel:4
                                                                      hasAlpha:YES
                                                                      isPlanar:NO
                                                                colorSpaceName:NSDeviceRGBColorSpace
                                                                   bytesPerRow:0
                                                                  bitsPerPixel:32];
    if (!rep) return 0.5;
    [NSGraphicsContext saveGraphicsState];
    NSGraphicsContext.currentContext = [NSGraphicsContext graphicsContextWithBitmapImageRep:rep];
    [image drawInRect:NSMakeRect(0, 0, w, h)];
    [NSGraphicsContext restoreGraphicsState];
    return madoverse::meanLuma(rep.bitmapData, w, h, int(rep.bytesPerRow), 4);
}

// The strip's ground: a pill of the panel colour, a hairline round it and a blue shadow.
@interface MVPillView : NSView
@end
@implementation MVPillView
- (instancetype)initWithFrame:(NSRect)frame {
    if ((self = [super initWithFrame:frame])) {
        self.wantsLayer = YES;
        self.layer.backgroundColor = theme::panel().CGColor;
        self.layer.borderColor = theme::hairline().CGColor;
        self.layer.borderWidth = 1;
        self.layer.shadowColor = theme::shadow().CGColor;
        self.layer.shadowOpacity = float(theme::kShadowOpacity);
        self.layer.shadowRadius = theme::kStripShadowRadius;
        self.layer.shadowOffset = CGSizeMake(0, -theme::kStripShadowY);
    }
    return self;
}
- (void)layout {
    [super layout];
    const CGFloat r = NSHeight(self.bounds) / 2;
    self.layer.cornerRadius = r;
    CGPathRef path = CGPathCreateWithRoundedRect(self.bounds, r, r, NULL);
    self.layer.shadowPath = path;
    CGPathRelease(path);
}
@end

// The dots of the strip: one per scene N/P step through, the shown one long and in the accent.
@interface MVDotsView : NSView
@property(nonatomic) int count;  // none above madoverse::kStripMaxDots
@property(nonatomic) int active; // 1-based; 0: none
@end
@implementation MVDotsView
- (int)shownCount {
    return self.count > 0 && self.count <= madoverse::kStripMaxDots ? self.count : 0;
}
- (NSSize)intrinsicContentSize {
    const int n = [self shownCount];
    if (!n) return NSMakeSize(0, theme::kStripDotHeight);
    const BOOL on = self.active > 0 && self.active <= n;
    return NSMakeSize((n - on) * theme::kStripDot + on * theme::kStripDotActive + (n - 1) * theme::kStripDotGap, theme::kStripDotHeight);
}
- (void)setCount:(int)count {
    if (count == _count) return;
    _count = count;
    [self invalidateIntrinsicContentSize];
    [self setNeedsDisplay:YES];
}
- (void)setActive:(int)active {
    if (active == _active) return;
    _active = active;
    [self invalidateIntrinsicContentSize];
    [self setNeedsDisplay:YES];
}
- (void)drawRect:(NSRect)rect {
    (void)rect;
    const CGFloat h = theme::kStripDotHeight, y = std::round((NSHeight(self.bounds) - h) / 2);
    CGFloat x = 0;
    for (int i = 1; i <= [self shownCount]; ++i) {
        const BOOL on = i == self.active;
        const CGFloat w = on ? theme::kStripDotActive : theme::kStripDot;
        [(on ? theme::accent() : theme::dotIdle()) setFill];
        [[NSBezierPath bezierPathWithRoundedRect:NSMakeRect(x, y, w, h) xRadius:h / 2 yRadius:h / 2] fill];
        x += w + theme::kStripDotGap;
    }
}
@end

// The logo with its chromatic aberration (ui-design-brief.md 3.3): the word three times, blue and
// red under the ink, each moved sideways by a share of the amount.
@interface MVLogoView : NSView
@property(nonatomic) BOOL dark;
- (void)setAberration:(double)points;
@end
@implementation MVLogoView {
    CATextLayer* _blue;
    CATextLayer* _red;
    CATextLayer* _ink;
    NSSize _size;
}
- (instancetype)initWithFrame:(NSRect)frame {
    if ((self = [super initWithFrame:frame])) {
        self.layer = [CALayer layer]; // layer-hosting: the text layers are ours
        self.wantsLayer = YES;
        _blue = [self textLayer];
        _red = [self textLayer];
        _ink = [self textLayer];
        [self.layer addSublayer:_blue];
        [self.layer addSublayer:_red];
        [self.layer addSublayer:_ink];
        [self paint];
        [self setAberration:0];
    }
    return self;
}
- (CATextLayer*)textLayer {
    CATextLayer* t = [CATextLayer layer];
    t.anchorPoint = CGPointZero;
    t.actions = @{@"position" : NSNull.null, @"bounds" : NSNull.null, @"contents" : NSNull.null, @"hidden" : NSNull.null};
    return t;
}
- (NSAttributedString*)word:(NSColor*)colour {
    // CATextLayer draws with Core Text: the colour under its own key.
    return [[NSAttributedString alloc] initWithString:@"Madoverse"
                                           attributes:@{NSFontAttributeName : theme::display(theme::kLogoSize),
                                                        NSKernAttributeName : @(theme::kLogoTrackingEm * theme::kLogoSize),
                                                        (__bridge NSString*)kCTForegroundColorAttributeName : (__bridge id)colour.CGColor}];
}
- (void)paint {
    NSAttributedString* ink = [self word:theme::sceneInk(self.dark)];
    _ink.string = ink;
    _red.string = [self word:theme::aberrationRed()];
    _blue.string = [self word:theme::aberrationBlue()];
    const NSSize s = ink.size;
    _size = NSMakeSize(std::ceil(s.width), std::ceil(s.height));
    for (CATextLayer* t in @[ _blue, _red, _ink ]) t.bounds = CGRectMake(0, 0, _size.width, _size.height);
    [self invalidateIntrinsicContentSize];
}
- (void)setDark:(BOOL)dark {
    if (dark == _dark) return;
    _dark = dark;
    [self paint];
}
- (NSSize)intrinsicContentSize {
    return _size;
}
- (void)viewDidMoveToWindow {
    [super viewDidMoveToWindow];
    [self viewDidChangeBackingProperties];
}
- (void)viewDidChangeBackingProperties {
    [super viewDidChangeBackingProperties];
    const CGFloat scale = self.window.backingScaleFactor > 0 ? self.window.backingScaleFactor : 2;
    for (CATextLayer* t in @[ _blue, _red, _ink ]) t.contentsScale = scale;
}
- (void)setAberration:(double)points {
    [CATransaction begin];
    [CATransaction setDisableActions:YES];
    const CGFloat dx = CGFloat(points) * theme::kAberrationOffset;
    _red.hidden = _blue.hidden = points <= 0;
    _red.position = CGPointMake(dx, 0);
    _blue.position = CGPointMake(-dx, 0);
    _ink.position = CGPointZero;
    [CATransaction commit];
}
@end

// A picture of a view for MADOVERSE_UI_SNAPSHOT (its layers, so the logo's text layers show too).
static void Snapshot(NSView* v, NSString* file) {
    if (!v.layer) {
        NSBitmapImageRep* rep = [v bitmapImageRepForCachingDisplayInRect:v.bounds];
        [v cacheDisplayInRect:v.bounds toBitmapImageRep:rep];
        [[rep representationUsingType:NSBitmapImageFileTypePNG properties:@{}] writeToFile:file atomically:YES];
        return;
    }
    const CGFloat scale = v.window.backingScaleFactor > 0 ? v.window.backingScaleFactor : 2;
    NSBitmapImageRep* rep = [[NSBitmapImageRep alloc] initWithBitmapDataPlanes:NULL
                                                                    pixelsWide:NSInteger(std::ceil(NSWidth(v.bounds) * scale))
                                                                    pixelsHigh:NSInteger(std::ceil(NSHeight(v.bounds) * scale))
                                                                 bitsPerSample:8
                                                               samplesPerPixel:4
                                                                      hasAlpha:YES
                                                                      isPlanar:NO
                                                                colorSpaceName:NSDeviceRGBColorSpace
                                                                   bytesPerRow:0
                                                                  bitsPerPixel:32];
    if (!rep) return;
    NSGraphicsContext* g = [NSGraphicsContext graphicsContextWithBitmapImageRep:rep];
    CGContextScaleCTM(g.CGContext, scale, scale);
    [v.layer renderInContext:g.CGContext];
    [[rep representationUsingType:NSBitmapImageFileTypePNG properties:@{}] writeToFile:file atomically:YES];
}

@interface MVAppUI () <NSMenuDelegate>
@property(nonatomic, strong) MVApi* api;
@property(nonatomic, weak) NSWindow* display;
@property(nonatomic) NSWindowLevel displayLevel;
@property(nonatomic, strong) NSDictionary* status;
@property(nonatomic, strong) NSArray* scenes;
@property(nonatomic, strong) NSStatusItem* statusItem;
@property(nonatomic, strong) NSMenu* mainControlMenu;
// The strip (Main.dc.html): previous, the place and the title, next | play, volume | tracking, library.
@property(nonatomic, strong) MVOverlayPanel* strip;
@property(nonatomic, strong) NSStackView* stripRow;
@property(nonatomic, strong) NSTextField* stripCounter;
@property(nonatomic, strong) MVDotsView* stripDots;
@property(nonatomic, strong) NSTextField* stripTitle;
@property(nonatomic, strong) MVRoundButton* playButton;
@property(nonatomic, strong) NSStackView* volumeGroup;
@property(nonatomic, strong) MVRoundButton* speakerButton;
@property(nonatomic, strong) NSSlider* volume;
@property(nonatomic, strong) NSTextField* volumeValue;
@property(nonatomic, strong) NSView* mediaDivider;
@property(nonatomic, strong) MVRoundButton* trackButton;
// The corner labels: with the strip (the tracking one also while the face is lost).
@property(nonatomic, strong) MVOverlayPanel* topLeft;
@property(nonatomic, strong) MVOverlayPanel* topRight;
@property(nonatomic, strong) MVOverlayPanel* bottomLeft;
@property(nonatomic, strong) MVOverlayPanel* bottomRight;
@property(nonatomic, strong) MVLogoView* logo;
@property(nonatomic, strong) NSTextField* sceneLine;
@property(nonatomic, strong) NSView* trackDot;
@property(nonatomic, strong) NSTextField* trackLabel;
@property(nonatomic, strong) NSStackView* keysRow;
@property(nonatomic, copy) NSString* keysShown;
@property(nonatomic, strong) NSTextField* motionLine;
@property(nonatomic, strong) NSTextField* soundLine;
// What the corners know of the shown scene: its brightness (its thumbnail) and its elements (the Studio's list).
@property(nonatomic, copy) NSString* cornerScene;
@property(nonatomic) BOOL sceneDark;
@property(nonatomic, copy) NSString* motionText;
@property(nonatomic, copy) NSString* soundText;
// The logo's chromatic aberration, stepped while the strip shows.
@property(nonatomic, strong) NSTimer* aberrationTimer;
@property(nonatomic) unsigned aberrationSteps;
@property(nonatomic) double eyeSpeed; // m/s, from the status
@property(nonatomic) BOOL reduceMotion;
@property(nonatomic) BOOL statusInFlight;
@property(nonatomic) BOOL statusAgain;
@property(nonatomic, strong) MVLibraryController* library;
@property(nonatomic, copy) NSString* shownMode; // the experience mode the lists were last fetched for
@property(nonatomic, strong) NSTimer* timer;
@property(nonatomic) NSTimeInterval lastActivity;
@property(nonatomic) BOOL stripShown;
@property(nonatomic) BOOL cursorHidden;
@property(nonatomic) BOOL pinStrip; // MADOVERSE_UI_SHOW=strip: never hidden
@property(nonatomic) unsigned ticks;
@property(nonatomic, strong) NSMutableArray<NSURL*>* waitingFiles; // dropped before the API listens
@end

@implementation MVAppUI {
    std::optional<madoverse::Aberration> _aberration;
}

+ (instancetype)shared {
    static MVAppUI* ui;
    static dispatch_once_t once;
    dispatch_once(&once, ^{
        ui = [[MVAppUI alloc] init];
    });
    return ui;
}
- (instancetype)init {
    if ((self = [super init])) {
        _api = [[MVApi alloc] init];
        _waitingFiles = [NSMutableArray array];
        _scenes = @[];
        _aberration.emplace(theme::kAberration);
    }
    return self;
}

#pragma mark application delegate

- (void)application:(NSApplication*)application openURLs:(NSArray<NSURL*>*)urls {
    (void)application;
    [self importFiles:urls];
}
// Quit from the Dock or the system: the Window stops in order (the Studio with it), then the app ends.
- (NSApplicationTerminateReply)applicationShouldTerminate:(NSApplication*)application {
    (void)application;
    madoverse::requestWindowStop();
    return NSTerminateCancel;
}
- (BOOL)applicationShouldHandleReopen:(NSApplication*)application hasVisibleWindows:(BOOL)visible {
    (void)application;
    (void)visible;
    if (self.display && !self.display.isVisible) [self toggleDisplay:nil];
    return NO;
}

#pragma mark set-up

- (void)attachDisplayWindow:(NSWindow*)window {
    self.display = window;
    self.displayLevel = window.level;
    self.cursorHidden = YES; // the presenter hides it over the full-screen display
    window.acceptsMouseMovedEvents = YES;
    [self buildMainMenu];
    [self buildStatusItem];
    [self buildCorners];
    [self buildStrip]; // after the corners: above them
    __weak MVAppUI* weakSelf = self;
    [NSEvent addLocalMonitorForEventsMatchingMask:NSEventMaskMouseMoved | NSEventMaskLeftMouseDown | NSEventMaskRightMouseDown | NSEventMaskScrollWheel |
                                                  NSEventMaskLeftMouseDragged
                                          handler:^NSEvent*(NSEvent* event) {
                                              MVAppUI* s = weakSelf;
                                              if (s && s.display && (event.window == s.display || event.window == s.strip)) [s showStrip];
                                              return event;
                                          }];
    // Reduced motion (System Settings, Accessibility): the logo keeps still.
    self.reduceMotion = NSWorkspace.sharedWorkspace.accessibilityDisplayShouldReduceMotion;
    [NSWorkspace.sharedWorkspace.notificationCenter addObserverForName:NSWorkspaceAccessibilityDisplayOptionsDidChangeNotification
                                                                object:nil
                                                                 queue:NSOperationQueue.mainQueue
                                                            usingBlock:^(NSNotification* note) {
                                                                (void)note;
                                                                weakSelf.reduceMotion = NSWorkspace.sharedWorkspace.accessibilityDisplayShouldReduceMotion;
                                                            }];
    self.timer = [NSTimer timerWithTimeInterval:0.5 target:self selector:@selector(tick) userInfo:nil repeats:YES];
    self.timer.tolerance = 0.1;
    [NSRunLoop.mainRunLoop addTimer:self.timer forMode:NSRunLoopCommonModes];
}

- (void)setPort:(int)port token:(NSString*)token {
    self.api.port = port;
    self.api.token = token;
    [self refreshStatus];
    [self refreshScenes];
    // A look at the controls without a mouse or keys (MADOVERSE_UI_SHOW=strip,library,import): for
    // checking the pictures by hand; the strip then stays.
    NSString* show = NSProcessInfo.processInfo.environment[@"MADOVERSE_UI_SHOW"];
    if (show.length) {
        dispatch_after(dispatch_time(DISPATCH_TIME_NOW, int64_t(1.5 * NSEC_PER_SEC)), dispatch_get_main_queue(), ^{
            if ([show containsString:@"strip"]) {
                self.pinStrip = YES;
                [self showStrip];
            }
            if ([show containsString:@"library"]) [self showLibrary:0];
            if ([show containsString:@"import"]) [self showLibrary:1];
        });
        // MADOVERSE_UI_SNAPSHOT=DIR: pictures of these windows' own views (no screen recording needed).
        NSString* dir = NSProcessInfo.processInfo.environment[@"MADOVERSE_UI_SNAPSHOT"];
        if (dir.length)
            dispatch_after(dispatch_time(DISPATCH_TIME_NOW, int64_t(7 * NSEC_PER_SEC)), dispatch_get_main_queue(), ^{
                NSMutableDictionary* all = [@{
                    @"strip" : self.strip.contentView,
                    @"corner-top-left" : self.topLeft.contentView,
                    @"corner-top-right" : self.topRight.contentView,
                    @"corner-bottom-left" : self.bottomLeft.contentView,
                    @"corner-bottom-right" : self.bottomRight.contentView
                } mutableCopy];
                if (self.library.window.isVisible) all[@"library"] = self.library.window.contentView;
                for (NSString* name in all) Snapshot(all[name], [dir stringByAppendingPathComponent:[name stringByAppendingString:@".png"]]);
            });
    }
    if (self.waitingFiles.count) {
        NSArray* files = [self.waitingFiles copy];
        [self.waitingFiles removeAllObjects];
        [self importFiles:files];
    }
}

- (BOOL)handleDisplayKey:(NSEvent*)event {
    const BOOL plain = !(event.modifierFlags & (NSEventModifierFlagCommand | NSEventModifierFlagControl | NSEventModifierFlagOption));
    if (event.keyCode == 48 && plain) { // Tab
        if (self.stripShown) [self hideStrip];
        else [self showStrip];
        return YES;
    }
    // Space plays and pauses, except during the start-up alignment, which it skips (the presenter).
    if (event.keyCode == 49 && plain) {
        NSDictionary* s = self.status;
        if (!Dict(s[@"playback"]) || Bool(Dict(s[@"alignment"])[@"active"])) return NO;
        [self togglePlay:nil];
        return YES;
    }
    return NO;
}

- (void)importFiles:(NSArray<NSURL*>*)urls {
    if (!self.api.ready || !self.display) {
        [self.waitingFiles addObjectsFromArray:urls];
        return;
    }
    [self showLibrary:1];
    [self.library importURLs:urls];
}

#pragma mark polling

- (void)tick {
    self.ticks += 1;
    if (!self.aberrationTimer) [self refreshStatus]; // while the strip shows, the aberration's steps read it faster
    if (self.ticks % 10 == 1) [self refreshScenes];
    if (self.stripShown && !self.pinStrip && NSDate.timeIntervalSinceReferenceDate - self.lastActivity > theme::kStripIdleS &&
        !NSPointInRect(NSEvent.mouseLocation, self.strip.frame))
        [self hideStrip];
}
- (void)refreshStatus {
    if (!self.api.ready) return;
    if (self.statusInFlight) {
        self.statusAgain = YES; // once this one is answered: an action's effect shows at once
        return;
    }
    self.statusInFlight = YES;
    __weak MVAppUI* weakSelf = self;
    [self.api get:@"/api/v1/status"
             done:^(NSInteger status, id json, NSData* data) {
                 (void)data;
                 MVAppUI* s = weakSelf;
                 s.statusInFlight = NO;
                 if (status == 200 && Dict(json)) {
                     s.status = json;
                     [s statusChanged];
                 }
                 if (s.statusAgain) {
                     s.statusAgain = NO;
                     [s refreshStatus];
                 }
             }];
}
- (void)refreshScenes {
    if (!self.api.ready) return;
    __weak MVAppUI* weakSelf = self;
    [self.api get:@"/api/v1/scenes"
             done:^(NSInteger status, id json, NSData* data) {
                 (void)data;
                 MVAppUI* s = weakSelf;
                 if (status != 200 || !Dict(json)) return;
                 s.scenes = Arr(json[@"scenes"]);
                 if (s.status) [s statusChanged];
             }];
}

- (void)statusChanged {
    // Another mode: its own library (the Window lists the current mode's packs only, SPEC 6.9).
    NSString* mode = Str(Dict(self.status[@"experience"])[@"mode"]);
    if (mode.length && ![mode isEqualToString:self.shownMode ?: @""]) {
        self.shownMode = mode;
        [self refreshScenes];
        [self.library refresh];
    }
    double speed2 = 0;
    for (id c in Arr(Dict(self.status[@"eye"])[@"velocity_mps"])) speed2 += Num(c, 0) * Num(c, 0);
    self.eyeSpeed = std::sqrt(speed2);
    [self updateStrip];
    [self updateCorners];
    [self layoutPanels];
}

// The shown scene's place among the scenes N/P step through (from /api/v1/scenes and the status).
- (madoverse::StripPosition)position {
    std::vector<madoverse::StripScene> rows;
    for (id raw in self.scenes) {
        NSDictionary* sc = Dict(raw);
        if (sc) rows.push_back({Utf8(Str(sc[@"pack_id"])), static_cast<bool>(Bool(sc[@"builtin"])), Str(sc[@"problem"]).length > 0});
    }
    return madoverse::stripPosition(rows, Utf8(Str(Dict(self.status[@"scene"])[@"pack_id"])));
}

#pragma mark the control strip

- (MVOverlayPanel*)overlayWithContent:(NSView*)content {
    MVOverlayPanel* panel = [[MVOverlayPanel alloc] initWithContentRect:NSMakeRect(0, 0, 200, 60)
                                                              styleMask:NSWindowStyleMaskBorderless | NSWindowStyleMaskNonactivatingPanel
                                                                backing:NSBackingStoreBuffered
                                                                  defer:NO];
    panel.opaque = NO;
    panel.backgroundColor = NSColor.clearColor;
    panel.hasShadow = NO; // the pill casts its own (blue) shadow
    panel.alphaValue = 0;
    panel.ignoresMouseEvents = YES;
    panel.releasedWhenClosed = NO;
    panel.becomesKeyOnlyIfNeeded = YES;
    panel.collectionBehavior = NSWindowCollectionBehaviorCanJoinAllSpaces | NSWindowCollectionBehaviorFullScreenAuxiliary;
    panel.appearance = [NSAppearance appearanceNamed:NSAppearanceNameAqua]; // the design is light in either system mode
    content.wantsLayer = YES;
    panel.contentView = content;
    panel.level = self.display.level;
    [self.display addChildWindow:panel ordered:NSWindowAbove];
    return panel;
}

- (void)buildStrip {
    MVRoundButton* previous = RoundButton(@"chevron.left", theme::kStripIcon, @"前の風景（← P）", self, @selector(previousScene:));
    MVRoundButton* next = RoundButton(@"chevron.right", theme::kStripIcon, @"次の風景（→ N）", self, @selector(nextScene:));
    // The place ("02 / 04" and the dots) over the scene's title.
    self.stripCounter = ThemeLabel(theme::mono(theme::kLabelSize), theme::textMuted());
    self.stripDots = [[MVDotsView alloc] initWithFrame:NSZeroRect];
    NSStackView* place = [[NSStackView alloc] init];
    place.orientation = NSUserInterfaceLayoutOrientationHorizontal;
    place.spacing = theme::kStripGap;
    [place addView:self.stripCounter inGravity:NSStackViewGravityLeading];
    [place addView:self.stripDots inGravity:NSStackViewGravityTrailing];
    self.stripTitle = ThemeLabel(theme::body(theme::kStripTitleSize, 500), theme::ink());
    [self.stripTitle setContentCompressionResistancePriority:NSLayoutPriorityDefaultLow forOrientation:NSLayoutConstraintOrientationHorizontal];
    [self.stripCounter setContentCompressionResistancePriority:NSLayoutPriorityDefaultLow forOrientation:NSLayoutConstraintOrientationHorizontal];
    NSStackView* centre = [NSStackView stackViewWithViews:@[ place, self.stripTitle ]];
    centre.orientation = NSUserInterfaceLayoutOrientationVertical;
    centre.alignment = NSLayoutAttributeLeading;
    centre.spacing = theme::kStripCenterGap;
    centre.edgeInsets = NSEdgeInsetsMake(0, theme::kStripCenterPadding, 0, theme::kStripCenterPadding);
    [NSLayoutConstraint activateConstraints:@[
        [centre.widthAnchor constraintGreaterThanOrEqualToConstant:theme::kStripCenterMin],
        [centre.widthAnchor constraintLessThanOrEqualToConstant:theme::kStripCenterMax],
        [place.widthAnchor constraintEqualToAnchor:centre.widthAnchor constant:-2 * theme::kStripCenterPadding],
        [self.stripTitle.widthAnchor constraintLessThanOrEqualToAnchor:centre.widthAnchor constant:-2 * theme::kStripCenterPadding],
    ]];
    // Play and pause: the one filled button.
    self.playButton = RoundButton(@"pause.fill", theme::kStripPlayIcon, @"一時停止（space）", self, @selector(togglePlay:));
    self.playButton.fill = theme::ink();
    self.playButton.hoverFill = theme::inkHover();
    self.playButton.contentTintColor = theme::panel(1);
    // Volume: the speaker mutes, the slider is 0-100 (linear in dB, app_strip.hpp), its value beside it.
    self.speakerButton = RoundButton(@"speaker.wave.2", theme::kStripIcon, @"消音", self, @selector(toggleMute:));
    self.volume = [NSSlider sliderWithValue:madoverse::volumePercent(-6) minValue:0 maxValue:100 target:self action:@selector(volumeChanged:)];
    self.volume.continuous = NO;
    self.volume.controlSize = NSControlSizeSmall;
    self.volume.trackFillColor = theme::ink();
    Relabel(self.volume, @"音量");
    [self.volume.widthAnchor constraintEqualToConstant:theme::kStripSlider].active = YES;
    self.volumeValue = ThemeLabel(theme::mono(theme::kLabelSize), theme::textMuted());
    [self.volumeValue.widthAnchor constraintEqualToConstant:theme::kStripVolumeValue].active = YES;
    self.volumeGroup = Row(@[ self.speakerButton, self.volume, self.volumeValue ]);
    self.volumeGroup.spacing = theme::kStripGap;
    [self.volumeGroup setCustomSpacing:theme::kStripVolumeGap afterView:self.volume];
    self.volumeGroup.edgeInsets = NSEdgeInsetsMake(0, 0, 0, theme::kStripVolumeGap);
    self.trackButton = RoundButton(@"eye", theme::kStripIcon, @"頭の追跡を切る（⌘T）", self, @selector(toggleTracking:));
    MVRoundButton* library = RoundButton(@"square.grid.2x2", theme::kStripIcon, @"ライブラリと取込（⌘L）", self, @selector(openLibrary:));
    NSView* divider = Divider();
    self.mediaDivider = Divider();
    self.stripRow = Row(@[ previous, centre, next, divider, self.playButton, self.volumeGroup, self.mediaDivider, self.trackButton, library ]);
    self.stripRow.spacing = theme::kStripGap;
    self.stripRow.alignment = NSLayoutAttributeCenterY;
    self.stripRow.edgeInsets = NSEdgeInsetsMake(theme::kStripPadding, theme::kStripPadding, theme::kStripPadding, theme::kStripPadding);
    // The dividers' margins (Main.dc.html): both sides of the first, after the second.
    [self.stripRow setCustomSpacing:theme::kStripGap + theme::kStripDividerMargin afterView:next];
    [self.stripRow setCustomSpacing:theme::kStripGap + theme::kStripDividerMargin afterView:divider];
    [self.stripRow setCustomSpacing:theme::kStripGap + theme::kStripDividerMargin afterView:self.mediaDivider];
    MVPillView* pill = [[MVPillView alloc] initWithFrame:NSZeroRect];
    pill.translatesAutoresizingMaskIntoConstraints = NO;
    self.stripRow.translatesAutoresizingMaskIntoConstraints = NO;
    [pill addSubview:self.stripRow];
    NSView* content = [[NSView alloc] init];
    [content addSubview:pill];
    const CGFloat m = theme::kStripShadowMargin; // room for the shadow
    [NSLayoutConstraint activateConstraints:@[
        [self.stripRow.leadingAnchor constraintEqualToAnchor:pill.leadingAnchor], [self.stripRow.trailingAnchor constraintEqualToAnchor:pill.trailingAnchor],
        [self.stripRow.topAnchor constraintEqualToAnchor:pill.topAnchor], [self.stripRow.bottomAnchor constraintEqualToAnchor:pill.bottomAnchor],
        [pill.leadingAnchor constraintEqualToAnchor:content.leadingAnchor constant:m], [pill.trailingAnchor constraintEqualToAnchor:content.trailingAnchor constant:-m],
        [pill.topAnchor constraintEqualToAnchor:content.topAnchor constant:m], [pill.bottomAnchor constraintEqualToAnchor:content.bottomAnchor constant:-m],
    ]];
    self.strip = [self overlayWithContent:content];
    [self layoutPanels];
}

- (void)updateStrip {
    NSDictionary* s = self.status;
    NSDictionary* scene = Dict(s[@"scene"]);
    const madoverse::StripPosition pos = [self position];
    NSString* counter = NS(madoverse::stripCounter(pos));
    NSString* title = SceneTitle(scene);
    NSColor* counterColour = theme::textMuted();
    NSString* counterTip = nil;
    NSDictionary* transition = Dict(scene[@"transition"]);
    NSString* phase = Str(transition[@"phase"]);
    if (phase.length && ![phase isEqualToString:@"idle"]) {
        counter = @"切替中…";
        if (Str(transition[@"pending"]).length) title = Str(transition[@"pending"]);
    } else if (Str(transition[@"last_error"]).length) {
        counter = @"切り替えられませんでした";
        counterColour = theme::problemText();
        counterTip = Str(transition[@"last_error"]);
    }
    self.stripCounter.stringValue = counter;
    self.stripCounter.textColor = counterColour;
    self.stripCounter.toolTip = counterTip;
    self.stripDots.count = pos.count;
    self.stripDots.active = pos.index;
    self.stripTitle.stringValue = title;
    self.stripTitle.toolTip = DepthText(scene);
    NSDictionary* playback = Dict(s[@"playback"]);
    const BOOL playing = Bool(playback[@"playing"]);
    self.playButton.hidden = !playback;
    self.playButton.image = Glyph(playing ? @"pause.fill" : @"play.fill", theme::kStripPlayIcon);
    Relabel(self.playButton, playing ? @"一時停止（space）" : @"再生（space）");
    NSDictionary* audio = Dict(playback[@"audio"]);
    self.volumeGroup.hidden = !audio;
    if (audio) {
        const BOOL muted = Bool(audio[@"muted"]);
        const int percent = madoverse::volumePercent(Num(audio[@"volume_db"], -6));
        self.speakerButton.image = Glyph(muted ? @"speaker.slash" : @"speaker.wave.2", theme::kStripIcon);
        Relabel(self.speakerButton, muted ? @"消音を解く" : @"消音");
        if (NSEvent.pressedMouseButtons == 0) self.volume.doubleValue = percent;
        self.volumeValue.stringValue = [NSString stringWithFormat:@"%d", percent];
    }
    self.mediaDivider.hidden = self.playButton.hidden && self.volumeGroup.hidden;
    const BOOL tracking = Bool(Dict(s[@"tracking"])[@"enabled"]);
    self.trackButton.contentTintColor = tracking ? theme::accent() : theme::iconOff();
    Relabel(self.trackButton, tracking ? @"頭の追跡を切る（⌘T）" : @"頭の追跡を入れる（⌘T）");
}

- (void)setCursorVisible:(BOOL)visible {
    if (visible && self.cursorHidden) {
        [NSCursor unhide];
        self.cursorHidden = NO;
    } else if (!visible && !self.cursorHidden) {
        [NSCursor hide];
        self.cursorHidden = YES;
    }
}

- (void)showStrip {
    self.lastActivity = NSDate.timeIntervalSinceReferenceDate;
    if (self.stripShown || !self.display.isVisible) return;
    self.stripShown = YES;
    [self refreshScenes];
    [self fetchSceneElements]; // the Studio may have come up, or the elements changed
    [self layoutPanels];
    self.strip.ignoresMouseEvents = NO;
    [self.strip show:YES];
    [self setCursorVisible:YES];
    [self updateCornerVisibility];
    [self startAberration];
    [self refreshStatus];
}
- (void)hideStrip {
    if (!self.stripShown || self.pinStrip) return;
    self.stripShown = NO;
    self.strip.ignoresMouseEvents = YES;
    [self.strip show:NO];
    [self stopAberration];
    if (!self.library.window.isVisible && self.display.isVisible) [self setCursorVisible:NO];
    [self updateCornerVisibility];
}

#pragma mark the corner labels

- (MVOverlayPanel*)cornerWithContent:(NSView*)view {
    NSView* content = [[NSView alloc] init];
    view.translatesAutoresizingMaskIntoConstraints = NO;
    [content addSubview:view];
    const CGFloat r = theme::kCornerRoom; // for the halo and the logo's fringes
    [NSLayoutConstraint activateConstraints:@[
        [view.leadingAnchor constraintEqualToAnchor:content.leadingAnchor constant:r], [view.trailingAnchor constraintEqualToAnchor:content.trailingAnchor constant:-r],
        [view.topAnchor constraintEqualToAnchor:content.topAnchor constant:r], [view.bottomAnchor constraintEqualToAnchor:content.bottomAnchor constant:-r],
    ]];
    return [self overlayWithContent:content];
}
static NSTextField* SceneLabel(void) {
    NSTextField* l = ThemeLabel(theme::mono(theme::kLabelSize), theme::sceneMuted(false));
    [l setContentCompressionResistancePriority:NSLayoutPriorityDefaultLow forOrientation:NSLayoutConstraintOrientationHorizontal];
    [l.widthAnchor constraintLessThanOrEqualToConstant:theme::kCornerMaxWidth].active = YES;
    return l;
}

- (void)buildCorners {
    // Top left: the logo and the scene's number, kind and depth level.
    self.logo = [[MVLogoView alloc] initWithFrame:NSZeroRect];
    self.sceneLine = SceneLabel();
    NSStackView* topLeft = [NSStackView stackViewWithViews:@[ self.logo, self.sceneLine ]];
    topLeft.orientation = NSUserInterfaceLayoutOrientationVertical;
    topLeft.alignment = NSLayoutAttributeLeading;
    topLeft.spacing = theme::kLogoGap;
    self.topLeft = [self cornerWithContent:topLeft];
    // Top right: tracking.
    self.trackDot = [[NSView alloc] init];
    self.trackDot.wantsLayer = YES;
    self.trackDot.layer.cornerRadius = theme::kCornerDot / 2;
    [self.trackDot.widthAnchor constraintEqualToConstant:theme::kCornerDot].active = YES;
    [self.trackDot.heightAnchor constraintEqualToConstant:theme::kCornerDot].active = YES;
    self.trackLabel = SceneLabel();
    NSStackView* topRight = Row(@[ self.trackDot, self.trackLabel ]);
    topRight.spacing = theme::kCornerDotGap;
    self.topRight = [self cornerWithContent:topRight];
    // Bottom left: the keys that work now.
    self.keysRow = Row(@[]);
    self.keysRow.spacing = theme::kKeysGap;
    self.bottomLeft = [self cornerWithContent:self.keysRow];
    // Bottom right: what moves and what sounds.
    self.motionLine = SceneLabel();
    self.soundLine = SceneLabel();
    self.motionLine.alignment = self.soundLine.alignment = NSTextAlignmentRight;
    NSStackView* bottomRight = [NSStackView stackViewWithViews:@[ self.motionLine, self.soundLine ]];
    bottomRight.orientation = NSUserInterfaceLayoutOrientationVertical;
    bottomRight.alignment = NSLayoutAttributeTrailing;
    bottomRight.spacing = theme::kCornerLineGap;
    self.bottomRight = [self cornerWithContent:bottomRight];
}

- (void)updateCorners {
    NSDictionary* s = self.status;
    if (!s) return;
    NSDictionary* scene = Dict(s[@"scene"]);
    NSString* packId = Str(scene[@"pack_id"]);
    const BOOL builtin = [Str(scene[@"source"]) isEqualToString:@"builtin"] || [packId isEqualToString:@"foundation_lab"];
    NSString* key = [NSString stringWithFormat:@"%@@%@", packId, Str(scene[@"version"])];
    if (![key isEqualToString:self.cornerScene ?: @""]) { // another scene: its brightness and elements
        self.cornerScene = key;
        self.sceneDark = NO;
        self.motionText = nil;
        self.soundText = nil;
        if (!builtin) {
            [self fetchSceneThumbnail:scene tries:0];
            [self fetchSceneElements];
        }
    }
    const BOOL dark = self.sceneDark;
    NSColor* muted = theme::sceneMuted(dark);
    self.logo.dark = dark;
    const std::string kind = madoverse::sceneKind(builtin, Utf8(Str(scene[@"origin"])), Utf8(Str(scene[@"representation"])), "");
    SetSceneText(self.sceneLine, NS(madoverse::sceneLabel(builtin ? 0 : [self position].index, kind, builtin ? "" : Utf8(Str(scene[@"depth_level"])))),
                 muted, dark);
    // Tracking: the dot in the accent while the face is followed.
    const BOOL enabled = Bool(Dict(s[@"tracking"])[@"enabled"]);
    NSString* state = Str(Dict(s[@"eye"])[@"state"]);
    NSString* text = @"頭の追跡 · Off（基準の眼）";
    NSColor* dot = theme::dotOff();
    if (enabled) {
        const BOOL following = [state isEqualToString:@"tracking"];
        text = following ? @"頭の追跡 · On" : [@"頭の追跡 · " stringByAppendingString:EyeStates()[state] ?: (state.length ? state : @"…")];
        dot = following ? theme::accent()
              : ([state isEqualToString:@"holding"] || [state isEqualToString:@"recovering"]) ? theme::accent(0.45)
                                                                                           : theme::problemDot();
    }
    SetSceneText(self.trackLabel, text, muted, dark);
    self.trackDot.layer.backgroundColor = dot.CGColor;
    // The keys that do something now (display_presenter_macos.mm and handleDisplayKey).
    NSMutableArray* keys = [NSMutableArray arrayWithObject:@"← → 風景"];
    if (Dict(s[@"playback"])) [keys addObject:@"space 再生"];
    if (Bool(Dict(s[@"alignment"])[@"enabled"])) [keys addObject:@"R 顔合わせ"];
    [keys addObject:@"esc 終了"];
    NSString* keysShown = [NSString stringWithFormat:@"%@|%d", [keys componentsJoinedByString:@"|"], dark];
    if (![keysShown isEqualToString:self.keysShown ?: @""]) {
        self.keysShown = keysShown;
        ClearStack(self.keysRow);
        for (NSString* k in keys) {
            NSTextField* l = ThemeLabel(theme::mono(theme::kLabelSize), muted);
            SetSceneText(l, k, muted, dark);
            [self.keysRow addArrangedSubview:l];
        }
    }
    SetSceneText(self.motionLine, self.motionText.length ? [@"動き：" stringByAppendingString:self.motionText] : @"", muted, dark);
    SetSceneText(self.soundLine, self.soundText.length ? [@"音：" stringByAppendingString:self.soundText] : @"", muted, dark);
    self.motionLine.hidden = !self.motionText.length;
    self.soundLine.hidden = !self.soundText.length;
    [self updateCornerVisibility];
}

// The corners show with the strip; the tracking one also while tracking is on and the face is lost
// (camera mode, not during the start-up alignment, whose camera picture shows the face).
- (void)updateCornerVisibility {
    NSDictionary* s = self.status;
    const BOOL enabled = Bool(Dict(s[@"tracking"])[@"enabled"]);
    NSString* state = Str(Dict(s[@"eye"])[@"state"]);
    const BOOL aligning = Bool(Dict(s[@"alignment"])[@"active"]);
    const BOOL camera = [Str(s[@"mode"]) isEqualToString:@"camera"];
    const BOOL lost = camera && enabled && ![state isEqualToString:@"tracking"] && !aligning;
    const BOOL visible = self.display.isVisible;
    const BOOL all = visible && self.stripShown;
    [self.topLeft show:all];
    [self.bottomLeft show:all];
    [self.bottomRight show:all && (self.motionText.length || self.soundText.length)];
    [self.topRight show:visible && (self.stripShown || lost)];
}

// The shown scene's brightness from its thumbnail (the Window renders it once, 202 meanwhile).
- (void)fetchSceneThumbnail:(NSDictionary*)scene tries:(int)tries {
    NSString* key = self.cornerScene;
    NSString* path = [NSString stringWithFormat:@"/api/v1/scenes/thumbnail?pack_id=%@&version=%@", Query(Str(scene[@"pack_id"])), Query(Str(scene[@"version"]))];
    __weak MVAppUI* weakSelf = self;
    [self.api get:path
             done:^(NSInteger status, id json, NSData* data) {
                 (void)json;
                 MVAppUI* s = weakSelf;
                 if (![key isEqualToString:s.cornerScene ?: @""]) return; // another scene by now
                 if (status == 200 && data.length) {
                     s.sceneDark = madoverse::isDarkScene(MeanLuma([[NSImage alloc] initWithData:data]));
                     [s updateCorners];
                 } else if (status == 202 && tries < 40) {
                     dispatch_after(dispatch_time(DISPATCH_TIME_NOW, int64_t(1.5 * NSEC_PER_SEC)), dispatch_get_main_queue(), ^{
                         if ([key isEqualToString:weakSelf.cornerScene ?: @""]) [weakSelf fetchSceneThumbnail:scene tries:tries + 1];
                     });
                 }
             }];
}
// What moves and sounds in the shown scene: the Studio's element list with the user's On/Off
// (imported photos; other packs have none, and then the corner stays empty).
- (void)fetchSceneElements {
    NSDictionary* scene = Dict(self.status[@"scene"]);
    NSString* key = self.cornerScene;
    if (!scene || !key.length || [Str(scene[@"source"]) isEqualToString:@"builtin"]) return;
    NSString* path = [NSString stringWithFormat:@"/studio/api/v1/library/%@/%@/items", Query(Str(scene[@"pack_id"])), Query(Str(scene[@"version"]))];
    __weak MVAppUI* weakSelf = self;
    [self.api get:path
             done:^(NSInteger status, id json, NSData* data) {
                 (void)data;
                 MVAppUI* s = weakSelf;
                 if (status != 200 || ![key isEqualToString:s.cornerScene ?: @""]) return;
                 NSMutableOrderedSet* motion = [NSMutableOrderedSet orderedSet];
                 NSMutableOrderedSet* sound = [NSMutableOrderedSet orderedSet];
                 for (id raw in Arr(Dict(json)[@"items"])) {
                     NSDictionary* it = Dict(raw);
                     if (!Bool(it[@"enabled"])) continue;
                     if (Arr(it[@"motion"]).count) [motion addObject:ItemLabels()[Str(it[@"id"])] ?: Str(it[@"id"])];
                     for (id snd in Arr(it[@"sound"])) [sound addObject:EffectLabels()[Str(snd)] ?: Str(snd)];
                 }
                 s.motionText = [motion.array componentsJoinedByString:@" · "];
                 s.soundText = [sound.array componentsJoinedByString:@" · "];
                 [s updateCorners];
             }];
}

#pragma mark the logo's chromatic aberration

- (void)startAberration {
    if (self.aberrationTimer) return;
    self.aberrationTimer = [NSTimer timerWithTimeInterval:theme::kAberrationStepS target:self selector:@selector(stepAberration) userInfo:nil repeats:YES];
    self.aberrationTimer.tolerance = theme::kAberrationStepS / 4;
    [NSRunLoop.mainRunLoop addTimer:self.aberrationTimer forMode:NSRunLoopCommonModes];
}
- (void)stopAberration {
    [self.aberrationTimer invalidate];
    self.aberrationTimer = nil;
    _aberration->step(0, false, self.reduceMotion, 1);
    [self.logo setAberration:0];
}
- (void)stepAberration {
    self.aberrationSteps += 1;
    const unsigned stepsPerPoll = unsigned(std::lround(theme::kEyePollS / theme::kAberrationStepS));
    if (self.aberrationSteps % stepsPerPoll == 0) [self refreshStatus]; // the eye's speed
    const BOOL tracking = Bool(Dict(self.status[@"tracking"])[@"enabled"]);
    const double random01 = double(arc4random_uniform(1u << 24)) / double(1u << 24);
    [self.logo setAberration:_aberration->step(self.eyeSpeed, tracking, self.reduceMotion, random01)];
}

#pragma mark placing the panels

static NSSize Fit(NSPanel* panel) {
    return panel.contentView.subviews.firstObject.fittingSize;
}
static void Place(NSWindow* w, NSRect r) {
    r.origin.x = std::round(r.origin.x);
    r.origin.y = std::round(r.origin.y);
    r.size.width = std::ceil(r.size.width);
    r.size.height = std::ceil(r.size.height);
    if (!NSEqualRects(w.frame, r)) [w setFrame:r display:YES];
}

- (void)layoutPanels {
    if (!self.display) return;
    const NSRect f = self.display.frame;
    const NSSize s = self.stripRow.fittingSize;
    const NSRect pill = NSMakeRect(std::round(NSMidX(f) - s.width / 2), NSMinY(f) + theme::kStripBottom, s.width, s.height);
    Place(self.strip, NSInsetRect(pill, -theme::kStripShadowMargin, -theme::kStripShadowMargin));
    // The corners (insets from Main.dc.html); the bottom ones go above the strip where they would meet it.
    const CGFloat r = theme::kCornerRoom, side = theme::kCornerSide;
    const NSSize tl = Fit(self.topLeft), tr = Fit(self.topRight), bl = Fit(self.bottomLeft), br = Fit(self.bottomRight);
    const CGFloat lifted = theme::kStripBottom + s.height + theme::kCornerClearance;
    const CGFloat blBottom = NSMinX(f) + side + bl.width + theme::kCornerClearance > NSMinX(pill) ? lifted : theme::kCornerBottom;
    const CGFloat brBottom = NSMaxX(f) - side - br.width - theme::kCornerClearance < NSMaxX(pill) ? lifted : theme::kCornerBottom;
    Place(self.topLeft, NSMakeRect(NSMinX(f) + side - r, NSMaxY(f) - theme::kCornerTop - tl.height - r, tl.width + 2 * r, tl.height + 2 * r));
    Place(self.topRight, NSMakeRect(NSMaxX(f) - side - tr.width - r, NSMaxY(f) - theme::kCornerTop - tr.height - r, tr.width + 2 * r, tr.height + 2 * r));
    Place(self.bottomLeft, NSMakeRect(NSMinX(f) + side - r, NSMinY(f) + blBottom - r, bl.width + 2 * r, bl.height + 2 * r));
    Place(self.bottomRight, NSMakeRect(NSMaxX(f) - side - br.width - r, NSMinY(f) + brBottom - r, br.width + 2 * r, br.height + 2 * r));
}

#pragma mark menus

- (void)buildMainMenu {
    NSMenu* main = [[NSMenu alloc] initWithTitle:@""];
    NSMenuItem* appItem = [main addItemWithTitle:@"Madoverse" action:nil keyEquivalent:@""];
    NSMenu* app = [[NSMenu alloc] initWithTitle:@"Madoverse"];
    [app addItemWithTitle:@"Madoverse について" action:@selector(orderFrontStandardAboutPanel:) keyEquivalent:@""];
    [app addItem:NSMenuItem.separatorItem];
    NSMenuItem* settings = [app addItemWithTitle:@"設定・診断（ブラウザ）…" action:@selector(openControlPage:) keyEquivalent:@","];
    settings.target = self;
    [app addItem:NSMenuItem.separatorItem];
    NSMenuItem* quit = [app addItemWithTitle:@"Madoverse を終了" action:@selector(quit:) keyEquivalent:@"q"];
    quit.target = self;
    appItem.submenu = app;
    // Editing in the library window's fields, and closing it.
    NSMenuItem* editItem = [main addItemWithTitle:@"編集" action:nil keyEquivalent:@""];
    NSMenu* edit = [[NSMenu alloc] initWithTitle:@"編集"];
    [edit addItemWithTitle:@"取り消す" action:@selector(undo:) keyEquivalent:@"z"];
    [edit addItem:NSMenuItem.separatorItem];
    [edit addItemWithTitle:@"カット" action:@selector(cut:) keyEquivalent:@"x"];
    [edit addItemWithTitle:@"コピー" action:@selector(copy:) keyEquivalent:@"c"];
    [edit addItemWithTitle:@"ペースト" action:@selector(paste:) keyEquivalent:@"v"];
    [edit addItemWithTitle:@"すべてを選択" action:@selector(selectAll:) keyEquivalent:@"a"];
    [edit addItem:NSMenuItem.separatorItem];
    [edit addItemWithTitle:@"ウインドウを閉じる" action:@selector(performClose:) keyEquivalent:@"w"];
    editItem.submenu = edit;
    NSMenuItem* controlItem = [main addItemWithTitle:@"操作" action:nil keyEquivalent:@""];
    NSMenu* control = [[NSMenu alloc] initWithTitle:@"操作"];
    control.delegate = self;
    control.autoenablesItems = NO;
    controlItem.submenu = control;
    self.mainControlMenu = control;
    [self fill:control forStatusItem:NO]; // now, so its shortcuts work before it is first opened
    NSApp.mainMenu = main;
}

- (void)buildStatusItem {
    self.statusItem = [NSStatusBar.systemStatusBar statusItemWithLength:NSSquareStatusItemLength];
    NSImage* image = [NSImage imageWithSystemSymbolName:@"mountain.2" accessibilityDescription:@"Madoverse"];
    [image setTemplate:YES];
    self.statusItem.button.image = image;
    self.statusItem.button.toolTip = @"Madoverse";
    NSMenu* menu = [[NSMenu alloc] initWithTitle:@"Madoverse"];
    menu.delegate = self;
    menu.autoenablesItems = NO;
    self.statusItem.menu = menu;
}

- (void)menuNeedsUpdate:(NSMenu*)menu {
    if (menu == self.statusItem.menu) [self fill:menu forStatusItem:YES];
    else if (menu == self.mainControlMenu) [self fill:menu forStatusItem:NO];
}

- (NSMenuItem*)add:(NSMenu*)menu title:(NSString*)title action:(SEL)action key:(NSString*)key {
    NSMenuItem* item = [menu addItemWithTitle:title action:action keyEquivalent:key ?: @""];
    item.target = self;
    return item;
}

// One list for the menu bar item and the application's 操作 menu (with the shortcuts).
- (void)fill:(NSMenu*)menu forStatusItem:(BOOL)statusItem {
    [menu removeAllItems];
    NSDictionary* s = self.status;
    NSDictionary* scene = Dict(s[@"scene"]);
    if (statusItem) {
        NSMenuItem* head = [menu addItemWithTitle:s ? SceneTitle(scene) : @"起動中…" action:nil keyEquivalent:@""];
        head.enabled = NO;
        if (s) {
            NSMenuItem* depth = [menu addItemWithTitle:DepthText(scene) action:nil keyEquivalent:@""];
            depth.enabled = NO;
        }
        [menu addItem:NSMenuItem.separatorItem];
    }
    // The experience modes (SPEC 2.4, 14.1): the current one ticked, one that cannot be chosen greyed with
    // its reason. The Window decides and switches (POST /api/v1/experience); nothing is decided here.
    NSDictionary* experience = Dict(s[@"experience"]);
    NSMenuItem* modeItem = [menu addItemWithTitle:@"モード" action:nil keyEquivalent:@""];
    NSMenu* modes = [[NSMenu alloc] initWithTitle:@"モード"];
    modes.autoenablesItems = NO;
    for (id raw in Arr(experience[@"modes"])) {
        NSDictionary* m = Dict(raw);
        NSMenuItem* item = [self add:modes title:Str(m[@"title"]) action:@selector(chooseMode:) key:nil];
        item.representedObject = Str(m[@"id"]);
        item.state = Bool(m[@"current"]) ? NSControlStateValueOn : NSControlStateValueOff;
        item.enabled = Bool(m[@"available"]) && !Bool(experience[@"switching"]);
        if (!Bool(m[@"available"]) && Str(m[@"reason"]).length) {
            item.toolTip = Str(m[@"reason"]);
            [modes addItemWithTitle:[@"　" stringByAppendingString:Str(m[@"reason"])] action:nil keyEquivalent:@""].enabled = NO;
        }
    }
    if (!Arr(experience[@"modes"]).count) [modes addItemWithTitle:@"（まだ読み込んでいません）" action:nil keyEquivalent:@""].enabled = NO;
    modeItem.submenu = modes;
    NSMenuItem* scenesItem = [menu addItemWithTitle:@"風景" action:nil keyEquivalent:@""];
    NSMenu* list = [[NSMenu alloc] initWithTitle:@"風景"];
    list.autoenablesItems = NO;
    for (NSDictionary* sc in self.scenes) {
        NSMenuItem* item = [self add:list title:SceneTitle(sc) action:@selector(activateScene:) key:nil];
        item.representedObject = sc;
        item.state = Bool(sc[@"active"]) ? NSControlStateValueOn : NSControlStateValueOff;
        item.enabled = Str(sc[@"problem"]).length == 0;
    }
    if (!self.scenes.count) [list addItemWithTitle:@"（まだ読み込んでいません）" action:nil keyEquivalent:@""].enabled = NO;
    scenesItem.submenu = list;
    [self add:menu title:@"前の風景（P、←）" action:@selector(previousScene:) key:nil];
    [self add:menu title:@"次の風景（N、→）" action:@selector(nextScene:) key:nil];
    [menu addItem:NSMenuItem.separatorItem];
    [self add:menu title:self.display.isVisible ? @"窓を隠す" : @"窓を表示" action:@selector(toggleDisplay:) key:@"o"];
    [self add:menu title:@"操作帯を表示（Tab）" action:@selector(showStripFromMenu:) key:nil].enabled = self.display.isVisible;
    [menu addItem:NSMenuItem.separatorItem];
    NSDictionary* tracking = Dict(s[@"tracking"]);
    NSMenuItem* track = [self add:menu title:@"視点の追跡" action:@selector(toggleTracking:) key:@"t"];
    track.state = Bool(tracking[@"enabled"]) ? NSControlStateValueOn : NSControlStateValueOff;
    track.enabled = s != nil;
    [self add:menu title:@"顔合わせをやり直す（R）" action:@selector(restartAlignment:) key:@"r"].enabled = Bool(Dict(s[@"alignment"])[@"enabled"]);
    NSDictionary* playback = Dict(s[@"playback"]);
    [self add:menu title:Bool(playback[@"playing"]) ? @"一時停止" : @"再生" action:@selector(togglePlay:) key:nil].enabled = playback != nil;
    NSDictionary* audio = Dict(playback[@"audio"]);
    NSMenuItem* volumeItem = [menu addItemWithTitle:@"音量" action:nil keyEquivalent:@""];
    NSMenu* volumes = [[NSMenu alloc] initWithTitle:@"音量"];
    volumes.autoenablesItems = NO;
    NSMenuItem* mute = [self add:volumes title:@"消音" action:@selector(toggleMute:) key:nil];
    mute.state = Bool(audio[@"muted"]) ? NSControlStateValueOn : NSControlStateValueOff;
    [volumes addItem:NSMenuItem.separatorItem];
    const double now = Num(audio[@"volume_db"], 0);
    for (NSNumber* db in @[ @0, @-6, @-12, @-20, @-30, @-40 ]) {
        NSMenuItem* item = [self add:volumes title:[NSString stringWithFormat:@"%@ dB", db] action:@selector(setVolumeItem:) key:nil];
        item.representedObject = db;
        item.state = std::abs(now - db.doubleValue) < 0.5 ? NSControlStateValueOn : NSControlStateValueOff;
    }
    volumeItem.submenu = volumes;
    volumeItem.enabled = audio != nil;
    [menu addItem:NSMenuItem.separatorItem];
    [self add:menu title:@"ライブラリと取込…" action:@selector(openLibrary:) key:@"l"];
    if (statusItem) {
        [self add:menu title:@"設定・診断（ブラウザ）…" action:@selector(openControlPage:) key:nil];
        [menu addItem:NSMenuItem.separatorItem];
        NSMenuItem* studio = [menu addItemWithTitle:Bool(Dict(s[@"studio"])[@"available"]) ? @"Studio：動作中" : @"Studio：停止中（取込は使えません）"
                                             action:nil
                                      keyEquivalent:@""];
        studio.enabled = NO;
        [self add:menu title:@"Madoverse を終了" action:@selector(quit:) key:nil];
    }
}

#pragma mark actions (all through the API)

- (void)post:(NSString*)path body:(id)body {
    __weak MVAppUI* weakSelf = self;
    [self.api post:path
              body:body
              done:^(NSInteger status, id json, NSData* data) {
                  (void)data;
                  if (status >= 300 || status == 0) NSLog(@"Madoverse: %@: %@", path, Failure(status, json));
                  [weakSelf refreshStatus];
              }];
}
- (void)chooseMode:(NSMenuItem*)item {
    [self post:@"/api/v1/experience" body:@{@"mode" : Str(item.representedObject)}];
}
- (void)activateScene:(NSMenuItem*)item {
    NSDictionary* scene = Dict(item.representedObject);
    if (!scene) return;
    NSMutableDictionary* body = [@{@"pack_id" : Str(scene[@"pack_id"])} mutableCopy];
    if (!Bool(scene[@"builtin"])) body[@"version"] = @(Num(scene[@"version"], 1));
    [self post:@"/api/v1/scenes/activate" body:body];
}
- (void)previousScene:(id)sender {
    (void)sender;
    self.lastActivity = NSDate.timeIntervalSinceReferenceDate;
    [self post:@"/api/v1/scenes/step" body:@{@"step" : @-1}];
}
- (void)nextScene:(id)sender {
    (void)sender;
    self.lastActivity = NSDate.timeIntervalSinceReferenceDate;
    [self post:@"/api/v1/scenes/step" body:@{@"step" : @1}];
}
- (void)togglePlay:(id)sender {
    (void)sender;
    const BOOL playing = Bool(Dict(self.status[@"playback"])[@"playing"]);
    [self post:playing ? @"/api/v1/playback?action=pause" : @"/api/v1/playback?action=play" body:@{}];
}
- (void)toggleMute:(id)sender {
    (void)sender;
    const BOOL muted = Bool(Dict(Dict(self.status[@"playback"])[@"audio"])[@"muted"]);
    [self post:muted ? @"/api/v1/playback?mute=0" : @"/api/v1/playback?mute=1" body:@{}];
}
// The strip's slider is 0-100 (app_strip.hpp); the API takes dB.
- (void)volumeChanged:(NSSlider*)slider {
    self.lastActivity = NSDate.timeIntervalSinceReferenceDate;
    self.volumeValue.stringValue = [NSString stringWithFormat:@"%ld", lround(slider.doubleValue)];
    [self post:[NSString stringWithFormat:@"/api/v1/playback?volume_db=%.1f", madoverse::volumeDbForPercent(slider.doubleValue)] body:@{}];
}
- (void)setVolumeItem:(NSMenuItem*)item {
    [self post:[NSString stringWithFormat:@"/api/v1/playback?volume_db=%@&mute=0", item.representedObject] body:@{}];
}
- (void)toggleTracking:(id)sender {
    (void)sender;
    self.lastActivity = NSDate.timeIntervalSinceReferenceDate;
    [self post:@"/api/v1/tracking" body:@{@"enabled" : @(!Bool(Dict(self.status[@"tracking"])[@"enabled"]))}];
}
- (void)restartAlignment:(id)sender {
    (void)sender;
    if (!self.display.isVisible) [self toggleDisplay:nil];
    [self post:@"/api/v1/alignment" body:@{@"action" : @"restart"}];
}
- (void)showStripFromMenu:(id)sender {
    (void)sender;
    [self showStrip];
}
- (void)openLibrary:(id)sender {
    (void)sender;
    [self showLibrary:0];
}
// Settings and diagnostics stay on the control page (SPEC 14.1): the browser, with the display out of the way.
- (void)openControlPage:(id)sender {
    (void)sender;
    if (!self.api.ready) return;
    if (self.display.isVisible) [self toggleDisplay:nil];
    [NSWorkspace.sharedWorkspace openURL:[NSURL URLWithString:[NSString stringWithFormat:@"http://127.0.0.1:%d/control", self.api.port]]];
}
- (void)quit:(id)sender {
    (void)sender;
    madoverse::requestWindowStop();
}

- (void)toggleDisplay:(id)sender {
    (void)sender;
    if (!self.display) return;
    if (self.display.isVisible) {
        [self hideStrip];
        [self.display orderOut:nil];
        [self setCursorVisible:YES];
    } else {
        [self.display makeKeyAndOrderFront:nil];
        [NSApp activateIgnoringOtherApps:YES];
        if (!self.library.window.isVisible && !self.stripShown) [self setCursorVisible:NO];
    }
    [self updateCornerVisibility];
}

- (void)showLibrary:(NSInteger)tab {
    if (!self.library) {
        self.library = [[MVLibraryController alloc] initWithApi:self.api];
        __weak MVAppUI* weakSelf = self;
        self.library.onClose = ^{
            [weakSelf libraryClosed];
        };
    }
    // The display steps down from over everything while the library is open: the library window,
    // the Finder (to drag files from) and dialogs can come in front of it, and the menu bar shows.
    [self hideStrip];
    [self setLevel:NSNormalWindowLevel];
    [self setCursorVisible:YES];
    [self.library showTab:tab];
}
- (void)libraryClosed {
    [self setLevel:self.displayLevel];
    if (self.display.isVisible) {
        [self.display makeKeyAndOrderFront:nil];
        if (!self.stripShown) [self setCursorVisible:NO];
    }
}
- (void)setLevel:(NSWindowLevel)level {
    self.display.level = level;
    for (NSWindow* panel in @[ self.strip, self.topLeft, self.topRight, self.bottomLeft, self.bottomRight ]) panel.level = level;
}

@end
