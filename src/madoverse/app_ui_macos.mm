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
#import "madoverse/app_ui_shared_macos.h"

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
void OnAction(NSControl* control, void (^block)(void)) {
    MVBlockTarget* target = [[MVBlockTarget alloc] init];
    target.block = block;
    objc_setAssociatedObject(control, &kBlockTargetKey, target, OBJC_ASSOCIATION_RETAIN_NONATOMIC);
    control.target = target;
    control.action = @selector(fire:);
}

#pragma mark - small helpers

NSTextField* Label(NSString* text, CGFloat size, BOOL bold) {
    NSTextField* l = [NSTextField labelWithString:text ?: @""];
    l.font = theme::body(size, bold ? 700 : 400);
    l.lineBreakMode = NSLineBreakByTruncatingTail;
    return l;
}
NSTextField* Wrapping(NSString* text, CGFloat width) {
    NSTextField* l = [NSTextField wrappingLabelWithString:text ?: @""];
    l.preferredMaxLayoutWidth = width;
    l.selectable = NO;
    return l;
}
NSImage* Symbol(NSString* name, CGFloat points) {
    NSImage* image = [NSImage imageWithSystemSymbolName:name accessibilityDescription:nil];
    return [image imageWithSymbolConfiguration:[NSImageSymbolConfiguration configurationWithPointSize:points weight:NSFontWeightSemibold]];
}

NSDictionary<NSString*, NSString*>* StateLabels(void) {
    return @{@"queued" : @"待機中", @"running" : @"処理中", @"suspended" : @"再開待ち", @"needs_decision" : @"確認が必要",
             @"preview_ready" : @"プレビュー確認待ち", @"installed" : @"登録済み", @"failed" : @"失敗", @"cancelled" : @"取消",
             @"discarded" : @"破棄", @"rejected" : @"取り込めません", @"expired" : @"期限切れ"};
}
NSDictionary<NSString*, NSString*>* StageLabels(void) {
    return @{@"I1" : @"調査", @"I2" : @"区間選択", @"I3" : @"正規化", @"I4" : @"画角と向き", @"I5" : @"奥行き化・補完", @"I7" : @"検査・プレビュー"};
}
NSDictionary<NSString*, NSString*>* ItemLabels(void) {
    return @{@"sky" : @"空・雲", @"sea" : @"海", @"lake" : @"湖・水面", @"river" : @"川", @"waterfall" : @"滝", @"trees" : @"木",
             @"plants" : @"草・植物・花", @"fire" : @"火", @"town" : @"町・通り", @"mountain" : @"山", @"beach" : @"砂浜",
             @"movers" : @"人・動物・車", @"birds" : @"鳥", @"mist" : @"かすみ"};
}
NSDictionary<NSString*, NSString*>* EffectLabels(void) {
    return @{@"clouds" : @"雲の流れ", @"shade" : @"雲の影", @"sea" : @"波", @"lake" : @"さざ波", @"river" : @"流れ", @"waterfall" : @"滝の流れ",
             @"trees" : @"木の揺れ", @"plants" : @"草花の揺れ", @"birds" : @"鳥", @"daylight" : @"光の変化", @"haze" : @"かすみ",
             @"sea_bed" : @"波の音", @"lake_bed" : @"水音", @"river_bed" : @"せせらぎ", @"waterfall_bed" : @"滝の音", @"leaves_bed" : @"葉ずれ",
             @"town_bed" : @"町のざわめき", @"fire_bed" : @"焚き火", @"wind_bed" : @"風", @"waves" : @"打ち寄せる波", @"bird_calls" : @"鳥の声",
             @"bell" : @"鐘"};
}
NSDictionary<NSString*, NSString*>* FieldLabels(void) {
    return @{@"loop_length_s" : @"ループの長さ（秒）", @"segment_start_s" : @"開始位置（秒）", @"front_azimuth_deg" : @"正面の方位（度、右が+）",
             @"projection" : @"写真の種類", @"hfov_deg" : @"水平画角（度）", @"vfov_deg" : @"垂直画角（度）", @"save_as" : @"残し方"};
}
NSDictionary<NSString*, NSString*>* ChoiceLabels(void) {
    return @{@"perspective" : @"普通の写真", @"cylindrical" : @"円筒パノラマ", @"equirectangular" : @"360度パノラマ",
             @"d0" : @"平面の動画として残す（奥行きなし）", @"d2" : @"奥行き付き（開始位置を選び直す）"};
}
NSDictionary<NSString*, NSString*>* EyeStates(void) {
    return @{@"tracking" : @"追跡中", @"holding" : @"直前の視点を保持", @"outside_eyebox" : @"観察範囲の外", @"unacquired" : @"顔を探しています",
             @"waiting" : @"追跡を待っています", @"recovering" : @"復帰中"};
}

NSString* SceneKey(NSDictionary* scene) {
    return [NSString stringWithFormat:@"%@@%@", Str(scene[@"pack_id"]), Str(scene[@"version"])];
}
NSString* SceneTitle(NSDictionary* scene) {
    NSString* t = Str(scene[@"title"]);
    return t.length ? t : Str(scene[@"pack_id"]);
}
NSString* DepthText(NSDictionary* scene) {
    if (Bool(scene[@"builtin"]) || [Str(scene[@"pack_id"]) isEqualToString:@"foundation_lab"]) return @"基準シーン";
    NSString* level = Str(scene[@"depth_level"]);
    if (Bool(scene[@"depth_window"])) return [NSString stringWithFormat:@"奥行きあり %@", level];
    if ([level isEqualToString:@"D0"]) return @"平面動画（奥行きなし）";
    if ([level isEqualToString:@"D1"]) return @"全方位（並進の奥行きなし）";
    return level.length ? level : @"基準シーン";
}
// An element of a photo with what it moves and sounds (SPEC 5.9's confirmation list).
NSString* ItemText(NSDictionary* item) {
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

NSString* Failure(NSInteger status, id json) {
    NSString* e = Str(Dict(json)[@"error"]);
    if (status == 0) return @"窓（Window）が応答しません";
    if (status == 503) return @"Studioが起動していません";
    return e.length ? e : [NSString stringWithFormat:@"%ld", (long)status];
}

#pragma mark - views

@implementation MVFlippedView
- (BOOL)isFlipped {
    return YES;
}
@end

// A vertical stack in a scroll view that grows downwards.
NSScrollView* ScrollingStack(NSStackView* __strong* out) {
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
void ClearStack(NSStackView* stack) {
    for (NSView* v in [stack.arrangedSubviews copy]) {
        [stack removeArrangedSubview:v];
        [v removeFromSuperview];
    }
}
// A row; given more width than it needs, its least hugging view takes the rest (a label before a
// switch, a spacer before a button).
NSStackView* Row(NSArray<NSView*>* views) {
    NSStackView* row = [NSStackView stackViewWithViews:views];
    row.orientation = NSUserInterfaceLayoutOrientationHorizontal;
    row.distribution = NSStackViewDistributionFill;
    row.spacing = 8;
    return row;
}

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
- (void)setRim:(NSColor*)rim {
    _rim = rim;
    [self paint];
}
- (void)paint {
    NSColor* c = _inside ? (self.hoverFill ?: self.fill) : self.fill;
    self.layer.backgroundColor = (c ?: NSColor.clearColor).CGColor;
    self.layer.borderColor = self.rim.CGColor;
    self.layer.borderWidth = self.rim ? 1 : 0;
}
@end

// The strip's symbols, made once each (the strip is refreshed at 10 Hz while it shows).
NSImage* Glyph(NSString* name, CGFloat points) {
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
void Relabel(NSControl* control, NSString* label) {
    control.toolTip = label;
    control.accessibilityLabel = label;
}
MVRoundButton* RoundButton(NSString* symbol, CGFloat points, NSString* label, id target, SEL action) {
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
NSTextField* ThemeLabel(NSFont* font, NSColor* colour) {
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
id LayerImage(NSImage* image) {
    return image ? [image layerContentsForContentsScale:[image recommendedLayerContentsScale:2]] : nil;
}

// The mean luma of a picture, drawn small (the shown scene's thumbnail: light or dark labels).
double MeanLuma(NSImage* image) {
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
- (instancetype)initWithSize:(CGFloat)size tracking:(CGFloat)trackingEm;
- (void)setAberration:(double)points;
@end
@implementation MVLogoView {
    CATextLayer* _blue;
    CATextLayer* _red;
    CATextLayer* _ink;
    NSSize _size;
    CGFloat _points, _tracking;
}
- (instancetype)initWithFrame:(NSRect)frame {
    return [self initWithSize:theme::kLogoSize tracking:theme::kLogoTrackingEm];
}
- (instancetype)initWithSize:(CGFloat)size tracking:(CGFloat)trackingEm {
    if ((self = [super initWithFrame:NSZeroRect])) {
        _points = size;
        _tracking = trackingEm;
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
                                           attributes:@{NSFontAttributeName : theme::display(_points),
                                                        NSKernAttributeName : @(_tracking * _points),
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

@implementation MVSwitch
- (NSSize)intrinsicContentSize {
    return NSMakeSize(theme::kSwitchWidth, theme::kSwitchHeight);
}
- (BOOL)acceptsFirstMouse:(NSEvent*)event {
    (void)event;
    return YES;
}
- (void)setOn:(BOOL)on {
    if (on == _on) return;
    _on = on;
    [self setNeedsDisplay:YES];
}
- (void)setEnabled:(BOOL)enabled {
    [super setEnabled:enabled];
    [self setNeedsDisplay:YES];
}
- (void)drawRect:(NSRect)rect {
    (void)rect;
    const NSRect track = NSMakeRect(0, std::round((NSHeight(self.bounds) - theme::kSwitchHeight) / 2), theme::kSwitchWidth, theme::kSwitchHeight);
    const CGFloat alpha = self.enabled ? 1 : 0.4;
    [[(self.on ? theme::accent() : theme::switchOff()) colorWithAlphaComponent:alpha] setFill];
    [[NSBezierPath bezierPathWithRoundedRect:track xRadius:theme::kSwitchHeight / 2 yRadius:theme::kSwitchHeight / 2] fill];
    const CGFloat inset = (theme::kSwitchHeight - theme::kSwitchKnob) / 2;
    const NSRect knob = NSMakeRect(self.on ? NSMaxX(track) - inset - theme::kSwitchKnob : NSMinX(track) + inset, NSMinY(track) + inset, theme::kSwitchKnob,
                                   theme::kSwitchKnob);
    [[NSColor colorWithWhite:1 alpha:alpha] setFill];
    [[NSBezierPath bezierPathWithOvalInRect:knob] fill];
}
- (void)toggle {
    if (!self.enabled) return;
    self.on = !self.on;
    [self sendAction:self.action to:self.target];
}
- (void)mouseDown:(NSEvent*)event {
    (void)event;
    [self toggle];
}
- (NSString*)accessibilityRole {
    return NSAccessibilityCheckBoxRole;
}
- (id)accessibilityValue {
    return @(self.on);
}
- (BOOL)accessibilityPerformPress {
    [self toggle];
    return YES;
}
- (BOOL)isAccessibilityElement {
    return YES;
}
@end

MVSwitch* Switch(BOOL on, NSString* label, void (^changed)(BOOL)) {
    MVSwitch* s = [[MVSwitch alloc] initWithFrame:NSMakeRect(0, 0, theme::kSwitchWidth, theme::kSwitchHeight)];
    s.on = on;
    s.accessibilityLabel = label;
    __weak MVSwitch* weak = s;
    OnAction(s, ^{
        if (changed) changed(weak.on);
    });
    return s;
}

// A row of the menu bar item's menu drawn by us (ui-design-brief.md 4.2): it highlights with the
// menu's own tracking and, clicked, closes the menu and acts.
@interface MVMenuRow : NSView
@property(nonatomic, copy) void (^action)(void);
@property(nonatomic) BOOL current; // the shown scene: a faint ground
@end
@implementation MVMenuRow
- (void)drawRect:(NSRect)rect {
    (void)rect;
    const BOOL lit = self.action && self.enclosingMenuItem.isHighlighted;
    if (!lit && !self.current) return;
    [theme::hover() setFill];
    [[NSBezierPath bezierPathWithRoundedRect:NSInsetRect(self.bounds, theme::kMenuInset, 0) xRadius:theme::kMenuRowRadius
                                     yRadius:theme::kMenuRowRadius] fill];
}
- (void)mouseUp:(NSEvent*)event {
    (void)event;
    if (!self.action) return;
    [self.enclosingMenuItem.menu cancelTracking];
    void (^action)(void) = self.action;
    dispatch_async(dispatch_get_main_queue(), action); // after the menu has gone
}
@end

static NSMenuItem* ViewItem(NSView* view) {
    NSMenuItem* item = [[NSMenuItem alloc] initWithTitle:@"" action:nil keyEquivalent:@""];
    view.frame = NSMakeRect(0, 0, theme::kMenuWidth, NSHeight(view.frame));
    item.view = view;
    return item;
}
// Pins a view inside a menu row at the row's padding, vertically centred.
static void Fill(NSView* row, NSView* content) {
    content.translatesAutoresizingMaskIntoConstraints = NO;
    [row addSubview:content];
    [NSLayoutConstraint activateConstraints:@[
        [content.leadingAnchor constraintEqualToAnchor:row.leadingAnchor constant:theme::kMenuInset + theme::kMenuPadding],
        [content.trailingAnchor constraintEqualToAnchor:row.trailingAnchor constant:-(theme::kMenuInset + theme::kMenuPadding)],
        [content.centerYAnchor constraintEqualToAnchor:row.centerYAnchor],
    ]];
}

// The picture of a scene, or a stand-in in the accent (the design's flat landscape) without one.
NSImage* SceneImage(NSImage* thumbnail, NSSize size, CGFloat radius) {
    return [NSImage imageWithSize:size
                          flipped:NO
                   drawingHandler:^BOOL(NSRect r) {
                       [[NSBezierPath bezierPathWithRoundedRect:r xRadius:radius yRadius:radius] addClip];
                       if (thumbnail) {
                           // Fill, keeping the aspect ratio.
                           const NSSize t = thumbnail.size;
                           const CGFloat k = std::max(r.size.width / std::max<CGFloat>(t.width, 1), r.size.height / std::max<CGFloat>(t.height, 1));
                           const NSSize d = NSMakeSize(t.width * k, t.height * k);
                           [thumbnail drawInRect:NSMakeRect(NSMidX(r) - d.width / 2, NSMidY(r) - d.height / 2, d.width, d.height)];
                           return YES;
                       }
                       [theme::paperBlue() setFill];
                       NSRectFill(r);
                       NSBezierPath* far = [NSBezierPath bezierPath];
                       [far moveToPoint:NSMakePoint(0, r.size.height * 0.3)];
                       [far lineToPoint:NSMakePoint(r.size.width * 0.5, r.size.height * 0.72)];
                       [far lineToPoint:NSMakePoint(r.size.width, r.size.height * 0.34)];
                       [far lineToPoint:NSMakePoint(r.size.width, 0)];
                       [far lineToPoint:NSMakePoint(0, 0)];
                       [theme::accentLight() setFill];
                       [far fill];
                       [theme::accentDeep() setFill];
                       NSRectFill(NSMakeRect(0, 0, r.size.width, r.size.height * 0.14));
                       return YES;
                   }];
}

// The menu bar's mark (Menu.dc.html): a ring with a dot, a template image.
static NSImage* StatusMark(void) {
    NSImage* image = [NSImage imageWithSize:NSMakeSize(18, 18)
                                    flipped:YES
                             drawingHandler:^BOOL(NSRect r) {
                                 (void)r;
                                 const CGFloat k = 18.0 / 24; // the design's 24-unit box
                                 NSBezierPath* ring = [NSBezierPath bezierPathWithOvalInRect:NSMakeRect((12 - 8.5) * k, (12 - 8.5) * k, 17 * k, 17 * k)];
                                 ring.lineWidth = 1.8 * k;
                                 [NSColor.blackColor set];
                                 [ring stroke];
                                 [[NSBezierPath bezierPathWithOvalInRect:NSMakeRect((14 - 3) * k, (10 - 3) * k, 6 * k, 6 * k)] fill];
                                 return YES;
                             }];
    [image setTemplate:YES]; // `template` is a C++ keyword
    image.accessibilityDescription = @"Madoverse";
    return image;
}


// A full-screen panel over the display that takes the keyboard (the mode screen, Home): borderless
// panels cannot become the key window unless they say so.
@interface MVKeyPanel : MVOverlayPanel
@end
@implementation MVKeyPanel
- (BOOL)canBecomeKeyWindow {
    return YES;
}
@end

// The root of such a panel: its keys go to a block (YES: taken).
@interface MVKeyView : MVFlippedView
@property(nonatomic, copy) BOOL (^onKey)(NSEvent*);
@end
@implementation MVKeyView
- (BOOL)acceptsFirstResponder {
    return YES;
}
- (void)keyDown:(NSEvent*)event {
    if (!(self.onKey && self.onKey(event))) [super keyDown:event];
}
@end

// One item of Home's menu (Home.dc.html): its number, label and line, its key; chosen or under the
// pointer, a faint ground and the words a little to the right.
@interface MVHomeRowView : NSView
@property(nonatomic, copy) void (^onPick)(void);
@property(nonatomic, copy) void (^onHover)(void);
@property(nonatomic) BOOL chosen;
@property(nonatomic, strong) NSTextField* number;
@property(nonatomic, strong) NSStackView* words;
@end
@implementation MVHomeRowView {
    NSTrackingArea* _area;
}
- (instancetype)initWithNumber:(NSString*)number label:(NSString*)label line:(NSString*)line key:(NSString*)key {
    if ((self = [super initWithFrame:NSZeroRect])) {
        self.wantsLayer = YES;
        self.layer.cornerRadius = theme::kRadiusCard;
        _number = ThemeLabel(theme::mono(theme::kLabelSize), theme::textMuted());
        _number.stringValue = number;
        [_number.widthAnchor constraintEqualToConstant:20].active = YES;
        NSTextField* title = ThemeLabel(theme::body(theme::kModeRowTitleSize, 700), theme::ink());
        title.stringValue = label;
        NSTextField* sub = ThemeLabel(theme::body(theme::kEyebrowSize), theme::textMuted());
        sub.stringValue = line;
        _words = [NSStackView stackViewWithViews:@[ title, sub ]];
        _words.orientation = NSUserInterfaceLayoutOrientationVertical;
        _words.alignment = NSLayoutAttributeLeading;
        _words.spacing = 2;
        _words.wantsLayer = YES;
        [_words setContentHuggingPriority:NSLayoutPriorityDefaultLow forOrientation:NSLayoutConstraintOrientationHorizontal];
        NSTextField* k = ThemeLabel(theme::mono(theme::kLabelSize), theme::textMuted());
        k.stringValue = key;
        k.alignment = NSTextAlignmentCenter;
        k.wantsLayer = YES;
        k.layer.borderColor = theme::rgb(0x141414, 0.16).CGColor;
        k.layer.borderWidth = 1;
        k.layer.cornerRadius = 6;
        [k.widthAnchor constraintGreaterThanOrEqualToConstant:24].active = YES;
        [k.heightAnchor constraintEqualToConstant:20].active = YES;
        NSStackView* line = Row(@[ _number, _words, k ]);
        line.spacing = 16;
        line.translatesAutoresizingMaskIntoConstraints = NO;
        [self addSubview:line];
        [NSLayoutConstraint activateConstraints:@[
            [line.leadingAnchor constraintEqualToAnchor:self.leadingAnchor constant:16], [line.trailingAnchor constraintEqualToAnchor:self.trailingAnchor constant:-16],
            [line.centerYAnchor constraintEqualToAnchor:self.centerYAnchor], [self.heightAnchor constraintEqualToConstant:theme::kHomeRowHeight]
        ]];
    }
    return self;
}
- (void)setChosen:(BOOL)chosen {
    _chosen = chosen;
    self.layer.backgroundColor = (chosen ? theme::hover() : NSColor.clearColor).CGColor;
    self.number.textColor = chosen ? theme::accent() : theme::textMuted();
    const BOOL move = chosen && !NSWorkspace.sharedWorkspace.accessibilityDisplayShouldReduceMotion;
    [NSAnimationContext
        runAnimationGroup:^(NSAnimationContext* context) {
            context.duration = theme::kHoverS;
            context.allowsImplicitAnimation = YES;
            self.words.layer.transform = CATransform3DMakeTranslation(move ? theme::kHoverLift : 0, 0, 0);
        }
        completionHandler:nil];
}
- (void)updateTrackingAreas {
    [super updateTrackingAreas];
    if (_area) [self removeTrackingArea:_area];
    _area = [[NSTrackingArea alloc] initWithRect:NSZeroRect
                                         options:NSTrackingMouseEnteredAndExited | NSTrackingActiveAlways | NSTrackingInVisibleRect
                                           owner:self
                                        userInfo:nil];
    [self addTrackingArea:_area];
}
- (void)mouseEntered:(NSEvent*)event {
    (void)event;
    if (self.onHover) self.onHover();
}
- (void)mouseUp:(NSEvent*)event {
    (void)event;
    if (self.onPick) self.onPick();
}
@end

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
@property(nonatomic, strong) NSImage* sceneThumbnail; // also the menu bar item's head
@property(nonatomic) BOOL sceneDark;
@property(nonatomic, copy) NSString* motionText;
@property(nonatomic, copy) NSString* soundText;
// The alignment's words over the camera view (Align.dc.html).
@property(nonatomic, strong) MVOverlayPanel* alignPanel;
@property(nonatomic, strong) NSTextField* alignStep;
@property(nonatomic, strong) NSTextField* alignHeadline;
@property(nonatomic, strong) NSTextField* alignGuide;
@property(nonatomic, strong) NSLayoutConstraint* alignFill;
@property(nonatomic, strong) NSTextField* alignProgress;
@property(nonatomic, strong) NSTextField* alignFoot;
@property(nonatomic, strong) NSTimer* alignTimer;
@property(nonatomic) BOOL alignWasActive;
@property(nonatomic) NSTimeInterval alignDoneUntil;
// The short notice at the top centre.
@property(nonatomic, strong) MVOverlayPanel* noticePanel;
@property(nonatomic, strong) NSTextField* noticeLabel;
// Home and the start (S8, Home.dc.html): Home -> the modes -> 始める -> the alignment -> the window.
@property(nonatomic, strong) MVKeyPanel* homePanel;
@property(nonatomic, strong) MVKeyView* homeRoot;
@property(nonatomic, strong) MVLogoView* homeLogo;
@property(nonatomic, strong) NSTextField* homeTagline;
@property(nonatomic, strong) NSTextField* homeMado;
@property(nonatomic, strong) NSTextField* homeVersion;
@property(nonatomic, strong) NSTextField* homeEye;
@property(nonatomic, strong) NSTextField* homeSceneHead;
@property(nonatomic, strong) NSTextField* homeScene;
@property(nonatomic, strong) NSTextField* homeStates;
@property(nonatomic, strong) NSArray<MVHomeRowView*>* homeRows;
@property(nonatomic) NSInteger homeChosen;
@property(nonatomic) BOOL homeStarted;     // Home was shown at start (or deferred)
@property(nonatomic) BOOL homeAfterAlign;  // an alignment running at start: Home once it ends
@property(nonatomic) BOOL alignedThisRun;  // once aligned, a later 始める goes straight to the window
@property(nonatomic) BOOL windowAfterAlign;
// The logo's chromatic aberration, stepped while the strip shows.
@property(nonatomic, strong) NSTimer* aberrationTimer;
@property(nonatomic) unsigned aberrationSteps;
@property(nonatomic) double eyeSpeed; // m/s, from the status
@property(nonatomic) BOOL reduceMotion;
@property(nonatomic) BOOL statusInFlight;
@property(nonatomic) BOOL statusAgain;
@property(nonatomic, strong) MVLibraryController* library;
@property(nonatomic, copy) NSString* shownMode; // the experience mode the lists were last fetched for
@property(nonatomic, strong) NSNumber* displayChangesSeen; // the Window's display.changes last shown (nil: none yet)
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
    [self buildAlign];
    [self buildStrip]; // after the corners and the alignment: above them
    [self buildNotice];
    [self buildHome];  // Home over everything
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
            if ([show containsString:@"home"]) [self showHome];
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
                    @"corner-bottom-right" : self.bottomRight.contentView,
                    @"alignment" : self.alignPanel.contentView,
                    @"home" : self.homePanel.contentView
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
    // A surface's display gone or back, or new displays for a mode (Sidecar, AirPlay;
    // docs/madoverse/stereo-displays.md): the Window's last display event as a notice.
    NSDictionary* display = Dict(self.status[@"display"]);
    const NSInteger changes = NSInteger(Num(display[@"changes"], 0));
    if (self.displayChangesSeen && changes > self.displayChangesSeen.integerValue) {
        NSString* text = Str(Dict(Arr(display[@"events"]).lastObject)[@"text"]);
        if (text.length) [self notice:text];
    }
    if (display) self.displayChangesSeen = @(changes);
    double speed2 = 0;
    for (id c in Arr(Dict(self.status[@"eye"])[@"velocity_mps"])) speed2 += Num(c, 0) * Num(c, 0);
    self.eyeSpeed = std::sqrt(speed2);
    [self updateStrip];
    [self updateCorners];
    [self updateAlign];
    if (self.homePanel.shown) [self renderHome];
    // At start: Home (S8), once the Window answers; after an alignment that runs from the start.
    if (!self.homeStarted && self.display.isVisible && !NSProcessInfo.processInfo.environment[@"MADOVERSE_UI_SHOW"].length) {
        self.homeStarted = YES;
        if (Bool(Dict(self.status[@"alignment"])[@"active"])) self.homeAfterAlign = YES;
        else [self showHome];
    }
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
    if (self.stripShown || !self.display.isVisible || self.homePanel.shown) return;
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
        self.sceneThumbnail = nil;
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
    if (Bool(Dict(s[@"debug_view"])[@"available"])) [keys addObject:@"D 処理の様子"];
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
                     s.sceneThumbnail = [[NSImage alloc] initWithData:data];
                     s.sceneDark = madoverse::isDarkScene(MeanLuma(s.sceneThumbnail));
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

#pragma mark the alignment's words

// Over the Window's camera view (its circles, the eyes, mirrored, never saved): the headline, what to
// do, the hold as a bar, skip and again (POST /api/v1/alignment). The view itself stays the
// Window's drawing (moving or restyling it is a Window change: ui-design-brief.md 4.3b).
- (void)buildAlign {
    const CGFloat width = theme::kAlignWidth;
    self.alignStep = ThemeLabel(theme::mono(theme::kEyebrowSize), theme::textMuted());
    self.alignHeadline = [NSTextField wrappingLabelWithString:@""];
    self.alignHeadline.selectable = NO;
    self.alignGuide = Wrapping(@"", width);
    self.alignGuide.font = theme::body(theme::kAlignGuideSize);
    self.alignGuide.textColor = theme::textSecondary();
    NSView* track = [[NSView alloc] init];
    track.wantsLayer = YES;
    track.layer.backgroundColor = theme::rgb(0x141414, 0.1).CGColor;
    track.layer.cornerRadius = theme::kStepBarHeight / 2;
    NSView* fill = [[NSView alloc] init];
    fill.wantsLayer = YES;
    fill.layer.backgroundColor = theme::accent().CGColor;
    fill.layer.cornerRadius = theme::kStepBarHeight / 2;
    fill.translatesAutoresizingMaskIntoConstraints = NO;
    [track addSubview:fill];
    self.alignFill = [fill.widthAnchor constraintEqualToConstant:0];
    [NSLayoutConstraint activateConstraints:@[
        [track.widthAnchor constraintEqualToConstant:theme::kAlignBarWidth], [track.heightAnchor constraintEqualToConstant:theme::kStepBarHeight],
        [fill.leadingAnchor constraintEqualToAnchor:track.leadingAnchor], [fill.topAnchor constraintEqualToAnchor:track.topAnchor],
        [fill.bottomAnchor constraintEqualToAnchor:track.bottomAnchor], self.alignFill
    ]];
    NSTextField* rule = ThemeLabel(theme::mono(theme::kLabelSize), theme::textMuted());
    rule.stringValue = @"左右・上下 2 cm、距離 4 cm 以内";
    [rule setContentHuggingPriority:NSLayoutPriorityDefaultLow forOrientation:NSLayoutConstraintOrientationHorizontal];
    self.alignProgress = ThemeLabel(theme::mono(theme::kLabelSize), theme::textMuted());
    NSStackView* under = Row(@[ rule, self.alignProgress ]);
    [under.widthAnchor constraintEqualToConstant:theme::kAlignBarWidth].active = YES;
    NSStackView* bar = [NSStackView stackViewWithViews:@[ track, under ]];
    bar.orientation = NSUserInterfaceLayoutOrientationVertical;
    bar.alignment = NSLayoutAttributeLeading;
    bar.spacing = theme::kButtonGap;
    __weak MVAppUI* weakSelf = self;
    MVPillButton* skip = Pill(@"省略して始める · space", MVPillPrimary, ^{
        [weakSelf post:@"/api/v1/alignment" body:@{@"action" : @"skip"}];
    });
    MVPillButton* again = Pill(@"やり直す · R", MVPillOutline, ^{
        [weakSelf post:@"/api/v1/alignment" body:@{@"action" : @"restart"}];
    });
    NSStackView* buttons = Row(@[ skip, again ]);
    buttons.spacing = theme::kMenuGap;
    self.alignFoot = ThemeLabel(theme::mono(theme::kLabelSize), theme::textMuted());
    NSStackView* stack = [NSStackView stackViewWithViews:@[ self.alignStep, self.alignHeadline, self.alignGuide, bar, buttons, self.alignFoot ]];
    stack.orientation = NSUserInterfaceLayoutOrientationVertical;
    stack.alignment = NSLayoutAttributeLeading;
    stack.spacing = theme::kAlignGap;
    [stack.widthAnchor constraintEqualToConstant:width].active = YES;
    // A floating panel: the scene shows behind it (the design's paper ground is the scene here).
    NSView* card = [[NSView alloc] init];
    card.wantsLayer = YES;
    card.layer.backgroundColor = theme::panel().CGColor;
    card.layer.cornerRadius = theme::kRadiusPanelLarge;
    card.layer.borderColor = theme::hairline().CGColor;
    card.layer.borderWidth = 1;
    card.layer.shadowColor = theme::shadow().CGColor;
    card.layer.shadowOpacity = float(theme::kShadowOpacity);
    card.layer.shadowRadius = theme::kStripShadowRadius;
    card.layer.shadowOffset = CGSizeMake(0, -theme::kStripShadowY);
    stack.translatesAutoresizingMaskIntoConstraints = NO;
    [card addSubview:stack];
    const CGFloat p = theme::kAlignPadding;
    [NSLayoutConstraint activateConstraints:@[
        [stack.leadingAnchor constraintEqualToAnchor:card.leadingAnchor constant:p], [stack.trailingAnchor constraintEqualToAnchor:card.trailingAnchor constant:-p],
        [stack.topAnchor constraintEqualToAnchor:card.topAnchor constant:p], [stack.bottomAnchor constraintEqualToAnchor:card.bottomAnchor constant:-p],
    ]];
    NSView* content = [[NSView alloc] init];
    card.translatesAutoresizingMaskIntoConstraints = NO;
    [content addSubview:card];
    const CGFloat m = theme::kStripShadowMargin;
    [NSLayoutConstraint activateConstraints:@[
        [card.leadingAnchor constraintEqualToAnchor:content.leadingAnchor constant:m], [card.trailingAnchor constraintEqualToAnchor:content.trailingAnchor constant:-m],
        [card.topAnchor constraintEqualToAnchor:content.topAnchor constant:m], [card.bottomAnchor constraintEqualToAnchor:content.bottomAnchor constant:-m],
    ]];
    self.alignPanel = [self overlayWithContent:content];
}

- (void)updateAlign {
    NSDictionary* s = self.status;
    NSDictionary* a = Dict(s[@"alignment"]);
    const BOOL active = Bool(a[@"active"]);
    const NSTimeInterval now = NSDate.timeIntervalSinceReferenceDate;
    NSArray* off = Arr(a[@"offset_mm"]);
    auto at = [&](NSUInteger i) { return i < off.count ? Num(off[i], 0) : 0.0; };
    madoverse::AlignmentWords w = madoverse::alignmentWords(Bool(a[@"face"]), Bool(a[@"aligned"]), Num(a[@"progress"], 0), at(0), at(1), at(2));
    if (active) self.alignWasActive = YES;
    else if (self.alignWasActive) { // just ended (aligned or skipped): "You are in." for a moment
        self.alignWasActive = NO;
        self.alignDoneUntil = now + theme::kAlignDoneS;
        self.alignedThisRun = YES;
        if (self.homeAfterAlign) {
            self.homeAfterAlign = NO;
            [self showHome];
        } else if (self.windowAfterAlign) {
            self.windowAfterAlign = NO;
            [self showStrip];
        }
    }
    if (!active) w = madoverse::alignmentWords(true, true, 1, 0, 0, 0);
    const BOOL show = self.display.isVisible && (active || now < self.alignDoneUntil);
    // While it shows, the status is read often enough for the bar to move smoothly.
    if (show && !self.alignTimer) {
        self.alignTimer = [NSTimer timerWithTimeInterval:theme::kAlignPollS target:self selector:@selector(refreshStatus) userInfo:nil repeats:YES];
        [NSRunLoop.mainRunLoop addTimer:self.alignTimer forMode:NSRunLoopCommonModes];
    } else if (!show && self.alignTimer) {
        [self.alignTimer invalidate];
        self.alignTimer = nil;
    }
    self.alignStep.stringValue = NS(w.step);
    NSAttributedString* headline = theme::displayText(NS(w.headline), theme::kAlignHeadingSize, theme::ink(), theme::kAlignHeadingTrackingEm);
    if (![self.alignHeadline.attributedStringValue isEqualToAttributedString:headline]) self.alignHeadline.attributedStringValue = headline;
    self.alignGuide.stringValue = NS(w.guide);
    const double progress = w.done ? 1 : std::max(0.0, std::min(1.0, Num(a[@"progress"], 0)));
    self.alignFill.constant = std::round(theme::kAlignBarWidth * progress);
    self.alignProgress.stringValue = NS(w.progress);
    NSDictionary* vp = Dict(s[@"viewpoint"]);
    NSMutableArray* foot = [NSMutableArray array];
    if (Num(vp[@"eye_z_ref_m"], 0) > 0) [foot addObject:[NSString stringWithFormat:@"基準の眼 · %.0f cm", 100 * Num(vp[@"eye_z_ref_m"], 0)]];
    if ([Str(Dict(s[@"screen"])[@"tilt_source"]) isEqualToString:@"lid"] && [Str(Dict(s[@"screen"])[@"lid_sensor"]) isEqualToString:@"available"])
        [foot addObject:@"蓋の角度に合わせて描画中"];
    [foot addObject:@"カメラの映像は保存しません"];
    self.alignFoot.stringValue = [foot componentsJoinedByString:@" · "];
    self.alignPanel.ignoresMouseEvents = !show;
    [self.alignPanel show:show];
}

#pragma mark the notice

// A short notice at the top centre, gone after a moment.
- (void)buildNotice {
    self.noticeLabel = ThemeLabel(theme::body(theme::kMenuTextSize, 500), theme::ink());
    NSView* pill = [[NSView alloc] init];
    pill.wantsLayer = YES;
    pill.layer.backgroundColor = theme::panel().CGColor;
    pill.layer.cornerRadius = theme::kNoticeHeight / 2;
    pill.layer.borderColor = theme::hairline().CGColor;
    pill.layer.borderWidth = 1;
    self.noticeLabel.translatesAutoresizingMaskIntoConstraints = NO;
    [pill addSubview:self.noticeLabel];
    [NSLayoutConstraint activateConstraints:@[
        [self.noticeLabel.leadingAnchor constraintEqualToAnchor:pill.leadingAnchor constant:20],
        [self.noticeLabel.trailingAnchor constraintEqualToAnchor:pill.trailingAnchor constant:-20],
        [self.noticeLabel.centerYAnchor constraintEqualToAnchor:pill.centerYAnchor], [pill.heightAnchor constraintEqualToConstant:theme::kNoticeHeight]
    ]];
    self.noticePanel = [self cornerWithContent:pill];
}
- (void)notice:(NSString*)text {
    self.noticeLabel.stringValue = text ?: @"";
    [self layoutPanels];
    [self.noticePanel show:YES];
    NSString* shown = self.noticeLabel.stringValue;
    dispatch_after(dispatch_time(DISPATCH_TIME_NOW, int64_t(theme::kNoticeS * NSEC_PER_SEC)), dispatch_get_main_queue(), ^{
        if ([self.noticeLabel.stringValue isEqualToString:shown]) [self.noticePanel show:NO];
    });
}

#pragma mark Home and the start (S8)

// Home (Home.dc.html) over the real window: the scene behind it is the Window's own, drawn for the
// tracked eye (not aligned yet). The logo with its aberration, the line under it, the menu on the
// right, the eye at the top right, the scene and the Window's and the Studio's state at the bottom.
- (void)buildHome {
    MVKeyView* root = [[MVKeyView alloc] init];
    root.wantsLayer = YES;
    root.layer.backgroundColor = NSColor.clearColor.CGColor;
    // A whisper of a veil: it takes the pointer over the scene (a clear window lets it through), and
    // keeps the big word legible over a bright sky.
    CAGradientLayer* veil = [CAGradientLayer layer];
    veil.colors = @[ (id)theme::paperBlue().CGColor, (id)[theme::paperBlue() colorWithAlphaComponent:0.02].CGColor ];
    veil.startPoint = CGPointMake(0, 0.5);
    veil.endPoint = CGPointMake(0.7, 0.5);
    veil.opacity = theme::kHomeVeil;
    veil.frame = CGRectMake(0, 0, 4000, 4000);
    veil.actions = @{@"opacity" : NSNull.null};
    [root.layer addSublayer:veil];
    __weak MVAppUI* weakSelf = self;
    root.onKey = ^BOOL(NSEvent* e) {
        return [weakSelf homeKey:e];
    };
    self.homeRoot = root;
    self.homeLogo = [[MVLogoView alloc] initWithSize:theme::kHomeLogoSize tracking:theme::kHeadingTrackingEm];
    self.homeTagline = ThemeLabel(theme::body(18, 500), theme::ink());
    self.homeTagline.stringValue = @"頭を動かすと、窓の向こうが動く。";
    NSTextField* mado = ThemeLabel(theme::mono(theme::kLabelSize), theme::rgb(0x3E3E4A));
    mado.stringValue = @"/mado · universe/";
    self.homeMado = mado;
    NSStackView* tag = Row(@[ self.homeTagline, mado ]);
    tag.spacing = 18;
    tag.alignment = NSLayoutAttributeFirstBaseline;
    tag.edgeInsets = NSEdgeInsetsMake(0, 8, 0, 0);
    NSStackView* word = [NSStackView stackViewWithViews:@[ self.homeLogo, tag ]];
    word.orientation = NSUserInterfaceLayoutOrientationVertical;
    word.alignment = NSLayoutAttributeLeading;
    word.spacing = 22;
    self.homeVersion = ThemeLabel(theme::mono(theme::kLabelSize), theme::rgb(0x3E3E4A));
    self.homeEye = ThemeLabel(theme::mono(theme::kLabelSize), theme::rgb(0x3E3E4A));
    // The menu.
    NSStackView* menu = [NSStackView stackViewWithViews:@[]];
    menu.orientation = NSUserInterfaceLayoutOrientationVertical;
    menu.spacing = 0;
    menu.edgeInsets = NSEdgeInsetsMake(10, 10, 10, 10);
    menu.wantsLayer = YES;
    menu.layer.backgroundColor = theme::panel(0.9).CGColor;
    menu.layer.cornerRadius = theme::kRadiusPanel;
    menu.layer.borderColor = theme::softHairline().CGColor;
    menu.layer.borderWidth = 1;
    const struct {
        NSString *label, *line, *key;
    } items[] = {{@"窓をひらく", @"顔を合わせて、窓へ", @"↵"},
                 {@"顔合わせ", @"目の位置を合わせてから追跡", @"R"},
                 {@"ライブラリ", @"風景を選ぶ", @"L"},
                 {@"取り込む", @"写真・動画・パノラマ", @"I"},
                 {@"設定・診断", @"校正・カメラ・画面", @","}};
    NSMutableArray* rows = [NSMutableArray array];
    for (NSInteger i = 0; i < 5; ++i) {
        MVHomeRowView* row = [[MVHomeRowView alloc] initWithNumber:[NSString stringWithFormat:@"%02ld", (long)i + 1]
                                                             label:items[i].label
                                                              line:items[i].line
                                                               key:items[i].key];
        row.onPick = ^{
            [weakSelf homeItem:i];
        };
        row.onHover = ^{
            weakSelf.homeChosen = i;
            [weakSelf paintHomeRows];
        };
        [menu addArrangedSubview:row];
        [row.widthAnchor constraintEqualToConstant:theme::kHomeMenuWidth - 20].active = YES;
        [rows addObject:row];
    }
    self.homeRows = rows;
    // The foot.
    self.homeSceneHead = ThemeLabel(theme::mono(theme::kLabelSize), theme::sceneMuted(false));
    self.homeSceneHead.stringValue = @"いまの風景";
    self.homeScene = ThemeLabel(theme::body(theme::kLeadSize, 500), theme::ink());
    NSStackView* scene = [NSStackView stackViewWithViews:@[ self.homeSceneHead, self.homeScene ]];
    scene.orientation = NSUserInterfaceLayoutOrientationVertical;
    scene.alignment = NSLayoutAttributeLeading;
    scene.spacing = 6;
    self.homeStates = ThemeLabel(theme::mono(theme::kLabelSize), theme::sceneMuted(false));
    for (NSView* v in @[ word, self.homeVersion, self.homeEye, menu, scene, self.homeStates ]) {
        v.translatesAutoresizingMaskIntoConstraints = NO;
        [root addSubview:v];
    }
    const CGFloat side = theme::kModesSide;
    [NSLayoutConstraint activateConstraints:@[
        [self.homeVersion.leadingAnchor constraintEqualToAnchor:root.leadingAnchor constant:side],
        [self.homeVersion.topAnchor constraintEqualToAnchor:root.topAnchor constant:44],
        [self.homeEye.trailingAnchor constraintEqualToAnchor:root.trailingAnchor constant:-side], [self.homeEye.topAnchor constraintEqualToAnchor:root.topAnchor constant:44],
        [word.leadingAnchor constraintEqualToAnchor:root.leadingAnchor constant:side], [word.topAnchor constraintEqualToAnchor:root.topAnchor constant:104],
        [menu.trailingAnchor constraintEqualToAnchor:root.trailingAnchor constant:-side], [menu.topAnchor constraintEqualToAnchor:root.topAnchor constant:theme::kHomeMenuTop],
        [scene.leadingAnchor constraintEqualToAnchor:root.leadingAnchor constant:side], [scene.bottomAnchor constraintEqualToAnchor:root.bottomAnchor constant:-44],
        [self.homeStates.trailingAnchor constraintEqualToAnchor:root.trailingAnchor constant:-side],
        [self.homeStates.bottomAnchor constraintEqualToAnchor:scene.bottomAnchor],
    ]];
    self.homePanel = [[MVKeyPanel alloc] initWithContentRect:NSMakeRect(0, 0, 400, 300)
                                                   styleMask:NSWindowStyleMaskBorderless | NSWindowStyleMaskNonactivatingPanel
                                                     backing:NSBackingStoreBuffered
                                                       defer:NO];
    self.homePanel.opaque = NO;
    self.homePanel.backgroundColor = NSColor.clearColor;
    self.homePanel.hasShadow = NO;
    self.homePanel.alphaValue = 0;
    self.homePanel.ignoresMouseEvents = YES;
    self.homePanel.releasedWhenClosed = NO;
    self.homePanel.collectionBehavior = NSWindowCollectionBehaviorCanJoinAllSpaces | NSWindowCollectionBehaviorFullScreenAuxiliary;
    self.homePanel.appearance = [NSAppearance appearanceNamed:NSAppearanceNameAqua];
    self.homePanel.contentView = root;
    self.homePanel.level = self.display.level;
    [self.display addChildWindow:self.homePanel ordered:NSWindowAbove];
}

- (void)showHome {
    if (!self.homePanel) return;
    if (!self.display.isVisible) [self toggleDisplay:nil];
    [self hideStrip];
    [self.homePanel setFrame:self.display.frame display:NO];
    self.homeChosen = 0;
    [self paintHomeRows];
    [self renderHome];
    self.homePanel.ignoresMouseEvents = NO;
    [self.homePanel show:YES];
    [self.homePanel makeKeyAndOrderFront:nil];
    [self.homePanel makeFirstResponder:self.homeRoot];
    [self setCursorVisible:YES];
    [self startAberration]; // the big word's fringes, and the eye read often
}
- (void)hideHome {
    if (!self.homePanel.shown) return;
    self.homePanel.ignoresMouseEvents = YES;
    [self.homePanel show:NO];
    if (!self.stripShown) [self stopAberration];
    [self.display makeKeyAndOrderFront:nil];
    if (!self.library.window.isVisible && !self.stripShown) [self setCursorVisible:NO];
}
- (void)paintHomeRows {
    for (NSUInteger i = 0; i < self.homeRows.count; ++i) self.homeRows[i].chosen = NSInteger(i) == self.homeChosen;
}
- (void)renderHome {
    if (!self.homePanel) return;
    NSDictionary* s = self.status;
    const BOOL dark = self.sceneDark;
    self.homeLogo.dark = dark;
    self.homeTagline.textColor = theme::sceneInk(dark);
    NSArray* eye = Arr(Dict(s[@"eye"])[@"render_eye_world_m"]);
    const BOOL following = Bool(Dict(s[@"tracking"])[@"enabled"]) && [Str(Dict(s[@"eye"])[@"state"]) isEqualToString:@"tracking"];
    SetSceneText(self.homeEye,
                 eye.count == 3 ? [NSString stringWithFormat:@"%@ · eye x %+.0f mm · y %+.0f mm", following ? @"顔を追跡中" : @"基準の眼", 1000 * Num(eye[0], 0),
                                                           1000 * Num(eye[1], 0)]
                                : @"",
                 theme::sceneMuted(dark), dark);
    SetSceneText(self.homeVersion, [NSString stringWithFormat:@"v1 · phase %@", Str(s[@"phase"]).length ? Str(s[@"phase"]) : @"1"], theme::sceneMuted(dark), dark);
    SetSceneText(self.homeMado, @"/mado · universe/", theme::sceneMuted(dark), dark);
    NSDictionary* scene = Dict(s[@"scene"]);
    const madoverse::StripPosition pos = [self position];
    SetSceneText(self.homeSceneHead, @"いまの風景", theme::sceneMuted(dark), dark);
    self.homeScene.textColor = theme::sceneInk(dark);
    self.homeScene.stringValue = scene ? [NSString stringWithFormat:@"%@%@", pos.index ? [NSString stringWithFormat:@"#%02d ", pos.index] : @"", SceneTitle(scene)] : @"";
    const BOOL studio = Bool(Dict(s[@"studio"])[@"available"]);
    SetSceneText(self.homeStates, [NSString stringWithFormat:@"Window %@    Studio %@    esc 閉じる", s ? @"●" : @"○", studio ? @"●" : @"○"],
                 theme::sceneMuted(dark), dark);
}
- (BOOL)homeKey:(NSEvent*)e {
    const BOOL plain = !(e.modifierFlags & (NSEventModifierFlagCommand | NSEventModifierFlagControl | NSEventModifierFlagOption));
    switch (e.keyCode) {
    case 126:
        self.homeChosen = std::max<NSInteger>(0, self.homeChosen - 1);
        [self paintHomeRows];
        return YES;
    case 125:
        self.homeChosen = std::min<NSInteger>(4, self.homeChosen + 1);
        [self paintHomeRows];
        return YES;
    case 36:
    case 76:
        [self homeItem:self.homeChosen];
        return YES;
    case 53: // Esc: the window alone
        [self hideHome];
        return YES;
    }
    if (!plain) return NO;
    NSString* key = e.charactersIgnoringModifiers.lowercaseString;
    const NSInteger item = [key isEqualToString:@"r"] ? 1 : [key isEqualToString:@"l"] ? 2 : [key isEqualToString:@"i"] ? 3 : [key isEqualToString:@","] ? 4 : -1;
    if (item < 0) return NO;
    [self homeItem:item];
    return YES;
}
- (void)homeItem:(NSInteger)item {
    [self hideHome];
    switch (item) {
    case 0: // 窓をひらく: the alignment (once a run), then the window
        [self openWindow];
        break;
    case 1: // 顔合わせ: now, then the window
        [self alignThenWindow];
        break;
    case 2: [self showLibrary:0]; break;
    case 3: [self showLibrary:1]; break;
    case 4: [self openControlPage:nil]; break;
    }
}
- (void)showHomeFromMenu:(id)sender {
    (void)sender;
    [self showHome];
}

// 窓をひらく: the alignment when this run has not aligned yet (and the Window uses it: camera mode,
// runtime startup_alignment), else straight to the window. The mode screen comes before it again
// once it is made anew on M13's two modes (ui-design-brief.md 4.4, 4.5).
- (void)openWindow {
    NSDictionary* a = Dict(self.status[@"alignment"]);
    if (Bool(a[@"enabled"]) && [Str(self.status[@"mode"]) isEqualToString:@"camera"] && !self.alignedThisRun) [self alignThenWindow];
    else [self showStrip];
}
- (void)alignThenWindow {
    __weak MVAppUI* weakSelf = self;
    [self.api post:@"/api/v1/alignment"
              body:@{@"action" : @"restart"}
              done:^(NSInteger status, id json, NSData* data) {
                  (void)data;
                  MVAppUI* s = weakSelf;
                  if (status != 204) {
                      [s notice:status == 409 ? @"顔合わせはカメラで追跡している時だけです" : [@"顔合わせを始められませんでした：" stringByAppendingString:Failure(status, json)]];
                      [s showStrip];
                      return;
                  }
                  s.windowAfterAlign = YES;
                  [s refreshStatus];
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
    [self.homeLogo setAberration:0];
}
- (void)stepAberration {
    self.aberrationSteps += 1;
    const unsigned stepsPerPoll = unsigned(std::lround(theme::kEyePollS / theme::kAberrationStepS));
    if (self.aberrationSteps % stepsPerPoll == 0) [self refreshStatus]; // the eye's speed
    const BOOL tracking = Bool(Dict(self.status[@"tracking"])[@"enabled"]);
    const double random01 = double(arc4random_uniform(1u << 24)) / double(1u << 24);
    const double amount = _aberration->step(self.eyeSpeed, tracking, self.reduceMotion, random01);
    [self.logo setAberration:amount];
    if (self.homePanel.shown) {
        [self.homeLogo setAberration:amount * theme::kHomeAberrationScale];
        [self renderHome];
    }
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
    // The notice at the top centre.
    const NSSize no = Fit(self.noticePanel);
    Place(self.noticePanel, NSMakeRect(std::round(NSMidX(f) - no.width / 2 - r), NSMaxY(f) - theme::kCornerTop - no.height - r, no.width + 2 * r, no.height + 2 * r));
    if (self.homePanel && !NSEqualRects(self.homePanel.frame, f)) [self.homePanel setFrame:f display:NO];
    // The alignment's panel on the left, clear of the camera view at the bottom centre.
    const NSSize al = Fit(self.alignPanel);
    const CGFloat am = theme::kStripShadowMargin;
    Place(self.alignPanel, NSMakeRect(NSMinX(f) + NSWidth(f) * theme::kAlignLeft - am, NSMaxY(f) - NSHeight(f) * theme::kAlignTop - al.height - am,
                                      al.width + 2 * am, al.height + 2 * am));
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
    [self fillControlMenu:control]; // now, so its shortcuts work before it is first opened
    NSApp.mainMenu = main;
}

- (void)buildStatusItem {
    self.statusItem = [NSStatusBar.systemStatusBar statusItemWithLength:NSSquareStatusItemLength];
    self.statusItem.button.image = StatusMark();
    self.statusItem.button.toolTip = @"Madoverse";
    NSMenu* menu = [[NSMenu alloc] initWithTitle:@"Madoverse"];
    menu.delegate = self;
    menu.autoenablesItems = NO;
    self.statusItem.menu = menu;
}

- (void)menuNeedsUpdate:(NSMenu*)menu {
    if (menu == self.statusItem.menu) [self fillStatusMenu:menu];
    else if (menu == self.mainControlMenu) [self fillControlMenu:menu];
}

- (NSMenuItem*)add:(NSMenu*)menu title:(NSString*)title action:(SEL)action key:(NSString*)key {
    NSMenuItem* item = [menu addItemWithTitle:title action:action keyEquivalent:key ?: @""];
    item.target = self;
    return item;
}

// One scene of the menu bar item's list: its number, title and, for the shown one, a dot.
- (NSMenuItem*)sceneRow:(NSDictionary*)scene number:(NSString*)number current:(BOOL)current enabled:(BOOL)enabled {
    MVMenuRow* row = [[MVMenuRow alloc] initWithFrame:NSMakeRect(0, 0, theme::kMenuWidth, theme::kMenuRowHeight)];
    row.current = current;
    NSTextField* num = ThemeLabel(theme::mono(theme::kLabelSize), current ? theme::accent() : theme::textMuted());
    num.stringValue = number;
    [num.widthAnchor constraintEqualToConstant:theme::kMenuNumberWidth].active = YES;
    NSTextField* title = ThemeLabel(theme::body(theme::kMenuTextSize), enabled ? theme::ink() : theme::textMuted());
    title.stringValue = enabled ? SceneTitle(scene) : [SceneTitle(scene) stringByAppendingString:@"（読めません）"];
    [title setContentHuggingPriority:NSLayoutPriorityDefaultLow forOrientation:NSLayoutConstraintOrientationHorizontal];
    [title setContentCompressionResistancePriority:NSLayoutPriorityDefaultLow forOrientation:NSLayoutConstraintOrientationHorizontal];
    NSView* dot = [[NSView alloc] init];
    dot.wantsLayer = YES;
    dot.layer.cornerRadius = theme::kMenuDot / 2;
    dot.layer.backgroundColor = (current ? theme::accent() : NSColor.clearColor).CGColor;
    [dot.widthAnchor constraintEqualToConstant:theme::kMenuDot].active = YES;
    [dot.heightAnchor constraintEqualToConstant:theme::kMenuDot].active = YES;
    NSStackView* line = Row(@[ num, title, dot ]);
    line.spacing = theme::kMenuGap;
    Fill(row, line);
    if (enabled) {
        __weak MVAppUI* weakSelf = self;
        row.action = ^{
            [weakSelf activateSceneDict:scene];
        };
    }
    row.accessibilityLabel = SceneTitle(scene);
    return ViewItem(row);
}
// A row with a label on the left and a control on the right (tracking, volume).
- (NSMenuItem*)controlRow:(NSArray<NSView*>*)views {
    MVMenuRow* row = [[MVMenuRow alloc] initWithFrame:NSMakeRect(0, 0, theme::kMenuWidth, theme::kMenuControlHeight)];
    NSStackView* line = Row(views);
    line.spacing = theme::kMenuGap;
    Fill(row, line);
    return ViewItem(row);
}

// The menu bar item's menu (Menu.dc.html): the shown scene, the scenes numbered, tracking and
// volume, the windows, and last the Window's and the Studio's state with quit. Rebuilt each time
// it opens, from the status.
- (void)fillStatusMenu:(NSMenu*)menu {
    [menu removeAllItems];
    NSDictionary* s = self.status;
    NSDictionary* scene = Dict(s[@"scene"]);
    __weak MVAppUI* weakSelf = self;
    // The head: the shown scene's picture, its place and its title.
    {
        MVMenuRow* head = [[MVMenuRow alloc] initWithFrame:NSMakeRect(0, 0, theme::kMenuWidth, theme::kMenuHeadHeight)];
        NSImageView* thumb = [NSImageView imageViewWithImage:SceneImage(self.sceneThumbnail, theme::kMenuThumb, theme::kMenuThumbRadius)];
        [thumb.widthAnchor constraintEqualToConstant:theme::kMenuThumb.width].active = YES;
        [thumb.heightAnchor constraintEqualToConstant:theme::kMenuThumb.height].active = YES;
        NSString* counter = NS(madoverse::stripCounter([self position]));
        NSTextField* place = ThemeLabel(theme::mono(theme::kLabelSize), theme::textMuted());
        place.stringValue = !s ? @"起動中…" : counter.length ? [@"表示中 · " stringByAppendingString:counter] : @"表示中";
        NSTextField* title = ThemeLabel(theme::body(theme::kStripTitleSize, 500), theme::ink());
        title.stringValue = s ? SceneTitle(scene) : @"";
        [title setContentCompressionResistancePriority:NSLayoutPriorityDefaultLow forOrientation:NSLayoutConstraintOrientationHorizontal];
        NSStackView* texts = [NSStackView stackViewWithViews:@[ place, title ]];
        texts.orientation = NSUserInterfaceLayoutOrientationVertical;
        texts.alignment = NSLayoutAttributeLeading;
        texts.spacing = theme::kMenuHeadTextGap;
        [texts setContentHuggingPriority:NSLayoutPriorityDefaultLow forOrientation:NSLayoutConstraintOrientationHorizontal];
        NSStackView* line = Row(@[ thumb, texts ]);
        line.spacing = theme::kMenuGap;
        Fill(head, line);
        [menu addItem:ViewItem(head)];
    }
    // The experience modes (SPEC 2.4, 14.1), under the scene: see modeMenuItem.
    [menu addItem:[self modeMenuItem]];
    // The scenes, numbered in the order N/P step through; a long library goes into a submenu.
    NSMenu* list = menu;
    if (self.scenes.count > NSUInteger(theme::kMenuMaxScenes)) {
        NSMenuItem* more = [menu addItemWithTitle:[NSString stringWithFormat:@"風景（%lu）", (unsigned long)self.scenes.count] action:nil keyEquivalent:@""];
        list = [[NSMenu alloc] initWithTitle:@"風景"];
        list.autoenablesItems = NO;
        more.submenu = list;
    }
    NSString* shown = Str(scene[@"pack_id"]);
    int number = 0;
    for (id raw in self.scenes) {
        NSDictionary* sc = Dict(raw);
        if (!sc) continue;
        const BOOL problem = Str(sc[@"problem"]).length > 0;
        NSString* label = Bool(sc[@"builtin"]) || problem ? @"—" : [NSString stringWithFormat:@"%02d", ++number];
        [list addItem:[self sceneRow:sc number:label current:[Str(sc[@"pack_id"]) isEqualToString:shown] enabled:!problem]];
    }
    if (!self.scenes.count) [list addItemWithTitle:@"（風景をまだ読み込んでいません）" action:nil keyEquivalent:@""].enabled = NO;
    [menu addItem:NSMenuItem.separatorItem];
    // Tracking, and the volume when the scene has sound.
    if (s) {
        NSTextField* label = ThemeLabel(theme::body(theme::kMenuTextSize), theme::ink());
        label.stringValue = @"頭の追跡";
        [label setContentHuggingPriority:NSLayoutPriorityDefaultLow forOrientation:NSLayoutConstraintOrientationHorizontal];
        NSTextField* key = ThemeLabel(theme::mono(theme::kLabelSize), theme::textMuted());
        key.stringValue = @"⌘T";
        MVSwitch* toggle = Switch(Bool(Dict(s[@"tracking"])[@"enabled"]), @"頭の追跡", ^(BOOL on) {
            [weakSelf post:@"/api/v1/tracking" body:@{@"enabled" : @(on)}];
        });
        [menu addItem:[self controlRow:@[ label, key, toggle ]]];
    }
    NSDictionary* audio = Dict(Dict(s[@"playback"])[@"audio"]);
    if (audio) {
        NSTextField* label = ThemeLabel(theme::body(theme::kMenuTextSize), theme::ink());
        label.stringValue = @"音量";
        [label.widthAnchor constraintEqualToConstant:theme::kMenuVolumeLabel].active = YES;
        const int percent = madoverse::volumePercent(Num(audio[@"volume_db"], -6));
        NSTextField* value = ThemeLabel(theme::mono(theme::kLabelSize), theme::textMuted());
        value.stringValue = [NSString stringWithFormat:@"%d", percent];
        value.alignment = NSTextAlignmentRight;
        [value.widthAnchor constraintEqualToConstant:theme::kMenuVolumeValue].active = YES;
        NSSlider* slider = [NSSlider sliderWithValue:percent minValue:0 maxValue:100 target:nil action:nil];
        slider.continuous = NO;
        slider.controlSize = NSControlSizeSmall;
        slider.trackFillColor = theme::accent();
        Relabel(slider, Bool(audio[@"muted"]) ? @"音量（消音中）" : @"音量");
        [slider setContentHuggingPriority:NSLayoutPriorityDefaultLow forOrientation:NSLayoutConstraintOrientationHorizontal];
        __weak NSSlider* weakSlider = slider;
        OnAction(slider, ^{
            value.stringValue = [NSString stringWithFormat:@"%ld", lround(weakSlider.doubleValue)];
            [weakSelf setVolumePercent:weakSlider.doubleValue];
        });
        [menu addItem:[self controlRow:@[ label, slider, value ]]];
    }
    // The raindrops on the glass, when the scene has them (SPEC 2.4): on or off, and how strong the rain is
    // (0..200 % of the scene's own; the rain falling and its sound follow). The Window keeps both.
    NSDictionary* rain = Dict(s[@"glass_drops_setting"]);
    if (Dict(s[@"glass_drops"]) && rain) {
        NSTextField* label = ThemeLabel(theme::body(theme::kMenuTextSize), theme::ink());
        label.stringValue = @"ガラスの雨粒";
        [label setContentHuggingPriority:NSLayoutPriorityDefaultLow forOrientation:NSLayoutConstraintOrientationHorizontal];
        MVSwitch* toggle = Switch(Bool(rain[@"enabled"]), @"ガラスの雨粒", ^(BOOL on) {
            [weakSelf post:@"/api/v1/glass-drops" body:@{@"enabled" : @(on)}];
        });
        [menu addItem:[self controlRow:@[ label, toggle ]]];
        NSTextField* strength = ThemeLabel(theme::body(theme::kMenuTextSize), theme::ink());
        strength.stringValue = @"雨";
        [strength.widthAnchor constraintEqualToConstant:theme::kMenuVolumeLabel].active = YES;
        const long percent = lround(Num(rain[@"scale"], 1) * 100);
        NSTextField* value = ThemeLabel(theme::mono(theme::kLabelSize), theme::textMuted());
        value.stringValue = [NSString stringWithFormat:@"%ld", percent];
        value.alignment = NSTextAlignmentRight;
        [value.widthAnchor constraintEqualToConstant:theme::kMenuVolumeValue].active = YES;
        NSSlider* slider = [NSSlider sliderWithValue:double(percent) minValue:0 maxValue:Num(rain[@"max_scale"], 2) * 100 target:nil action:nil];
        slider.continuous = NO;
        slider.controlSize = NSControlSizeSmall;
        slider.trackFillColor = theme::accent();
        Relabel(slider, @"雨の強さ（風景の雨を100として）");
        [slider setContentHuggingPriority:NSLayoutPriorityDefaultLow forOrientation:NSLayoutConstraintOrientationHorizontal];
        __weak NSSlider* weakSlider = slider;
        OnAction(slider, ^{
            value.stringValue = [NSString stringWithFormat:@"%ld", lround(weakSlider.doubleValue)];
            [weakSelf post:@"/api/v1/glass-drops" body:@{@"scale" : @(lround(weakSlider.doubleValue) / 100.0)}];
        });
        [menu addItem:[self controlRow:@[ strength, slider, value ]]];
    }
    [menu addItem:NSMenuItem.separatorItem];
    // The windows and the rest of what was here (the strip, play and pause).
    [self add:menu title:self.display.isVisible ? @"窓を隠す" : @"窓を開く" action:@selector(toggleDisplay:) key:@"o"];
    [self add:menu title:@"操作帯を表示（Tab）" action:@selector(showStripFromMenu:) key:nil].enabled = self.display.isVisible;
    [self add:menu title:@"顔合わせをやり直す" action:@selector(restartAlignment:) key:@"r"].enabled = Bool(Dict(s[@"alignment"])[@"enabled"]);
    [self addDebugViewItem:menu status:s];
    NSDictionary* playback = Dict(s[@"playback"]);
    if (playback) [self add:menu title:Bool(playback[@"playing"]) ? @"一時停止（space）" : @"再生（space）" action:@selector(togglePlay:) key:nil];
    [self add:menu title:@"ライブラリと取込…" action:@selector(openLibrary:) key:@"l"];
    [self add:menu title:@"メインメニュー" action:@selector(showHomeFromMenu:) key:@"0"];
    [self add:menu title:@"設定・診断…" action:@selector(openControlPage:) key:@","];
    [menu addItem:NSMenuItem.separatorItem];
    // Last: is the Window answering, is the Studio up; quit.
    {
        MVMenuRow* foot = [[MVMenuRow alloc] initWithFrame:NSMakeRect(0, 0, theme::kMenuWidth, theme::kMenuFootHeight)];
        const BOOL studio = Bool(Dict(s[@"studio"])[@"available"]);
        NSStackView* window = [self stateDot:s ? theme::accent() : theme::problemDot() text:s ? @"Window" : @"Window（応答なし）"];
        NSStackView* studioDot = [self stateDot:studio ? theme::accent() : theme::dotOff() text:studio ? @"Studio" : @"Studio（停止中）"];
        NSStackView* states = Row(@[ window, studioDot ]);
        states.spacing = theme::kMenuStateGap;
        [states setContentHuggingPriority:NSLayoutPriorityDefaultLow forOrientation:NSLayoutConstraintOrientationHorizontal];
        NSMutableAttributedString* q = [[NSMutableAttributedString alloc]
            initWithString:@"終了 "
                attributes:@{NSFontAttributeName : theme::body(theme::kMenuTextSize), NSForegroundColorAttributeName : theme::ink()}];
        [q appendAttributedString:[[NSAttributedString alloc] initWithString:@"⌘Q"
                                                                  attributes:@{NSFontAttributeName : theme::mono(theme::kLabelSize),
                                                                               NSForegroundColorAttributeName : theme::textMuted()}]];
        NSButton* quit = [NSButton buttonWithTitle:@"" target:nil action:nil];
        quit.bordered = NO;
        quit.attributedTitle = q;
        Relabel(quit, @"Madoverse を終了");
        OnAction(quit, ^{
            [menu cancelTracking];
            [weakSelf quit:nil];
        });
        Fill(foot, Row(@[ states, quit ]));
        [menu addItem:ViewItem(foot)];
    }
}
- (NSStackView*)stateDot:(NSColor*)colour text:(NSString*)text {
    NSView* dot = [[NSView alloc] init];
    dot.wantsLayer = YES;
    dot.layer.cornerRadius = theme::kMenuDot / 2;
    dot.layer.backgroundColor = colour.CGColor;
    [dot.widthAnchor constraintEqualToConstant:theme::kMenuDot].active = YES;
    [dot.heightAnchor constraintEqualToConstant:theme::kMenuDot].active = YES;
    NSTextField* label = ThemeLabel(theme::mono(theme::kLabelSize), theme::textMuted());
    label.stringValue = text;
    NSStackView* row = Row(@[ dot, label ]);
    row.spacing = theme::kCornerLineGap;
    return row;
}

// The application's 操作 menu: plain items, so that their shortcuts work from anywhere in the app.
- (void)fillControlMenu:(NSMenu*)menu {
    [menu removeAllItems];
    NSDictionary* s = self.status;
    [menu addItem:[self modeMenuItem]];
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
    NSMenuItem* track = [self add:menu title:@"頭の追跡" action:@selector(toggleTracking:) key:@"t"];
    track.state = Bool(Dict(s[@"tracking"])[@"enabled"]) ? NSControlStateValueOn : NSControlStateValueOff;
    track.enabled = s != nil;
    [self add:menu title:@"顔合わせをやり直す（R）" action:@selector(restartAlignment:) key:@"r"].enabled = Bool(Dict(s[@"alignment"])[@"enabled"]);
    [self addDebugViewItem:menu status:s];
    NSDictionary* playback = Dict(s[@"playback"]);
    [self add:menu title:Bool(playback[@"playing"]) ? @"一時停止（space）" : @"再生（space）" action:@selector(togglePlay:) key:nil].enabled = playback != nil;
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
    // The raindrops on the glass (SPEC 2.4): on or off, and the rain's strength (the scene's rain = ふつう).
    NSDictionary* rain = Dict(s[@"glass_drops_setting"]);
    NSMenuItem* rainItem = [menu addItemWithTitle:@"雨" action:nil keyEquivalent:@""];
    NSMenu* rains = [[NSMenu alloc] initWithTitle:@"雨"];
    rains.autoenablesItems = NO;
    NSMenuItem* drops = [self add:rains title:@"ガラスの雨粒" action:@selector(toggleGlassDrops:) key:nil];
    drops.state = Bool(rain[@"enabled"]) ? NSControlStateValueOn : NSControlStateValueOff;
    [rains addItem:NSMenuItem.separatorItem];
    const double scale = Num(rain[@"scale"], 1);
    NSArray* steps = @[ @[ @"雨なし", @0 ], @[ @"弱い", @0.5 ], @[ @"ふつう（風景のまま）", @1 ], @[ @"強い", @1.5 ], @[ @"とても強い", @2 ] ];
    for (NSArray* step in steps) {
        NSMenuItem* item = [self add:rains title:step[0] action:@selector(setRainItem:) key:nil];
        item.representedObject = step[1];
        item.state = std::abs(scale - [step[1] doubleValue]) < 0.05 ? NSControlStateValueOn : NSControlStateValueOff;
    }
    rainItem.submenu = rains;
    rainItem.enabled = Dict(s[@"glass_drops"]) != nil && rain != nil;
    [menu addItem:NSMenuItem.separatorItem];
    [self add:menu title:@"ライブラリと取込…" action:@selector(openLibrary:) key:@"l"];
    [self add:menu title:@"メインメニュー" action:@selector(showHomeFromMenu:) key:@"0"]; // ⌘H is the system's Hide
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
// The experience modes (SPEC 2.4, 14.1) for the menu bar item and the 操作 menu: the current one ticked,
// one that cannot be chosen greyed with its reason. The Window decides and switches (POST
// /api/v1/experience); nothing is decided here.
- (NSMenuItem*)modeMenuItem {
    NSDictionary* experience = Dict(self.status[@"experience"]);
    NSString* current = @"";
    for (id raw in Arr(experience[@"modes"]))
        if (Bool(Dict(raw)[@"current"])) current = Str(Dict(raw)[@"title"]);
    NSMenuItem* modeItem = [[NSMenuItem alloc] initWithTitle:current.length ? [@"モード：" stringByAppendingString:current] : @"モード"
                                                      action:nil
                                               keyEquivalent:@""];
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
    return modeItem;
}
- (void)chooseMode:(NSMenuItem*)item {
    [self post:@"/api/v1/experience" body:@{@"mode" : Str(item.representedObject)}];
}
- (void)activateScene:(NSMenuItem*)item {
    [self activateSceneDict:Dict(item.representedObject)];
}
- (void)activateSceneDict:(NSDictionary*)scene {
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
    [self setVolumePercent:slider.doubleValue];
}
- (void)setVolumePercent:(double)percent {
    [self post:[NSString stringWithFormat:@"/api/v1/playback?volume_db=%.1f", madoverse::volumeDbForPercent(percent)] body:@{}];
}
- (void)toggleGlassDrops:(id)sender {
    (void)sender;
    [self post:@"/api/v1/glass-drops" body:@{@"enabled" : @(!Bool(Dict(self.status[@"glass_drops_setting"])[@"enabled"]))}];
}
- (void)setRainItem:(NSMenuItem*)item {
    [self post:@"/api/v1/glass-drops" body:@{@"scale" : item.representedObject}];
}
- (void)setVolumeItem:(NSMenuItem*)item {
    [self post:[NSString stringWithFormat:@"/api/v1/playback?volume_db=%@&mute=0", item.representedObject] body:@{}];
}
- (void)toggleTracking:(id)sender {
    (void)sender;
    self.lastActivity = NSDate.timeIntervalSinceReferenceDate;
    [self post:@"/api/v1/tracking" body:@{@"enabled" : @(!Bool(Dict(self.status[@"tracking"])[@"enabled"]))}];
}
// The processing view (the Window draws it at the top left: the camera, the face, the eye and the view).
- (void)addDebugViewItem:(NSMenu*)menu status:(NSDictionary*)s {
    NSDictionary* debug = Dict(s[@"debug_view"]);
    NSMenuItem* item = [self add:menu title:@"処理の様子を表示（D）" action:@selector(toggleDebugView:) key:nil];
    item.state = Bool(debug[@"enabled"]) ? NSControlStateValueOn : NSControlStateValueOff;
    item.enabled = Bool(debug[@"available"]) || Bool(debug[@"enabled"]);
    if (debug && !Bool(debug[@"available"])) item.toolTip = @"窓モードの時だけ出ます";
}
- (void)toggleDebugView:(id)sender {
    (void)sender;
    [self post:@"/api/v1/debug-view" body:@{@"enabled" : @(!Bool(Dict(self.status[@"debug_view"])[@"enabled"]))}];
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
    for (NSWindow* panel in @[ self.strip, self.topLeft, self.topRight, self.bottomLeft, self.bottomRight, self.alignPanel, self.noticePanel, self.homePanel ])
        panel.level = level;
}

@end
